#
# PROJECT:     LinOS NT Intel Wi-Fi 6 Native 802.11 Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build rules for the driver of the Intel AX200, AX201, AX210 and AX211 wireless adapters
# COPYRIGHT:   Copyright 2026 LinOS Team
#

add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1)

# The 802.11 layer is the one of the older cards, only the hardware side differs
list(APPEND SOURCE
    ../iwmwifi/iwmwifi.c
    ../iwmwifi/bsd.c
    ../iwmwifi/hw.c
    ../iwmwifi/mlme.c
    ../iwmwifi/oid.c
    ../iwmwifi/tkip.c
    log.c
    port.c
    iwx_hw.c)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ../iwmwifi
    ${LIBERNT_SOURCE_DIR}/sdk/lib/drivers/rsna_supplicant)

add_library(iwxwifi MODULE ${SOURCE} iwxwifi.rc)
set_module_type(iwxwifi kernelmodedriver)
target_link_libraries(iwxwifi rsna_supplicant)
add_importlibs(iwxwifi ndis ntoskrnl hal)
add_cd_file(TARGET iwxwifi DESTINATION libernt/system32/drivers NO_CAB FOR all)
add_driver_inf(iwxwifi netiwxwifi.inf)

foreach(_firmware
        iwlwifi-Qu-b0-hr-b0-77.ucode
        iwlwifi-Qu-b0-jf-b0-77.ucode
        iwlwifi-Qu-c0-hr-b0-77.ucode
        iwlwifi-Qu-c0-jf-b0-77.ucode
        iwlwifi-QuZ-a0-hr-b0-77.ucode
        iwlwifi-QuZ-a0-jf-b0-77.ucode
        iwlwifi-cc-a0-77.ucode
        iwlwifi-ma-b0-gf-a0-89.ucode
        iwlwifi-ma-b0-gf-a0.pnvm
        iwlwifi-ma-b0-hr-b0-89.ucode
        iwlwifi-so-a0-gf-a0-77.ucode
        iwlwifi-so-a0-gf-a0.pnvm
        iwlwifi-so-a0-gf4-a0-77.ucode
        iwlwifi-so-a0-gf4-a0.pnvm
        iwlwifi-so-a0-hr-b0-77.ucode
        iwlwifi-so-a0-jf-b0-77.ucode
        iwlwifi-ty-a0-gf-a0-77.ucode
        iwlwifi-ty-a0-gf-a0.pnvm
        )
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/${_firmware} DESTINATION libernt/system32/drivers/iwlwifi NO_CAB FOR all)
endforeach()
