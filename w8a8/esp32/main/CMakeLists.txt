set(core "${CMAKE_CURRENT_LIST_DIR}/../../src")
set(engine "${core}/tv.c" "${core}/tv_dsp.c")
if(IDF_TARGET STREQUAL "esp32s3")
    list(APPEND engine esp32s3/tv_kernels_s3.c esp32s3/kernels_s3.S)
    set(serial esp_driver_usb_serial_jtag)
    set(SPX_MMAP_MANDARIN ON)
elseif(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND engine esp32p4/tv_kernels_p4.c esp32p4/kernels_p4.S esp32p4/dot_rows_p4.S)
    set(serial esp_driver_uart)
    set(SPX_DEFLATE_ENGLISH ON)
else()
    message(FATAL_ERROR "Specify -DIDF_TARGET=esp32s3 or -DIDF_TARGET=esp32p4")
endif()
idf_component_register(
    SRCS speaker.cpp ${engine}
    INCLUDE_DIRS "${core}" "${IDF_TARGET}" "${CMAKE_BINARY_DIR}"
    REQUIRES esp_codec_dev esp_timer esp_psram esp_partition esp_driver_i2s esp_driver_i2c
             esp_driver_gpio ${serial}
    EMBED_FILES "${SPX_FRONTEND}/assets/speech/phones.txt")
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
include("${SPX_FRONTEND}/cmake/spx_frontend.cmake")
spx_add_frontend(${COMPONENT_LIB})
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-format-truncation)
set_property(SOURCE "${SPX_FRONTEND}/src/normalization/text_normalizer.cpp"
             APPEND PROPERTY COMPILE_OPTIONS -Os)
if(IDF_TARGET STREQUAL "esp32s3")
    set_source_files_properties("${core}/tv.c" "${core}/tv_dsp.c" esp32s3/tv_kernels_s3.c
        PROPERTIES COMPILE_OPTIONS
        "-O3;-fno-math-errno;-fno-trapping-math;-ffp-contract=fast;-fno-strict-aliasing")
endif()
