
add_rc_deps(lntguard.rc ${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc ${CMAKE_CURRENT_SOURCE_DIR}/lang/tr-TR.rc)
add_executable(lntguard lntguard.cpp lntguard.rc)
set_module_type(lntguard win32gui UNICODE)
target_include_directories(lntguard PRIVATE ${REACTOS_SOURCE_DIR}/base/services/mpssvc)
target_link_libraries(lntguard cpprt uuid)
add_importlibs(lntguard advapi32 gdi32 user32 comctl32 dwmapi shell32 version msvcrt kernel32 ntdll)
add_cd_file(TARGET lntguard DESTINATION reactos/system32 FOR all)
