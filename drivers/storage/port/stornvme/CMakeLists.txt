list(APPEND SOURCE
    attach.c
    core.c
    pci.c
    power.c
    queue.c
    scsi.c)

if((ARCH STREQUAL "arm64") AND APPLE_SILICON_SUPPORT)
    list(APPEND SOURCE apple.c)
else()
    list(APPEND SOURCE platform_none.c)
endif()

add_library(stornvme MODULE ${SOURCE} stornvme.rc)

set_module_type(stornvme kernelmodedriver)
add_importlibs(stornvme storport ntoskrnl hal)
if((ARCH STREQUAL "arm64") AND APPLE_SILICON_SUPPORT)
    target_link_libraries(stornvme applertkit fdtdrv)
endif()

add_cd_file(TARGET stornvme DESTINATION libernt/system32/drivers NO_CAB FOR all)

add_driver_inf(stornvme stornvme.inf)

# The same controller code for functions that hide NVMe controllers (intelvmd, storahci)
add_library(nvmehub attach.c core.c hub.c power.c queue.c scsi.c)
