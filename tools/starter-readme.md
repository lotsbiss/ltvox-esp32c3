# LtVox · ESP32-S3 最小接入工程

用 ESP-IDF 6.1 打开解压后的 `ltvox-pcm` 目录。执行 `idf.py build` 会生成 `build/ltvox_consumer.bin`。这是单核示例，使用默认主任务栈、4 MiB Flash 配置和片内 RAM，无需 PSRAM、外部模型或音频硬件。

示例输入“下一站，重庆北站。”，在回调中计算 PCM 校验值，不会驱动扬声器。已安装 Espressif QEMU 时，可在 ESP-IDF 终端执行 `python tools/qemu_app.py build`，正常输出包含下面这一行。

~~~text
PCM samples=30200 crc32=9056500e
~~~

在 [main/main.c](main/main.c) 中将 `on_pcm` 换成已有播放器的写入逻辑。16 kHz 单声道 PCM16 每帧 200 个采样点，共 400 字节。回调返回前请消费或复制缓冲区，返回 `ESP_OK` 可继续，返回其他值可取消。

接回原工程只需复制 [components/ltvox](components/ltvox) 并在调用者现有的组件依赖里加 `ltvox`。原工程保留自己的主程序、引脚、播放器、分区表和 PSRAM 配置。[组件说明](components/ltvox/README.md)包含完整的队列回调、内存布局与语音调节说明。
