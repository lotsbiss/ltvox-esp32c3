# LtVox for ESP32-S3

This local DW64 port streams 16 kHz mono speech on an ESP32-S3. It supports Mandarin, English, three voices and six speech presets. The default profile targets N16R8 with 16 MB quad flash and 8 MB octal PSRAM. One 240 MHz core runs synthesis, UART processing and audio playback. ESP-IDF is built with `CONFIG_FREERTOS_UNICORE=y`. The S3 SIMD path uses signed INT8 vector products and fixed-point FFT kernels.

## Add speech to an existing ESP-IDF project

Copy [components/ltvox](../components/ltvox) into your project's `components/` folder, including its model files. Add `ltvox` to the caller's `PRIV_REQUIRES`, include `ltvox.h` and call `ltvox_init(NULL)` once. Call `ltvox_say(text, callback, context)` for each UTF-8 string. A [minimal buildable C example](../examples/pcm_sink/main/main.c) consumes the output without an audio driver. After adding the component, run `idf.py reconfigure build`.

The synchronous call returns after the last callback. Each callback receives 200 signed 16-bit mono samples at 16 kHz. Copy the 400 bytes before returning if your player is asynchronous. Return `ESP_OK` to continue or an error to stop. There is one engine. Concurrent and recursive calls return `ESP_ERR_INVALID_STATE`. Release its dynamic storage with `ltvox_deinit()` when finished.

The default worker runs on CPU0 with a 12 KiB stack. A CPU0 task with adequate free stack can set `use_caller_task=true`. The default workspace prefers PSRAM and falls back to internal RAM. `LTVOX_MEMORY_COMPACT` saves 69,568 bytes of internal RAM by reusing external scratch. Your firmware keeps its own pinout, audio drivers, task configuration and partition layout. Allow room in each app slot for the entire linked image. The minimal ESP-IDF 6.1 example is about 1.63 MiB.

## Memory budget

The table includes 30.5 KiB of on-chip data and instructions plus the change in free heap at initialization. Choose one of the two internal RAM columns. The default worker includes its 12 KiB stack. Direct mode reuses your CPU0 task, whose existing stack is excluded. The memory measurements use ESP-IDF 6.1 and single-core ESP32-S3 QEMU with 8 MiB of quad PSRAM. The host audio driver and playback buffers are separate.

| Mode | Internal RAM with worker | Internal RAM in direct mode | PSRAM | Board RTF ↓ |
|---|---:|---:|---:|---:|
| `LTVOX_MEMORY_AUTO` | 110.7 KiB | 98.4 KiB | 641.5 KiB | 0.1654 |
| `LTVOX_MEMORY_COMPACT` | 42.8 KiB | 30.5 KiB | 641.5 KiB | 0.1760 |
| `LTVOX_MEMORY_HYBRID` | 165.0 KiB | 152.7 KiB | 519.3 KiB | 0.1645 |
| `LTVOX_MEMORY_INTERNAL` | 165.0 KiB | 152.7 KiB | 0 | 0.1814 |

The RTF column uses a physical ESP32-S3 N16R8 at 240 MHz, with one core, SIMD and direct calls on CPU0. Each mode ran six scripts three times without playback. RTF is total synthesis time divided by total audio duration. Lower values are faster.

The internal-only mode needs a contiguous 125,136-byte workspace. The UART player adds a 50 KiB PCM ring, in PSRAM by default or in internal RAM for `sram`. The corresponding full application images are 1.66 MiB and 1.65 MiB. See [memory details](model.md#单核和内存).

## Build and connect

Run these commands from the root in an ESP-IDF 6.1 terminal. The application is `build/ltvox_s3.bin`. The full flash command writes the bootloader, partition table and application. Check existing data and the board layout first. Replace COM8 with your UART0 adapter.

~~~sh
idf.py build
idf.py -p COM8 flash monitor
~~~

For an N8R8 board, build and flash with `idf.py -B build_n8 -D LTVOX_FLASH_8MB=ON -p COM8 flash monitor`. Use `-D LTVOX_PROFILE=compact` in a separate build directory to keep the decoder scratch in PSRAM. The default R8 profile uses 69,568 bytes of internal RAM for this scratch and stores the text workspace, prepacked weights and the PCM ring in PSRAM.

The S3 UART0 pins are TX GPIO43 and RX GPIO44. Use 115200 8N1 and UTF-8. The PDM output on GPIO10 needs a [filter and amplifier](../README.md#接线). The [Chinese guide](../README.md) covers the SRAM-only and hybrid builds.

## Try the voices

After `READY`, send `/tone`. Wait for the next `READY` and send the following line.

~~~text
[01]Good morning,早上好。[02]今天重庆多云。[03]我是你的AI助理。
~~~

[Listen to the three voices · 16 kHz WAV · 4.36 s](../examples/three-voices.wav)

Voice 01 is male and the default. Voices 02 and 03 are female. Send a tag by itself to select the default voice. Inline tags apply only to the current script. For a specific change of speaker, put the tag directly before the line.

Close IDF Monitor before starting the optional desktop console. Use Python 3.10 or later with Tk.

~~~sh
python -m pip install -r serial_assistant/requirements.txt
python serial_assistant/monitor.py COM8
~~~

- Click **读取** to read the current settings if you missed the startup prompt. **三人对话** plays the [three-speaker example](../examples/dialogue.txt). **长文…** loads a UTF-8 file such as the [weather forecast](../examples/weather.txt).
- After `LIVE READY`, click a voice button or send another line of up to 96 UTF-8 bytes. Wait for `VOICE`, `QUEUED` or `LIVE_REJECT` before sending more. Up to four lines can wait in the queue.
- Previously generated audio keeps its voice. A live switch can be delayed when the buffer is low. A late addition may start as a separate stream. Check for `PLAY ESP_OK` and `underrun=0` at the end.

## Speech controls

Pick a voice and a preset independently. Send the [sample script](../examples/controls.txt) as one line, or [listen to the example · 6.44 s](../examples/six-styles.wav).

~~~text
[01][m1]欢迎光临。[m2]列车进站。[m3]我们出发吧！[02][m4]注意脚下。[m5]请站稳。[m6]小心车门！[03][r]谢谢。
~~~

| Control | Values | Default |
|---|---|---|
| Preset | `[m1]` natural, `[m2]` broadcast, `[m3]` cheerful, `[m4]` gentle, `[m5]` serious, `[m6]` urgent | `[m3]` |
| Speed | `[s0]` to `[s30]`, target 0.60× to 1.50× | `[s15]` |
| Pitch | `[t0]` to `[t10]`, −5 to +5 semitones | `[t5]` |
| Pause | `[p0]` to `[p10]`, adjustable portion 0.10× to 3.00× | `[p5]` |
| Expressiveness | `[e0]` to `[e10]` | `[e5]` |

Use `/ctrl` when idle. The six presets are available when `READY` contains `/ctrl m=6`. Send a line such as `[s18][m2]` after `LIVE READY`, or use the sliders in the desktop console. Wait for `CTRL OK` or `CTRL REJECT` before sending the next setting. Send `[r]` to restore the defaults and keep the selected voice.

Standalone controls update subsequent speech until reset. Inline tags affect only the current script. Buffered audio stays unchanged. Speed and pause adjustments take effect at a safe syllable or word boundary, sometimes in the next segment. Pronunciation and timing limits can reduce the audible range.

## Mandarin and mixed input

`【03】` is equivalent to `[03]`. In Mandarin text, `调频98.6MHz` is read as “调频九十八点六兆赫”. Numbers and units in English phrases keep their English readings. Mainland Chinese mobile numbers are grouped into 3, 4 and 4 digits, with 1 pronounced yāo. See the [reading example](../examples/reading.txt).

## Model and buffering

The shared weights and three voice files occupy 609,868 bytes. The pronunciation dictionary occupies 735,408 bytes. Use the model, voice files and fixed-point tables together.

The PCM ring holds 1.6 seconds. Keep `/lead auto` for adaptive startup. Compare `/kernel scalar` and `/kernel simd` with `python tools/board_test.py COM8 --reset scalar dialogue simd dialogue`. The [board measurements](benchmarks.md) include four memory profiles for the current component and playback results from the earlier R1 firmware. See the [model and memory details](model.md) and [UART protocol](protocol.md) in Chinese.
