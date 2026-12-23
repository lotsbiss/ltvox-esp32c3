# 最小示例 · 接收 PCM

这个独立的 ESP-IDF 工程从 [main/main.c](main/main.c) 调用 [ltvox.h](../../components/ltvox/include/ltvox.h)。无需音频硬件。示例会计算 CRC32，不会播放声音。它只为自己的构建选择单核、4 MiB Flash 和足够大的应用分区，保持主任务默认栈大小，默认关闭 PSRAM。

在 ESP-IDF 6.1 终端进入本目录，执行 `idf.py build`。用 Espressif QEMU 测试时执行 `python ../../tools/qemu_app.py build`。成功时会看到以下一行，随后主任务返回。

~~~text
PCM samples=30200 crc32=9056500e
~~~

若接入已有系统，只需复制 [ltvox](../../components/ltvox) 到项目 `components/`，给调用端加 `PRIV_REQUIRES ltvox`，并将 `on_pcm` 换成原有的音频写入函数。该示例用 `EXTRA_COMPONENT_DIRS` 直接引用仓库内的同一组件，以免维护两份模型。现有工程按常规目录放置后可省去该设置。
