# LtVox 轻语 · ESP32-S3

在 ESP32-S3 上离线朗读中文、英文和中英混合文本。三种声线都能搭配六种语气，在一段话里也可以用标签切换角色。模型和发音词库随程序写入 Flash，运行时无需联网。

**单核 CPU0 · 16 kHz 单声道 PCM16 · INT8 推理 · 可选 PSRAM**

[**在线试音**](https://lotsbiss.github.io/ltvox-esp32c3/) · [作者 lotsbiss · B 站](https://space.bilibili.com/1343697) · [资源占用](#资源占用) · [ESP32-C3 主线](https://github.com/lotsbiss/ltvox-esp32c3/tree/main) · [English](docs/quickstart-en.md)

~~~text
[01]Good morning,早上好。[02]今天重庆多云。[03]我是你的AI助理。
~~~

[试听三声线 · WAV](examples/three-voices.wav) · [试听六种语气 · WAV](examples/six-styles.wav) · [完整对话稿](examples/dialogue.txt)

| 想做什么 | 从这里开始 |
|---|---|
| 给已有产品加上语音播报 | [接入已有工程](#接入已有工程)，沿用自己的音频驱动和播放器 |
| 暂时没有扬声器，先跑通合成 | [最小 C 示例](examples/pcm_sink/README.md)，接收 PCM 并计算校验值 |
| 用开发板接功放直接试听 | [开发板演示](#开发板演示)，串口输入文本，GPIO10 输出 PDM |

## 单核性能

S3 版使用 Xtensa SIMD 加速矩阵运算、卷积和定点 FFT。默认 PSRAM 配置在 ESP32-S3 N16R8 上以 240 MHz 运行，仅使用 CPU0。合成一轮 136.81 秒的语音平均耗时 **22.63 秒**，相当于 **6.05 倍实时**。

| 当前组件版实板测试 | 结果 |
|---|---:|
| 六篇稿件、三轮加权实时因子（RTF） | **0.1654** |
| 三人对话首帧 PCM（三轮平均） | 38.6 ms |

四种内存配置共完成 72 次静默合成，每次的 PCM 点数和 CRC32 都与对应的参考值一致。实测起播时间和欠载数据来自早期 R1 播放固件。[各轮结果、逐篇数据和测试方法](docs/benchmarks.md)

## 资源占用

### 单独接入 LtVox

使用默认合成任务时，纯 SRAM 模式约需 **165.0 KiB 片内 SRAM**。启用 PSRAM 并成功分配缓存后，默认配置约需 **110.7 KiB**，选择 `COMPACT` 可降到 **42.8 KiB**。

| 组件配置 | 片内 SRAM（默认任务） | 片内 SRAM（复用已有任务） | PSRAM | 实板 RTF ↓ |
|---|---:|---:|---:|---:|
| 默认 PSRAM `LTVOX_MEMORY_AUTO` | 110.7 KiB | 98.4 KiB | 641.5 KiB | 0.1654 |
| 节省 SRAM `LTVOX_MEMORY_COMPACT` | 42.8 KiB | 30.5 KiB | 641.5 KiB | 0.1760 |
| 混合 `LTVOX_MEMORY_HYBRID` | 165.0 KiB | 152.7 KiB | 519.3 KiB | 0.1645 |
| 纯 SRAM `LTVOX_MEMORY_INTERNAL` | 165.0 KiB | 152.7 KiB | 0 | 0.1814 |

**RTF 越低，合成越快。** RTF 取自 N16R8 实板，使用单核 240 MHz、SIMD，复用 CPU0 主任务。每种配置静默合成六篇稿件各三轮，按总合成时间除以总音频时长计算。

两列片内 SRAM 对应不同的任务配置，无需相加。内存数据来自 ESP-IDF 6.1 的单核 QEMU 测试，包含组件的 30.5 KiB 静态占用和初始化时分配的堆。默认任务一列已含 12 KiB 栈。复用任务一列不含原有任务的栈。播放器、音频队列和其他系统开销另计。

- `ltvox_init(NULL)` 默认使用 `AUTO`。无 PSRAM 时，工作区放在片内。纯 SRAM 模式需要一块连续的 125,136 字节内存。
- `COMPACT` 将计算临时区放回 PSRAM 工作区，适合需要给 Wi-Fi、显示等功能多留片内内存的项目。
- 单独接入组件时，混合和纯 SRAM 模式占用的片内内存相同。混合模式多用约 519.3 KiB PSRAM 缓存预排权重。在这次测试中，相比纯 SRAM，混合模式合成耗时减少约 9.3%。
- 模型和词库共 **1,345,276 字节**，存放在 Flash 中。无 PSRAM 的[最小示例](examples/pcm_sink)应用镜像约 **1.63 MiB**。

### 完整串口播放示例

根目录的演示工程复用 CPU0 主任务，并增加 50 KiB 的 PCM 播放环。与纯 SRAM 相比，默认 PSRAM 配置启动时多留约 94.8 KiB 片内堆。

| 演示配置 | 应用镜像 | 播放环位置 | 剩余片内堆 | 剩余 PSRAM 堆 | 实板 RTF ↓ |
|---|---:|---|---:|---:|---:|
| 默认 PSRAM `r8` | 1.66 MiB | PSRAM | 260.7 KiB | 7.32 MiB | 0.1654 |
| 节省 SRAM `compact` | 1.66 MiB | PSRAM | 328.6 KiB | 7.32 MiB | 0.1760 |
| 混合 `hybrid` | 1.66 MiB | PSRAM | 206.4 KiB | 7.44 MiB | 0.1645 |
| 纯 SRAM `sram` | 1.65 MiB | 片内 SRAM | 165.8 KiB | 0 | 0.1814 |

剩余堆取自同一块 N16R8 的启动日志，测量时已分配播放环，尚未启动 I²S。纯 SRAM 配置关闭了 PSRAM。RTF 与上表来自同一组静默测试。[逐项分配和统计方法](docs/model.md#单核和内存)

## 接入已有工程

组件支持 C 和 C++，把 UTF-8 文本转换成 PCM。原工程继续管理引脚、通信协议、播放器和系统配置。以下步骤已在 ESP-IDF 6.1 验证。

1. 复制整个 [components/ltvox](components/ltvox) 到目标工程的 `components/` 目录。复制后，`CMakeLists.txt` 应位于 `components/ltvox/` 目录下。
2. 在调用方的 `idf_component_register(...)` 中加入 `PRIV_REQUIRES ltvox`。已有 `PRIV_REQUIRES` 时，在列表中追加 `ltvox` 即可。
3. 启动时调用一次 `ltvox_init(NULL)`。之后每次播报调用 `ltvox_say()`，通过回调把 PCM 交给播放器。

下面的例子适用于已有 FreeRTOS 音频队列的工程。队列每项为 **400 字节**，由另一个任务持续取出播放。

~~~c
#include "ltvox.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static esp_err_t on_pcm(const int16_t *pcm, size_t count, void *user)
{
    QueueHandle_t audio = (QueueHandle_t)user;
    if (count != LTVOX_FRAME_SAMPLES) return ESP_ERR_INVALID_SIZE;
    return xQueueSend(audio, pcm, pdMS_TO_TICKS(500)) == pdTRUE
           ? ESP_OK : ESP_ERR_TIMEOUT;
}

// 在启动阶段完成 ltvox_init(NULL) 后，可多次调用。
esp_err_t announce(QueueHandle_t audio)
{
    return ltvox_say("[02][m2]下一站，重庆北站。", on_pcm, audio);
}
~~~

每帧 200 个采样点，时长 12.5 ms。回调返回前请消费或复制数据。返回错误码可中止本次合成。`ltvox_say()` 会等到 PCM 交付完毕，播放器可能仍有排队的声音。

首次接入后运行 `idf.py reconfigure build`，按完整工程的构建结果检查应用分区和 OTA 槽容量。如果已有固定在 CPU0 的语音任务，且栈空间充足，可设置 `use_caller_task = true`，省去独立合成任务。

[完整接入说明](components/ltvox/README.md) · [C 接口](components/ltvox/include/ltvox.h) · [分片输入](components/ltvox/include/ltvox/stream.h) · [模型与内存明细](docs/model.md)

## 声线和语气

`[01]` 是男声，也是默认声线。`[02]` 和 `[03]` 是两种女声。把标签放在对应台词前，`【03】` 和 `[03]` 等效。

| 标签 | `[m1]` | `[m2]` | `[m3]` | `[m4]` | `[m5]` | `[m6]` |
|---|---|---|---|---|---|---|
| 语气 | 自然 | 播报 | 欢快（默认） | 温柔 | 严肃 | 紧急 |

~~~text
[01][m1]欢迎光临。[m2]列车进站。[m3]我们出发吧！[02][m4]注意脚下。[m5]请站稳。[m6]小心车门！[03][r]谢谢。
~~~

还可以调节语速、音调和停顿。例如 `[02][m4][s12][t4][p7]请慢慢说，我在听。` 会用温柔的女声放慢语速，降低一个半音，延长停顿。`[r]` 恢复默认调节值，保留当前声线。

[全部调节参数](docs/protocol.md#语音调节) · [数字、日期与单位](examples/reading.txt) · [人名与多音字](examples/names.txt)

## 开发板演示

根目录的 [main](main) 是完整的串口播放器。它使用 UART0 接收文本，用 I²S0 在 GPIO10 输出 PDM。只接入组件时可以跳过本节。

### 接线

确认 GPIO10 空闲。接模拟功放时，可使用两级低通滤波和隔直电容。

~~~text
GPIO10 ── 330 Ω ──●── 1.8 kΩ ──●── 1 µF ── AMP IN
                  │            │
                 27 nF        4.7 nF
                  │            │
                 GND          GND
~~~

开发板与功放共地，扬声器接功放输出。使用外接 3.3 V USB 转串口时，转换器 TX 接 GPIO44，RX 接 GPIO43，GND 共地。

### 编译和烧录

在 ESP-IDF 6.1 终端进入本分支根目录。目标已设为 `esp32s3`，按板子的 Flash 容量选择一条命令。将 `COM8` 换成实际串口。

~~~sh
# N16R8，16 MB Flash，8 MB 八线 PSRAM
idf.py -p COM8 flash monitor

# N8R8，8 MB Flash，8 MB 八线 PSRAM
idf.py -B build_n8 -D LTVOX_FLASH_8MB=ON -p COM8 flash monitor
~~~

`flash` 会写入引导程序、[分区表](partitions.csv)和应用。板上有重要数据时请先备份。只编译时用 `idf.py build`，N8R8 保留相应的 `-B` 和 `-D` 参数。已烧录同一配置的引导程序与分区表后，可用 `app-flash` 更新应用。

没有 PSRAM，或需要给其他任务留出更多片内内存时，可以单独选择内存配置。下列命令默认使用 16 MB Flash。

~~~sh
idf.py -B build_compact -D LTVOX_PROFILE=compact build
idf.py -B build_hybrid -D LTVOX_PROFILE=hybrid build
idf.py -B build_sram -D LTVOX_PROFILE=sram build
~~~

| 演示配置 | 合成工作区 | 计算临时区 | PCM 播放环 | 预排权重 | 实板 RTF ↓ |
|---|---|---|---|---|---:|
| `r8`（默认） | PSRAM | 优先使用片内 SRAM | PSRAM | PSRAM | 0.1654 |
| `compact` | PSRAM | 复用工作区 | PSRAM | PSRAM | 0.1760 |
| `hybrid` | SRAM | 复用工作区 | PSRAM | PSRAM | 0.1645 |
| `sram` | SRAM | 复用工作区 | SRAM | 按需转换 | 0.1814 |

### 试听

1. 串口使用 **115200、8N1、UTF-8**。看到 `READY` 后发送 `/tone`，确认能听见短测试音。
2. 再次看到 `READY` 后，发送 `/demo` 或任意一行文本。发送 `/long` 可试听长文。
3. 使用[图形串口助手](serial_assistant/README.md)前先退出 IDF Monitor。播放中收到 `LIVE READY` 后，可拖动滑块调参、换声或追加台词。

正常播完会显示 `PLAY ESP_OK` 和 `underrun=0`。长文分包、实时控制和静默测速见[串口协议](docs/protocol.md)。

## 组件打包和验证

直接复制源码即可使用。需要分发 ZIP 时，在仓库根目录执行以下命令。

~~~sh
python tools/package_component.py
python tools/package_starter.py
~~~

| 生成文件 | 用途 |
|---|---|
| `dist/ltvox-esp32s3-component.zip` | 解压到已有工程的 `components/` 下 |
| `dist/ltvox-esp32s3-starter.zip` | 解压后进入 `ltvox-pcm/`，运行 `idf.py build`。示例只计算 PCM 校验值，无需音频硬件 |

安装 Espressif QEMU 后，在 ESP-IDF 终端执行 `python tools/test_component.py`，可将组件包解压到临时 C++ 工程并验证分片输入、取消、重入保护和四种内存布局。更多复测命令见[测试记录](docs/benchmarks.md)。

[Apache-2.0](LICENSE) · [模型来源与第三方许可](NOTICE)
