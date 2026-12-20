cmake_minimum_required(VERSION 3.16)
project(gdal_blockinfo VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(GDAL 3.12 CONFIG REQUIRED)

# GDAL loads plugins named gdal_<NAME> from GDAL_DRIVER_PATH and calls
# GDALRegister_<NAME>(), or failing that GDALRegisterMe().
add_library(gdal_BLOCKINFO MODULE
  src/plugin.cpp
  src/blockinfo_output.cpp
  src/mdim_block_info.cpp
  src/raster_block_info.cpp)
set_target_properties(gdal_BLOCKINFO PROPERTIES PREFIX "")
target_link_libraries(gdal_BLOCKINFO PRIVATE GDAL::GDAL)
target_compile_options(gdal_BLOCKINFO PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra>)

include(GNUInstallDirs)
set(GDAL_BLOCKINFO_PLUGIN_DIR "${CMAKE_INSTALL_LIBDIR}/gdalplugins" CACHE STRING
    "Install directory for the plugin, relative to the install prefix or absolute (point GDAL_DRIVER_PATH at it)")
install(TARGETS gdal_BLOCKINFO LIBRARY DESTINATION ${GDAL_BLOCKINFO_PLUGIN_DIR})

enable_testing()
# Setting GDAL_DRIVER_PATH hides GDAL's own plugin directory (where
# conda-forge puts netCDF, HDF5 and Parquet), so the tests list it too.
find_program(GDAL_BLOCKINFO_GDAL_CONFIG gdal-config)
if(GDAL_BLOCKINFO_GDAL_CONFIG)
  execute_process(COMMAND ${GDAL_BLOCKINFO_GDAL_CONFIG} --plugindir
                  OUTPUT_VARIABLE GDAL_OWN_PLUGIN_DIR
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
add_test(NAME roundtrip
  COMMAND ${CMAKE_COMMAND} -E env
          "GDAL_DRIVER_PATH=$<TARGET_FILE_DIR:gdal_BLOCKINFO>:${GDAL_OWN_PLUGIN_DIR}"
          sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/roundtrip.sh
          ${CMAKE_CURRENT_BINARY_DIR}/test-roundtrip)
