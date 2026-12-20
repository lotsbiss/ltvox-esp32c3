// Optional private dispatch shim for ESP-IDF 6.1 on ESP32-C3.
// Link with --wrap=_interrupt_handler. IDF still allocates the dedicated,
// non-shared timer IRQ and owns all enable/disable and clock operations.
// Any condition other than a proven middle-of-buffer tick is delegated
// with the original mcause, mepc, mstatus, registers and stack unchanged.
#include <stddef.h>
#if !CONFIG_IDF_TARGET_ESP32C3 || !CONFIG_FREERTOS_UNICORE || CONFIG_SECURE_ENABLE_TEE
#error "Requires machine-mode ESP32-C3 with the IDF INTC vector table"
#endif
_Static_assert(sizeof(void *) == 4 && SAMPLE_HZ == 16000 && MID == 256, "PCM format");
_Static_assert(TIMG_T0CONFIG_REG(0) == DR_REG_TIMG_BASE(0) &&
               TIMG_INT_CLR_TIMERS_REG(0) == DR_REG_TIMG_BASE(0) + 124 &&
               TIMG_T0CONFIG_REG(1) == DR_REG_TIMG_BASE(1) &&
               TIMG_INT_CLR_TIMERS_REG(1) == DR_REG_TIMG_BASE(1) + 124 &&
               TIMER_LL_EVENT_ALARM(0) == 1, "timer layout");
_Static_assert(LEDC_LSCH0_DUTY_REG == 0x60019008 &&
               LEDC_LSCH0_CONF1_REG == 0x6001900c &&
               LEDC_LSCH0_CONF0_REG == 0x60019000, "LEDC channel zero layout");
#define PWM_OFFSET(field, n) _Static_assert(offsetof(__typeof__(stream), field) == n, #field)
PWM_OFFSET(next, 0);
PWM_OFFSET(limit, 4);
PWM_OFFSET(alarm, 8);
PWM_OFFSET(ledc0, 12);
PWM_OFFSET(ledc1, 16);
PWM_OFFSET(played, 36);
#undef PWM_OFFSET

static volatile uint32_t pwm_irq_match __attribute__((used));

#if CH8_FAST_IRQ_TRACE
#include <stdio.h>
static volatile uint32_t pwm_irq_hits __attribute__((used));
#define PWM_TRACE_ASM "lla a2, pwm_irq_hits\nlw a3, 0(a2)\naddi a3, a3, 1\nsw a3, 0(a2)\n"
#else
#define PWM_TRACE_ASM ""
#endif

// Keep MIE clear for this short, bounded leaf. It never calls the RTOS,
// schedules a task, accesses flash, writes a CSR or enables nesting.
// On any fallback, restore the interrupted state before entering IDF.
// norelax prevents gp-relative references into the interrupted context.
__asm__(
    // Keep the JAL offset below 1024 for IDF 6.1's signed JAL bitfields.
    ".pushsection .exception_vectors.text,\"ax\",@progbits\n"
    ".option push\n"
    ".option norelax\n"
    ".balign 4\n"
    ".global __wrap__interrupt_handler\n"
    ".type __wrap__interrupt_handler, @function\n"
    "__wrap__interrupt_handler:\n"
    "addi sp, sp, -16\n"
    "sw a0, 0(sp)\n"
    "sw a1, 4(sp)\n"
    "csrr a0, mcause\n"
    "lw a1, pwm_irq_match\n"
    "bne a0, a1, .Lpwm_delegate\n"
    "sw a2, 8(sp)\n"
    "sw a3, 12(sp)\n"
    "lla a0, stream\n"
    "lw a1, 36(a0)\n"
    "lw a2, 4(a0)\n"
    "bgeu a1, a2, .Lpwm_edge\n"
    "lw a2, peripheral\n"
    "li a3, 1\n"
    "sw a3, 124(a2)\n"
    "lw a3, 8(a0)\n"
    "sw a3, 0(a2)\n"
    "lw a2, 0(a0)\n"
    "lh a3, 0(a2)\n"
    "addi a2, a2, 2\n"
    "sw a2, 0(a0)\n"
    "addi a3, a3, 128\n"
    "srai a3, a3, 8\n"
    "addi a3, a3, 256\n"
    "slli a3, a3, 4\n"
    "lui a2, 0x60019\n"
    "sw a3, 8(a2)\n"
    "lw a3, 16(a0)\n"
    "sw a3, 12(a2)\n"
    "lw a3, 12(a0)\n"
    "sw a3, 0(a2)\n"
    "addi a1, a1, 1\n"
    "sw a1, 36(a0)\n"
    PWM_TRACE_ASM
    "fence iorw, iorw\n"
    "lw a2, 8(sp)\n"
    "lw a3, 12(sp)\n"
    "lw a0, 0(sp)\n"
    "lw a1, 4(sp)\n"
    "addi sp, sp, 16\n"
    "mret\n"
    ".Lpwm_edge:\n"
    "lw a2, 8(sp)\n"
    "lw a3, 12(sp)\n"
    ".Lpwm_delegate:\n"
    "lw a0, 0(sp)\n"
    "lw a1, 4(sp)\n"
    "addi sp, sp, 16\n"
    "j __real__interrupt_handler\n"
    ".size __wrap__interrupt_handler, .-__wrap__interrupt_handler\n"
    ".option pop\n"
    ".popsection\n"
);
#undef PWM_TRACE_ASM
