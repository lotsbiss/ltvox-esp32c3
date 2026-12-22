# LtVox 串口助手

在本目录用带 Tk 的 Python 3.10 或更新版本运行。请保留与 `serial_assistant` 并列的 `examples` 目录，「三人对话」从 [dialogue.txt](../examples/dialogue.txt) 读取台词。

```sh
python -m pip install -r requirements.txt
python monitor.py
```

也可用 `python monitor.py COM5` 或 `python monitor.py /dev/ttyUSB0` 直接连接。Windows 安装依赖后可双击 `start.cmd`。默认不写日志，传入 `--log-dir ./serial_logs` 可开启本地收发日志。

选择串口并点击「连接」。串口参数为 115200、8N1、UTF-8。收到 `READY` 后可以开始一项任务。收到 `LIVE READY` 后，播放期间也能切换声线和追加台词。

| 操作 | 使用方法 |
|---|---|
| 切换声线 | 点击 01、02、03 选择默认声线。播放期间会请求切换尚未合成的部分。已进入音频队列的部分会按原声线播完 |
| 三人对话 | 点击「三人对话」，助手按分块协议发送示例。可自行输入 `[01]早上好。[02]你好！[03]Good morning!` |
| 追加台词 | 显示「可换声或追加」时发送 `[02]新的台词。`，最多 96 个 UTF-8 字节。等待确认后再发下一条，最多排队四条 |
| 朗读短句 | 在底部输入一句话，按 Enter 播放。助手可直接发送最多 96 个 UTF-8 字节 |
| 朗读长文 | 收到带 `/read N` 的 `READY` 后，点击「长文…」粘贴文字或载入 UTF-8 文件，最大 16 MiB。若错过上电提示，先点「测试音」 |
| 静默测速 | 点击「测速」运行六轮合成，查看六组 `PCM` 计时和最后的 `READY`。测速不播放声音 |

`QUEUED ... join=pending` 表示台词已入队。出队时，`JOIN current` 会接续当前播放，`JOIN next_stream` 会另起一段，可能有间隔。剩余音频太短时，固件会推迟实时换声。`VOICE_APPLIED` 表示已采纳，`VOICE_DEFER` 表示本次请求未在当前语段生效。需要精准切换时可直接在稿件内写入声线标签。

朗读结束后检查 `PLAY ESP_OK` 与 `underrun=0`。点击「断开」释放端口。

窗口只处理串口收发和手动 RTS 复位。烧录请使用 ESP-IDF 或 esptool。协议实现位于 `flow_sender.py`，没有串口和 Tk 依赖，可单独导入。
