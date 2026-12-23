"""Pack only the standalone ESP-IDF component. No build or network required."""
from pathlib import Path
import argparse
import zipfile

ROOT = Path(__file__).resolve().parents[1]
COMPONENT = ROOT / "components" / "ltvox"
DEFAULT = ROOT / "dist" / "ltvox-esp32s3-component.zip"


def pack(destination=DEFAULT):
    files = [COMPONENT / name for name in ("CMakeLists.txt", "README.md", "LICENSE", "NOTICE")]
    for directory in ("include", "src", "extras", "licenses", "models"):
        files.extend(p for p in sorted((COMPONENT / directory).rglob("*"))
                     if p.is_file() and not p.name.startswith(".") and p.suffix not in {".log", ".pyc"})
    destination.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for path in files:
            z.write(path, path.relative_to(COMPONENT.parent).as_posix())
    print(f"{destination} ({len(files)} files, {destination.stat().st_size:,} bytes)")
    return destination


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=DEFAULT)
    pack(parser.parse_args().output)
