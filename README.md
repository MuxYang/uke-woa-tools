# uke-woa-tools

Native ARM64 user-mode companion tools for Xiaomi Pad 7 (`uke`, Qualcomm SM7675) running Windows 11 ARM64.

## Components

| Binary | Source | Purpose |
|---|---|---|
| `UkePadHub.exe` | `src/main.cpp` | Direct2D/DirectWrite control center: battery & charging policy (`uke-battery` IOCTLs), Focus Pen dock/BLE telemetry, NEC IR remote control (`uke-ir` IOCTLs), thermal telemetry (`uke-tsens`), display/power controls, and one-click Reboot to Android (Slot A). |
| `UkeAutoRotate.exe` | `src/rotation.cpp` | Lightweight C++/WinRT orientation-sensor desktop rotation helper (`SimpleOrientationSensor` -> `ChangeDisplaySettingsExW`), automatically paused when the Pogo keyboard is attached (`uke_kbd` `PogoRawStatus`). |
| `UkeBootSwitch.exe` | `src/slot_switch.cpp`, `src/slot_switch_core.h` | Qualcomm UFS A/B dual-boot slot switcher (`status`, `dry-run`, `switch-a`, `switch-b`, `mark-successful`, `--reboot`) using `uke_ufs` v1.0.0.4 surgical GPT-metadata-only IOCTL (`"UKEGPT00"` + `bBootLunEn`) with primary/backup GPT CRC32 verification and automatic snapshot backup. |
| `Install-UkeAutoRotate.ps1` | `scripts/Install-UkeAutoRotate.ps1` | SHA-256 verified scheduled-task installer for `UkeAutoRotate.exe`. |
| `Install-UkeDualBoot.ps1` | `scripts/Install-UkeDualBoot.ps1` | Installs `UkeBootSwitch.exe` + `UkePadHub.exe`, registers a `SYSTEM` startup task (`UkeMarkBootSlotSuccessful`) so Slot B Windows never exhausts ABL's retry counter, and creates a Desktop `Reboot to Android` shortcut. |
| `add_avb_footer.py` | `scripts/add_avb_footer.py` | Appends a 96 MiB AOSP AVB 1.0 `SHA256_RSA2048` hash footer (`AVBf` + `AVB0`) to `Mu-Silicium` UEFI `boot.img` so Xiaomi Pad 7 ABL accepts `boot_b` with stock `vbmeta_b`. |
| Android KSU Switcher | `scripts/android/` | One-tap KernelSU/Magisk module (`action.sh` + `uke-boot-windows.sh`) using HyperOS 4 AIDL `android.hardware.boot.IBootControl` to switch Slot A -> Slot B (Windows 11) with payload verification. |

Other driver-coupled user-mode helpers are maintained directly alongside their kernel drivers in [MuxYang/uke-woa-repository](https://github.com/MuxYang/uke-woa-repository):

- `UkePenBridge.exe` (`drivers/uke-pen/bridge/`)
- `UkePenProRadio.exe` (`drivers/uke-pen/pro-radio/`)
- `UkeCameraProbe.exe` / `UkeCameraMfProbe.exe` (`drivers/uke-camera/src/`)

UEFI firmware source and ACPI ASL tables are maintained in [MuxYang/Mu-Silicium-uke](https://github.com/MuxYang/Mu-Silicium-uke).

## Build

Prerequisites: Windows x64 host, MSVC ARM64 cross-compiler (Visual Studio 2022/2026), Windows SDK 10.0.26100.0+, Python 3.11+.

```powershell
# Optional if MSVC is discoverable via vswhere.exe:
# $env:UKE_MSVC_DIR = "C:\path\to\VC\Tools\MSVC\14.xx.xxxxx"
python build.py
```

Outputs are written to `out/arm64/UkePadHub.exe` and `out/arm64/UkeAutoRotate.exe`.

## License

MIT — see [LICENSE](LICENSE).

## 中文简介

Xiaomi Pad 7（`uke`，SM7675）Windows 11 ARM64 配套原生用户态工具集，包含控制中心 `UkePadHub.exe` 与屏幕自动旋转辅助服务 `UkeAutoRotate.exe`（MIT 许可）。与具体驱动强耦合的工具（`UkePenBridge`、`UkePenProRadio`、`UkeCameraProbe`）已随对应驱动发布于 [uke-woa-repository](https://github.com/MuxYang/uke-woa-repository)，UEFI/ACPI 源码见 [Mu-Silicium-uke](https://github.com/MuxYang/Mu-Silicium-uke)。
