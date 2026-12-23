// SPDX-License-Identifier: Apache-2.0
#include "ltvox.h"
#include "ltvox/stream.h"
#include "esp_heap_caps.h"
#include "esp_cpu.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#include <cstring>

#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL line %d: %s\n", __LINE__, #cond); fflush(stdout); abort(); \
} } while (0)

namespace {
constexpr char line[] = "[02][m2]下一站，重庆北站。";
constexpr char body[] = "[m2]下一站，重庆北站。";
constexpr uint32_t expected_crc = 0x9056500e;
constexpr unsigned expected_samples = 30200;
TaskHandle_t caller;
struct Sink {
    bool direct = false;
    unsigned fail_at = 0;
    uint32_t samples = 0;
    uint32_t crc = 0;
    unsigned calls = 0;
    unsigned stack = 0;
};
struct Input { const char *p; size_t left; };

int one_byte(void *ctx, char *dst, size_t cap)
{
    auto &in = *static_cast<Input *>(ctx);
    CHECK(cap > 0);
    if (!in.left) return 0;
    *dst = *in.p++;
    --in.left;
    return 1;
}

int broken_input(void *, char *, size_t) { return -1; }

esp_err_t sink(const int16_t *pcm, size_t count, void *user)
{
    auto &out = *static_cast<Sink *>(user);
    CHECK(count == LTVOX_FRAME_SAMPLES && pcm && esp_cpu_get_core_id() == 0);
    CHECK((xTaskGetCurrentTaskHandle() == caller) == out.direct);
    if (!out.calls) {
        CHECK(ltvox_say("busy", sink, user) == ESP_ERR_INVALID_STATE);
        CHECK(ltvox_deinit() == ESP_ERR_INVALID_STATE);
        out.stack = uxTaskGetStackHighWaterMark(nullptr);
    }
    if (++out.calls == out.fail_at) return ESP_ERR_TIMEOUT;
    out.crc = esp_rom_crc32_le(out.crc, reinterpret_cast<const uint8_t *>(pcm), count * sizeof(*pcm));
    out.samples += count;
    return ESP_OK;
}

void verify(const Sink &s)
{
    CHECK(s.samples == expected_samples && s.crc == expected_crc);
    CHECK(s.calls == expected_samples / LTVOX_FRAME_SAMPLES);
    printf("OK %s samples=%u crc32=%08lx stack_marker=%u\n",
           s.direct ? "direct" : "worker", unsigned(s.samples),
           static_cast<unsigned long>(s.crc), s.stack);
}

void exercise()
{
    Sink out;
    ltvox_info_t info{};
    CHECK(ltvox_say(line, sink, &out) == ESP_ERR_INVALID_STATE);
    CHECK(ltvox_init(nullptr) == ESP_OK);
    CHECK(ltvox_init(nullptr) == ESP_ERR_INVALID_STATE);
    CHECK(ltvox_get_info(&info) == ESP_OK);
    printf("Worker=%d SIMD=%d PSRAM=%d work=%u tile=%u cache=%u\n",
           info.uses_worker, info.simd, info.workspace_in_psram, unsigned(info.workspace_bytes),
           unsigned(info.extra_internal_bytes), unsigned(info.packed_bytes));
    CHECK(info.uses_worker && info.simd && info.workspace_in_psram);
    CHECK(info.workspace_bytes == 125136 && info.extra_internal_bytes == 69568);
    CHECK(info.packed_bytes == 531792);
    CHECK(ltvox_say("", sink, &out) == ESP_ERR_INVALID_ARG);
    CHECK(ltvox_say("[09]bad", sink, &out) == ESP_ERR_INVALID_ARG);
    CHECK(ltvox_say("ok[m7]bad", sink, &out) == ESP_ERR_INVALID_ARG);
    CHECK(ltvox_say_n("\xe4\xb8", 2, sink, &out) == ESP_ERR_INVALID_ARG);
    CHECK(ltvox_say(line, nullptr, &out) == ESP_ERR_INVALID_ARG);
    CHECK(out.calls == 0);

    ltvox_request_t request{};
    ltvox_stats_t stats{};
    request.output = sink;
    request.user = &out;
    request.read = broken_input;
    CHECK(ltvox_synthesize(&request, &stats) == ESP_FAIL && stats.samples == 0);
    request.text = line;
    request.bytes = sizeof(line) - 1;
    CHECK(ltvox_synthesize(&request, &stats) == ESP_ERR_INVALID_ARG);
    request.read = nullptr;
    request.voice = 4;
    CHECK(ltvox_synthesize(&request, &stats) == ESP_ERR_INVALID_ARG);
    request.voice = 0;
    out.fail_at = 3;
    CHECK(ltvox_synthesize(&request, &stats) == ESP_ERR_TIMEOUT);
    CHECK(out.calls == 3 && stats.samples == 400 && stats.engine_status == -15);
    printf("OK invalid input, read failure, busy and cancellation\n");

    out = {};
    char slice[sizeof(line) - 1];
    memcpy(slice, line, sizeof(slice));
    CHECK(ltvox_say_n(slice, sizeof(slice), sink, &out) == ESP_OK);
    verify(out);
    out = {};
    Input input{body, sizeof(body) - 1};
    request.text = nullptr;
    request.bytes = 0;
    request.voice = 2;
    request.read = one_byte;
    request.source = &input;
    CHECK(ltvox_synthesize(&request, &stats) == ESP_OK);
    CHECK(input.left == 0 && stats.consumed == sizeof(body) - 1);
    CHECK(stats.samples == out.samples && stats.chunks > 0);
    verify(out);
    CHECK(ltvox_deinit() == ESP_OK);
    CHECK(ltvox_deinit() == ESP_ERR_INVALID_STATE);

    for (auto layout : {LTVOX_MEMORY_COMPACT, LTVOX_MEMORY_INTERNAL, LTVOX_MEMORY_HYBRID}) {
        ltvox_config_t cfg{};
        cfg.memory = layout;
        cfg.use_caller_task = true;
        CHECK(ltvox_init(&cfg) == ESP_OK);
        CHECK(ltvox_get_info(&info) == ESP_OK && !info.uses_worker);
        CHECK(info.workspace_in_psram == (layout == LTVOX_MEMORY_COMPACT));
        CHECK(info.extra_internal_bytes == 0);
        CHECK(info.packed_bytes == (layout == LTVOX_MEMORY_INTERNAL ? 0u : 531792u));
        out = {};
        out.direct = true;
        CHECK(ltvox_say(line, sink, &out) == ESP_OK);
        verify(out);
        CHECK(ltvox_deinit() == ESP_OK);
        CHECK(heap_caps_check_integrity_all(true));
    }
}
} // namespace

extern "C" void app_main()
{
    caller = xTaskGetCurrentTaskHandle();
    const size_t external = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    exercise();
    CHECK(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) == external);
    puts("COMPONENT PASS");
}
