# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

# XPowersLib is a separate checkout, not part of this repository (it is the
# lewisxhe/XPowersLib library, pinned to v0.3.1 - see doc/IMPROVEMENTS.md §9).
# Point KAIKU_XPOWERSLIB at it, or keep it next to this tree as
# ../esp32/XPowersLib.
if(DEFINED ENV{KAIKU_XPOWERSLIB})
    set(EXTRA_COMPONENT_DIRS $ENV{KAIKU_XPOWERSLIB})
else()
    set(EXTRA_COMPONENT_DIRS ../esp32/XPowersLib)
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(Kaiku)
idf_build_set_property(COMPILE_OPTIONS "-Wno-unused-function" APPEND)

