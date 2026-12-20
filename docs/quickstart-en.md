# LtVox for ESP32-C3

Offline Mandarin and English streaming TTS, including mixed sentences. The firmware uses a single 160 MHz core and no PSRAM.

[**Try the online demo**](https://lotsbiss.github.io/ltvox-esp32c3/) · [lotsbiss on Bilibili](https://space.bilibili.com/1343697)

## Build

Use an ESP-IDF 6.1 shell in the project root. The target is already ESP32-C3.

```sh
idf.py build
```

The application image is `build/ltvox_c3.bin`. [Prebuilt firmware and console](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) are available together.

## Connect and flash

Use a 4 MiB board supporting QIO at 80 MHz. Check that GPIO10 is available. Follow the [low-pass filter schematic](../README.md#接线) to connect the PWM output to the analog input of an amplifier. Share ground and start at low volume. Use UART0 at 115200 8N1 with UTF-8 text.

Replace COM5 with the actual serial port. Back up important data before flashing the bootloader, partition table and application. Adapt the procedure if your layout differs or if secure boot or flash encryption is enabled.

```sh
idf.py -p COM5 flash monitor
```

Send `/tone` after `READY`, then wait for the next `READY` and type a sentence. Try `/demo` for a bilingual prompt or `/bench` for a silent benchmark.

## Optional desktop console

Close IDF Monitor first. Run these commands from the project root with a Tk-enabled Python installation.

```sh
python -m pip install -r serial_assistant/requirements.txt
python serial_assistant/monitor.py COM5
```

Send a short sentence to play it. **测速** runs six silent benchmarks. Once the console shows `READY` with `/read N`, click **长文…** and load `examples/weather.txt`. After playback, check for `PLAY ESP_OK` and `underrun=0`.
