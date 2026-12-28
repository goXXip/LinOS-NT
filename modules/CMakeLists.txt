
option(ENABLE_KMTESTS "Build kernel-mode tests without the full test suite" OFF)
option(ENABLE_APPSMOKE_TESTS "Build the fast application smoke tests without the full test suite" OFF)
option(ENABLE_RISCV64_TESTS "Build and package the RISC-V port regression tests" OFF)

if(ENABLE_RISCV64_TESTS)
    if(NOT ARCH STREQUAL "riscv64")
        message(FATAL_ERROR "ENABLE_RISCV64_TESTS requires ARCH=riscv64")
    endif()
    add_subdirectory(rostests/tests/riscv64)
endif()

if(ENABLE_ROSTESTS OR ENABLE_ROSAUTOTEST_BOOT_RUN)
    add_subdirectory(rostests)
elseif(ENABLE_KMTESTS OR ENABLE_KMTEST_BOOT_RUN)
    # The boot runner needs the kernel-mode harness, but not the complete
    # application and Wine test suites.
    add_subdirectory(rostests/kmtests)
endif()

if(ENABLE_APPSMOKE_TESTS AND NOT ENABLE_ROSTESTS AND NOT ENABLE_ROSAUTOTEST_BOOT_RUN)
    add_subdirectory(rostests/apitests/appsmoke)
endif()

add_subdirectory(wallpapers)

# The LinOS programs (LinIRC, LinSSH, LinDisk, LinSurf) are built outside this tree. LINOS_APPS_DIR holds one
# directory per program, which is preinstalled as it is under Program Files.
set(LINOS_APPS_DIR "" CACHE PATH "Directory of prebuilt LinOS programs to preinstall (empty: none)")
if(LINOS_APPS_DIR)
    file(GLOB_RECURSE _linos_apps CONFIGURE_DEPENDS RELATIVE "${LINOS_APPS_DIR}" "${LINOS_APPS_DIR}/*")
    if(NOT _linos_apps)
        message(FATAL_ERROR "LINOS_APPS_DIR has no files: ${LINOS_APPS_DIR}")
    endif()
    foreach(_file ${_linos_apps})
        get_filename_component(_dir "${_file}" DIRECTORY)
        get_filename_component(_name "${_file}" NAME)
        add_cd_file(FILE "${LINOS_APPS_DIR}/${_file}" DESTINATION "Program Files/${_dir}" NAME_ON_CD "${_name}" FOR all)
    endforeach()
endif()

# The files of ICU, FFmpeg and Wine Mono as their packages leave them, below the system directory. With them in the
# image nothing has to be installed at the first start. ready.inf holds the registry entries.
if(LINOS_READY_DIR AND ARCH STREQUAL "amd64")
    file(GLOB_RECURSE _linos_ready CONFIGURE_DEPENDS RELATIVE "${LINOS_READY_DIR}/files" "${LINOS_READY_DIR}/files/*")
    if(NOT _linos_ready)
        message(FATAL_ERROR "LINOS_READY_DIR has no files: ${LINOS_READY_DIR}")
    endif()
    foreach(_file ${_linos_ready})
        get_filename_component(_dir "${_file}" DIRECTORY)
        get_filename_component(_name "${_file}" NAME)
        add_cd_file(FILE "${LINOS_READY_DIR}/files/${_file}" DESTINATION "reactos/${_dir}" NAME_ON_CD "${_name}" FOR all)
    endforeach()
    add_registry_inf("${LINOS_READY_DIR}/ready.inf")
endif()

add_subdirectory(n64emu)
add_subdirectory(fexbench)
add_subdirectory(rostests/tests/emulation)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/AHK_Tests/)
    add_subdirectory(AHK_Tests)
endif()

## Extra files for the Boot/Live CD. You need to put them under "[boot|live]cd_extras"
## using the same layout as you want them to be in the CD.
## If you change the content of any of the following folders later on,
## run "cmake ." before compiling.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/ ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/${item} DESTINATION extras NO_CAB NAME_ON_CD ${item} FOR bootcd)
    endforeach(item)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/ ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/${item} DESTINATION extras NO_CAB NAME_ON_CD ${item} FOR livecd)
    endforeach(item)
endif()

## Extra files which you need existing on the hard drive after the installation.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/ ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/${item} DESTINATION reactos/3rdParty NAME_ON_CD ${item} FOR bootcd)
    endforeach(item)
endif()

# Add font file DroidSansFallback.ttf for LiveCD
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/optional/DroidSansFallback.ttf)
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/optional/DroidSansFallback.ttf" DESTINATION reactos/Fonts FOR all)
endif()
