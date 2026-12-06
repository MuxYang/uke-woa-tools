#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build native ARM64 (or x64 compile-check) user-mode tools for Xiaomi Pad 7 (uke) WoA."""
from __future__ import annotations

import argparse
import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEFAULT_SDK_VERSION = ".".join(("10", "0", "26100", "0"))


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
    chosen = DEFAULT_SDK_VERSION if DEFAULT_SDK_VERSION in vers else vers[0]
    return sdk, chosen


def build_tool(
    vc: Path,
    arch: str,
    out_dir: Path,
    env: dict[str, str],
    source: str,
    binary: str,
    subsystem: str,
    libraries: list[str],
    compile_only: bool,
) -> None:
    cl = vc / f"bin/Hostx64/{arch}/cl.exe"
    obj = out_dir / Path(source).with_suffix(".obj")
    cmd = [
        str(cl),
        "/nologo", "/std:c++20", "/utf-8", "/W4", "/O2", "/MT", "/EHsc",
        str(ROOT / "src" / source),
        "/Fo:" + str(obj),
    ]
    if compile_only:
        cmd.insert(1, "/c")
    else:
        exe = out_dir / binary
        machine = "ARM64" if arch == "arm64" else "X64"
        cmd.extend(["/Fe:" + str(exe), "/link", "/SUBSYSTEM:" + subsystem, "/MACHINE:" + machine, *libraries])

    subprocess.run(cmd, cwd=out_dir, env=env, check=True)
    if compile_only:
        print(f"COMPILED {obj} ({obj.stat().st_size} B)")
    else:
        exe = out_dir / binary
        print(f"BUILT {exe} ({exe.stat().st_size} B)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--arch", choices=("arm64", "x64"), default="arm64", help="Target architecture (default: arm64)")
    ap.add_argument("--compile-only", action="store_true", help="Compile objects only (/c) for static analysis / CI")
    args = ap.parse_args()

    vc = find_msvc()
    sdk, sdk_ver = find_sdk()
    out_dir = ROOT / "out" / args.arch
    out_dir.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([
        str(vc / f"bin/Hostx64/{args.arch}"),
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
        str(vc / f"lib/{args.arch}"),
        str(sdk / f"Lib/{sdk_ver}/um/{args.arch}"),
        str(sdk / f"Lib/{sdk_ver}/ucrt/{args.arch}"),
    ])

    build_tool(vc, args.arch, out_dir, env, "main.cpp", "UkePadHub.exe", "WINDOWS", [
        "d2d1.lib", "dwrite.lib", "dwmapi.lib", "user32.lib", "gdi32.lib",
        "shell32.lib", "advapi32.lib", "powrprof.lib", "ole32.lib",
    ], args.compile_only)
    build_tool(vc, args.arch, out_dir, env, "rotation.cpp", "UkeAutoRotate.exe", "CONSOLE", [
        "user32.lib", "advapi32.lib", "runtimeobject.lib", "ole32.lib", "oleaut32.lib",
    ], args.compile_only)
    build_tool(vc, args.arch, out_dir, env, "slot_switch.cpp", "UkeBootSwitch.exe", "CONSOLE", [
        "advapi32.lib",
    ], args.compile_only)

    if args.arch == "x64" and not args.compile_only:
        test_exe = out_dir / "slot_switch_test.exe"
        cl = vc / "bin/Hostx64/x64/cl.exe"
        subprocess.run([
            str(cl), "/nologo", "/std:c++20", "/utf-8", "/W4", "/WX", "/O2", "/MT", "/EHsc",
            str(ROOT / "tests/slot_switch_test.cpp"),
            "/Fo:" + str(out_dir / "slot_switch_test.obj"),
            "/Fe:" + str(test_exe),
        ], cwd=out_dir, env=env, check=True)
        subprocess.run([str(test_exe)], cwd=out_dir, env=env, check=True)


if __name__ == "__main__":
    main()
