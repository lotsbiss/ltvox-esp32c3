cmake_minimum_required(VERSION 3.22)
set(IDF_TARGET "esp32c3")
set(PROJECT_VER "1.1.0")
option(LTVOX_PDM "Use GPIO10 I2S0 PCM-to-PDM instead of LEDC PWM" OFF)
option(LTVOX_PDM_EXACT "Use 6.144 MHz fractional PDM clock" OFF)
if(LTVOX_PDM_EXACT AND NOT LTVOX_PDM)
    message(FATAL_ERROR "LTVOX_PDM_EXACT requires LTVOX_PDM=ON")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(ltvox_c3)

# Preserve the driver IRAM mapping and the compiler options of main, GDMA,
# I2S, UART, FreeRTOS, esp_timer and all other real-time libraries.
foreach(_ltv_cold_component IN ITEMS esp_hal_mspi spi_flash)
    idf_component_get_property(_ltv_cold_lib "${_ltv_cold_component}" COMPONENT_LIB)
    target_compile_options("${_ltv_cold_lib}" PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Os>")
endforeach()
unset(_ltv_cold_lib)
