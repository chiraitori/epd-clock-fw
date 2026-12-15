import argparse
import concurrent.futures
import os
import re
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
import zlib

PROJ_DIR = os.path.dirname(os.path.abspath(__file__))
KEIL_DIR = os.path.join(PROJ_DIR, "Keil_5")
BUILD_DIR = os.path.join(PROJ_DIR, "build_gcc")

CC = "arm-none-eabi-gcc"
OBJCOPY = "arm-none-eabi-objcopy"
SIZE = "arm-none-eabi-size"
MAX_OTA_BIN_BYTES = 65535


def find_sdk_root(explicit: str | None = None) -> str:
    candidates = []
    if explicit:
        candidates.append(explicit)
    if os.environ.get("DA145XX_SDK"):
        candidates.append(os.environ["DA145XX_SDK"])
    candidates.extend([
        os.path.abspath(os.path.join(PROJ_DIR, "..", "..", "..", "..")),
        os.path.abspath(os.path.join(PROJ_DIR, "..", "..", "DA145xx_SDK", "DA145xx_SDK", "6.0.22.1401")),
        os.path.abspath(os.path.join(PROJ_DIR, "..", "DA145xx_SDK", "6.0.22.1401")),
        r"D:\trigger\DA145xx_SDK\DA145xx_SDK\6.0.22.1401",
    ])
    for cand in candidates:
        if os.path.isfile(os.path.join(cand, "sdk", "common_project_files", "ldscripts", "ldscript_DA14585_586.lds.S")):
            return os.path.abspath(cand)
    raise RuntimeError(
        "DA145xx SDK 6.0.22.1401 not found. Set DA145XX_SDK env var or pass --sdk <path-to-6.0.22.1401>."
    )


def resolve_uvprojx_path(norm: str, sdk_root: str) -> str:
    # In Keil_5/ble_app_peripheral.uvprojx, SDK paths start with ../../../../../ (5 levels up from Keil_5)
    # while project-local paths start with ../src/ or ./
    prefix = "../../../../../"
    if norm.startswith(prefix):
        return os.path.normpath(os.path.join(sdk_root, norm[len(prefix):]))
    for marker in ("/sdk/", "/third_party/"):
        if marker in norm:
            rel = norm.split(marker, 1)[1]
            return os.path.normpath(os.path.join(sdk_root, marker.strip("/"), rel))
    return os.path.normpath(os.path.join(KEIL_DIR, norm))


def parse_uvprojx(sdk_root: str):
    tree = ET.parse(os.path.join(KEIL_DIR, "ble_app_peripheral.uvprojx"))
    target = next(t for t in tree.findall(".//Target") if t.findtext("TargetName") == "DA14585")
    inc_raw = target.findtext(".//Cads/VariousControls/IncludePath") or ""
    inc_dirs = []
    for p in inc_raw.split(";"):
        p = p.strip().replace("\\", "/")
        if not p or "/ARM" in p:
            continue
        full = resolve_uvprojx_path(p, sdk_root)
        if os.path.isdir(full) and full not in inc_dirs:
            inc_dirs.append(full)
    for extra in [
        "sdk/platform/arch/compiler/GCC",
        "sdk/platform/arch/boot/GCC",
        "sdk/common_project_files",
        "sdk/common_project_files/ldscripts",
        "sdk/common_project_files/misc",
    ]:
        full = os.path.normpath(os.path.join(sdk_root, extra))
        if os.path.isdir(full) and full not in inc_dirs:
            inc_dirs.append(full)

    srcs = []
    for f in target.findall(".//File"):
        fp = f.findtext("FilePath")
        if not fp:
            continue
        inc_build = f.findtext(".//FileOption/CommonProperty/IncludeInBuild")
        if inc_build == "0":
            continue
        norm = fp.replace("\\", "/")
        if not norm.lower().endswith((".c", ".s")):
            continue
        if "DA14531" in norm or "DA14535" in norm:
            continue
        if "ARM/startup_DA14585_586.s" in norm:
            continue
        full = resolve_uvprojx_path(norm, sdk_root)
        if os.path.isfile(full):
            srcs.append(full)

    srcs.append(os.path.normpath(os.path.join(sdk_root, "sdk/platform/arch/boot/GCC/startup_DA14585_586.S")))
    srcs.append(os.path.normpath(os.path.join(sdk_root, "sdk/platform/arch/boot/GCC/ivtable_DA14585_586.S")))
    return inc_dirs, srcs


def main():
    parser = argparse.ArgumentParser(description="Build HMCLOCK DA14585 firmware with arm-none-eabi-gcc")
    parser.add_argument("--sdk", help="Path to Renesas DA145xx SDK 6.0.22.1401 root")
    parser.add_argument("--version", default="6.0.22.hm1", help="16-byte image header version tag")
    args = parser.parse_args()

    sdk_root = find_sdk_root(args.sdk)
    os.makedirs(BUILD_DIR, exist_ok=True)
    print(f"Using SDK: {sdk_root}")

    inc_dirs, srcs = parse_uvprojx(sdk_root)
    print(f"Found {len(srcs)} sources, {len(inc_dirs)} include dirs")

    inc_flags = [f"-I{d}" for d in inc_dirs]
    common_flags = [
        "-mcpu=cortex-m0", "-mthumb", "-Os",
        "-ffunction-sections", "-fdata-sections",
        "-fmessage-length=0", "-fsigned-char",
        "-D__DA14585__", "-DGCC",
    ] + inc_flags
    c_preincludes = [
        "-include", os.path.join(PROJ_DIR, "src", "config", "da1458x_config_basic.h"),
        "-include", os.path.join(PROJ_DIR, "src", "config", "da1458x_config_advanced.h"),
        "-include", os.path.join(PROJ_DIR, "src", "config", "user_config.h"),
    ]
    asm_preincludes = [
        "-include", os.path.join(PROJ_DIR, "src", "config", "da1458x_config_basic.h"),
        "-include", os.path.join(PROJ_DIR, "src", "config", "da1458x_config_advanced.h"),
    ]

    lds_in = os.path.join(sdk_root, "sdk/common_project_files/ldscripts/ldscript_DA14585_586.lds.S")
    lds_out = os.path.join(BUILD_DIR, "ldscript_DA14585_586.lds")
    subprocess.run([CC, "-E", "-P", "-xc"] + common_flags + asm_preincludes + [lds_in, "-o", lds_out], check=True)

    objs = []
    tasks = []
    for idx, src in enumerate(srcs):
        obj = os.path.join(BUILD_DIR, f"{idx:03d}_{os.path.basename(src)}.o")
        objs.append(obj)
        if src.endswith(".S") or src.endswith(".s"):
            cmd = [CC, "-x", "assembler-with-cpp"] + common_flags + asm_preincludes + ["-c", src, "-o", obj]
        else:
            cmd = [
                CC, "-std=gnu99",
                "-Wno-implicit-function-declaration",
                "-Wno-incompatible-pointer-types",
                "-Wno-int-conversion",
            ] + common_flags + c_preincludes + ["-c", src, "-o", obj]
        tasks.append((src, cmd))

    def compile_one(item):
        src, cmd = item
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Compile failed for {src}:\n{res.stderr}")
        return src

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
        for _ in ex.map(compile_one, tasks):
            pass
    print("Compiled all objects!")

    sys_lib = os.path.join(sdk_root, "sdk/platform/system_library/output/IAR/da14585_586.a")
    elf = os.path.join(BUILD_DIR, "hmclock.elf")
    bin_file = os.path.join(BUILD_DIR, "hmclock.bin")
    img_file = os.path.join(BUILD_DIR, "hmclock.img")

    link_cmd = [
        CC, "-mcpu=cortex-m0", "-mthumb", "-Os",
        "--specs=nano.specs", "-Wl,--gc-sections",
        f"-L{os.path.join(sdk_root, 'sdk/common_project_files/ldscripts')}",
        f"-L{os.path.join(sdk_root, 'sdk/common_project_files/misc')}",
        f"-T{lds_out}",
        "-Wl,-Map=" + os.path.join(BUILD_DIR, "hmclock.map"),
        "-o", elf,
    ] + objs + [sys_lib, "-lgcc", "-lc", "-lnosys"]
    res = subprocess.run(link_cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Link failed:\n{res.stderr}")

    subprocess.run([SIZE, elf], check=True)
    subprocess.run([OBJCOPY, "-O", "binary", elf, bin_file], check=True)

    code = open(bin_file, "rb").read()
    if len(code) > MAX_OTA_BIN_BYTES:
        raise RuntimeError(f"hmclock.bin ({len(code)} B) exceeds 16-bit OTA limit ({MAX_OTA_BIN_BYTES} B)")
    crc = zlib.crc32(code) & 0xFFFFFFFF
    epd_ver = 0
    cfg_path = os.path.join(PROJ_DIR, "src", "config", "user_config.h")
    if os.path.exists(cfg_path):
        m = re.search(r"#define\s+EPD_VERSION\s+(0x[0-9a-fA-F]+|\d+)", open(cfg_path, encoding="utf-8", errors="ignore").read())
        if m:
            epd_ver = int(m.group(1), 0) & 0xFFFFFFFF
    ver = args.version.encode("ascii")[:15].ljust(16, b"\x00")
    hdr = struct.pack("<HBBII16sII28s", 0x5170, 0xAA, 0x00, len(code), crc, ver, epd_ver, 0, b"\x00" * 28)
    open(img_file, "wb").write(hdr + code)
    print(f"BUILT hmclock.bin ({len(code)} bytes, headroom {MAX_OTA_BIN_BYTES - len(code)} bytes)")
    print(f"BUILT hmclock.img ({len(hdr)+len(code)} bytes), CRC=0x{crc:08X}, EPD_VERSION=0x{epd_ver:08X}")


if __name__ == "__main__":
    main()
