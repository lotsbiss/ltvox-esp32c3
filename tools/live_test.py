"""Exercise the single S3 producer, live controls and queued playback over UART."""
import argparse
import re
import time

from board_test import receive, serial


def send(port, text):
    data = text.encode("utf-8") + b"\n"
    if len(data) > 97 or port.write(data) != len(data):
        raise RuntimeError("Bad live packet")


def playback(port, text, actions=()):
    send(port, text)
    lines = []
    step = 0
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if not line:
            continue
        print(line, flush=True)
        lines.append(line)
        if any(s in line for s in ("REJECT", "PLAY FAILED", "Guru Meditation", "assert failed")):
            raise RuntimeError(line)
        if step < len(actions) and line.startswith(actions[step][0]):
            send(port, actions[step][1])
            step += 1
        if line.startswith("READY "):
            break
    else:
        raise TimeoutError("No READY")
    if step != len(actions):
        raise RuntimeError(f"Only {step}/{len(actions)} control packets sent")
    result = "\n".join(lines)
    pcm = re.findall(r"PCM samples=(\d+) ", result)
    play = re.findall(r"PLAY ESP_OK samples=(\d+) .*? underrun=0 ", result)
    if not pcm or play != pcm:
        raise RuntimeError("PCM not completely drained")
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port")
    args = ap.parse_args()
    with serial.Serial(port=None, baudrate=115200, timeout=0.3, write_timeout=2) as port:
        port.port = args.port
        port.dtr = port.rts = False
        port.open()
        def reset():
            port.rts = True
            time.sleep(0.12)
            port.reset_input_buffer()
            port.rts = False
            receive(port, timeout=12, boot=True)
        reset()
        try:
            playback(port, "好。Flight ABC1234567890 is ready.")
            playback(port, "[s20][01]好。[02]请注意，编号为987654321012的航班现在开始登机。")
            log = playback(port, "天气晴朗，今天我们一起去公园走走，然后去听音乐会。", (
                ("LIVE READY", "[s14][m2]"),
                ("CTRL OK", "[02]"),
                ("VOICE 02 ", "[03][r]下一站到了，请注意安全。"),
            ))
            for token in ("CTRL OK [s14]", "VOICE 02 ", "QUEUED lines=1", "JOIN current"):
                if token not in log:
                    raise RuntimeError(f"Missing {token!r}")
            print("PASS live UART, queue drain and zero underruns")
        finally:
            reset()  # Restore startup voice, controls and any test-only options.


if __name__ == "__main__":
    main()
