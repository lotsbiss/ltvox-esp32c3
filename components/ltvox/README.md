# LtVox 轻语 · ESP32-S3 组件

离线中英混读，三种声线，六种语气。输入 UTF-8，按帧回调 16 kHz 单声道有符号 PCM16。合成在 CPU0 上运行。组件自带模型和词库，没有串口、引脚、文件系统、I²S 驱动或播放器依赖。

## 接入现有 ESP-IDF 工程

1. 把整个 `ltvox` 放到现有工程的 `components/` 下。确认能找到 `components/ltvox/CMakeLists.txt`。不需要复制演示工程的 `main`、`sdkconfig` 或分区表。
2. 在调用方现有的 `idf_component_register(...)` 里加入 `PRIV_REQUIRES ltvox`。已有 `PRIV_REQUIRES` 时把 `ltvox` 追加到列表即可。若公开头文件也包含 `ltvox.h`，用 `REQUIRES ltvox`。目标是 ESP32-S3，已验证 ESP-IDF 6.1。
3. 在启动阶段调用一次 `ltvox_init(NULL)`。需要朗读时调用 `ltvox_say(text, on_pcm, user)`。项目首次增加组件后执行 `idf.py reconfigure build`。

下面的适配函数把每帧复制到已有的 FreeRTOS 音频队列。队列的每项必须正好是 400 字节，另一个任务持续取帧播放。也可以把回调内容换成自己的同步写入函数。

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

// 启动时调用一次，保留实例供以后多次朗读。
esp_err_t speech_start(void)
{
    return ltvox_init(NULL);
}

// audio 队列应按 LTVOX_FRAME_SAMPLES * sizeof(int16_t) 创建。
esp_err_t announce(QueueHandle_t audio)
{
    return ltvox_say("[02][m2]下一站，重庆北站。", on_pcm, audio);
}
~~~

`ltvox_say` 同步等待所有 PCM 交付，返回时播放器可能还在播放队列尾部。不要在负责消费同一个音频队列的任务中阻塞等待。回调中 `count` 的单位为采样点，每帧 200 点、12.5 ms。缓冲指针仅在回调期间有效，异步队列或 DMA 必须使用自己的副本。双声道设备按原有音频管线配置单声道或复制到左右声道。音频增益、首尾淡化、缓冲与停止播放由宿主控制。

## C / C++ 接口

只需 [ltvox.h](include/ltvox.h)。C++ 可直接包含。实例为单例，只在任务上下文使用。

| 调用 | 用法 |
|---|---|
| `ltvox_init(NULL)` | 默认使用自动内存布局和 12 KiB 栈的 CPU0 合成任务。不会修改调用方的任务通知值 |
| `ltvox_say(str, cb, user)` | 读到字符串末尾的 NUL。普通文本默认使用 01，每次调用独立解析标签 |
| `ltvox_say_n(ptr, bytes, cb, user)` | 输入有明确字节数的 UTF-8 片段，可没有结尾 NUL |
| `ltvox_get_info(&info)` | 在空闲时查询工作区、额外片内临时区、预排权重字节数、任务模式和 SIMD |
| `ltvox_deinit()` | 不再使用时销毁任务并释放动态分配。连续多句之间无需销毁 |

- 回调返回 `ESP_OK` 继续合成。返回其他值立即请求中止，调用方收到同一错误码。取消后可以直接合成下一句。需要清空旧音频时同时清理自己的播放队列。
- 单实例同一时间处理一项请求。并发、回调重入、重复初始化或未初始化会返回 `ESP_ERR_INVALID_STATE`。无效文本、空指针或不合法标签通常返回 `ESP_ERR_INVALID_ARG`。内存不足返回 `ESP_ERR_NO_MEM`。输入和上下文要在调用返回前保持有效。
- [ltvox/stream.h](include/ltvox/stream.h) 额外提供 `ltvox_synthesize`。用 `text + bytes` 或 `read + source` 两种方式之一输入，`output + user` 接收 PCM。`voice` 为 1、2、3，0 取 1。可选统计包含已接受采样点和完整文本块。读回调每次返回 1 至 `capacity` 字节，允许拆开 UTF-8 和标签，0 仅表示真正结束，负数表示失败。分片输入后段失败时可能已交付前段 PCM。

## 内存和任务

组件用私有依赖让精简构建也能识别 ESP-IDF 的 PSRAM 选项，是否启用由宿主决定。组件不会覆盖宿主的 Flash、PSRAM、任务栈、CPU 频率、分区或 FreeRTOS 核心数设置。启用 PSRAM 时，确保它加入可按 `MALLOC_CAP_SPIRAM` 分配的堆。N8R8 和 N16R8 都使用八线 PSRAM。没有 PSRAM 可用时，默认模式尝试片内工作区。宿主自己的应用和每个可升级应用槽必须能容纳链接后的镜像，按 `idf.py build` 给出的分区检查结果判断。模型和词库共 1,345,276 字节，直接链接进应用。

### 启动后需要留给组件的内存

| 组件配置 | 片内 SRAM（默认任务） | 片内 SRAM（复用已有任务） | PSRAM | 实板 RTF ↓ |
|---|---:|---:|---:|---:|
| 默认 PSRAM `LTVOX_MEMORY_AUTO` | 110.7 KiB | 98.4 KiB | 641.5 KiB | 0.1654 |
| 节省 SRAM `LTVOX_MEMORY_COMPACT` | 42.8 KiB | 30.5 KiB | 641.5 KiB | 0.1760 |
| 混合 `LTVOX_MEMORY_HYBRID` | 165.0 KiB | 152.7 KiB | 519.3 KiB | 0.1645 |
| 纯 SRAM `LTVOX_MEMORY_INTERNAL` | 165.0 KiB | 152.7 KiB | 0 | 0.1814 |

**RTF 越低，合成越快。** RTF 取自 N16R8 实板，使用单核 240 MHz、SIMD，复用 CPU0 主任务。每种配置静默合成六篇稿件各三轮，按总合成时间除以总音频时长计算。

内存占用在 ESP-IDF 6.1、单核 ESP32-S3 QEMU 上测得。两种任务方式任选其一。片内数值包含组件的静态数据和指令（共 30.5 KiB）以及初始化时增加的堆占用。默认任务一列已含 12 KiB 栈，复用任务一列不含原任务已有的栈。以上均不含宿主的播放队列、音频驱动及其他系统开销。PSRAM 数据取预排缓存成功时的值，纯 SRAM 模式关闭该缓存。

### 主要缓冲区

| `ltvox_config_t.memory` | 125,136 B 连续工作区 | 69,568 B 额外片内临时区 | 531,792 B 外部预排缓存 |
|---|---|---|---|
| `LTVOX_MEMORY_AUTO` 默认 | 优先 PSRAM，可回退片内 | 工作区在 PSRAM 且可分配时使用 | 有空间时使用 |
| `LTVOX_MEMORY_COMPACT` | 要求 PSRAM | 复用工作区 | 有空间时使用 |
| `LTVOX_MEMORY_INTERNAL` | 片内 | 复用工作区 | 关闭 |
| `LTVOX_MEMORY_HYBRID` | 片内 | 复用工作区 | 有空间时使用 |

缓存不可用时按块转换。上面的缓冲区已计入前一张表，无需再次相加。SIMD 版主要静态缓冲为 13,824 B 和 4,096 B。若已有固定在 CPU0 的语音任务，且其剩余栈能容纳推理和回调，可省去内部任务。建议从 12 KiB 或以上开始，结合实际回调检查栈余量。此时在该任务里初始化和调用合成。

~~~c
ltvox_config_t cfg = {LTVOX_MEMORY_COMPACT, true};
ESP_ERROR_CHECK(ltvox_init(&cfg));
~~~

默认模式的读写回调在 CPU0 合成任务内运行，直接模式在调用任务内运行。不要在回调内执行高栈消耗操作，也不要在合成时删除正在等待的任务。

## 常用文本标签

`[01]` 男声，`[02]` 和 `[03]` 女声。语气从 `[m1]` 至 `[m6]` 分别为自然、播报、欢快、温柔、严肃和紧急。`[s0]` 至 `[s30]` 调语速，默认 15。`[t0]` 至 `[t10]` 调音调，默认 5。`[p0]` 至 `[p10]` 调停顿，默认 5。`[r]` 恢复默认调节值，保留当前声线。

~~~text
[01][m1]请确认今天的天气。[02][m2]重庆多云。[03][m4]Have a good flight.
~~~

`src/` 是内部实现，`extras/` 是参考串口工程的诊断接口。请完整保留整个目录，业务代码只依赖 `include/` 下的公开接口。[许可](LICENSE) · [来源与第三方许可](NOTICE)
