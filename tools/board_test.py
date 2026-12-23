"""Run a repeatable LtVox S3 UART test. No flashing. Requires pyserial."""
import argparse
from pathlib import Path
import re
import time
import serial

ROOT = Path(__file__).resolve().parents[1]
EXPECTED = {
    "dialogue": (172200, "f6b30f30"),
    "weather": (586800, "9d5861df"),
    "controls": (103000, "9cacfb3e"),
    "names": (407600, "ec534173"),
    "reading": (260200, "e1c85e41"),
    "flight": (659200, "fe209bd4"),
}


def receive(port, payload=b"", timeout=100, boot=False):
    deadline = time.monotonic() + timeout
    pos = 0
    lines = []
    while time.monotonic() < deadline:
        data = port.readline()
        if not data:
            continue
        line = data.decode("utf-8", "replace").strip()
        if not line:
            continue
        lines.append(line)
        if not line.startswith("PULL "):
            print(line, flush=True)
        if line.startswith("PULL "):
            n = int(line.split()[1])
            if not 1 <= n <= min(96, len(payload)-pos):
                raise RuntimeError("Invalid request: " + line)
            if port.write(payload[pos:pos+n]) != n:
                raise RuntimeError("Incomplete UART write")
            pos += n
        if line.startswith(("REJECT", "PLAY FAILED", "CTRL REJECT")):
            raise RuntimeError(line)
        if "Guru Meditation" in line or "assert failed" in line or "abort() was called" in line:
            time.sleep(0.5)
            print(port.read_all().decode("utf-8", "replace"))
            raise RuntimeError(line)
        if line.startswith("READY "):
            if pos != len(payload):
                raise RuntimeError("Premature READY")
            if boot and not any(x.startswith("LTVOX S3 ") for x in lines):
                raise RuntimeError("Expected S3 memory report")
            if boot and not any(x.startswith("S3 cores=1 ") for x in lines):
                raise RuntimeError("Expected single-core startup")
            return "\n".join(lines)
    raise TimeoutError("Timed out waiting for READY")


def run(port, op):
    print(">>>", op, flush=True)
    if op in ("scalar", "simd"):
        port.write(f"/kernel {op}\n".encode())
        if f"KERNEL {op}" not in receive(port):
            raise RuntimeError("Kernel unavailable")
        return
    if op.startswith("/"):
        port.write((op+"\n").encode())
        return receive(port)
    play = op.startswith("play:")
    name = op.removeprefix("play:")
    payload = (ROOT / "examples" / (name + ".txt")).read_bytes()
    port.write(("/read " if play else "/test ").encode()+str(len(payload)).encode()+b"\n")
    out = receive(port, payload, timeout=180)
    pcm = re.search(r"PCM samples=(\d+) crc32=([0-9a-f]{8}) .*?synth_us=(\d+)", out)
    if not pcm:
        raise RuntimeError("No PCM result")
    result = (int(pcm[1]), pcm[2])
    if name in EXPECTED and EXPECTED[name] != result:
        raise RuntimeError(f"{name}: expected {EXPECTED[name]}, got {result}")
    if play and not re.search(r"PLAY ESP_OK samples="+pcm[1]+r" .*? underrun=0 ",out):
        raise RuntimeError("Playback verification failed")
    print(f"OK {name} RTF={int(pcm[3])*0.016/int(pcm[1]):.5f} "
          f"audio_s={int(pcm[1])/16000:.4f} compute_s={int(pcm[3])/1e6:.6f}", flush=True)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port")
    ap.add_argument("--reset", action="store_true", help="Reset over RTS before testing")
    ap.add_argument("operations", nargs="*", help="scalar, simd, dialogue, weather, play:dialogue, /ctrl, etc.")
    args = ap.parse_intermixed_args()
    with serial.Serial(port=None, baudrate=115200, timeout=0.4, write_timeout=2) as port:
        port.port = args.port
        port.dtr = port.rts = False
        port.open()
        if args.reset:
            port.rts = True
            time.sleep(0.12)
            port.reset_input_buffer()
            port.rts = False
            receive(port, timeout=12, boot=True)
        for op in args.operations or ["dialogue"]:
            if op in ("all", "play:all"):
                prefix = op.removesuffix("all")
                for name in EXPECTED:
                    run(port, prefix + name)
            else:
                run(port, op)


if __name__ == "__main__":
    main()
