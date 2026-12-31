cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "2026.12.29")
set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig" CACHE FILEPATH "ESP-IDF configuration")
get_filename_component(SPX_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(SPX_FRONTEND "${SPX_ROOT}/spx_tts_frontend" CACHE PATH "Path to SPX TTS Frontend Lite")
set(SPX_WEIGHTS "${SPX_ROOT}" CACHE PATH "Directory with voices.json and four W8A8 files")
if(NOT EXISTS "${SPX_FRONTEND}/cmake/spx_frontend.cmake")
    message(FATAL_ERROR "Initialize the SPX TTS Frontend Lite submodule before building")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(spx_tts_mini)

set(voices "${SPX_WEIGHTS}/voices.json")
set(phones "${SPX_FRONTEND}/assets/speech/phones.txt")
set(check "${CMAKE_CURRENT_SOURCE_DIR}/voice.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${voices}" "${phones}" "${SPX_WEIGHTS}/K01.w8a8.bin" "${SPX_WEIGHTS}/E06.w8a8.bin"
    "${SPX_WEIGHTS}/E01.w8a8.bin" "${SPX_WEIGHTS}/TW02.w8a8.bin" "${check}")
idf_build_get_property(python PYTHON)
execute_process(COMMAND "${python}" "${check}" "${voices}" "${phones}" "${SPX_WEIGHTS}"
    "${CMAKE_BINARY_DIR}/voice.h" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Voice configuration failed")
endif()
foreach(voice K01 E06)
    esptool_py_flash_to_partition(flash ${voice} "${SPX_WEIGHTS}/${voice}.w8a8.bin")
endforeach()
