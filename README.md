# LtVox 轻语 · ESP32-C3

在 ESP32-C3 上离线朗读中文、英文和中英混合文本。串口只需发送文字，开发板边合成边播放。三种声线可分别搭配六种语气。可在稿件里标注角色和语气，也可在朗读过程中调整语速、音调和停顿。

**16 kHz 单声道 · U16 INT8 · 64 维 · GPIO10 PDM · 单核 160 MHz · 无需 PSRAM**

[**在线试音 · 三声线六语气**](https://lotsbiss.github.io/ltvox-esp32c3/) · [作者 lotsbiss · B站](https://space.bilibili.com/1343697) · [发行包](https://github.com/lotsbiss/ltvox-esp32c3/releases/latest) · [接线](#接线) · [串口协议](docs/protocol.md) · [模型与资源](docs/model.md) · [English](docs/quickstart-en.md)

## 三声线对话

收到 `READY` 后，发送下面这一行。

~~~text
[01]Good morning,早上好。[02]今天重庆多云。[03]我是你的AI助理。
~~~

[试听三声线 · 16 kHz WAV · 4.36 秒](examples/three-voices.wav)

01 是男声，02 和 03 是两种女声。默认使用 01。单独发送 `[02]` 可以切换默认声线，写在稿件里的标签只影响本次朗读。需要在指定台词处切换时，直接把标签放在该句前。

[在线混合声线](https://lotsbiss.github.io/ltvox-esp32c3/#mix)可以边听边调两种声线的比例。选择目标编号，导出 `.spk` 后替换 `models/u16/` 下的同名文件，再重新编译。声线文件只保存导出时的混合比例，语速、音调、停顿和语气可用「插入参数」写入文本。

## 六种语气

| 标签 | [m1] | [m2] | [m3] | [m4] | [m5] | [m6] |
|---|---|---|---|---|---|---|
| 语气 | 自然 | 播报 | 欢快（默认） | 温柔 | 严肃 | 紧急 |

~~~text
[01][m1]欢迎光临。[m2]列车进站。[m3]我们出发吧！[02][m4]注意脚下。[m5]请站稳。[m6]小心车门！[03][r]谢谢。
~~~

[试听六种语气 · 16 kHz WAV · 6.44 秒](examples/six-styles.wav) · [示例文本](examples/controls.txt)

`[02][m4][s12][t4][p7]请慢慢说，我在听。` 使用 02 号声线和温柔语气，略微放慢、降低一个半音并延长停顿。`[r]` 恢复默认调节值，保留声线。

- **语速** `[s0]`～`[s30]`，设定范围 0.60～1.50 倍，`[s15]` 为原速。
- **音调** `[t0]`～`[t10]`，相对当前声线和语气升降 5 个半音，`[t5]` 为原调。
- **停顿** `[p0]`～`[p10]`，可调部分为 0.10～3.00 倍，`[p5]` 为默认。短标点的相邻档位可能等长。

收到 `LIVE READY` 后，可在[串口助手](serial_assistant/README.md)拖动滑块，或单独发送一行 `[s20][m2]`。已缓存的语音会照常播完。要精确指定切换位置，请把标签写在对应短语前。完整参数见[语音调节协议](docs/protocol.md#语音调节)。

## 中文读法

`【03】` 和 `[03]` 都能指定声线。例如输入 `【03】调频98.6MHz，电量85%。`，会读成“调频九十八点六兆赫，电量百分之八十五”。纯英文句子保留英文数字和单位。

在“主帅乐进”里，“乐”读 yuè。“快乐进步”里的“乐”读 lè。识别为中国大陆手机号时，按 3、4、4 位分组，数字 1 读“幺”。金额、日期、验证码和普通数量分别处理。可直接发送[中文与单位示例](examples/reading.txt)或[人名与多音字示例](examples/names.txt)。

## 编译

预编译固件采用 GPIO10 整数分频 PDM，位时钟约 6.154 MHz，播放速率比标称值快约 0.16%。播放结束后保持零 PCM 输出。

在 [ESP-IDF 6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32c3/get-started/index.html) 终端进入工程根目录。模型、声线、词库和查表数据均已包含。用以下命令构建与实测一致的配置。

~~~sh
idf.py -B build_pdm -D LTVOX_PDM=ON build
~~~

应用镜像位于 `build_pdm/ltvox_c3.bin`。建议从干净的工程目录开始，已有的 `sdkconfig` 和 CMake 缓存可能覆盖默认值。源码仍可单独构建 PWM，省略输出选项时新工程默认使用 PWM。

## 接线

选用支持 QIO 80 MHz 的 4 MiB Flash 开发板，确认 GPIO10 空闲。接模拟功放时，可使用下面的两级低通和隔直电路。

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
idf.py -B build_pdm -p COM5 flash monitor
~~~

仅更新应用时，先确认板上分区表匹配，再使用 `idf.py -B build_pdm -p COM5 app-flash monitor`。随附分区表的应用偏移为 `0x10000`。

1. 看到 `READY` 后发送 `/tone`。听到短测试音后，等下一次 `READY` 再发对话或普通文本。
2. 也可退出 IDF Monitor，打开[图形串口助手](serial_assistant/README.md)。选择串口并连接，参数为 UART0、115200、8N1、UTF-8。若错过上电提示，点「读取」查询当前参数。
3. 点击「三人对话」播放[完整示例](examples/dialogue.txt)，或点「长文…」载入[重庆天气](examples/weather.txt)或[飞行课](examples/flight.txt)。出现 `LIVE READY` 后可以调参、换声或追加台词。
4. 正文播放完后检查 `PLAY ESP_OK` 和 `underrun=0`。`/bench` 可单独执行六轮静默测速。

## C3 实板表现

ESP32-C3 单核 160 MHz，GPIO10 整数分频 PDM，自动预填。两段原稿先用 `/test` 静默核对，再通过 `/read` 边合成边播放。

| 输入 | 标称时长 | 合成 RTF | 首帧 | 起播 | 欠载点数 |
|---|---:|---:|---:|---:|---:|
| 三人对话 | 10.76 s | 0.5423 | 161.8 ms | 409.1 ms | 0 |
| 重庆天气 · 02 | 36.67 s | 0.5424 | 224.3 ms | 499.8 ms | 0 |
| 重庆天气 · 实时调节 | 37.10 s | 0.5409 | 205.3 ms | 478.3 ms | 0 |

复测三次播放均完整结束，实时调节时 15 组参数全部收到确认。首次试播曾触发欠压复位，请检查开发板与功放的供电。测试条件及原稿见[模型与实测](docs/model.md)。

三声线权重共 **609,868 B**，词库 **735,408 B**。PDM 播放环容量 1.6 秒，PWM 为 2.6 秒。上述 PDM 复测最低空闲内部堆为 **107,668 B**。

## 工程目录

| 目录 | 内容 |
|---|---|
| [main](main) | 设备入口、文本接收和流式调度 |
| [main/engine](main/engine) | 双语前端、声学模型和声码器推理 |
| [main/rt](main/rt) | RV32 内积内核、分块缓存和渲染 |
| [main/opt](main/opt) | 编码、解码、PWM 和 PDM 驱动 |
| [models](models) | 共享权重、三份声线参数和双语词库 |
| [serial_assistant](serial_assistant) | 可选的桌面串口助手，独立于固件构建 |

[Apache-2.0](LICENSE) · [来源与第三方许可](NOTICE)
