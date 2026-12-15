import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD_DIR = os.path.join(ROOT, "build_gcc")
DIST_DIR = os.path.join(ROOT, "dist")


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    version = sys.argv[1] if len(sys.argv) > 1 else "v1.0.0"
    os.makedirs(DIST_DIR, exist_ok=True)

    cmd = [sys.executable, os.path.join(ROOT, "build_gcc.py"), "--version", version]
    if len(sys.argv) > 2:
        cmd += ["--sdk", sys.argv[2]]
    subprocess.run(cmd, check=True)

    bin_src = os.path.join(BUILD_DIR, "hmclock.bin")
    img_src = os.path.join(BUILD_DIR, "hmclock.img")
    shutil.copy2(img_src, os.path.join(DIST_DIR, "hmclock.img"))
    shutil.copy2(bin_src, os.path.join(DIST_DIR, "hmclock.bin"))

    code = open(bin_src, "rb").read()
    crc = zlib.crc32(code) & 0xFFFFFFFF
    epd_ver = 0
    cfg_path = os.path.join(ROOT, "src", "config", "user_config.h")
    if os.path.exists(cfg_path):
        m = re.search(r"#define\s+EPD_VERSION\s+(0x[0-9a-fA-F]+|\d+)", open(cfg_path, encoding="utf-8", errors="ignore").read())
        if m:
            epd_ver = int(m.group(1), 0) & 0xFFFFFFFF

    manifest = {
        "version": version,
        "epd_version": f"0x{epd_ver:08X}",
        "build_code": epd_ver & 0xFFFF,
        "target": "HMCLOCK_OTA",
        "panels": ["212x104", "250x128", "296x128"],
        "firmware_img": "hmclock.img",
        "firmware_bin": "hmclock.bin",
        "bin_size": len(code),
        "img_size": os.path.getsize(img_src),
        "crc32": f"0x{crc:08X}",
        "sha256_img": sha256(img_src),
        "sha256_bin": sha256(bin_src),
    }
    with open(os.path.join(DIST_DIR, "firmware-manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")

    with open(os.path.join(DIST_DIR, "SHA256SUMS.txt"), "w", encoding="utf-8") as f:
        f.write(f"{manifest['sha256_img']}  hmclock.img\n")
        f.write(f"{manifest['sha256_bin']}  hmclock.bin\n")

    print("Packaged firmware release artifacts in dist/:")
    for name in sorted(os.listdir(DIST_DIR)):
        p = os.path.join(DIST_DIR, name)
        print(f"  - {name} ({os.path.getsize(p)} bytes)")


if __name__ == "__main__":
    main()
