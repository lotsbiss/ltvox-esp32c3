# Everything specific to the reference board lives here.
idf_component_register(
    SRCS "main.c" "opt/flow_pdm/audio.c"
    PRIV_REQUIRES ltvox esp_driver_i2s esp_timer heap)

# Only this example uses the diagnostic hooks for live UART commands.
idf_component_get_property(ltvox_dir ltvox COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${ltvox_dir}/extras")

if(LTVOX_PROFILE STREQUAL "sram")
    set(demo_memory INTERNAL)
elseif(LTVOX_PROFILE STREQUAL "hybrid")
    set(demo_memory HYBRID)
elseif(LTVOX_PROFILE STREQUAL "compact")
    set(demo_memory COMPACT)
else()
    set(demo_memory AUTO)
endif()
if(NOT LTVOX_PROFILE STREQUAL "sram")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_PSRAM_RING=1)
endif()
if(LTVOX_QEMU_QUAD)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LTVOX_QEMU_QUAD=1)
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    LTVOX_DEMO_MEMORY=LTVOX_MEMORY_${demo_memory}
    LTVOX_SIMD=$<BOOL:${LTVOX_SIMD}> LTVOX_PDM=1
    LTVOX_PDM_EXACT=$<BOOL:${LTVOX_PDM_EXACT}>)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3)
