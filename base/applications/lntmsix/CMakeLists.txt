include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/libernt/libs/zlib
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/zlib/contrib)

list(APPEND SOURCE
    main.cpp
    package.cpp)

file(GLOB lntmsix_rc_deps lang/*.rc)
add_rc_deps(lntmsix.rc ${lntmsix_rc_deps}
    ${CMAKE_CURRENT_SOURCE_DIR}/lntmsix.exe.manifest
    ${CMAKE_CURRENT_SOURCE_DIR}/../cmdutils/lntget/res/lntget.ico)
add_executable(lntmsix ${SOURCE} lntmsix.rc)
set_property(TARGET lntmsix PROPERTY CXX_STANDARD 17)
set_property(TARGET lntmsix PROPERTY CXX_STANDARD_REQUIRED ON)
set_module_type(lntmsix win32gui UNICODE)
if(MSVC)
    set_target_cpp_properties(lntmsix WITH_EXCEPTIONS)
endif()
target_link_libraries(lntmsix cppstl cpprt uuid minizip zlib)
add_importlibs(lntmsix advapi32 bcrypt comctl32 crypt32 gdi32 gdiplus ole32 shell32 shlwapi user32 wintrust xmllite msvcrt kernel32 ntdll)
add_cd_file(TARGET lntmsix DESTINATION reactos/system32 FOR all)
