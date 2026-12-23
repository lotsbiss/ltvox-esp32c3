"""Install the local component archive into a fresh C++ ESP-IDF project and run it in QEMU."""
from pathlib import Path, PurePosixPath
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

from package_component import ROOT, DEFAULT
from qemu_app import run


def test(archive):
    idf_py = Path(os.environ["IDF_PATH"]) / "tools" / "idf.py"
    with tempfile.TemporaryDirectory(prefix="ltvox-s3-") as tmp:
        host = Path(tmp) / "consumer"
        shutil.copytree(ROOT / "tests" / "component", host,
                        ignore=shutil.ignore_patterns("build*", "sdkconfig", "components", "managed_components"))
        shutil.copyfile(ROOT / "examples" / "pcm_sink" / "partitions.csv", host / "partitions.csv")
        with zipfile.ZipFile(archive) as z:
            for name in z.namelist():
                p = PurePosixPath(name)
                if (not p.parts or p.parts[0] != "ltvox" or ".." in p.parts or
                        "\\" in name or ":" in name):
                    raise ValueError(f"Unexpected path {name}")
            z.extractall(host / "components")
        subprocess.run([sys.executable, str(idf_py), "build"], cwd=host, check=True)
        run(host / "build", "COMPONENT PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="?", default=DEFAULT)
    args = parser.parse_args()
    test(args.archive)
