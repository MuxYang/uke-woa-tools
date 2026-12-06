#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build native ARM64 user-mode tools for Xiaomi Pad 7 (uke) Windows on ARM."""
from __future__ import annotations

import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent
OUT = ROOT / "out" / "arm64"


def find_msvc() -> Path:
    env = os.environ.get("UKE_MSVC_DIR", "").strip()
    if env and Path(env).is_dir():
        return Path(env).resolve()
    vswhere = (
        Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        / "Microsoft Visual Studio"
        / "Installer"
        / "vswhere.exe"
    )
    if vswhere.is_file():
        res = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
            capture_output=True,
            text=True,
            check=False,
        )
        inst = res.stdout.strip()
        if inst:
            msvc_root = Path(inst) / "VC" / "Tools" / "MSVC"
            if msvc_root.is_dir():
                vers = sorted((p for p in msvc_root.iterdir() if p.is_dir()), reverse=True)
                if vers:
                    return vers[0].resolve()
    raise SystemExit("MSVC toolset not found; set UKE_MSVC_DIR to your VC\\Tools\\MSVC\\<version> directory.")


def find_sdk() -> tuple[Path, str]:
    sdk = Path(os.environ.get("UKE_SDK_DIR", r"C:\Program Files (x86)\Windows Kits\10")).resolve()
    inc_root = sdk / "Include"
    if not inc_root.is_dir():
        raise SystemExit(f"Windows SDK Include directory not found under {sdk}")
    vers = sorted([p.name for p in inc_root.iterdir() if p.is_dir() and p.name.startswith("10.0.")], reverse=True)
    if not vers:
        raise SystemExit(f"No 10.0.* Windows SDK version found under {inc_root}")
    chosen = "10.0.26100.0" if "10.0.26100.0" in vers else vers[0]
    return sdk, chosen


def build_tool(
    vc: Path,
    env: dict[str, str],
    source: str,
    binary: str,
    subsystem: str,
    libraries: list[str],
) -> None:
    exe = OUT / binary
    cmd = [
        str(vc / "bin/Hostx64/arm64/cl.exe"),
        "/nologo", "/std:c++20", "/utf-8", "/W4", "/O2", "/MT", "/EHsc",
        str(ROOT / "src" / source),
        "/Fe:" + str(exe),
        "/Fo:" + str(OUT / Path(source).with_suffix(".obj")),
        "/link", "/SUBSYSTEM:" + subsystem, "/MACHINE:ARM64", *libraries,
    ]
    subprocess.run(cmd, cwd=OUT, env=env, check=True)
    print(f"BUILT {exe} ({exe.stat().st_size} B)")


def main() -> None:
    vc = find_msvc()
    sdk, sdk_ver = find_sdk()
    OUT.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([
        str(vc / "bin/Hostx64/arm64"),
        str(vc / "bin/Hostx64/x64"),
        env.get("PATH", ""),
    ])
    env["INCLUDE"] = os.pathsep.join([
        str(vc / "include"),
        str(sdk / f"Include/{sdk_ver}/um"),
        str(sdk / f"Include/{sdk_ver}/shared"),
        str(sdk / f"Include/{sdk_ver}/ucrt"),
        str(sdk / f"Include/{sdk_ver}/winrt"),
        str(sdk / f"Include/{sdk_ver}/cppwinrt"),
    ])
    env["LIB"] = os.pathsep.join([
        str(vc / "lib/arm64"),
        str(sdk / f"Lib/{sdk_ver}/um/arm64"),
        str(sdk / f"Lib/{sdk_ver}/ucrt/arm64"),
    ])

    build_tool(vc, env, "main.cpp", "UkePadHub.exe", "WINDOWS", [
        "d2d1.lib", "dwrite.lib", "dwmapi.lib", "user32.lib", "gdi32.lib",
        "shell32.lib", "advapi32.lib", "powrprof.lib", "ole32.lib",
    ])
    build_tool(vc, env, "rotation.cpp", "UkeAutoRotate.exe", "CONSOLE", [
        "user32.lib", "advapi32.lib", "runtimeobject.lib", "ole32.lib", "oleaut32.lib",
    ])


if __name__ == "__main__":
    main()
