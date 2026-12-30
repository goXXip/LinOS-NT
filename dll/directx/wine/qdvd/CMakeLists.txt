
add_definitions(-DWINE_REGISTER_DLL)

spec2def(qdvd.dll qdvd.spec)

list(APPEND SOURCE
    graph.c
    navigator.c
    qdvd_main.c)

add_library(qdvd MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/qdvd.def)

add_idl_reg_scripts(qdvd registry qdvd_classes.idl)
target_compile_definitions(qdvd PRIVATE __WINESRC__)
set_module_type(qdvd win32dll)
target_link_libraries(qdvd strmbase strmiids uuid wine wine_dll_canunload)
add_importlibs(qdvd advapi32 oleaut32 ole32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET qdvd DESTINATION libernt/system32 FOR all)
set_wine_module_FIXME(qdvd) # CORE-5743: No ARRAY_SIZE and CONST_VTABLE
