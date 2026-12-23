"""Turn the tested component ZIP into a self-contained ESP-IDF PCM example."""
import zipfile
from package_component import DEFAULT, ROOT

EXAMPLE = ROOT / "examples" / "pcm_sink"
OUTPUT = ROOT / "dist" / "ltvox-esp32s3-starter.zip"


def make_starter():
    if not DEFAULT.is_file():
        raise SystemExit("Run python tools/package_component.py first.")
    prefix = "ltvox-pcm/"
    with zipfile.ZipFile(DEFAULT) as src, zipfile.ZipFile(
            OUTPUT, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as dst:
        for path in src.namelist():
            dst.writestr(prefix + "components/" + path, src.read(path))
        for path in ("sdkconfig.defaults", "partitions.csv", "main/main.c", "main/CMakeLists.txt"):
            dst.write(EXAMPLE / path, prefix + path)
        # Use the same clean host project as the external consumer test.
        dst.write(ROOT / "tests/component/CMakeLists.txt", prefix + "CMakeLists.txt")
        dst.write(ROOT / "tools/qemu_app.py", prefix + "tools/qemu_app.py")
        dst.write(ROOT / "tools/starter-readme.md", prefix + "README.md")
    print(f"{OUTPUT} ({OUTPUT.stat().st_size:,} bytes)")


if __name__ == "__main__":
    make_starter()
