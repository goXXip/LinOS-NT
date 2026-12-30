
spec2def(wintrust.dll wintrust.spec ADD_IMPORTLIB)

include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/libs/zlib)

list(APPEND SOURCE
    asn.c
    cdf.c
    crypt.c
    msix.c
    register.c
    softpub.c
    wintrust_main.c
    precomp.h
    ${CMAKE_CURRENT_BINARY_DIR}/wintrust_stubs.c)

add_library(wintrust MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wintrust.def)

if(MSVC)
    # Disable warning C4090: 'function': different 'const' qualifiers
    target_compile_options(wintrust PRIVATE /wd4090)
endif()

set_module_type(wintrust win32dll)
target_link_libraries(wintrust wine zlib oldnames ${PSEH_LIB})
# FIXME: imagehlp should be delay-imported. See CORE-6504
#add_delay_importlibs(wintrust cryptui imagehlp)
add_delay_importlibs(wintrust cryptui)
add_importlibs(wintrust imagehlp crypt32 user32 advapi32 rpcrt4 msvcrt kernel32 ntdll)
add_pch(wintrust precomp.h SOURCE)
add_cd_file(TARGET wintrust DESTINATION libernt/system32 FOR all)
set_wine_module_FIXME(wintrust) # CORE-5743: No ARRAY_SIZE macro
