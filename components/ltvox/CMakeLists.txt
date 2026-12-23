# Drop this directory into an ESP-IDF project's components/ folder.
idf_component_register(
    SRCS "src/ltvox.c" "src/engine/stream8.cpp" "src/engine/text8.cpp"
         "src/engine/live8.cpp" "src/assets.S"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src/engine" "src/opt/flow_acoustic" "src/opt/flow_text"
                      "src/opt/flow_speed/reuse" "src/rt"
    PRIV_REQUIRES esp_timer heap esp_psram
    REQUIRED_IDF_TARGETS esp32s3)

target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
if(NOT DEFINED LTVOX_SIMD OR LTVOX_SIMD)
    target_sources(${COMPONENT_LIB} PRIVATE "src/rt/s3_dot.S")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_SIMD=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_SIMD=0)
endif()

# Embed the checked-in files directly with the assembler. No generated sources.
set(assets "${CMAKE_CURRENT_LIST_DIR}/models")
# Xtensa linker relaxation prevents a GAS .if over label differences.
function(ltvox_check_asset name expected)
    set(path "${assets}/${name}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SIZE "${path}" actual)
    if(NOT actual EQUAL expected)
        message(FATAL_ERROR "Unexpected size of ${name}: ${actual}, expected ${expected}")
    endif()
endfunction()
ltvox_check_asset(u16/acoustic.shared 441484)
ltvox_check_asset(u16/vocoder16.bin 135792)
ltvox_check_asset(speech16.lex 735408)
foreach(speaker IN ITEMS 01 02 03)
    ltvox_check_asset("u16/${speaker}.spk" 10864)
endforeach()
set_source_files_properties(src/assets.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${assets}"
    OBJECT_DEPENDS "${assets}/u16/acoustic.shared;${assets}/u16/01.spk;${assets}/u16/02.spk;${assets}/u16/03.spk;${assets}/u16/vocoder16.bin;${assets}/speech16.lex")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    CH8_TRI_LIVE=1 CH8_FLOW_SMOOTH=1 CH8_FLOW_FIRST_VOC=1
    CH8_RING CH8_MAX_PHONES=256 CH8_DMA_FRAMES=1 CH8_C3_FFT
    CH8_C3_MATH CH8_C3_NORM CH8_C3_TILES CH16_MORE CH8_C3_FLOW
    CH8_FLOW_REUSE CH8_C3_STAGED CH8_C3_WIDE CH8_WIDE_FRAMES=40 CH8_WIDE_BYTES=65312
    CH8_VOC_WIDE CH8_C3_PANEL_CACHE CH8_C3_RENDER
    CH8_C3_RENDER_DRAM)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks)
