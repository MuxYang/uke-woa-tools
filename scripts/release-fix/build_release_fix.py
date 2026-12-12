# SPDX-License-Identifier: MIT
"""Build a cumulative Pad 7 fix from signed driver folders and original release hashes.

The baseline JSON contains a GPU.files map of filenames to SHA-256 in the
original image's UkeDrivers/GPU. --firmware has uke_{audio,adsp,sensors}
subdirectories. The release_pack directory supplies the three-file flash script overlay.
No previously installed fix or update archive is read.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import zipfile

ROOT = Path(__file__).resolve().parent
GROUPS = {"GPU", "VPU"} | {"uke_" + name for name in (
    "adsp audio backlight battery bt camera gpio hall ir kbd pen pen_hidfix pmic_rtc "
    "ppm_pep qtee qup_i2c qup_spi qup_uart sensors soc_arb spmi spmi_buttons "
    "touch_hid tsens usb_phy wpss"
).split()}
THUMBPRINT = "92AE51BC780CD44464D3E5724F36F8E5B3E135DC"


def require(test, message):
    if not test:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def powershell(name, substitutions):
    text = (ROOT / name).read_text(encoding="utf-8-sig")
    for key, value in substitutions.items():
        require(text.count(key) == 1, key)
        text = text.replace(key, value)
    return text.replace("\n", "\r\n").encode("utf-8-sig")


def build(opts):
    original = json.loads(opts.baseline.read_text(encoding="utf-8-sig"))
    require(set(p.name for p in opts.drivers.iterdir()) == GROUPS, "Unexpected driver list")
    files, payload, reuse, versions, overlay = {}, {}, {}, {}, {}
    names = set()
    for group in sorted(GROUPS):
        folder = opts.drivers / group
        inf, = folder.glob("*.inf")
        cat, = folder.glob("*.cat")
        require(cat.stem.lower() == inf.stem.lower(), group)
        value = re.search(r"(?im)^DriverVer\s*=\s*[\d/]+,([\d.]+)", inf.read_text(encoding="utf-8-sig"))
        versions[group] = value[1]
        for item in sorted(folder.iterdir()):
            ext = item.suffix.lower()
            require(item.is_file() and not item.is_symlink() and ext in {
                ".sys", ".cat", ".inf", ".dll", ".json", ".tlv", ".mbn", ".bin"
            }, item)
            require(item.name.lower() not in names and "uke_ufs" not in item.name.lower(), item)
            names.add(item.name.lower())
            key = f"drivers/{group}/{item.name}"
            data = item.read_bytes()
            if group == "GPU" and ext in {".dll", ".json"}:
                require(original[group]["files"][item.name] == digest(data), item)
                reuse[key] = digest(data)
            else:
                payload[key] = data
    require(len(reuse) == 10, "Unexpected GPU user mode set")
    for component in ("uke_audio", "uke_adsp", "uke_sensors"):
        directory = opts.firmware / component
        require(directory.is_dir(), directory)
        for item in sorted(directory.rglob("*")):
            if item.is_file():
                require(not item.is_symlink(), item)
                payload["firmware/" + item.relative_to(opts.firmware).as_posix()] = item.read_bytes()
    require(digest(payload["firmware/uke_audio/fs19xx.fsm"]) ==
            "f319e71d60ed19d539296665fa06cc07fbcf93bf82f773c787bed65289129e7b", "Wrong amplifier preset")
    require(any(p.startswith("firmware/uke_sensors/readwrite/registry/registry/") for p in payload),
            "Missing sensors registry")
    require("firmware/uke_adsp/adsp.mdt" in payload, "Missing ADSP firmware")
    cert = opts.cert.read_bytes()
    # Certificate identifier, matching the Windows signing store thumbprint.
    require(hashlib.sha1(cert, usedforsecurity=False).hexdigest().upper() == THUMBPRINT, "Wrong public certificate")
    payload["certs/MuxYangUkeCodeSign.cer"] = cert
    payload["UkeBootDriverGuard.ps1"] = powershell("UkeBootDriverGuard.ps1", {
        "__MFT64_SHA256__": digest(payload["drivers/VPU/WinQcomIrisMft.dll"]),
        "__MFT32_SHA256__": digest(payload["drivers/VPU/WinQcomIrisMft_x86.dll"]),
    })
    for name in ("flash.py", "flash_gpt.py", "checksums.sha256"):
        path = "release_pack/" + name
        files[path] = (ROOT / path).read_bytes()
        overlay[name] = digest(files[path])
    for component, folder in (("GPU", opts.gpu), ("VPU", opts.vpu),
                              ("drivers", opts.bsp), ("tools", ROOT.parents[1])):
        payload[f"licenses/{component}/LICENSE"] = (folder / "LICENSE").read_bytes()
        if component in ("GPU", "VPU"):
            payload[f"licenses/{component}/NOTICE.md"] = (folder / "NOTICE.md").read_bytes()
    sums = files["release_pack/checksums.sha256"].decode("utf-8-sig").splitlines()
    for k in ("flash.py", "flash_gpt.py"):
        require(f"{overlay[k]}  {k}" in sums, k)
    require(f"{opts.image_hash}  win.img" in sums, "Wrong image hash")
    manifest = dict(image=opts.image_hash, count=len(GROUPS), versions=versions,
                    fix={name: digest(data) for name, data in payload.items()},
                    reuse=reuse, release=overlay)
    files["release-fix.json"] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
    files["Install-UkeReleaseFix.ps1"] = powershell("Install-UkeReleaseFix.ps1", {
        "__MANIFEST_SHA256__": digest(files["release-fix.json"])
    })
    for name in ("一键修复驱动.cmd", "Check-Audio.cmd", "Check-Audio.ps1"):
        files[name] = (ROOT / name).read_bytes()
    files.update({"FixPack/" + k: v for k, v in payload.items()})
    require(not any("uke_ufs" in name.lower() for name in files), "Storage payload prohibited")
    with zipfile.ZipFile(opts.out, "x", zipfile.ZIP_DEFLATED, compresslevel=7) as z:
        for key, data in sorted(files.items()):
            entry = zipfile.ZipInfo(key, (2026, 12, 12, 0, 0, 0))
            z.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=7)
    with zipfile.ZipFile(opts.out) as z:
        require(z.testzip() is None and len(z.namelist()) == len(files), "ZIP integrity error")
    print(len(files), "files", opts.out.stat().st_size, "bytes", digest(opts.out.read_bytes()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("drivers", "baseline", "cert", "firmware", "bsp", "gpu", "vpu", "out"):
        parser.add_argument("--" + field, type=Path, required=True)
    parser.add_argument("--image-hash", required=True)
    build(parser.parse_args())
