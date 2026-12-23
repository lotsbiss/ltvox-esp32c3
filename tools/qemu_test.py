"""Run silent S3 inference in Espressif QEMU. Does not open a serial device."""
from pathlib import Path
import argparse
import queue
import subprocess
import sys
import threading
import time
import json
import re

from board_test import EXPECTED, ROOT


def test(build, modes, scripts):
    config = json.loads((build / "config" / "sdkconfig.json").read_text(encoding="utf-8"))
    if not config.get("FREERTOS_UNICORE") or config.get("FREERTOS_NUMBER_OF_CORES") != 1:
        raise ValueError("The S3 firmware must be built in single-core mode.")
    if config.get("SPIRAM_MODE_OCT"):
        raise ValueError("Use build_qemu or build_sram. QEMU does not emulate the R8 octal device.")
    external = bool(config.get("SPIRAM"))
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge-bin",
                    "-o", "qemu.bin", "--pad-to-size", "16MB", "@flash_args"], cwd=build, check=True)
    args = ["qemu-system-xtensa", "-nographic", "-machine", "esp32s3",
            "-drive", "file=qemu.bin,if=mtd,format=raw", "-monitor", "none",
            "-serial", "stdio", "-no-reboot"]
    if external:
        args += ["-m", "8M"]
    process = subprocess.Popen(args, cwd=build, stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    lines = queue.Queue()

    def reader():
        for data in iter(process.stdout.readline, b""):
            lines.put(data.decode("utf-8", "replace").strip())
        lines.put(None)

    def command(cmd=None, data=b"", timeout=90):
        if cmd is not None:
            process.stdin.write(cmd.encode() + b"\n")
            process.stdin.flush()
        pos = 0
        deadline = time.monotonic() + timeout
        output = []
        while time.monotonic() < deadline:
            try:
                line = lines.get(timeout=max(0.01, deadline-time.monotonic()))
            except queue.Empty as err:
                raise TimeoutError(f"{cmd or 'boot'} timed out\n" + "\n".join(output[-30:])) from err
            if line is None:
                raise RuntimeError("QEMU exited\n" + "\n".join(output[-24:]))
            if line.startswith("PULL "):
                n = int(line.split()[1])
                if not 1 <= n <= min(96, len(data)-pos):
                    raise RuntimeError(line)
                process.stdin.write(data[pos:pos+n])
                process.stdin.flush()
                pos += n
            elif line.startswith("READY "):
                if pos != len(data):
                    raise RuntimeError(f"{cmd} bytes {pos}/{len(data)}: {output[-14:]}")
                return "\n".join(output)
            else:
                output.append(line)
        raise TimeoutError(cmd)

    threading.Thread(target=reader, daemon=True).start()
    expected = dict(EXPECTED)
    try:
        startup = command(timeout=60)
        for line in startup.splitlines():
            if line.startswith(("S3 cores=", "LTVOX S3 ", "CHOTU U16 ")):
                print(line, flush=True)
        if "S3 cores=1 " not in startup:
            raise RuntimeError("Expected single-core boot")
        mem = "PSRAM" if external else "SRAM"
        if f"work=125136@{mem} ring=51200@{mem}" not in startup:
            raise RuntimeError(startup)
        for mode in modes:
            if "KERNEL "+mode not in command("/kernel "+mode):
                raise RuntimeError("Kernel unavailable: "+mode)
            for name in scripts:
                body = (ROOT / "examples" / (name+".txt")).read_bytes()
                out = command(f"/test {len(body)}", body)
                m = re.search(r"PCM samples=(\d+) crc32=([0-9a-f]{8})", out)
                if not m:
                    raise RuntimeError(out)
                result = int(m[1]), m[2]
                if expected.setdefault(name, result) != result:
                    raise RuntimeError(f"{name} {mode}: {expected[name]} vs {result}")
                print(f"{mode:6} {name:10} {m[0]}", flush=True)
        if external and "simd" in modes:
            if "PACKED on" not in command("/packed"):
                raise RuntimeError("No cached weights")
            command("/packed off")
            body = (ROOT / "examples/dialogue.txt").read_bytes()
            out = command(f"/test {len(body)}", body)
            if "PCM samples=172200 crc32=f6b30f30" not in out:
                raise RuntimeError(out)
            print("On-demand weight transposition OK")
    finally:
        if process.poll() is None:
            process.terminate()
        try:
            process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=15)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build", type=Path, default=ROOT / "build_qemu")
    ap.add_argument("--modes", nargs="+", default=["scalar", "simd"])
    ap.add_argument("--scripts", nargs="+", default=["dialogue", "weather", "controls", "names", "reading", "flight"])
    opt = ap.parse_args()
    test(opt.build.resolve(), opt.modes, opt.scripts)
