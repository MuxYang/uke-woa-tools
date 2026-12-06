// SPDX-License-Identifier: MIT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Devices.Sensors.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Sensors;

static bool IsRotationAllowed() {
    AR_STATE state{};
    if (!GetAutoRotationState(&state) || state != AR_NOSENSOR ||
        GetSystemMetrics(SM_CMONITORS) != 1) return false;

    DWORD enabled = 0;
    DWORD size = sizeof(enabled);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AutoRotation",
        L"Enable", RRF_RT_REG_DWORD, nullptr, &enabled, &size) != ERROR_SUCCESS || enabled == 0) return false;

    DWORD pogo = 0;
    size = sizeof(pogo);
    (void)RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\uke_kbd\\Parameters",
        L"PogoRawStatus", RRF_RT_REG_DWORD | RRF_ZEROONFAILURE, nullptr, &pogo, &size);
    return (pogo & 1U) == 0;
}

static void SetDesktopRotation(DWORD desired) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) ||
        (mode.dmFields & DM_DISPLAYORIENTATION) == 0 || mode.dmDisplayOrientation == desired) return;

    // Restrict the fallback to the Pad 7 panel's current native mode in either orientation.
    if (std::max(mode.dmPelsWidth, mode.dmPelsHeight) != 3200 ||
        std::min(mode.dmPelsWidth, mode.dmPelsHeight) != 2136) return;

    if (((mode.dmDisplayOrientation ^ desired) & 1U) != 0) std::swap(mode.dmPelsWidth, mode.dmPelsHeight);
    mode.dmDisplayOrientation = desired;
    mode.dmFields = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT;

    LONG result = ChangeDisplaySettingsExW(nullptr, &mode, nullptr, CDS_TEST, nullptr);
    if (result == DISP_CHANGE_SUCCESSFUL) {
        result = ChangeDisplaySettingsExW(nullptr, &mode, nullptr, 0, nullptr);
    }
    std::printf("SetDesktopRotation orientation=%lu width=%lu height=%lu result=%ld\n",
        desired, mode.dmPelsWidth, mode.dmPelsHeight, result);
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc > 2) return 2;
    char* end = nullptr;
    const long seconds = argc == 2 ? std::strtol(argv[1], &end, 10) : 0;
    if (argc == 2 && (end == argv[1] || *end != '\0' || seconds < 1 || seconds > 300)) return 2;

    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
        session != WTSGetActiveConsoleSessionId()) return 3;

    try {
        winrt::init_apartment();
        const auto sensor = SimpleOrientationSensor::GetDefault();
        if (!sensor) return 4;

        const auto changed = std::make_shared<winrt::handle>(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!*changed) return 5;
        const auto subscription = sensor.OrientationChanged(winrt::auto_revoke,
            [changed](const SimpleOrientationSensor&, const SimpleOrientationSensorOrientationChangedEventArgs&) {
                SetEvent(changed->get());
            });

        using Clock = std::chrono::steady_clock;
        const auto deadline = seconds == 0 ? Clock::time_point::max() : Clock::now() + std::chrono::seconds(seconds);
        constexpr auto landscapeSensor = SimpleOrientation::Rotated180DegreesCounterclockwise;
        DWORD candidate = 4;
        DWORD handled = 4;
        auto stableSince = Clock::now();
        std::printf("Ready session=%lu orientation=%d\n", session, static_cast<int>(sensor.GetCurrentOrientation()));
        std::fflush(stdout);

        while (Clock::now() < deadline && session == WTSGetActiveConsoleSessionId()) {
            const auto pose = sensor.GetCurrentOrientation();
            if (!IsRotationAllowed()) {
                candidate = handled = 4;
            } else if (pose <= SimpleOrientation::Rotated270DegreesCounterclockwise) {
                // The physical pose and the display correction rotate in opposite directions.
                const DWORD desired = (static_cast<DWORD>(landscapeSensor) + 4 - static_cast<DWORD>(pose)) % 4;
                const auto now = Clock::now();
                if (desired != candidate) {
                    candidate = desired;
                    stableSince = now;
                } else if (desired != handled && now - stableSince >= 500ms) {
                    SetDesktopRotation(desired);
                    handled = desired;
                }
            } else {
                candidate = 4;
            }
            const DWORD timeout = candidate != 4 && candidate != handled ? 500 : 1500;
            if (WaitForSingleObject(changed->get(), timeout) == WAIT_FAILED) return 6;
        }
        return 0;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "Orientation sensor HRESULT=0x%08X\n", static_cast<unsigned>(error.code().value));
        return 7;
    }
}
