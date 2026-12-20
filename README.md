# LtVox 轻语 · ESP32-C3

在 ESP32-C3 上离线朗读中文、英文和中英混合文本。电脑只发文字，开发板边合成边播放。单核 160 MHz，无需 PSRAM 或网络。

**16 kHz 单声道 · U16 INT8 · GPIO10 PWM · ESP-IDF 6.1**

[**在线试音**](https://lotsbiss.github.io/ltvox-esp32c3/) · [作者 lotsbiss · B站](https://space.bilibili.com/1343697) · [下载固件与串口助手](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) · [接线](#接线) · [串口协议](docs/protocol.md) · [模型与实测](docs/model.md) · [English](docs/quickstart-en.md)

## 编译

在 [ESP-IDF 6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32c3/get-started/index.html) 终端进入工程根目录，运行以下命令。

```sh
idf.py build
```

目标芯片已设为 ESP32-C3。编译完成后，应用镜像位于 `build/ltvox_c3.bin`。

## 接线

选用支持 QIO 80 MHz 的 4 MiB Flash 开发板，确认 GPIO10 空闲。GPIO10 输出 156.25 kHz、9 位 PWM。先低通滤波，再通过隔直电容接到模拟功放输入。

```text
GPIO10 ── 330 Ω ──●── 1.8 kΩ ──●── 1 µF ── AMP IN
                  │            │
                 27 nF        4.7 nF
                  │            │
                 GND          GND
```

开发板与功放共地，扬声器接功放输出。先调低音量，检查供电和功放使能。使用外接 3.3 V USB 转串口时，转换器 TX 接 GPIO20，RX 接 GPIO21，GND 共地。

## 烧录与试听

将 `COM5` 换成实际端口。烧录会写入引导程序、[分区表](partitions.csv)和应用，操作前请保留板上重要数据。使用自定义分区、Flash 加密或安全启动的板子需按自己的配置进行适配。

```sh
idf.py -p COM5 flash monitor
```

看到 `READY` 后发送 `/tone` 测试音频输出。等下一次 `READY`，输入一句话并按回车。

> 早上好，我是你的 AI 助理。请打开 Remotion。Keep the wings level.

也可以退出 IDF Monitor，打开[图形串口助手](serial_assistant/README.md)。两个程序不能同时占用同一端口。串口参数为 UART0、115200、8N1、UTF-8。

| 操作 | 作用 |
|---|---|
| `/tone` | 播放 200 ms 的 1 kHz 测试音 |
| `/demo` | 朗读中英混合短句 |
| `/long` | 朗读中文飞行课 |
| `/bench` | 六轮静默合成计时 |
| `/lead auto` | 自动选择起播预存长度 |

串口助手收到带 `/read N` 的 `READY` 后，点击「长文…」载入[重庆天气](examples/weather.txt)或[飞行课](examples/flight.txt)。如果错过上电提示，可先点「测试音」。朗读完成后检查 `PLAY ESP_OK` 和 `underrun=0`。

## 实板性能

单核 160 MHz，边合成边播放 41.325 秒的重庆天气稿。

| 指标 | 结果 |
|---|---:|
| RTF | 0.872 |
| 首块 PCM | 309.7 ms |
| 定时器起播 | 1,898.6 ms |
| 播放欠载 | 0 点 |
| 最低内部堆余量 | 20,396 B |

首帧与起播的差值主要来自预存音频。具体配置和测试口径见[模型与实测](docs/model.md)。

## 工程目录

| 目录 | 内容 |
|---|---|
| [main](main) | 设备入口、文本接收和流式调度 |
| [main/engine](main/engine) | 双语前端、声学模型和声码器推理 |
| [main/rt](main/rt) | RV32 内积内核、分块缓存和渲染 |
| [main/opt](main/opt) | 编码、解码和 PWM 输出优化 |
| [models](models) | U16 权重和双语发音词库 |
| [serial_assistant](serial_assistant) | 可选的桌面串口助手，独立于固件构建 |

本项目的 PWM 快速中断路径按 ESP-IDF 6.1 的 C3 向量布局实现。排查中断冲突时可用 `idf.py -D LTVOX_DISABLE_FAST_IRQ=ON build` 关闭该优化。关闭后的性能需要单独测量。

[Apache-2.0](LICENSE) · [来源与第三方许可](NOTICE)
