"""Boot a self-checking, single-core ESP32-S3 example without using a serial port."""
from pathlib import Path
import argparse
import json
import queue
import subprocess
import sys
import threading
import time


def run(build, marker, timeout=120):
    config = json.loads((build / "config" / "sdkconfig.json").read_text(encoding="utf-8"))
    if not config.get("FREERTOS_UNICORE") or config.get("SPIRAM_MODE_OCT"):
        raise ValueError("QEMU requires this test's single-core SRAM or quad-PSRAM build.")
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge-bin",
                    "-o", "test-app.bin", "--pad-to-size", "16MB", "@flash_args"],
                   cwd=build, check=True)
    args = ["qemu-system-xtensa", "-machine", "esp32s3", "-nographic", "-no-reboot",
            "-monitor", "none", "-serial", "stdio",
            "-drive", "file=test-app.bin,if=mtd,format=raw"]
    if config.get("SPIRAM"):
        args += ["-m", "8M"]
    proc = subprocess.Popen(args, cwd=build, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    messages = queue.Queue()

    def reader():
        for line in proc.stdout:
            messages.put(line.decode("utf-8", "replace").strip())
        messages.put(None)

    threading.Thread(target=reader, daemon=True).start()
    limit = time.monotonic() + timeout
    try:
        while True:
            line = messages.get(timeout=max(0.1, limit - time.monotonic()))
            if line is None:
                raise RuntimeError("QEMU exited without " + marker)
            print(line, flush=True)
            if marker in line:
                return
            if "Rebooting..." in line or time.monotonic() >= limit:
                raise RuntimeError("Expected " + marker)
    except queue.Empty:
        raise TimeoutError("No " + marker) from None
    finally:
        if proc.poll() is None:
            proc.terminate()
        proc.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--expect", default="Returned from app_main()")
    args = parser.parse_args()
    run(args.build.resolve(), args.expect)
