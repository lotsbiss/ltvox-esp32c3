if(LTVOX_PDM)
    set(audio_src "opt/flow_pdm/audio.c")
else()
    set(audio_src "opt/flow_pwm/audio.c")
endif()
idf_component_register(
    SRCS "main.c" "${audio_src}" "engine/stream8.cpp"
         "engine/text8.cpp" "engine/live8.cpp" "rt/mac32.S" "assets.S"
    PRIV_INCLUDE_DIRS "engine" "opt/flow_acoustic" "opt/flow_text" "opt/flow_speed/reuse" "rt"
    PRIV_REQUIRES esp_timer esp_driver_ledc esp_driver_gptimer esp_driver_i2s heap)

# Embed the checked-in files directly with the assembler. No generated sources.
set(assets "${CMAKE_CURRENT_LIST_DIR}/../models")
set_source_files_properties(assets.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${assets}"
    OBJECT_DEPENDS "${assets}/u16/acoustic.shared;${assets}/u16/01.spk;${assets}/u16/02.spk;${assets}/u16/03.spk;${assets}/u16/vocoder16.bin;${assets}/speech16.lex")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    CH8_TRI_LIVE=1 CH8_FLOW_SMOOTH=1 CH8_FLOW_FIRST_VOC=1
    CH8_RING CH8_MAX_PHONES=256 CH8_DMA_FRAMES=1 CH8_C3_DOT CH8_C3_FFT
    CH8_C3_MATH CH8_C3_NORM CH8_C3_PACK CH8_C3_TILES CH16_MORE CH8_C3_FLOW
    CH8_FLOW_REUSE CH8_C3_STAGED CH8_C3_WIDE CH8_WIDE_FRAMES=40 CH8_WIDE_BYTES=75504
    CH8_VOC_WIDE CH8_C3_PANEL_CACHE CH8_C3_RENDER CH8_C3_RENDER_IRAM
    CH8_C3_RENDER_DRAM CH8_C3_MIXED)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks)
if(LTVOX_PDM)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_PDM=1)
    if(LTVOX_PDM_EXACT)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_PDM_EXACT=1)
    endif()
elseif(NOT LTVOX_DISABLE_FAST_IRQ)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CH8_C3_FAST_PWM_IRQ=1)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=_interrupt_handler"
        "-T${CMAKE_CURRENT_LIST_DIR}/opt/flow_pwm/pwm_guard.ld")
endif()
