/*
 * PROJECT:     LinOS NT App Package Installer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Reads, checks, installs and removes MSIX and APPX packages
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 */

#pragma once

#define NOMINMAX
#include <windows.h>

#include <string>
#include <vector>

namespace lntmsix
{

/* Application defined HRESULTs; every other one comes from the system */
constexpr HRESULT E_NOT_A_PACKAGE = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x201);
constexpr HRESULT E_STORE_APP = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x202);
constexpr HRESULT E_WRONG_MACHINE = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x203);
constexpr HRESULT E_PUBLISHER_MISMATCH = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x204);
constexpr HRESULT E_NO_APPLICATION = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x205);
constexpr HRESULT E_ENCRYPTED = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x206);

struct FileType
{
    std::wstring Name;
    std::wstring DisplayName;
    std::vector<std::wstring> Extensions;
};

struct Alias
{
    std::wstring Name;
    std::wstring Executable;
};

struct Application
{
    std::wstring Id;
    std::wstring Executable;
    std::wstring Parameters;
    std::wstring DisplayName;
    std::wstring Description;
    bool Desktop = false;
    bool Hidden = false;
    std::vector<std::wstring> Protocols;
    std::vector<FileType> FileTypes;
    std::vector<Alias> Aliases;
};

struct Package
{
    std::wstring File;          /* the package itself; for a bundle the extracted one */
    bool Temporary = false;
    std::wstring Name;
    std::wstring Publisher;
    std::wstring Version;
    std::wstring Architecture;
    std::wstring ResourceId;
    std::wstring DisplayName;
    std::wstring PublisherDisplayName;
    std::wstring Logo;
    std::wstring Signer;
    bool Framework = false;
    std::vector<std::wstring> Dependencies;
    std::vector<Application> Applications;
    ULONGLONG Size = 0;
    std::vector<BYTE> LogoImage;

    std::wstring FamilyName() const;
    std::wstring FullName() const;
};

struct Progress
{
    volatile LONG Percent = 0;
    volatile LONG Cancelled = 0;
};

/* Opens the package or the fitting one of a bundle; the signature has to be valid and by the named publisher */
HRESULT OpenPackage(const std::wstring &file, Package &package);
void ClosePackage(Package &package);
HRESULT InstallPackage(const Package &package, Progress &progress, std::wstring &launch, std::wstring &parameters);
/* Takes the full name or the name of the package */
HRESULT RemovePackage(const std::wstring &name);
bool InstalledPackageName(const std::wstring &name, std::wstring &displayName);
std::wstring PublisherHash(const std::wstring &publisher);

} // namespace lntmsix
