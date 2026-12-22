# LtVox 轻语 · ESP32-C3

在 ESP32-C3 上离线朗读中文、英文和中英混合文本。串口只需发送文字，开发板边合成边播放。支持三种声线，可在一段对话里直接指定角色。

**16 kHz 单声道 · U16 INT8 · GPIO10 PWM / PDM · 单核 160 MHz · 无需 PSRAM**

[**在线试音**](https://lotsbiss.github.io/ltvox-esp32c3/) · [作者 lotsbiss · B站](https://space.bilibili.com/1343697) · [发行包](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) · [接线](#接线) · [串口协议](docs/protocol.md) · [模型与实测](docs/model.md) · [English](docs/quickstart-en.md)

## 三声线对话

收到 `READY` 后，发送下面这一行。

~~~text
[01]Good morning,早上好。[02]今天重庆多云。[03]我是你的AI助理。
~~~

https://github.com/user-attachments/assets/30ea6065-4b8c-4c0e-80d2-262e5940be9e

[原始 WAV · 16 kHz · 4.375 秒](examples/three-voices.wav)

01 是男声，02 和 03 是两种女声。默认使用 01。单独发送 `[02]` 可以切换默认声线，写在稿件里的标签只影响本次朗读。需要在指定台词处切换时，直接把标签放在该句前。

## 编译

在 [ESP-IDF 6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32c3/get-started/index.html) 终端进入工程根目录。选择一种输出方式即可。模型、词库和推理所需的表已包含在工程中。

| 输出方式 | 编译命令 | 应用镜像 |
|---|---|---|
| PWM，默认 | `idf.py build` | `build/ltvox_c3.bin` |
| PDM，整数分频 | `idf.py -B build_pdm -D LTVOX_PDM=ON build` | `build_pdm/ltvox_c3.bin` |
| PDM，精确分频 | `idf.py -B build_pdm_exact -D LTVOX_PDM=ON -D LTVOX_PDM_EXACT=ON build` | `build_pdm_exact/ltvox_c3.bin` |

三种配置都使用 GPIO10。PWM 载波为 156.25 kHz。整数分频 PDM 位时钟约 6.154 MHz，实际播放速率约比标称值快 0.16%。精确分频 PDM 位时钟为 6.144 MHz。两种 PDM 均在正常播放结束后保持零 PCM 输出。

## 接线

选用支持 QIO 80 MHz 的 4 MiB Flash 开发板，确认 GPIO10 空闲。接模拟功放时，PWM 和 PDM 均可使用下面的两级低通和隔直电路。

```text
GPIO10 ── 330 Ω ──●── 1.8 kΩ ──●── 1 µF ── AMP IN
                  │            │
                 27 nF        4.7 nF
                  │            │
                 GND          GND
```

开发板与功放共地，扬声器接功放输出。先调低音量，检查供电和功放使能。使用外接 3.3 V USB 转串口时，转换器 TX 接 GPIO20，RX 接 GPIO21，GND 共地。

## 烧录与试听

将 `COM5` 换成实际端口。首次烧录会写入引导程序、[分区表](partitions.csv)和应用，操作前请保留板上重要数据。使用自定义分区、Flash 加密或安全启动的板子需按自己的配置适配。

~~~sh
idf.py -p COM5 flash monitor
~~~

若编译的是整数分频 PDM，使用 `idf.py -B build_pdm -p COM5 flash monitor`。精确分频使用 `-B build_pdm_exact`。只更新已有板子的应用时，先确认板上分区布局匹配，再把 `flash` 换成 `app-flash`。

1. 看到 `READY` 后发送 `/tone`。听到短测试音后，等下一次 `READY` 再发对话或普通文本。
2. 也可退出 IDF Monitor，打开[图形串口助手](serial_assistant/README.md)。选择串口并连接，参数为 UART0、115200、8N1、UTF-8。若错过上电提示，先点「测试音」。
3. 点击「三人对话」播放[完整示例](examples/dialogue.txt)，或点「长文…」载入[重庆天气](examples/weather.txt)或[飞行课](examples/flight.txt)。显示「可换声或追加」时可选声线或追加一句台词。
4. 正文播放完后检查 `PLAY ESP_OK` 和 `underrun=0`。`/bench` 可单独执行六轮静默测速。

## C3 实板表现

以下结果使用整数分频 PDM 和默认自动预填，先播放 200 ms 测试音，再依次发送两段稿件。

| 输入 | 标称时长 | RTF | 首帧 | 起播 | 欠载 |
|---|---:|---:|---:|---:|---:|
| 三人对话 01 → 02 → 03 → 01 | 10.76 s | 0.871 | 312 ms | 809 ms | 0 点 |
| 重庆天气 01 | 37.40 s | 0.876 | 265 ms | 1098 ms | 0 点 |

两次最低空闲内部堆均为 **41.5 KiB**。首帧是第一块音频生成的时间，起播还包括预填等待。详见[模型、内存与测试条件](docs/model.md)。

## 工程目录

| 目录 | 内容 |
|---|---|
| [main](main) | 设备入口、文本接收和流式调度 |
| [main/engine](main/engine) | 双语前端、声学模型和声码器推理 |
| [main/rt](main/rt) | RV32 内积内核、分块缓存和渲染 |
| [main/opt](main/opt) | 编码、解码、PWM 和 PDM 驱动 |
| [models](models) | 共享权重、三份声线参数和双语词库 |
| [serial_assistant](serial_assistant) | 可选的桌面串口助手，独立于固件构建 |

PWM 快速中断路径依赖 ESP-IDF 6.1 的 C3 向量布局。排查中断冲突时可用 `idf.py -D LTVOX_DISABLE_FAST_IRQ=ON build` 关闭该优化。关闭后的性能需要单独测量。

[Apache-2.0](LICENSE) · [来源与第三方许可](NOTICE)
