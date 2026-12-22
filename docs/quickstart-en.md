# LtVox for ESP32-C3

LtVox reads Mandarin, English and mixed text offline on a single 160 MHz core. It generates 16 kHz mono speech and plays it while synthesis continues. Three voices share the same acoustic weights and vocoder. No PSRAM or network connection is required.

[**Try the online demo**](https://lotsbiss.github.io/ltvox-esp32c3/) · [lotsbiss on Bilibili](https://space.bilibili.com/1343697) · [Releases](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) · [中文](../README.md)

## Build with ESP-IDF

Open an ESP-IDF 6.1 shell in the project root. The C3 target, weights, pronunciation dictionary and inference tables are included. Choose one configuration.

| GPIO10 output | Build command | Application image |
|---|---|---|
| 156.25 kHz PWM, default | `idf.py build` | `build/ltvox_c3.bin` |
| PDM, integer divider | `idf.py -B build_pdm -D LTVOX_PDM=ON build` | `build_pdm/ltvox_c3.bin` |
| PDM, fractional divider | `idf.py -B build_pdm_exact -D LTVOX_PDM=ON -D LTVOX_PDM_EXACT=ON build` | `build_pdm_exact/ltvox_c3.bin` |

Integer PDM uses a bit clock of about 6.154 MHz and plays about 0.16% faster than nominal. Fractional PDM targets 6.144 MHz. Both keep sending zero PCM after normal playback to maintain the filtered DC level.

## Connect and flash

Use a 4 MiB board with QIO at 80 MHz. Check that GPIO10 is available. Follow the [filter schematic](../README.md#接线) for the amplifier's analog input. Share ground and start at low volume. Use UART0 at 115200 8N1 with UTF-8 text.

Replace COM5 with the actual serial port. A full flash writes the bootloader, partition table and application. Back up important data and check the board layout, flash encryption and secure boot settings first.

~~~sh
idf.py -p COM5 flash monitor
~~~

For PDM, use the same build directory you selected above, for example `idf.py -B build_pdm -p COM5 flash monitor`. On an existing board with a matching partition table, use `app-flash` instead of `flash` to update only the application.

## Try the voices

After `READY`, send `/tone`. Wait for the next `READY` and send the following line.

~~~text
[01]Good morning,早上好。[02]今天重庆多云。[03]我是你的AI助理。
~~~

https://github.com/user-attachments/assets/30ea6065-4b8c-4c0e-80d2-262e5940be9e

[Original WAV · 16 kHz · 4.375 s](../examples/three-voices.wav)

Voice 01 is male and the default. Voices 02 and 03 are female. Send a tag by itself to select the default voice. Inline tags apply only to the current script. For a specific change of speaker, put the tag directly before the line.

Close IDF Monitor before starting the optional desktop console. Use Python 3.10 or later with Tk.

~~~sh
python -m pip install -r serial_assistant/requirements.txt
python serial_assistant/monitor.py COM5
~~~

- Click **测试音** if you missed the startup prompt. **三人对话** plays the [three-speaker example](../examples/dialogue.txt). **长文…** loads a UTF-8 file such as the [weather forecast](../examples/weather.txt).
- After `LIVE READY`, click a voice button or send another line of up to 96 UTF-8 bytes. Wait for `VOICE`, `QUEUED` or `LIVE_REJECT` before sending more. Up to four lines can wait in the queue.
- Previously generated audio keeps its voice. A live switch can be delayed when the buffer is low. A late addition may start as a separate stream. Check for `PLAY ESP_OK` and `underrun=0` at the end.

## Board measurements

An ESP32-C3 with integer PDM and automatic buffering played a 200 ms test tone followed by both scripts. Each ran once at 160 MHz. The weather script starts with `[01]`.

| Input | Audio | Synthesis RTF | First PCM | Playback start | Missing samples |
|---|---:|---:|---:|---:|---:|
| Dialogue | 10.76 s | 0.871 | 312 ms | 809 ms | 0 |
| Weather | 37.40 s | 0.876 | 265 ms | 1098 ms | 0 |

Minimum free internal heap was 42,472 bytes. RTF divides synthesis time by nominal audio duration and excludes waits for space in the playback ring. See [model and test details](model.md) and the [UART protocol](protocol.md) in Chinese.
