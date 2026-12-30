#
# PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build rules for the driver of the Intel 3160, 7000, 8000 and 9000 wireless adapters
# COPYRIGHT:   Copyright 2026 LinOS Team
#

add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1)

list(APPEND SOURCE
    iwmwifi.c
    bsd.c
    hw.c
    mlme.c
    oid.c
    port.c
    iwm_hw.c
    tkip.c)

include_directories(${LIBERNT_SOURCE_DIR}/sdk/lib/drivers/rsna_supplicant)

add_library(iwmwifi MODULE ${SOURCE} iwmwifi.rc)
set_module_type(iwmwifi kernelmodedriver)
target_link_libraries(iwmwifi rsna_supplicant)
add_importlibs(iwmwifi ndis ntoskrnl hal)
add_cd_file(TARGET iwmwifi DESTINATION libernt/system32/drivers NO_CAB FOR all)
add_driver_inf(iwmwifi netiwmwifi.inf)

foreach(_firmware
        3160-17
        3168-29
        7260-17
        7265-17
        7265D-29
        8000C-36
        8265-36
        9000-pu-b0-jf-b0-46
        9260-th-b0-jf-b0-46
        )
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/iwlwifi-${_firmware}.ucode DESTINATION libernt/system32/drivers/iwlwifi NO_CAB FOR all)
endforeach()
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/LICENCE.iwlwifi_firmware.txt DESTINATION libernt/3rdParty NO_CAB FOR all)
