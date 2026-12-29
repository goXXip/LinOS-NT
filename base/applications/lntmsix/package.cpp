/*
 * PROJECT:     LinOS NT App Package Installer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Reads, checks, installs and removes MSIX and APPX packages
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 *
 * An MSIX package is a signed ZIP file with a manifest. LinOS NT has no package identity for processes, so a
 * package is installed as an ordinary program: its files below "Program Files\WindowsApps", Start menu shortcuts,
 * protocols, file types and an entry in the list of installed programs. Only desktop programs run that way.
 */

#include "package.hpp"

#include <bcrypt.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <xmllite.h>

#include "minizip/ioapi.h"
#include "minizip/iowin32.h"
#include "minizip/unzip.h"

#include <algorithm>

namespace lntmsix
{

namespace
{

constexpr ULONGLONG MaximumManifest = 16 * 1024 * 1024;
constexpr ULONGLONG MaximumInstalledSize = 64ull * 1024 * 1024 * 1024;
constexpr wchar_t UninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
constexpr wchar_t AppPathsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths";
constexpr wchar_t PackageValue[] = L"LinOSPackageName";
constexpr wchar_t ShortcutsValue[] = L"LinOSShortcuts";
constexpr wchar_t KeysValue[] = L"LinOSKeys";

HRESULT LastError()
{
    const DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

std::wstring Join(const std::wstring &left, const std::wstring &right)
{
    return left + L"\\" + right;
}

bool Same(const std::wstring &left, const std::wstring &right)
{
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

std::wstring Wide(const std::string &text)
{
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(length, L'\0');
    if (length)
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &result[0], length);
    return result;
}

std::wstring Folder(int csidl)
{
    wchar_t path[MAX_PATH]{};
    return SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, path)) ? path : L"";
}

/* The names in the package are percent encoded; the ones in the manifest are not */
std::string DecodeName(const char *name)
{
    std::string result;
    for (; *name; ++name)
    {
        if (name[0] == '%' && isxdigit(static_cast<unsigned char>(name[1])) && isxdigit(static_cast<unsigned char>(name[2])))
        {
            const char digits[] = { name[1], name[2], 0 };
            result.push_back(static_cast<char>(strtoul(digits, nullptr, 16)));
            name += 2;
        }
        else
            result.push_back(*name);
    }
    return result;
}

/* Accepts only a name that stays below the directory it is put in */
bool SafeRelativePath(const std::wstring &name, std::wstring &path)
{
    path = name;
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.empty() || path[0] == L'\\' || path.find_first_of(L":*?\"<>|") != std::wstring::npos)
        return false;
    for (const wchar_t character : path)
    {
        if (character < 0x20)
            return false;
    }
    std::size_t start = 0;
    while (start <= path.size())
    {
        std::size_t end = path.find(L'\\', start);
        if (end == std::wstring::npos)
            end = path.size();
        const std::wstring part = path.substr(start, end - start);
        /* A trailing dot or space would name another file */
        if (part.empty() || part.back() == L'.' || part.back() == L' ')
            return false;
        start = end + 1;
    }
    return true;
}

class Archive
{
public:
    explicit Archive(const std::wstring &file)
    {
        zlib_filefunc64_def functions{};
        fill_win32_filefunc64W(&functions);
        zip_ = unzOpen2_64(file.c_str(), &functions);
    }
    ~Archive() { if (zip_) unzClose(zip_); }
    Archive(const Archive &) = delete;
    Archive &operator=(const Archive &) = delete;

    explicit operator bool() const { return zip_ != nullptr; }
    unzFile Get() const { return zip_; }

    bool Current(std::wstring &name, ULONGLONG &size) const
    {
        char raw[2048]{};
        unz_file_info64 information{};
        if (unzGetCurrentFileInfo64(zip_, &information, raw, sizeof(raw) - 1, nullptr, 0, nullptr, 0) != UNZ_OK)
            return false;
        name = Wide(DecodeName(raw));
        std::replace(name.begin(), name.end(), L'/', L'\\');
        size = information.uncompressed_size;
        return true;
    }

    bool Find(const std::wstring &wanted, ULONGLONG &size) const
    {
        std::wstring name;
        for (int result = unzGoToFirstFile(zip_); result == UNZ_OK; result = unzGoToNextFile(zip_))
        {
            if (Current(name, size) && Same(name, wanted))
                return true;
        }
        return false;
    }

    HRESULT Read(const std::wstring &name, std::vector<BYTE> &data) const
    {
        ULONGLONG size = 0;
        if (!Find(name, size))
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (size > MaximumManifest)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        if (unzOpenCurrentFile(zip_) != UNZ_OK)
            return HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
        data.resize(static_cast<std::size_t>(size));
        std::size_t done = 0;
        int read = 0;
        while (done < data.size() && (read = unzReadCurrentFile(zip_, data.data() + done, static_cast<unsigned>(data.size() - done))) > 0)
            done += read;
        const int closed = unzCloseCurrentFile(zip_);
        return done == data.size() && closed == UNZ_OK ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
    }

    /* Writes the current entry; done counts the bytes of all entries */
    HRESULT Extract(const std::wstring &target, ULONGLONG size, ULONGLONG total, ULONGLONG &done, Progress *progress) const
    {
        if (unzOpenCurrentFile(zip_) != UNZ_OK)
            return HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const HRESULT hr = LastError();
            unzCloseCurrentFile(zip_);
            return hr;
        }
        std::vector<BYTE> buffer(256 * 1024);
        HRESULT hr = S_OK;
        ULONGLONG written = 0;
        int read = 0;
        while (SUCCEEDED(hr) && (read = unzReadCurrentFile(zip_, buffer.data(), static_cast<unsigned>(buffer.size()))) > 0)
        {
            DWORD count = 0;
            if (!WriteFile(file, buffer.data(), read, &count, nullptr) || count != static_cast<DWORD>(read))
                hr = LastError();
            written += read;
            done += read;
            if (progress)
            {
                if (total)
                    progress->Percent = static_cast<LONG>(done * 100 / total);
                if (progress->Cancelled)
                    hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
        }
        CloseHandle(file);
        const int closed = unzCloseCurrentFile(zip_);
        if (SUCCEEDED(hr) && (read < 0 || closed != UNZ_OK || written != size))
            hr = HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
        if (FAILED(hr))
            DeleteFileW(target.c_str());
        return hr;
    }

private:
    unzFile zip_ = nullptr;
};

/* Calls back for each element with the names of the elements around it, and for each text */
class XmlWalker
{
public:
    virtual ~XmlWalker() {}
    HRESULT Walk(const std::vector<BYTE> &data);

protected:
    virtual void Element() = 0;
    virtual void Text(const std::wstring &text) = 0;

    std::wstring Attribute(const wchar_t *wanted)
    {
        std::wstring value;
        for (HRESULT hr = reader_->MoveToFirstAttribute(); hr == S_OK; hr = reader_->MoveToNextAttribute())
        {
            const WCHAR *name = nullptr, *text = nullptr;
            if (SUCCEEDED(reader_->GetLocalName(&name, nullptr)) && !wcscmp(name, wanted) &&
                SUCCEEDED(reader_->GetValue(&text, nullptr)) && text)
            {
                value = text;
                break;
            }
        }
        reader_->MoveToElement();
        return value;
    }

    bool Inside(const wchar_t *name) const
    {
        return std::find(path_.begin(), path_.end(), name) != path_.end();
    }

    const std::wstring &Name() const { return path_.back(); }
    std::wstring Parent() const { return path_.size() > 1 ? path_[path_.size() - 2] : std::wstring(); }

private:
    IXmlReader *reader_ = nullptr;
    std::vector<std::wstring> path_;
};

HRESULT XmlWalker::Walk(const std::vector<BYTE> &data)
{
    IStream *stream = SHCreateMemStream(data.data(), static_cast<UINT>(data.size()));
    if (!stream)
        return E_OUTOFMEMORY;
    HRESULT hr = CreateXmlReader(IID_IXmlReader, reinterpret_cast<void **>(&reader_), nullptr);
    if (SUCCEEDED(hr))
        hr = reader_->SetInput(stream);
    XmlNodeType type = XmlNodeType_None;
    while (SUCCEEDED(hr) && (hr = reader_->Read(&type)) == S_OK)
    {
        const WCHAR *text = nullptr;
        if (type == XmlNodeType_Element)
        {
            hr = reader_->GetLocalName(&text, nullptr);
            if (FAILED(hr))
                break;
            path_.push_back(text);
            const bool empty = reader_->IsEmptyElement() != FALSE;
            Element();
            if (empty)
                path_.pop_back();
        }
        else if (type == XmlNodeType_EndElement)
        {
            if (!path_.empty())
                path_.pop_back();
        }
        else if ((type == XmlNodeType_Text || type == XmlNodeType_CDATA) && !path_.empty())
        {
            if (SUCCEEDED(reader_->GetValue(&text, nullptr)) && text)
                Text(text);
        }
    }
    if (reader_)
        reader_->Release();
    reader_ = nullptr;
    stream->Release();
    return FAILED(hr) ? hr : S_OK;
}

class ManifestReader : public XmlWalker
{
public:
    explicit ManifestReader(Package &package) : package_(package) {}

protected:
    void Element() override
    {
        const std::wstring &name = Name();
        if (name == L"Identity" && Parent() == L"Package")
        {
            package_.Name = Attribute(L"Name");
            package_.Publisher = Attribute(L"Publisher");
            package_.Version = Attribute(L"Version");
            package_.Architecture = Attribute(L"ProcessorArchitecture");
            package_.ResourceId = Attribute(L"ResourceId");
            if (package_.Architecture.empty())
                package_.Architecture = L"neutral";
        }
        else if (name == L"PackageDependency" && Parent() == L"Dependencies")
            package_.Dependencies.push_back(Attribute(L"Name"));
        else if (name == L"Application" && Parent() == L"Applications")
        {
            Application application;
            application.Id = Attribute(L"Id");
            application.Executable = Attribute(L"Executable");
            application.Parameters = Attribute(L"Parameters");
            application.Desktop = Same(Attribute(L"EntryPoint"), L"Windows.FullTrustApplication") ||
                                  Same(Attribute(L"TrustLevel"), L"mediumIL") ||
                                  Same(Attribute(L"RuntimeBehavior"), L"packagedClassicApp") ||
                                  Same(Attribute(L"RuntimeBehavior"), L"win32App");
            package_.Applications.push_back(application);
        }
        else if (!package_.Applications.empty() && Inside(L"Application"))
            ApplicationElement(name, package_.Applications.back());
    }

    void Text(const std::wstring &text) override
    {
        const std::wstring &name = Name();
        if (Parent() == L"Properties")
        {
            if (name == L"DisplayName")
                package_.DisplayName = text;
            else if (name == L"PublisherDisplayName")
                package_.PublisherDisplayName = text;
            else if (name == L"Logo")
                package_.Logo = text;
            else if (name == L"Framework")
                package_.Framework = text == L"true";
        }
        else if (!package_.Applications.empty() && !package_.Applications.back().FileTypes.empty() &&
                 Inside(L"FileTypeAssociation"))
        {
            FileType &type = package_.Applications.back().FileTypes.back();
            if (name == L"FileType")
                type.Extensions.push_back(text);
            else if (name == L"DisplayName")
                type.DisplayName = text;
        }
    }

private:
    void ApplicationElement(const std::wstring &name, Application &application)
    {
        if (name == L"VisualElements")
        {
            application.DisplayName = Attribute(L"DisplayName");
            application.Description = Attribute(L"Description");
            application.Hidden = Attribute(L"AppListEntry") == L"none";
        }
        else if (name == L"Extension")
            extensionExecutable_ = Attribute(L"Executable");
        else if (name == L"Protocol")
            application.Protocols.push_back(Attribute(L"Name"));
        else if (name == L"FileTypeAssociation")
        {
            FileType type;
            type.Name = Attribute(L"Name");
            application.FileTypes.push_back(type);
        }
        else if (name == L"ExecutionAlias")
        {
            Alias alias;
            alias.Name = Attribute(L"Alias");
            alias.Executable = extensionExecutable_.empty() ? application.Executable : extensionExecutable_;
            application.Aliases.push_back(alias);
        }
    }

    Package &package_;
    std::wstring extensionExecutable_;
};

struct BundledPackage
{
    std::wstring File;
    std::wstring Architecture;
};

class BundleReader : public XmlWalker
{
public:
    std::vector<BundledPackage> Packages;

protected:
    void Element() override
    {
        if (Name() != L"Package" || Attribute(L"Type") != L"application")
            return;
        BundledPackage package;
        package.File = Attribute(L"FileName");
        package.Architecture = Attribute(L"Architecture");
        if (package.Architecture.empty())
            package.Architecture = L"neutral";
        Packages.push_back(package);
    }

    void Text(const std::wstring &) override {}
};

/* How well a package fits this machine; 0 is not at all */
int ArchitectureRank(const std::wstring &architecture)
{
    SYSTEM_INFO information{};
    GetNativeSystemInfo(&information);
    if (Same(architecture, L"neutral"))
        return 2;
    switch (information.wProcessorArchitecture)
    {
        case PROCESSOR_ARCHITECTURE_AMD64:
            return Same(architecture, L"x64") ? 3 : Same(architecture, L"x86") ? 1 : 0;
        case PROCESSOR_ARCHITECTURE_ARM64:
            return Same(architecture, L"arm64") ? 3 : 0;
        case PROCESSOR_ARCHITECTURE_INTEL:
            return Same(architecture, L"x86") ? 3 : 0;
        default:
            return 0;
    }
}

/* The values of a distinguished name, sorted: the names of the fields differ between the manifest and the system */
std::vector<std::wstring> NameValues(const std::wstring &name)
{
    std::vector<std::wstring> values;
    std::size_t position = 0;
    while ((position = name.find(L'=', position)) != std::wstring::npos)
    {
        std::wstring value;
        ++position;
        while (position < name.size() && name[position] == L' ')
            ++position;
        if (position < name.size() && name[position] == L'"')
        {
            for (++position; position < name.size(); ++position)
            {
                if (name[position] == L'"')
                {
                    if (position + 1 >= name.size() || name[position + 1] != L'"')
                        break;
                    ++position;
                }
                value.push_back(name[position]);
            }
            ++position;
        }
        else
        {
            while (position < name.size() && name[position] != L',' && name[position] != L'+')
                value.push_back(name[position++]);
            while (!value.empty() && value.back() == L' ')
                value.pop_back();
        }
        values.push_back(value);
    }
    std::sort(values.begin(), values.end());
    return values;
}

std::wstring CertificateSubject(PCCERT_CONTEXT certificate)
{
    const DWORD format = CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG;
    const DWORD length = CertNameToStrW(X509_ASN_ENCODING, &certificate->pCertInfo->Subject, format, nullptr, 0);
    std::vector<wchar_t> text(length + 1);
    CertNameToStrW(X509_ASN_ENCODING, &certificate->pCertInfo->Subject, format, text.data(), length);
    return text.data();
}

HRESULT CheckSignature(const std::wstring &file, std::wstring &signer, std::wstring &subject)
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO information{};
    WINTRUST_DATA data{};

    information.cbStruct = sizeof(information);
    information.pcwszFilePath = file.c_str();
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &information;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    HRESULT hr = static_cast<HRESULT>(WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data));
    if (hr > 0)
        hr = HRESULT_FROM_WIN32(hr);
    if (SUCCEEDED(hr))
    {
        CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR *signerData = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT *certificate = signerData ? WTHelperGetProvCertFromChain(signerData, 0) : nullptr;
        if (certificate && certificate->pCert)
        {
            wchar_t name[256]{};
            CertGetNameStringW(certificate->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, ARRAYSIZE(name));
            signer = name;
            subject = CertificateSubject(certificate->pCert);
        }
        else
            hr = TRUST_E_NO_SIGNER_CERT;
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return hr;
}

/* "ms-resource:" names a text in resources.pri, which is not read */
bool IsResource(const std::wstring &text)
{
    return text.empty() || _wcsnicmp(text.c_str(), L"ms-resource:", 12) == 0;
}

void SetFallbackNames(Package &package)
{
    if (IsResource(package.DisplayName))
    {
        const std::size_t dot = package.Name.rfind(L'.');
        package.DisplayName = dot == std::wstring::npos ? package.Name : package.Name.substr(dot + 1);
        for (const Application &application : package.Applications)
        {
            if (!IsResource(application.DisplayName))
            {
                package.DisplayName = application.DisplayName;
                break;
            }
        }
    }
    if (IsResource(package.PublisherDisplayName))
        package.PublisherDisplayName = package.Signer;
    for (Application &application : package.Applications)
    {
        if (IsResource(application.DisplayName))
            application.DisplayName = package.Applications.size() == 1 ? package.DisplayName : package.DisplayName + L" " + application.Id;
        if (IsResource(application.Description))
            application.Description.clear();
        for (FileType &type : application.FileTypes)
        {
            if (IsResource(type.DisplayName))
                type.DisplayName = application.DisplayName;
        }
    }
}

/* The picture is there as named or only as "name.scale-200.png" and the like */
void ReadLogo(const Archive &archive, Package &package)
{
    std::wstring wanted = package.Logo;
    std::replace(wanted.begin(), wanted.end(), L'/', L'\\');
    const std::size_t dot = wanted.rfind(L'.');
    if (dot == std::wstring::npos)
        return;
    const std::wstring stem = wanted.substr(0, dot) + L".scale-", extension = wanted.substr(dot);
    std::wstring name, best;
    ULONGLONG size = 0, bestSize = 0;
    for (int result = unzGoToFirstFile(archive.Get()); result == UNZ_OK; result = unzGoToNextFile(archive.Get()))
    {
        if (!archive.Current(name, size) || size > 1024 * 1024 || size <= bestSize)
            continue;
        if (Same(name, wanted) ||
            (name.size() > stem.size() + extension.size() && _wcsnicmp(name.c_str(), stem.c_str(), stem.size()) == 0 &&
             Same(name.substr(name.size() - extension.size()), extension)))
        {
            best = name;
            bestSize = size;
        }
    }
    if (!best.empty() && FAILED(archive.Read(best, package.LogoImage)))
        package.LogoImage.clear();
}

HRESULT ReadPackage(const std::wstring &file, Package &package)
{
    Archive archive(file);
    if (!archive)
        return E_NOT_A_PACKAGE;
    std::vector<BYTE> manifest;
    HRESULT hr = archive.Read(L"AppxManifest.xml", manifest);
    if (FAILED(hr))
        return E_NOT_A_PACKAGE;
    ManifestReader reader(package);
    hr = reader.Walk(manifest);
    if (FAILED(hr))
        return hr;
    /* The full name becomes a directory and a registry key */
    if (package.Name.empty() || package.Publisher.empty() || package.Version.empty() ||
        package.FullName().find_first_of(L"\\/:*?\"<>|") != std::wstring::npos || package.FullName()[0] == L'.')
        return E_NOT_A_PACKAGE;

    std::wstring name;
    ULONGLONG size = 0;
    for (int result = unzGoToFirstFile(archive.Get()); result == UNZ_OK; result = unzGoToNextFile(archive.Get()))
    {
        if (!archive.Current(name, size))
            return HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
        package.Size += size;
        if (package.Size > MaximumInstalledSize)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    ReadLogo(archive, package);
    return S_OK;
}

HRESULT CheckPackage(Package &package)
{
    std::wstring subject;
    HRESULT hr = CheckSignature(package.File, package.Signer, subject);
    if (FAILED(hr))
        return hr;
    /* Without this anyone with a certificate could pass a package off as somebody else's */
    if (NameValues(subject) != NameValues(package.Publisher))
        return E_PUBLISHER_MISMATCH;
    if (!ArchitectureRank(package.Architecture))
        return E_WRONG_MACHINE;
    std::vector<Application> desktop;
    std::wstring path;
    for (const Application &application : package.Applications)
    {
        if (application.Desktop && SafeRelativePath(application.Executable, path))
            desktop.push_back(application);
    }
    if (desktop.empty())
        return package.Applications.empty() ? E_NO_APPLICATION : E_STORE_APP;
    package.Applications = desktop;
    SetFallbackNames(package);
    return S_OK;
}

HRESULT ExtractFromBundle(const Archive &archive, const std::vector<BYTE> &manifest, std::wstring &file)
{
    BundleReader reader;
    HRESULT hr = reader.Walk(manifest);
    if (FAILED(hr))
        return hr;
    const BundledPackage *best = nullptr;
    for (const BundledPackage &package : reader.Packages)
    {
        if (ArchitectureRank(package.Architecture) && (!best || ArchitectureRank(package.Architecture) > ArchitectureRank(best->Architecture)))
            best = &package;
    }
    if (!best)
        return E_WRONG_MACHINE;
    ULONGLONG size = 0, done = 0;
    if (!archive.Find(best->File, size))
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    wchar_t directory[MAX_PATH]{}, name[MAX_PATH]{};
    if (!GetTempPathW(ARRAYSIZE(directory), directory) || !GetTempFileNameW(directory, L"msx", 0, name))
        return LastError();
    file = name;
    hr = archive.Extract(file, size, size, done, nullptr);
    if (FAILED(hr))
        DeleteFileW(name);
    return hr;
}

void DeleteTree(const std::wstring &directory)
{
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(Join(directory, L"*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L".."))
                continue;
            const std::wstring child = Join(directory, data.cFileName);
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                DeleteTree(child);
            else
            {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (!((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(child.c_str()) : DeleteFileW(child.c_str())))
                    MoveFileExW(child.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    if (!RemoveDirectoryW(directory.c_str()))
        MoveFileExW(directory.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

std::wstring PackagesRoot(bool machine)
{
    return Join(machine ? Folder(CSIDL_PROGRAM_FILES) : Join(Folder(CSIDL_LOCAL_APPDATA), L"Programs"), L"WindowsApps");
}

HRESULT ExtractAll(const Package &package, const std::wstring &target, Progress &progress)
{
    Archive archive(package.File);
    if (!archive)
        return E_NOT_A_PACKAGE;
    std::wstring name, path;
    ULONGLONG size = 0, done = 0;
    int result;
    for (result = unzGoToFirstFile(archive.Get()); result == UNZ_OK; result = unzGoToNextFile(archive.Get()))
    {
        if (!archive.Current(name, size))
            return HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
        if (!name.empty() && name.back() == L'\\')
            continue;
        if (!SafeRelativePath(name, path))
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        const std::wstring file = Join(target, path);
        const std::wstring directory = file.substr(0, file.rfind(L'\\'));
        const int created = SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
        if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS && created != ERROR_FILE_EXISTS)
            return HRESULT_FROM_WIN32(created);
        const HRESULT hr = archive.Extract(file, size, package.Size, done, &progress);
        if (FAILED(hr))
            return hr;
    }
    return result == UNZ_END_OF_LIST_OF_FILE ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
}

bool SetText(HKEY key, const wchar_t *name, const std::wstring &value)
{
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

void SetList(HKEY key, const wchar_t *name, const std::vector<std::wstring> &values)
{
    std::wstring data;
    for (const std::wstring &value : values)
        data.append(value.c_str(), value.size() + 1);
    data.push_back(L'\0');
    RegSetValueExW(key, name, 0, REG_MULTI_SZ, reinterpret_cast<const BYTE *>(data.data()),
                   static_cast<DWORD>(data.size() * sizeof(wchar_t)));
}

std::wstring GetText(HKEY root, const std::wstring &subKey, const wchar_t *name)
{
    DWORD size = 0;
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return std::wstring();
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 1);
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, data.data(), &size) != ERROR_SUCCESS)
        return std::wstring();
    return data.data();
}

std::vector<std::wstring> GetList(HKEY root, const std::wstring &subKey, const wchar_t *name)
{
    std::vector<std::wstring> values;
    DWORD size = 0;
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_MULTI_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return values;
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 2);
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_MULTI_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, data.data(), &size) != ERROR_SUCCESS)
        return values;
    for (const wchar_t *text = data.data(); *text; text += wcslen(text) + 1)
        values.push_back(text);
    return values;
}

HKEY CreateKey(HKEY root, const std::wstring &subKey)
{
    HKEY key = nullptr;
    return RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) ==
           ERROR_SUCCESS ? key : nullptr;
}

/* Registers a class that opens its argument with the program */
bool RegisterClass(HKEY root, const std::wstring &subKey, const std::wstring &title, bool protocol, const std::wstring &executable)
{
    HKEY key = CreateKey(root, subKey);
    if (!key)
        return false;
    SetText(key, nullptr, title);
    if (protocol)
        SetText(key, L"URL Protocol", L"");
    RegCloseKey(key);
    if ((key = CreateKey(root, subKey + L"\\DefaultIcon")) != nullptr)
    {
        SetText(key, nullptr, L"\"" + executable + L"\",0");
        RegCloseKey(key);
    }
    key = CreateKey(root, subKey + L"\\shell\\open\\command");
    if (!key)
        return false;
    const bool done = SetText(key, nullptr, L"\"" + executable + L"\" \"%1\"");
    RegCloseKey(key);
    return done;
}

bool PlainName(const std::wstring &name)
{
    return !name.empty() && name.find_first_of(L"\\/:*?\"<>|") == std::wstring::npos;
}

struct Registration
{
    std::vector<std::wstring> Keys;         /* below the root, removed with the package */
    std::vector<std::wstring> Shortcuts;
};

void RegisterApplication(HKEY root, const Package &package, const Application &application, const std::wstring &directory,
                         Registration &registration)
{
    const std::wstring classes = L"Software\\Classes\\";
    const std::wstring executable = Join(directory, application.Executable);

    for (const std::wstring &protocol : application.Protocols)
    {
        if (!PlainName(protocol))
            continue;
        const std::wstring subKey = classes + protocol;
        /* A protocol that already belongs to another program stays with it */
        const std::wstring command = GetText(root, subKey + L"\\shell\\open\\command", nullptr);
        if (!command.empty() && !StrStrIW(command.c_str(), (L"\\WindowsApps\\" + package.Name + L"_").c_str()))
            continue;
        if (RegisterClass(root, subKey, L"URL:" + protocol, true, executable))
            registration.Keys.push_back(subKey);
    }
    for (const FileType &type : application.FileTypes)
    {
        if (!PlainName(type.Name))
            continue;
        const std::wstring program = package.FamilyName() + L"." + application.Id + L"." + type.Name;
        if (!RegisterClass(root, classes + program, type.DisplayName, false, executable))
            continue;
        registration.Keys.push_back(classes + program);
        for (const std::wstring &extension : type.Extensions)
        {
            if (!PlainName(extension) || extension[0] != L'.' || extension.size() < 2)
                continue;
            HKEY key = CreateKey(root, classes + extension + L"\\OpenWithProgids");
            if (key)
            {
                RegSetValueExW(key, program.c_str(), 0, REG_NONE, nullptr, 0);
                RegCloseKey(key);
            }
            if (GetText(HKEY_CLASSES_ROOT, extension, nullptr).empty() && (key = CreateKey(root, classes + extension)) != nullptr)
            {
                SetText(key, nullptr, program);
                RegCloseKey(key);
            }
        }
    }
    for (const Alias &alias : application.Aliases)
    {
        std::wstring path;
        if (!PlainName(alias.Name) || !SafeRelativePath(alias.Executable, path))
            continue;
        const std::wstring subKey = Join(AppPathsKey, alias.Name);
        const std::wstring previous = GetText(root, subKey, nullptr);
        if (!previous.empty() && !StrStrIW(previous.c_str(), (L"\\WindowsApps\\" + package.Name + L"_").c_str()))
            continue;
        HKEY key = CreateKey(root, subKey);
        if (!key)
            continue;
        SetText(key, nullptr, Join(directory, path));
        RegCloseKey(key);
        registration.Keys.push_back(subKey);
    }
}

std::wstring FileTitle(std::wstring name)
{
    for (wchar_t &character : name)
    {
        if (character < 0x20 || wcschr(L"\\/:*?\"<>|", character))
            character = L'_';
    }
    return name;
}

HRESULT CreateShortcut(const std::wstring &file, const Application &application, const std::wstring &executable)
{
    IShellLinkW *link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link));
    if (FAILED(hr))
        return hr;
    link->SetPath(executable.c_str());
    link->SetArguments(application.Parameters.c_str());
    link->SetDescription(application.Description.substr(0, 250).c_str());
    link->SetWorkingDirectory(executable.substr(0, executable.rfind(L'\\')).c_str());
    link->SetIconLocation(executable.c_str(), 0);
    IPersistFile *persist = nullptr;
    hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&persist));
    if (SUCCEEDED(hr))
    {
        hr = persist->Save(file.c_str(), TRUE);
        persist->Release();
    }
    link->Release();
    return hr;
}

struct InstalledEntry
{
    HKEY Root;
    std::wstring FullName;
    std::wstring Name;
    std::wstring Location;
};

void ListInstalled(HKEY root, std::vector<InstalledEntry> &entries)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, UninstallKey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return;
    wchar_t name[256];
    for (DWORD index = 0;; ++index)
    {
        DWORD length = ARRAYSIZE(name);
        if (RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        InstalledEntry entry;
        entry.Root = root;
        entry.FullName = name;
        entry.Name = GetText(root, Join(UninstallKey, name), PackageValue);
        entry.Location = GetText(root, Join(UninstallKey, name), L"InstallLocation");
        if (!entry.Name.empty())
            entries.push_back(entry);
    }
    RegCloseKey(key);
}

std::vector<InstalledEntry> Installed()
{
    std::vector<InstalledEntry> entries;
    ListInstalled(HKEY_LOCAL_MACHINE, entries);
    ListInstalled(HKEY_CURRENT_USER, entries);
    return entries;
}

bool EndsWith(const std::wstring &text, const std::wstring &end)
{
    return text.size() >= end.size() && Same(text.substr(text.size() - end.size()), end);
}

HRESULT RemoveEntry(const InstalledEntry &entry)
{
    const std::wstring subKey = Join(UninstallKey, entry.FullName);
    /* Only a directory this program has made is ever deleted */
    if (!EndsWith(entry.Location, L"\\WindowsApps\\" + entry.FullName))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    /* The registrations of a newer version have replaced the ones of this package */
    for (const std::wstring &key : GetList(entry.Root, subKey, KeysValue))
    {
        const std::wstring command = GetText(entry.Root, key + L"\\shell\\open\\command", nullptr) + GetText(entry.Root, key, nullptr);
        if (!key.empty() && StrStrIW(command.c_str(), (entry.Location + L"\\").c_str()))
            RegDeleteTreeW(entry.Root, key.c_str());
    }
    for (const std::wstring &shortcut : GetList(entry.Root, subKey, ShortcutsValue))
    {
        bool shared = false;
        for (const InstalledEntry &other : Installed())
        {
            if (Same(other.FullName, entry.FullName))
                continue;
            for (const std::wstring &used : GetList(other.Root, Join(UninstallKey, other.FullName), ShortcutsValue))
                shared = shared || Same(used, shortcut);
        }
        if (!shared && EndsWith(shortcut, L".lnk"))
        {
            DeleteFileW(shortcut.c_str());
            SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, shortcut.c_str(), nullptr);
        }
    }
    DeleteTree(entry.Location);
    RegDeleteKeyExW(entry.Root, subKey.c_str(), KEY_WOW64_64KEY, 0);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

} // namespace

std::wstring PublisherHash(const std::wstring &publisher)
{
    static constexpr wchar_t Digits[] = L"0123456789abcdefghjkmnpqrstvwxyz";
    BYTE hash[32]{};
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                                   reinterpret_cast<PUCHAR>(const_cast<wchar_t *>(publisher.c_str())),
                                   static_cast<ULONG>(publisher.size() * sizeof(wchar_t)), hash, sizeof(hash))))
        return std::wstring();
    /* 64 bits and one zero bit make 13 digits of five bits */
    std::wstring result;
    for (unsigned digit = 0; digit < 13; ++digit)
    {
        unsigned value = 0;
        for (unsigned bit = digit * 5; bit < digit * 5 + 5; ++bit)
            value = value << 1 | (bit < 64 ? hash[bit / 8] >> (7 - bit % 8) & 1 : 0);
        result.push_back(Digits[value]);
    }
    return result;
}

std::wstring Package::FamilyName() const
{
    return Name + L"_" + PublisherHash(Publisher);
}

std::wstring Package::FullName() const
{
    return Name + L"_" + Version + L"_" + Architecture + L"_" + ResourceId + L"_" + PublisherHash(Publisher);
}

HRESULT OpenPackage(const std::wstring &file, Package &package)
{
    package = Package();
    package.File = file;
    {
        Archive archive(file);
        if (!archive)
        {
            /* Encrypted packages of the Microsoft Store are no ZIP files */
            const std::size_t dot = file.rfind(L'.');
            return dot != std::wstring::npos && (file[dot + 1] == L'e' || file[dot + 1] == L'E') ? E_ENCRYPTED : E_NOT_A_PACKAGE;
        }
        std::vector<BYTE> manifest;
        if (SUCCEEDED(archive.Read(L"AppxMetadata\\AppxBundleManifest.xml", manifest)))
        {
            std::wstring signer, subject;
            HRESULT hr = CheckSignature(file, signer, subject);
            if (SUCCEEDED(hr))
                hr = ExtractFromBundle(archive, manifest, package.File);
            if (FAILED(hr))
                return hr;
            package.Temporary = true;
        }
    }
    HRESULT hr = ReadPackage(package.File, package);
    if (SUCCEEDED(hr))
        hr = CheckPackage(package);
    if (FAILED(hr))
        ClosePackage(package);
    return hr;
}

void ClosePackage(Package &package)
{
    if (package.Temporary)
        DeleteFileW(package.File.c_str());
    package.Temporary = false;
}

HRESULT InstallPackage(const Package &package, Progress &progress, std::wstring &launch, std::wstring &parameters)
{
    const bool machine = IsUserAnAdmin() != FALSE;
    const HKEY root = machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const std::wstring fullName = package.FullName();
    const std::wstring directory = Join(PackagesRoot(machine), fullName);
    const std::wstring staging = directory + L".new";
    ULARGE_INTEGER available{};

    if (!PathIsDirectoryW(PackagesRoot(machine).c_str()))
    {
        const int created = SHCreateDirectoryExW(nullptr, PackagesRoot(machine).c_str(), nullptr);
        if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS && created != ERROR_FILE_EXISTS)
            return HRESULT_FROM_WIN32(created);
    }
    if (GetDiskFreeSpaceExW(PackagesRoot(machine).c_str(), &available, nullptr, nullptr) && available.QuadPart < package.Size)
        return HRESULT_FROM_WIN32(ERROR_DISK_FULL);

    /* The package appears under its name only when all of its files are there */
    DeleteTree(staging);
    HRESULT hr = ExtractAll(package, staging, progress);
    if (SUCCEEDED(hr))
    {
        for (const Application &application : package.Applications)
        {
            if (GetFileAttributesW(Join(staging, application.Executable).c_str()) == INVALID_FILE_ATTRIBUTES)
                hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
    }
    if (SUCCEEDED(hr) && PathIsDirectoryW(directory.c_str()))
    {
        /* The same version again: a running program keeps its files */
        const std::wstring old = directory + L".old";
        DeleteTree(old);
        if (MoveFileExW(directory.c_str(), old.c_str(), 0))
            DeleteTree(old);
        else
            hr = LastError();
    }
    if (SUCCEEDED(hr) && !MoveFileExW(staging.c_str(), directory.c_str(), 0))
        hr = LastError();
    if (FAILED(hr))
    {
        DeleteTree(staging);
        return hr;
    }

    Registration registration;
    for (const Application &application : package.Applications)
    {
        RegisterApplication(root, package, application, directory, registration);
        if (application.Hidden)
            continue;
        const std::wstring shortcut = Join(Folder(machine ? CSIDL_COMMON_PROGRAMS : CSIDL_PROGRAMS), FileTitle(application.DisplayName) + L".lnk");
        if (SUCCEEDED(CreateShortcut(shortcut, application, Join(directory, application.Executable))))
        {
            registration.Shortcuts.push_back(shortcut);
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, shortcut.c_str(), nullptr);
        }
        if (launch.empty())
        {
            launch = Join(directory, application.Executable);
            parameters = application.Parameters;
        }
    }

    HKEY key = CreateKey(root, Join(UninstallKey, fullName));
    if (!key)
        return LastError();
    SYSTEMTIME now{};
    wchar_t date[16]{};
    GetLocalTime(&now);
    wsprintfW(date, L"%04u%02u%02u", now.wYear, now.wMonth, now.wDay);
    const std::wstring command = L"\"" + Join(Folder(CSIDL_SYSTEM), L"lntmsix.exe") + L"\" /uninstall \"" + fullName + L"\"";
    const DWORD kilobytes = static_cast<DWORD>(std::min<ULONGLONG>(package.Size / 1024, MAXDWORD)), one = 1;
    SetText(key, L"DisplayName", package.DisplayName);
    SetText(key, L"DisplayVersion", package.Version);
    SetText(key, L"Publisher", package.PublisherDisplayName);
    SetText(key, L"DisplayIcon", Join(directory, package.Applications[0].Executable));
    SetText(key, L"InstallLocation", directory);
    SetText(key, L"InstallDate", date);
    SetText(key, L"UninstallString", command);
    SetText(key, L"QuietUninstallString", command + L" /quiet");
    SetText(key, PackageValue, package.Name);
    SetList(key, ShortcutsValue, registration.Shortcuts);
    SetList(key, KeysValue, registration.Keys);
    RegSetValueExW(key, L"EstimatedSize", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&kilobytes), sizeof(kilobytes));
    RegSetValueExW(key, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&one), sizeof(one));
    RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&one), sizeof(one));
    RegCloseKey(key);

    for (const InstalledEntry &entry : Installed())
    {
        if (entry.Root == root && Same(entry.Name, package.Name) && !Same(entry.FullName, fullName))
            RemoveEntry(entry);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

HRESULT RemovePackage(const std::wstring &name)
{
    for (const InstalledEntry &entry : Installed())
    {
        if (Same(entry.FullName, name) || Same(entry.Name, name))
            return RemoveEntry(entry);
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

bool InstalledPackageName(const std::wstring &name, std::wstring &displayName)
{
    for (const InstalledEntry &entry : Installed())
    {
        if (Same(entry.FullName, name) || Same(entry.Name, name))
        {
            displayName = GetText(entry.Root, Join(UninstallKey, entry.FullName), L"DisplayName");
            return true;
        }
    }
    return false;
}

} // namespace lntmsix
