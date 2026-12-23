# LtVox for ESP32-C3

LtVox reads Mandarin, English and mixed text offline on a single 160 MHz core. It generates 16 kHz mono speech and plays it while synthesis continues. Three voices share a 64-dimensional acoustic decoder and a vocoder. Each voice supports six speech presets and live changes to speed, pitch and pauses. No PSRAM or network connection is required.

[**Try the online demo**](https://lotsbiss.github.io/ltvox-esp32c3/) · [lotsbiss on Bilibili](https://space.bilibili.com/1343697) · [Releases](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) · [中文](../README.md)

[Blend two voices in the demo](https://lotsbiss.github.io/ltvox-esp32c3/#mix), choose a slot and export the `.spk` file. Replace the matching file in `models/u16/` and rebuild. The file stores the voice at the chosen mix ratio. Use the text tags to keep speed, pitch, pause and style settings.

## Build with ESP-IDF

Open an ESP-IDF 6.1 shell in the project root. The C3 target, weights, pronunciation dictionary and inference tables are included. The prebuilt firmware uses integer PDM on GPIO10. Build this configuration from a clean directory.

~~~sh
idf.py -B build_pdm -D LTVOX_PDM=ON build
~~~

The application image is `build_pdm/ltvox_c3.bin`. The PDM bit clock is about 6.154 MHz. Playback runs about 0.16% faster than nominal. The driver keeps sending zero PCM after normal playback. A fresh build without the PDM option defaults to PWM.

## Connect and flash

Use a 4 MiB board with QIO at 80 MHz. Check that GPIO10 is available. Follow the [filter schematic](../README.md#接线) for the amplifier's analog input. Share ground and start at low volume. Use UART0 at 115200 8N1 with UTF-8 text.

Replace COM5 with the actual serial port. A full flash writes the bootloader, partition table and application. Back up important data and check the board layout, flash encryption and secure boot settings first.

~~~sh
idf.py -B build_pdm -p COM5 flash monitor
~~~

To update just the application on a board with a matching partition table, use `idf.py -B build_pdm -p COM5 app-flash monitor`. The supplied partition table places it at `0x10000`.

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
python serial_assistant/monitor.py COM5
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

PDM uses a 1.6-second PCM ring. PWM uses a 2.6-second ring. Keep `/lead auto` for adaptive startup. Manual values are 200–1600 ms for PDM and 200–2400 ms for PWM, in steps of 25 ms. For continuous playback, queue lines early and check for `JOIN current`. Read the [model and memory details](model.md) and [UART protocol](protocol.md) in Chinese.

## Board measurements

ESP32-C3 at 160 MHz, integer PDM, automatic buffering. The [dialogue](../examples/dialogue.txt) and [weather forecast](../examples/weather.txt) passed a silent synthesis check before playback. Both matched the reference sample counts and CRC32 values.

| Input | Audio | RTF | First PCM | Playback start | Missing samples |
|---|---:|---:|---:|---:|---:|
| Dialogue | 10.76 s | 0.5423 | 161.8 ms | 409.1 ms | 0 |
| Chongqing weather · 02 | 36.67 s | 0.5424 | 224.3 ms | 499.8 ms | 0 |
| Weather · live controls | 37.10 s | 0.5409 | 205.3 ms | 478.3 ms | 0 |

The first playback attempt triggered a brownout. The table reports the subsequent run under the same power conditions. All three plays finished without an underrun or restart. The console received matching acknowledgements for all 15 live changes. Minimum free internal heap was 107,668 bytes.

RTF divides synthesis time by nominal audio duration, excluding waits for buffer space or additional input. First PCM and playback start are timed from the device task start to the first PCM callback and audio driver start, respectively.
