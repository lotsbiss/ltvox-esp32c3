# LtVox 串口助手

在本目录用带 Tk 的 Python 3.10 或更新版本运行。

```sh
python -m pip install -r requirements.txt
python monitor.py
```

也可用 `python monitor.py COM5` 或 `python monitor.py /dev/ttyUSB0` 直接连接。Windows 安装依赖后可双击 `start.cmd`。默认不写日志，传入 `--log-dir ./serial_logs` 可开启本地收发日志。

选择串口并点击「连接」。串口参数为 115200、8N1、UTF-8。每次操作后等到 `READY` 再继续。

| 操作 | 使用方法 |
|---|---|
| 朗读短句 | 在底部输入一句话，按 Enter 播放。助手可直接发送最多 96 个 UTF-8 字节 |
| 朗读长文 | 收到带 `/read N` 的 `READY` 后，点击「长文…」粘贴文字或载入 UTF-8 文件，最大 16 MiB。若错过上电提示，先点「测试音」 |
| 静默测速 | 点击「测速」运行六轮合成，查看六组 `PCM` 计时和最后的 `READY`。测速不播放声音 |

朗读结束后检查 `PLAY ESP_OK` 与 `underrun=0`。点击「断开」释放端口。

窗口只处理串口收发和手动 RTS 复位。烧录请使用 ESP-IDF 或 esptool。协议实现位于 `flow_sender.py`，没有串口和 Tk 依赖，可单独导入。
