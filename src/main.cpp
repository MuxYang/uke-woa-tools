// SPDX-License-Identifier: MIT
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <powrprof.h>
#include <winioctl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMSBT_MAINWINDOW
#define DWMSBT_MAINWINDOW 2
#endif

#define IOCTL_UKE_IR_GET_STATUS      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x820, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UKE_IR_TX_NEC          CTL_CODE(FILE_DEVICE_UNKNOWN, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UKE_BATTERY_SET_POLICY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UKE_BATTERY_GET_POLICY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UKE_KBD_CLAIM_HOTKEY   CTL_CODE(0x8011U, 0x801U, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UKE_KBD_TRIGGER_BACKLIGHT CTL_CODE(0x8011U, 0x802U, METHOD_BUFFERED, FILE_ANY_ACCESS)

static constexpr uint32_t UKE_KBD_BL_BTN_INC   = 0x01u;
static constexpr uint32_t UKE_KBD_BL_BTN_DEC   = 0x02u;

/* Backward-compatible modifier bits packed into upper 16 bits of KeyRemapRule::srcVk. */
static constexpr uint32_t RULE_VK_MASK   = 0x0000FFFFu;
static constexpr uint32_t RULE_MOD_CTRL  = 0x00010000u;
static constexpr uint32_t RULE_MOD_ALT   = 0x00020000u;
static constexpr uint32_t RULE_MOD_SHIFT = 0x00040000u;
static constexpr uint32_t RULE_MOD_WIN   = 0x00080000u;
static constexpr uint32_t RULE_MOD_MASK  = 0x000F0000u;

struct UkeBatteryPolicyReq {
    uint32_t Version;
    uint32_t ChargeSpeedMode; /* 0=cool, 1=OEM smart, 2=turbo */
    uint32_t ChargeLimitPct;  /* 0=off, 80, 90 */
    uint32_t LimitPaused;
};

struct UkeIrNecReq {
    uint8_t  Address;
    uint8_t  Command;
    uint16_t Reserved;
    uint32_t CarrierHz;
    uint32_t DutyPct;
};

// ============================================================================
// Telemetry & Persistent Config
// ============================================================================

struct Telemetry {
    int    socPct         = 0;
    int    vbatMv         = 0;
    int    ibatMa         = 0;
    int    rateMw         = 0;
    int    powerState     = 0;
    int    usbPresent     = 0;
    int    pmicGlinkOk    = 0;
    int    battTempCentiC = 0;
    int    cycles         = 0;
    int    sohPct         = 100;
    int    designMah      = 8850;
    int    fullMah        = 8850;
    int    adapterMv      = 0;
    int    adapterMa      = 0;
    int    adapterWatts   = 0;
    int    apdoMaxWatts   = 0;
    int    fastchgMode    = 0;
    int    fastchgActive  = 0;
    int    pdVerified     = 0;
    int    usbRealType    = 0;
    int    socDecimal     = 0;
    int    socDecimalRate = 0;
    int    ocvMv          = 0;
    int    chargeMah      = 0;
    int    thermalLevel   = 0;
    int    chgCtrlLimMa   = 0;
    int    adapterSvid    = 0;
    int    ccOrientation  = 0;
    int    nightCharging  = 0;
    int    chargeCtrlEn   = 1;
    int    cpValidMask    = 0;
    int    cpMode         = 0;
    int    cpMainCurrRaw  = 0;
    int    cpSlaveCurrRaw = 0;
    int    chargeSpeedMode = 1;
    int    chargeLimitPct  = 0;
    int    chargeLimitPaused = 0;

    /* Pen dock & BLE live status */
    int    penDockSoc     = -1;
    int    penDockHall3   = 1;
    int    penDockHall4   = 0;
    bool   penDocked      = false;
    bool   penBleConnected = false;
    int    penBleBattPct  = -1;
    uint32_t penCapFlags  = 0;
    uint32_t penAckMask   = 0;
    std::wstring penModel;
    std::wstring penAddress;
    std::wstring penFwVersion;
    std::wstring penLastGesture;

    int    cpuTempMilliC  = 0;
    int    gpuTempMilliC  = 0;
    int    ddrTempMilliC  = 0;
    int    tsensCount     = 0;

    int    pogoRawStatus  = 0;
    int    pogoIsrCount   = 0;
    int    pogoKbdVer     = 0;
    int    pogoTpVer      = 0;

    bool   isCharging     = false;
    bool   isFastCharging = false;
    double liveWatts      = 0.0;
    int    displayFastW   = 0;
};

enum RemapActionType : int {
    REMAP_KEY        = 0,
    REMAP_SCREENSHOT = 1,
    REMAP_TASKVIEW   = 2,
    REMAP_DESKTOP    = 3,
    REMAP_MUTE       = 4,
    REMAP_PLAYPAUSE  = 5,
    REMAP_NEXTTRACK  = 6,
    REMAP_PREVTRACK  = 7,
    REMAP_KBD_BL_UP  = 8,
    REMAP_KBD_BL_DOWN = 9,
    REMAP_ACTION_COUNT = 10,
};

struct KeyRemapRule {
    uint32_t srcVk   = 0;
    int      actType = REMAP_KEY;
    uint32_t dstVk   = 0;
    bool     enabled = true;
};

struct PenUserConfig {
    bool     mappingEnabled    = true;
    bool     squeezeEnable     = true;
    int      squeezeLevel      = 2; /* 0..4 */
    bool     doubleTapEnable   = true;
    bool     slideEnable       = true;
    int      hapticLevel       = 3; /* 0..5 */
    int      writeTexture      = 0; /* 0..4 */
    int      writeTextureLevel = 3; /* 1..5 */
    int      actProSqueeze     = 1; /* Ctrl+Z */
    int      actProDoubleTap   = 4; /* Eraser E */
    int      actProSlideUp     = 6; /* Brush ] */
    int      actProSlideDown   = 7; /* Brush [ */
    int      actM80pFocus      = 1; /* Ctrl+Z */
    int      actM80pShot       = 3; /* Screenshot */
    int      actM80pWrite      = 4; /* Eraser E */
};

struct AppConfig {
    bool remapEnabled   = true;
    bool osdEnabled     = true;
    bool eyeCareEnabled = false;
    int  eyeCareKelvin  = 4500;
    bool keepAwake      = false;
    bool autoStart      = true;
    int  powerMode      = 1;
    int  chgSpeedMode   = 1; /* 0=cool, 1=OEM smart, 2=turbo */
    int  chgLimitPct    = 0; /* 0=100%, 80, 90 */
    PenUserConfig pen;
    std::vector<KeyRemapRule> rules;
};

// ============================================================================
// Fluent 2 Color Tokens (WinUI 3 Dark / Light)
// ============================================================================

struct FluentPalette {
    bool         dark = true;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentHover;
    D2D1_COLOR_F accentText;
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textMuted;
    D2D1_COLOR_F layerBg;
    D2D1_COLOR_F cardFill;
    D2D1_COLOR_F cardSecondary;
    D2D1_COLOR_F ctrlFill;
    D2D1_COLOR_F ctrlHover;
    D2D1_COLOR_F cardBorder;
    D2D1_COLOR_F divider;
    D2D1_COLOR_F navSelected;
    D2D1_COLOR_F navHover;
    D2D1_COLOR_F trackBg;
    D2D1_COLOR_F pillBg;
    D2D1_COLOR_F pillBorder;
    D2D1_COLOR_F success;
    D2D1_COLOR_F fastAmber;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F keycapBg;
};

static bool IsSystemDarkTheme() {
    HKEY hKey = nullptr;
    DWORD val = 0, cb = sizeof(val);
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr, (LPBYTE)&val, &cb);
        RegCloseKey(hKey);
        return val == 0;
    }
    return true;
}

static D2D1_COLOR_F GetSystemAccentColor(bool dark) {
    DWORD argb = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
        float r = ((argb >> 16) & 0xFF) / 255.0f;
        float g = ((argb >> 8) & 0xFF) / 255.0f;
        float b = (argb & 0xFF) / 255.0f;
        if (dark) {
            r = std::min(1.0f, r * 0.78f + 0.28f);
            g = std::min(1.0f, g * 0.78f + 0.28f);
            b = std::min(1.0f, b * 0.78f + 0.28f);
        }
        return D2D1::ColorF(r, g, b, 1.0f);
    }
    return dark ? D2D1::ColorF(0.38f, 0.80f, 1.0f, 1.0f) : D2D1::ColorF(0.0f, 0.40f, 0.75f, 1.0f);
}

static FluentPalette BuildPalette() {
    FluentPalette p{};
    p.dark   = IsSystemDarkTheme();
    p.accent = GetSystemAccentColor(p.dark);
    p.accentHover = D2D1::ColorF(
        std::min(1.0f, p.accent.r * 1.06f),
        std::min(1.0f, p.accent.g * 1.06f),
        std::min(1.0f, p.accent.b * 1.06f),
        0.92f
    );
    if (p.dark) {
        p.accentText    = D2D1::ColorF(0.05f, 0.05f, 0.06f, 1.0f);
        p.textPrimary   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
        p.textSecondary = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.68f);
        p.textMuted     = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f);
        p.layerBg       = D2D1::ColorF(0.12f, 0.12f, 0.13f, 0.36f);
        p.cardFill      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.052f);
        p.cardSecondary = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.032f);
        p.ctrlFill      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f);
        p.ctrlHover     = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.105f);
        p.cardBorder    = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f);
        p.divider       = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f);
        p.navSelected   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.078f);
        p.navHover      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f);
        p.trackBg       = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f);
        p.pillBg        = D2D1::ColorF(0.165f, 0.165f, 0.172f, 0.94f);
        p.pillBorder    = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f);
        p.success       = D2D1::ColorF(0.42f, 0.86f, 0.48f, 1.0f);
        p.fastAmber     = D2D1::ColorF(1.0f, 0.75f, 0.25f, 1.0f);
        p.danger        = D2D1::ColorF(1.0f, 0.48f, 0.48f, 1.0f);
        p.keycapBg      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f);
    } else {
        p.accentText    = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
        p.textPrimary   = D2D1::ColorF(0.08f, 0.08f, 0.09f, 0.96f);
        p.textSecondary = D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.64f);
        p.textMuted     = D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.44f);
        p.layerBg       = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f);
        p.cardFill      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.74f);
        p.cardSecondary = D2D1::ColorF(0.98f, 0.98f, 0.99f, 0.60f);
        p.ctrlFill      = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f);
        p.ctrlHover     = D2D1::ColorF(0.96f, 0.96f, 0.98f, 0.96f);
        p.cardBorder    = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f);
        p.divider       = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f);
        p.navSelected   = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.052f);
        p.navHover      = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.032f);
        p.trackBg       = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f);
        p.pillBg        = D2D1::ColorF(0.97f, 0.97f, 0.98f, 0.95f);
        p.pillBorder    = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.09f);
        p.success       = D2D1::ColorF(0.07f, 0.54f, 0.16f, 1.0f);
        p.fastAmber     = D2D1::ColorF(0.84f, 0.48f, 0.0f, 1.0f);
        p.danger        = D2D1::ColorF(0.76f, 0.16f, 0.16f, 1.0f);
        p.keycapBg      = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.055f);
    }
    return p;
}

// ============================================================================
// Global State
// ============================================================================

static constexpr UINT WM_TRAYICON          = WM_APP + 1;
static constexpr UINT WM_REMAP_CAPTURED    = WM_APP + 2;
static constexpr UINT WM_KBD_BACKLIGHT_STEP = WM_APP + 3;
static constexpr UINT TIMER_TELEMETRY   = 1;
static constexpr UINT TIMER_OSD_ANIM    = 2;
static constexpr UINT TIMER_DEMO_MORPH  = 3;

static constexpr int  ID_TRAY_OPEN      = 1001;
static constexpr int  ID_TRAY_DEMO_OSD  = 1002;
static constexpr int  ID_TRAY_EYECARE   = 1003;
static constexpr int  ID_TRAY_AWAKE     = 1004;
static constexpr int  ID_TRAY_EXIT      = 1005;
static constexpr int  ID_TRAY_BOOT_ANDR = 1006;

struct HitRegion {
    D2D1_RECT_F rect;
    int         id;
    int         param;
};

enum HitId : int {
    HIT_NONE = 0,
    HIT_NAV_OVERVIEW = 1,
    HIT_NAV_PEN      = 2,
    HIT_NAV_REMAP    = 3,
    HIT_NAV_EXTRAS   = 4,
    HIT_DEMO_OSD     = 10,
    HIT_TOGGLE_OSD   = 11,
    HIT_RESTART_POGO = 12,
    HIT_CHG_SPEED    = 13,
    HIT_CHG_LIMIT    = 14,
    HIT_TOGGLE_REMAP = 20,
    HIT_ADD_RULE     = 21,
    HIT_RULE_TOGGLE  = 22,
    HIT_RULE_DELETE  = 23,
    HIT_CAP_SRC      = 24,
    HIT_CAP_DST      = 25,
    HIT_ACT_CYCLE    = 26,
    HIT_PRESET_CAPS  = 27,
    HIT_PRESET_SHOT  = 28,
    HIT_RULE_REBIND  = 29,
    HIT_TOGGLE_EYE   = 30,
    HIT_SLIDER_EYE   = 31,
    HIT_ROTATE       = 32,
    HIT_POWER_MODE   = 33,
    HIT_TOGGLE_AWAKE = 34,
    HIT_TOGGLE_AUTO  = 35,
    HIT_IR_TEST      = 36,
    HIT_BOOT_ANDROID = 37,
    HIT_PEN_FIND     = 40,
    HIT_PEN_SQUEEZE  = 41, /* param: 0=off, 1..5 = level 0..4 */
    HIT_PEN_HAPTIC   = 42, /* param: 0..5 */
    HIT_PEN_TEXTURE  = 43, /* param: 0..4 */
    HIT_PEN_DBLTAP   = 44,
    HIT_PEN_SLIDE    = 45,
    HIT_PEN_MAP_EN   = 46,
    HIT_PEN_ACT      = 47, /* param: 0..6 gesture slot */
};

enum OsdKind : int {
    OSD_HIDDEN   = 0,
    OSD_CHARGING = 1,
    OSD_FASTCHG  = 2,
    OSD_UNPLUG   = 3,
    OSD_ACTION   = 4,
};

struct OsdState {
    OsdKind      kind         = OSD_HIDDEN;
    std::wstring prevText;
    std::wstring curText;
    bool         useAmber     = false;
    bool         useGreen     = false;
    ULONGLONG    showStartMs  = 0;
    ULONGLONG    holdEndMs    = 0;
    ULONGLONG    morphStartMs = 0;
    bool         morphing     = false;
    bool         fadingOut    = false;
    ULONGLONG    fadeStartMs  = 0;
    float        alpha        = 0.0f;
    float        slideY       = 14.0f;
    float        morphT       = 1.0f;
    float        prevWidth    = 148.0f;
    float        targetWidth  = 148.0f;
};

static HINSTANCE              g_hInst       = nullptr;
static HWND                   g_hwndMain    = nullptr;
static HWND                   g_hwndOsd     = nullptr;
static HHOOK                  g_kbdHook     = nullptr;
static NOTIFYICONDATAW        g_nid         = {};
static ID2D1Factory          *g_d2dFactory  = nullptr;
static IDWriteFactory        *g_dwFactory   = nullptr;
static ID2D1HwndRenderTarget *g_mainRT      = nullptr;
static ID2D1DCRenderTarget   *g_osdRT       = nullptr;
static ID2D1StrokeStyle      *g_roundCap    = nullptr;

static IDWriteTextFormat     *g_fmtTitle    = nullptr;
static IDWriteTextFormat     *g_fmtSection  = nullptr;
static IDWriteTextFormat     *g_fmtBody     = nullptr;
static IDWriteTextFormat     *g_fmtBodySemi = nullptr;
static IDWriteTextFormat     *g_fmtCaption  = nullptr;
static IDWriteTextFormat     *g_fmtHeroNum  = nullptr;
static IDWriteTextFormat     *g_fmtTileVal  = nullptr;
static IDWriteTextFormat     *g_fmtIcon     = nullptr;
static IDWriteTextFormat     *g_fmtIconSm   = nullptr;
static IDWriteTextFormat     *g_fmtOsd      = nullptr;

static FluentPalette          g_pal;
static Telemetry              g_tel;
static AppConfig              g_cfg;
static OsdState               g_osd;
static int                    g_page        = 0;
static int                    g_hoverId     = HIT_NONE;
static int                    g_hoverParam  = 0;
static bool                   g_draggingEye = false;
static std::vector<HitRegion> g_hits;

static int                    g_captureMode = 0;
static int                    g_rebindRuleIdx = -1;
static uint32_t               g_editSrcVk   = VK_CAPITAL;
static int                    g_editActType = REMAP_KEY;
static uint32_t               g_editDstVk   = VK_ESCAPE;
static HANDLE                 g_kbdCtlHandle = INVALID_HANDLE_VALUE;
static std::wstring           g_statusNote;

static bool                   g_prevInit       = false;
static bool                   g_prevCharging   = false;
static bool                   g_prevFastChg    = false;
static int                    g_prevFastWatts  = 0;

// ============================================================================
// Utility Helpers
// ============================================================================

static bool ReadRegDword(HKEY root, const wchar_t *subkey, const wchar_t *name, DWORD &out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = sizeof(out);
    LSTATUS st = RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)&out, &cb);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && (type == REG_DWORD || type == REG_QWORD));
}

static bool ReadRegString(HKEY root, const wchar_t *subkey, const wchar_t *name, std::wstring &out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &cb) != ERROR_SUCCESS ||
        type != REG_SZ || cb < sizeof(wchar_t) || cb > 2048) {
        RegCloseKey(hKey);
        return false;
    }
    std::wstring buf(cb / sizeof(wchar_t), L'\0');
    LSTATUS st = RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)buf.data(), &cb);
    RegCloseKey(hKey);
    if (st != ERROR_SUCCESS) return false;
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    out = std::move(buf);
    return true;
}

static const wchar_t *PenActionName(int act) {
    switch (act) {
        case 0:  return L"无操作";
        case 1:  return L"撤销 Ctrl+Z";
        case 2:  return L"重做 Ctrl+Y";
        case 3:  return L"区域截屏";
        case 4:  return L"橡皮擦 E";
        case 5:  return L"画笔 B";
        case 6:  return L"笔刷放大 ]";
        case 7:  return L"笔刷缩小 [";
        case 8:  return L"上一页";
        case 9:  return L"下一页";
        case 10: return L"音量增大";
        case 11: return L"音量减小";
        case 12: return L"播放/暂停";
        case 13: return L"放大 Ctrl+";
        case 14: return L"缩小 Ctrl-";
        case 15: return L"右键菜单";
        case 16: return L"快速笔记";
        case 17: return L"原键值透传";
        default: return L"无操作";
    }
}

static const wchar_t *UsbRealTypeName(int realType, int pdVerified) {
    if (pdVerified != 0) return L"MI FC2.0";
    switch (realType) {
        case 1:    return L"USB SDP";
        case 2:    return L"USB DCP";
        case 3:    return L"USB CDP";
        case 5:    return L"USB-C";
        case 6:    return L"USB PD";
        case 7:    return L"USB PD DRP";
        case 8:    return L"USB PD PPS";
        case 0x80: return L"QC 2.0";
        case 0x81: return L"QC 3.0";
        case 0x82: return L"QC 3.5";
        case 0x83: return L"USB Float";
        default:   return L"标准 USB";
    }
}

static std::wstring VkToName(uint32_t vk) {
    switch (vk) {
        case VK_ESCAPE:           return L"Esc";
        case VK_CAPITAL:          return L"CapsLock";
        case VK_TAB:              return L"Tab";
        case VK_LCONTROL:         return L"LCtrl";
        case VK_RCONTROL:         return L"RCtrl";
        case VK_CONTROL:          return L"Ctrl";
        case VK_LSHIFT:           return L"LShift";
        case VK_RSHIFT:           return L"RShift";
        case VK_LMENU:            return L"LAlt";
        case VK_RMENU:            return L"RAlt";
        case VK_LWIN:             return L"LWin";
        case VK_RWIN:             return L"RWin";
        case VK_APPS:             return L"Menu";
        case VK_RETURN:           return L"Enter";
        case VK_BACK:             return L"Backspace";
        case VK_DELETE:           return L"Del";
        case VK_INSERT:           return L"Ins";
        case VK_HOME:             return L"Home";
        case VK_END:              return L"End";
        case VK_PRIOR:            return L"PgUp";
        case VK_NEXT:             return L"PgDn";
        case VK_SPACE:            return L"Space";
        case VK_UP:               return L"↑";
        case VK_DOWN:             return L"↓";
        case VK_LEFT:             return L"←";
        case VK_RIGHT:            return L"→";
        case VK_SNAPSHOT:         return L"PrtSc";
        case VK_OEM_3:            return L"` ~";
        case VK_VOLUME_MUTE:      return L"Mute";
        case VK_VOLUME_DOWN:      return L"Vol-";
        case VK_VOLUME_UP:        return L"Vol+";
        case VK_MEDIA_PLAY_PAUSE: return L"Play";
        case VK_MEDIA_NEXT_TRACK: return L"Next";
        case VK_MEDIA_PREV_TRACK: return L"Prev";
        case VK_BROWSER_SEARCH:   return L"Search";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        wchar_t buf[16];
        swprintf_s(buf, L"F%u", vk - VK_F1 + 1);
        return buf;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        wchar_t buf[4] = { (wchar_t)vk, 0 };
        return buf;
    }
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t name[64] = {};
    if (scan && GetKeyNameTextW((LONG)(scan << 16), name, 64) > 0) return name;
    wchar_t hex[16];
    swprintf_s(hex, L"0x%02X", vk);
    return hex;
}

static inline uint32_t RuleVk(uint32_t code) { return code & RULE_VK_MASK; }
static inline uint32_t RuleMods(uint32_t code) { return code & RULE_MOD_MASK; }

static bool IsModifierVk(uint32_t vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU    ||
           vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT   ||
           vk == VK_LWIN    || vk == VK_RWIN;
}

static uint32_t QueryCurrentMods() {
    uint32_t mods = 0;
    if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) mods |= RULE_MOD_CTRL;
    if ((GetAsyncKeyState(VK_MENU)    & 0x8000) != 0) mods |= RULE_MOD_ALT;
    if ((GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0) mods |= RULE_MOD_SHIFT;
    if (((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0) mods |= RULE_MOD_WIN;
    return mods;
}

static std::wstring KeyComboToName(uint32_t code) {
    uint32_t mods = RuleMods(code);
    uint32_t vk   = RuleVk(code);
    std::wstring s;
    if (mods & RULE_MOD_WIN)   s += L"Win + ";
    if (mods & RULE_MOD_CTRL)  s += L"Ctrl + ";
    if (mods & RULE_MOD_ALT)   s += L"Alt + ";
    if (mods & RULE_MOD_SHIFT) s += L"Shift + ";
    s += VkToName(vk);
    return s;
}

static std::wstring ActionToName(int actType, uint32_t dstVk) {
    switch (actType) {
        case REMAP_KEY:         return VkToName(dstVk);
        case REMAP_SCREENSHOT:  return L"区域截屏";
        case REMAP_TASKVIEW:    return L"任务视图";
        case REMAP_DESKTOP:     return L"显示桌面";
        case REMAP_MUTE:        return L"系统静音";
        case REMAP_PLAYPAUSE:   return L"播放/暂停";
        case REMAP_NEXTTRACK:   return L"下一曲";
        case REMAP_PREVTRACK:   return L"上一曲";
        case REMAP_KBD_BL_UP:   return L"键盘背光调亮";
        case REMAP_KBD_BL_DOWN: return L"键盘背光调暗";
        default:                return VkToName(dstVk);
    }
}

static void SyncKbdHotkeyOwnership(bool wantClaim) {
    if (wantClaim) {
        if (g_kbdCtlHandle == INVALID_HANDLE_VALUE) {
            HANDLE h = CreateFileW(L"\\\\.\\UkeKbd", GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD claim = 1, br = 0;
                if (DeviceIoControl(h, IOCTL_UKE_KBD_CLAIM_HOTKEY, &claim, sizeof(claim),
                                    nullptr, 0, &br, nullptr)) {
                    g_kbdCtlHandle = h;
                } else {
                    CloseHandle(h);
                }
            }
        }
    } else if (g_kbdCtlHandle != INVALID_HANDLE_VALUE) {
        DWORD claim = 0, br = 0;
        DeviceIoControl(g_kbdCtlHandle, IOCTL_UKE_KBD_CLAIM_HOTKEY, &claim, sizeof(claim),
                        nullptr, 0, &br, nullptr);
        CloseHandle(g_kbdCtlHandle);
        g_kbdCtlHandle = INVALID_HANDLE_VALUE;
    }
}

static bool TriggerKbdBacklight(uint32_t btnMask) {
    if (g_kbdCtlHandle == INVALID_HANDLE_VALUE && g_cfg.remapEnabled) {
        SyncKbdHotkeyOwnership(true);
    }
    HANDLE h = g_kbdCtlHandle;
    bool tempHandle = false;
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileW(L"\\\\.\\UkeKbd", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        tempHandle = true;
    }
    DWORD mask = btnMask, br = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_UKE_KBD_TRIGGER_BACKLIGHT, &mask, sizeof(mask),
                              nullptr, 0, &br, nullptr);
    if (!ok && !tempHandle) {
        CloseHandle(g_kbdCtlHandle);
        g_kbdCtlHandle = INVALID_HANDLE_VALUE;
    }
    if (tempHandle) CloseHandle(h);
    return ok != FALSE;
}

static float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

static float GetDpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return dpi > 0 ? (float)dpi / 96.0f : 1.0f;
}

// ============================================================================
// Persistence
// ============================================================================

static void ApplyAutoStart(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        if (enable) {
            wchar_t path[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, path, MAX_PATH);
            std::wstring cmd = L"\"";
            cmd += path;
            cmd += L"\" --minimized";
            RegSetValueExW(hKey, L"UkePadHub", 0, REG_SZ,
                           (const BYTE *)cmd.c_str(),
                           (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
        } else {
            RegDeleteValueW(hKey, L"UkePadHub");
        }
        RegCloseKey(hKey);
    }
}

static void SaveConfig() {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\UkePadHub",
                        0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
    DWORD d;
    d = g_cfg.remapEnabled ? 1 : 0;   RegSetValueExW(hKey, L"RemapEnabled", 0, REG_DWORD, (BYTE *)&d, 4);
    d = g_cfg.osdEnabled ? 1 : 0;     RegSetValueExW(hKey, L"OsdEnabled", 0, REG_DWORD, (BYTE *)&d, 4);
    d = g_cfg.eyeCareEnabled ? 1 : 0; RegSetValueExW(hKey, L"EyeCareEnabled", 0, REG_DWORD, (BYTE *)&d, 4);
    d = (DWORD)g_cfg.eyeCareKelvin;   RegSetValueExW(hKey, L"EyeCareKelvin", 0, REG_DWORD, (BYTE *)&d, 4);
    d = g_cfg.keepAwake ? 1 : 0;      RegSetValueExW(hKey, L"KeepAwake", 0, REG_DWORD, (BYTE *)&d, 4);
    d = g_cfg.autoStart ? 1 : 0;      RegSetValueExW(hKey, L"AutoStart", 0, REG_DWORD, (BYTE *)&d, 4);
    d = (DWORD)g_cfg.powerMode;       RegSetValueExW(hKey, L"PowerMode", 0, REG_DWORD, (BYTE *)&d, 4);
    d = (DWORD)g_cfg.rules.size();    RegSetValueExW(hKey, L"RuleCount", 0, REG_DWORD, (BYTE *)&d, 4);
    d = 1;                            RegSetValueExW(hKey, L"KbdBlDefaultsSeeded", 0, REG_DWORD, (BYTE *)&d, 4);
    for (size_t i = 0; i < g_cfg.rules.size(); ++i) {
        wchar_t name[32];
        swprintf_s(name, L"Rule%zu", i);
        uint32_t packed[4] = {
            g_cfg.rules[i].srcVk,
            (uint32_t)g_cfg.rules[i].actType,
            g_cfg.rules[i].dstVk,
            g_cfg.rules[i].enabled ? 1u : 0u
        };
        RegSetValueExW(hKey, name, 0, REG_BINARY, (const BYTE *)packed, sizeof(packed));
    }
    RegCloseKey(hKey);
    ApplyAutoStart(g_cfg.autoStart);
}

static void SignalNamedEvent(const wchar_t *name) {
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    if (h) {
        SetEvent(h);
        CloseHandle(h);
    }
}

static void SavePenConfig(bool triggerPreview = false) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\XiaomiPad7WoA\\PenSettings",
                        0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto wr = [&](const wchar_t *n, DWORD v) {
            RegSetValueExW(hKey, n, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
        };
        wr(L"MappingEnabled",    g_cfg.pen.mappingEnabled ? 1 : 0);
        wr(L"SqueezeEnable",     g_cfg.pen.squeezeEnable ? 1 : 0);
        wr(L"SqueezeLevel",      (DWORD)g_cfg.pen.squeezeLevel);
        wr(L"DoubleTapEnable",   g_cfg.pen.doubleTapEnable ? 1 : 0);
        wr(L"SlideEnable",       g_cfg.pen.slideEnable ? 1 : 0);
        wr(L"HapticLevel",       (DWORD)g_cfg.pen.hapticLevel);
        wr(L"WriteTexture",      (DWORD)g_cfg.pen.writeTexture);
        wr(L"WriteTextureLevel", (DWORD)g_cfg.pen.writeTextureLevel);
        wr(L"ActProSqueeze",     (DWORD)g_cfg.pen.actProSqueeze);
        wr(L"ActProDoubleTap",   (DWORD)g_cfg.pen.actProDoubleTap);
        wr(L"ActProSlideUp",     (DWORD)g_cfg.pen.actProSlideUp);
        wr(L"ActProSlideDown",   (DWORD)g_cfg.pen.actProSlideDown);
        wr(L"ActM80pFocus",      (DWORD)g_cfg.pen.actM80pFocus);
        wr(L"ActM80pShot",       (DWORD)g_cfg.pen.actM80pShot);
        wr(L"ActM80pWrite",      (DWORD)g_cfg.pen.actM80pWrite);
        RegCloseKey(hKey);
    }
    SignalNamedEvent(L"Local\\UkePenSettingsChanged");
    if (triggerPreview) {
        SignalNamedEvent(L"Local\\UkePenHapticPreview");
    }
}

static void LoadPenConfig() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\XiaomiPad7WoA\\PenSettings",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return;
    }
    auto rd = [&](const wchar_t *n, DWORD def) -> DWORD {
        DWORD v = def, cb = 4;
        RegQueryValueExW(hKey, n, nullptr, nullptr, (BYTE *)&v, &cb);
        return v;
    };
    g_cfg.pen.mappingEnabled    = rd(L"MappingEnabled", 1) != 0;
    g_cfg.pen.squeezeEnable     = rd(L"SqueezeEnable", 1) != 0;
    g_cfg.pen.squeezeLevel      = std::clamp((int)rd(L"SqueezeLevel", 2), 0, 4);
    g_cfg.pen.doubleTapEnable   = rd(L"DoubleTapEnable", 1) != 0;
    g_cfg.pen.slideEnable       = rd(L"SlideEnable", 1) != 0;
    g_cfg.pen.hapticLevel       = std::clamp((int)rd(L"HapticLevel", 3), 0, 5);
    g_cfg.pen.writeTexture      = std::clamp((int)rd(L"WriteTexture", 0), 0, 4);
    g_cfg.pen.writeTextureLevel = std::clamp((int)rd(L"WriteTextureLevel", 3), 1, 5);
    g_cfg.pen.actProSqueeze     = std::clamp((int)rd(L"ActProSqueeze", 1), 0, 17);
    g_cfg.pen.actProDoubleTap   = std::clamp((int)rd(L"ActProDoubleTap", 4), 0, 17);
    g_cfg.pen.actProSlideUp     = std::clamp((int)rd(L"ActProSlideUp", 6), 0, 17);
    g_cfg.pen.actProSlideDown   = std::clamp((int)rd(L"ActProSlideDown", 7), 0, 17);
    g_cfg.pen.actM80pFocus      = std::clamp((int)rd(L"ActM80pFocus", 1), 0, 17);
    g_cfg.pen.actM80pShot       = std::clamp((int)rd(L"ActM80pShot", 3), 0, 17);
    g_cfg.pen.actM80pWrite      = std::clamp((int)rd(L"ActM80pWrite", 4), 0, 17);
    RegCloseKey(hKey);
}

static bool ApplyBatteryPolicyToDriver(int speedMode, int limitPct) {
    HANDLE h = CreateFileW(L"\\\\.\\UkeBattery", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    UkeBatteryPolicyReq req{ 1u, (uint32_t)speedMode, (uint32_t)limitPct, 0u };
    DWORD br = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_UKE_BATTERY_SET_POLICY, &req, sizeof(req), nullptr, 0, &br, nullptr);
    CloseHandle(h);
    return ok != FALSE;
}

static void SyncBatteryPolicyFromDriver() {
    HANDLE h = CreateFileW(L"\\\\.\\UkeBattery", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    UkeBatteryPolicyReq pol{};
    DWORD br = 0;
    if (DeviceIoControl(h, IOCTL_UKE_BATTERY_GET_POLICY, nullptr, 0, &pol, sizeof(pol), &br, nullptr) &&
        br == sizeof(pol)) {
        g_cfg.chgSpeedMode = std::clamp((int)pol.ChargeSpeedMode, 0, 2);
        g_cfg.chgLimitPct  = (int)pol.ChargeLimitPct;
    }
    CloseHandle(h);
}

static void LoadConfig() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\UkePadHub", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        g_cfg.rules.push_back({ RULE_MOD_WIN | RULE_MOD_CTRL | VK_UP,   REMAP_KBD_BL_UP,   0, true });
        g_cfg.rules.push_back({ RULE_MOD_WIN | RULE_MOD_CTRL | VK_DOWN, REMAP_KBD_BL_DOWN, 0, true });
        g_cfg.rules.push_back({ VK_CAPITAL, REMAP_KEY, VK_ESCAPE, false });
        g_cfg.rules.push_back({ VK_APPS, REMAP_SCREENSHOT, 0, true });
        return;
    }
    auto rd = [&](const wchar_t *name, DWORD def) -> DWORD {
        DWORD v = def, cb = 4;
        RegQueryValueExW(hKey, name, nullptr, nullptr, (BYTE *)&v, &cb);
        return v;
    };
    g_cfg.remapEnabled   = rd(L"RemapEnabled", 1) != 0;
    g_cfg.osdEnabled     = rd(L"OsdEnabled", 1) != 0;
    g_cfg.eyeCareEnabled = rd(L"EyeCareEnabled", 0) != 0;
    g_cfg.eyeCareKelvin  = std::clamp((int)rd(L"EyeCareKelvin", 4500), 3500, 6500);
    g_cfg.keepAwake      = rd(L"KeepAwake", 0) != 0;
    g_cfg.autoStart      = rd(L"AutoStart", 1) != 0;
    g_cfg.powerMode      = std::clamp((int)rd(L"PowerMode", 1), 0, 2);
    DWORD blSeeded       = rd(L"KbdBlDefaultsSeeded", 0);
    DWORD cnt = std::min<DWORD>(rd(L"RuleCount", 0), 32);
    g_cfg.rules.clear();
    for (DWORD i = 0; i < cnt; ++i) {
        wchar_t name[32];
        swprintf_s(name, L"Rule%u", i);
        uint32_t packed[4] = {};
        DWORD cb = sizeof(packed);
        if (RegQueryValueExW(hKey, name, nullptr, nullptr, (BYTE *)packed, &cb) == ERROR_SUCCESS && cb == sizeof(packed)) {
            g_cfg.rules.push_back({ packed[0], (int)packed[1], packed[2], packed[3] != 0 });
        }
    }
    RegCloseKey(hKey);
    if (blSeeded == 0) {
        bool hasUp = false, hasDn = false;
        for (const auto &r : g_cfg.rules) {
            if (r.actType == REMAP_KBD_BL_UP)   hasUp = true;
            if (r.actType == REMAP_KBD_BL_DOWN) hasDn = true;
        }
        if (!hasDn) {
            g_cfg.rules.insert(g_cfg.rules.begin(),
                               { RULE_MOD_WIN | RULE_MOD_CTRL | VK_DOWN, REMAP_KBD_BL_DOWN, 0, true });
        }
        if (!hasUp) {
            g_cfg.rules.insert(g_cfg.rules.begin(),
                               { RULE_MOD_WIN | RULE_MOD_CTRL | VK_UP, REMAP_KBD_BL_UP, 0, true });
        }
        SaveConfig();
    }
}

// ============================================================================
// System Actions
// ============================================================================

static void ApplyEyeCare(bool enabled, int kelvin) {
    HDC hdc = GetDC(nullptr);
    if (!hdc) return;
    WORD ramp[3][256];
    double rMul = 1.0, gMul = 1.0, bMul = 1.0;
    if (enabled) {
        double t = std::clamp((6500.0 - (double)kelvin) / 3000.0, 0.0, 1.0);
        gMul = 1.0 - 0.18 * t;
        bMul = 1.0 - 0.50 * t;
    }
    for (int i = 0; i < 256; ++i) {
        double base = (double)i * 256.0;
        ramp[0][i] = (WORD)std::clamp((int)(base * rMul), 0, 65535);
        ramp[1][i] = (WORD)std::clamp((int)(base * gMul), 0, 65535);
        ramp[2][i] = (WORD)std::clamp((int)(base * bMul), 0, 65535);
    }
    SetDeviceGammaRamp(hdc, ramp);
    ReleaseDC(nullptr, hdc);
}

static void ApplyKeepAwake(bool enabled) {
    SetThreadExecutionState(enabled
        ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)
        : ES_CONTINUOUS);
}

static void ApplyPowerMode(int mode) {
    static const GUID kSaver = { 0xa1841308, 0x3541, 0x4fab, { 0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a } };
    static const GUID kBal   = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };
    static const GUID kPerf  = { 0x8c5e7fda, 0xe8bf, 0x4a96, { 0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c } };
    PowerSetActiveScheme(nullptr, (mode == 0) ? &kSaver : (mode == 2 ? &kPerf : &kBal));
}

static bool ApplyScreenOrientation(DWORD orientation) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) return false;
    bool curP = (dm.dmDisplayOrientation == DMDO_90 || dm.dmDisplayOrientation == DMDO_270);
    bool newP = (orientation == DMDO_90 || orientation == DMDO_270);
    if (curP != newP) std::swap(dm.dmPelsWidth, dm.dmPelsHeight);
    dm.dmDisplayOrientation = orientation;
    dm.dmFields = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT;
    return ChangeDisplaySettingsExW(nullptr, &dm, nullptr, CDS_UPDATEREGISTRY, nullptr) == DISP_CHANGE_SUCCESSFUL;
}

static bool LaunchRebootToAndroid(HWND owner) {
    int ans = MessageBoxW(
        owner,
        L"确认将 UFS 活动槽位切换为 A（Android）并立即重启？\n\n切换后重启将直接进入 Android，可在 Android 中一键切回 Windows（槽位 B）。",
        L"双系统切换 · 重启到 Android",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2
    );
    if (ans != IDYES) {
        return false;
    }

    wchar_t selfPath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    std::wstring toolPath = L"C:\\Program Files\\UkeWoA\\UkeBootSwitch.exe";
    if (len > 0 && len < MAX_PATH) {
        std::wstring dir(selfPath, len);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            std::wstring sibling = dir.substr(0, slash + 1) + L"UkeBootSwitch.exe";
            if (GetFileAttributesW(sibling.c_str()) != INVALID_FILE_ATTRIBUTES) {
                toolPath = sibling;
            }
        }
    }

    if (GetFileAttributesW(toolPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_statusNote = L"未找到 UkeBootSwitch.exe（请先运行 Install-UkeDualBoot.ps1）";
        return false;
    }

    HINSTANCE res = ShellExecuteW(owner, L"runas", toolPath.c_str(), L"switch-a --reboot", nullptr, SW_HIDE);
    if (reinterpret_cast<INT_PTR>(res) <= 32) {
        g_statusNote = L"切槽被取消或管理员授权失败";
        return false;
    }
    g_statusNote = L"正在切换至槽位 A（Android）并重启...";
    return true;
}

static bool SendIrNecTest(uint8_t addr, uint8_t cmd) {
    HANDLE h = CreateFileW(L"\\\\.\\UkeIr", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    UkeIrNecReq req{ addr, cmd, 0, 38000, 33 };
    DWORD br = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_UKE_IR_TX_NEC, &req, sizeof(req), nullptr, 0, &br, nullptr);
    CloseHandle(h);
    return ok != FALSE;
}

static void RestartPogoKeyboard() {
    ShellExecuteW(nullptr, L"runas", L"pnputil.exe",
                  L"/restart-device \"ACPI\\UKEK0001\\0\"", nullptr, SW_HIDE);
}

// ============================================================================
// Telemetry Polling
// ============================================================================

static void PollTelemetry() {
    const wchar_t *kBat = L"SYSTEM\\CurrentControlSet\\Services\\uke_battery\\Parameters";
    const wchar_t *kTmp = L"SYSTEM\\CurrentControlSet\\Services\\uke_tsens\\Parameters";
    const wchar_t *kKbd = L"SYSTEM\\CurrentControlSet\\Services\\uke_kbd\\Parameters";

    DWORD v = 0;
    auto rb = [&](const wchar_t *k, const wchar_t *n, int &dst) {
        if (ReadRegDword(HKEY_LOCAL_MACHINE, k, n, v)) dst = (int)v;
    };

    rb(kBat, L"SocPercent",       g_tel.socPct);
    rb(kBat, L"VbatMv",           g_tel.vbatMv);
    rb(kBat, L"IbatMa",           g_tel.ibatMa);
    rb(kBat, L"RateMw",           g_tel.rateMw);
    rb(kBat, L"PowerState",       g_tel.powerState);
    rb(kBat, L"UsbPresent",       g_tel.usbPresent);
    rb(kBat, L"PmicGlinkOk",      g_tel.pmicGlinkOk);
    rb(kBat, L"PmicTempCentiC",   g_tel.battTempCentiC);
    rb(kBat, L"PmicCycles",       g_tel.cycles);
    rb(kBat, L"PmicSohPct",       g_tel.sohPct);
    rb(kBat, L"PmicDesignMah",    g_tel.designMah);
    rb(kBat, L"PmicFullMah",      g_tel.fullMah);
    rb(kBat, L"PmicAdapterMv",    g_tel.adapterMv);
    rb(kBat, L"PmicAdapterMa",    g_tel.adapterMa);
    rb(kBat, L"PmicAdapterWatts", g_tel.adapterWatts);
    rb(kBat, L"PmicApdoMaxWatts", g_tel.apdoMaxWatts);
    rb(kBat, L"PmicFastchgMode",  g_tel.fastchgMode);
    rb(kBat, L"PmicFastchgActive",g_tel.fastchgActive);
    rb(kBat, L"PmicPdVerified",   g_tel.pdVerified);
    rb(kBat, L"PmicUsbRealType",  g_tel.usbRealType);
    rb(kBat, L"PmicSocDecimal",   g_tel.socDecimal);
    rb(kBat, L"PmicSocDecimalRate", g_tel.socDecimalRate);
    rb(kBat, L"PmicOcvMv",        g_tel.ocvMv);
    rb(kBat, L"PmicChargeMah",    g_tel.chargeMah);
    rb(kBat, L"PmicThermalLevel", g_tel.thermalLevel);
    rb(kBat, L"PmicChgCtrlLimMa", g_tel.chgCtrlLimMa);
    rb(kBat, L"PmicAdapterSvid",  g_tel.adapterSvid);
    rb(kBat, L"PmicCcOrientation",g_tel.ccOrientation);
    rb(kBat, L"PmicNightCharging",g_tel.nightCharging);
    rb(kBat, L"PmicChargeControlEn", g_tel.chargeCtrlEn);
    rb(kBat, L"PmicChargePumpValidMask", g_tel.cpValidMask);
    rb(kBat, L"PmicChargePumpMode", g_tel.cpMode);
    rb(kBat, L"PmicChargePumpMainCurrentRaw", g_tel.cpMainCurrRaw);
    rb(kBat, L"PmicChargePumpSlaveCurrentRaw", g_tel.cpSlaveCurrRaw);
    rb(kBat, L"ChargeSpeedMode",  g_tel.chargeSpeedMode);
    rb(kBat, L"ChargeLimitPct",   g_tel.chargeLimitPct);
    rb(kBat, L"ChargeLimitPaused",g_tel.chargeLimitPaused);
    g_cfg.chgSpeedMode = std::clamp(g_tel.chargeSpeedMode, 0, 2);
    g_cfg.chgLimitPct  = g_tel.chargeLimitPct;

    /* Magnetic pen dock telemetry from uke_battery */
    {
        DWORD dockVal = 0;
        if (ReadRegDword(HKEY_LOCAL_MACHINE, kBat, L"PenSoc", dockVal) && dockVal <= 100) {
            g_tel.penDockSoc = (int)dockVal;
        }
        if (ReadRegDword(HKEY_LOCAL_MACHINE, kBat, L"PenHall3", dockVal)) g_tel.penDockHall3 = (int)dockVal;
        if (ReadRegDword(HKEY_LOCAL_MACHINE, kBat, L"PenHall4", dockVal)) g_tel.penDockHall4 = (int)dockVal;
        g_tel.penDocked = (g_tel.penDockHall3 == 0 && g_tel.penDockHall4 == 1);
    }

    /* Live Focus Pen Pro BLE/FE11 status from UkePenProRadio */
    {
        const wchar_t *kPen = L"Software\\XiaomiPad7WoA\\PenStatus";
        DWORD dv = 0;
        g_tel.penBleConnected = ReadRegDword(HKEY_CURRENT_USER, kPen, L"Connected", dv) && dv != 0;
        if (ReadRegDword(HKEY_CURRENT_USER, kPen, L"BleBatteryPct", dv) && dv <= 100) {
            g_tel.penBleBattPct = (int)dv;
        } else {
            g_tel.penBleBattPct = -1;
        }
        if (ReadRegDword(HKEY_CURRENT_USER, kPen, L"CapFlags", dv)) g_tel.penCapFlags = dv;
        if (ReadRegDword(HKEY_CURRENT_USER, kPen, L"ConfigAckMask", dv)) g_tel.penAckMask = dv;
        ReadRegString(HKEY_CURRENT_USER, kPen, L"Model", g_tel.penModel);
        ReadRegString(HKEY_CURRENT_USER, kPen, L"Address", g_tel.penAddress);
        ReadRegString(HKEY_CURRENT_USER, kPen, L"FwVersion", g_tel.penFwVersion);
        ReadRegString(HKEY_CURRENT_USER, kPen, L"LastGesture", g_tel.penLastGesture);
    }

    rb(kTmp, L"CpuMaxMilliC",     g_tel.cpuTempMilliC);
    rb(kTmp, L"GpuMaxMilliC",     g_tel.gpuTempMilliC);
    rb(kTmp, L"DdrTempMilliC",    g_tel.ddrTempMilliC);
    rb(kTmp, L"ValidSensorCount", g_tel.tsensCount);

    rb(kKbd, L"PogoRawStatus",    g_tel.pogoRawStatus);
    rb(kKbd, L"IsrCount",         g_tel.pogoIsrCount);
    rb(kKbd, L"KbdVersion",       g_tel.pogoKbdVer);
    rb(kKbd, L"TpVersion",        g_tel.pogoTpVer);

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        if (g_tel.socPct == 0 && sps.BatteryLifePercent <= 100) g_tel.socPct = sps.BatteryLifePercent;
    }

    g_tel.isCharging = (g_tel.usbPresent != 0) || ((g_tel.powerState & 0x05) != 0) || (sps.ACLineStatus == 1);
    double battW = std::abs((double)g_tel.rateMw) / 1000.0;
    double adpW  = (g_tel.adapterMv > 0 && g_tel.adapterMa > 0)
                   ? ((double)g_tel.adapterMv * (double)g_tel.adapterMa / 1000000.0)
                   : (double)g_tel.adapterWatts;
    g_tel.liveWatts = g_tel.isCharging ? std::max(adpW, (g_tel.rateMw > 0) ? battW : 0.0) : battW;

    int negW = std::max({ g_tel.apdoMaxWatts, g_tel.adapterWatts, (int)std::round(g_tel.liveWatts) });
    g_tel.isFastCharging = g_tel.isCharging &&
                           (g_tel.fastchgActive != 0 || g_tel.fastchgMode != 0 ||
                            g_tel.pdVerified != 0 || negW >= 15 || g_tel.adapterMv >= 8000);
    g_tel.displayFastW = negW;
}

// ============================================================================
// Ultra-Clean Bottom-Center Native Pill OSD (NO Progress Bar!)
// ============================================================================

static float MeasureTextWidth(const std::wstring &s, IDWriteTextFormat *fmt) {
    if (!g_dwFactory || !fmt || s.empty()) return 40.0f;
    IDWriteTextLayout *layout = nullptr;
    if (FAILED(g_dwFactory->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, 400.0f, 44.0f, &layout))) {
        return 72.0f;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    layout->Release();
    return m.widthIncludingTrailingWhitespace;
}

static void RenderOsdPill();

static void ShowOsd(OsdKind kind, const std::wstring &text, bool useGreen, bool useAmber,
                    DWORD holdMs, bool isMorph = false) {
    ULONGLONG now = GetTickCount64();
    bool wasVisible = (g_osd.kind != OSD_HIDDEN && !g_osd.fadingOut);
    float textW = MeasureTextWidth(text, g_fmtOsd);
    float desiredW = std::clamp(textW + 64.0f, 128.0f, 260.0f);

    if (isMorph && wasVisible) {
        g_osd.prevText     = g_osd.curText;
        g_osd.prevWidth    = g_osd.targetWidth;
        g_osd.morphing     = true;
        g_osd.morphStartMs = now;
        g_osd.morphT       = 0.0f;
    } else {
        g_osd.prevText     = text;
        g_osd.prevWidth    = desiredW;
        g_osd.morphing     = false;
        g_osd.morphT       = 1.0f;
        if (!wasVisible) {
            g_osd.showStartMs = now;
            g_osd.alpha       = 0.0f;
            g_osd.slideY      = 14.0f;
        }
    }

    g_osd.kind        = kind;
    g_osd.curText     = text;
    g_osd.targetWidth = desiredW;
    g_osd.useGreen    = useGreen;
    g_osd.useAmber    = useAmber;
    g_osd.fadingOut   = false;
    g_osd.holdEndMs   = now + holdMs;

    if (g_hwndOsd) {
        ShowWindow(g_hwndOsd, SW_SHOWNOACTIVATE);
        SetTimer(g_hwndMain, TIMER_OSD_ANIM, 16, nullptr);
        RenderOsdPill();
    }
}

static void TriggerDemoFastChargeOsd() {
    ShowOsd(OSD_CHARGING, L"充电中", true, false, 3200, false);
    SetTimer(g_hwndMain, TIMER_DEMO_MORPH, 1150, nullptr);
}

static void CheckChargingOsdTransitions() {
    if (!g_cfg.osdEnabled) {
        g_prevInit = true;
        g_prevCharging = g_tel.isCharging;
        g_prevFastChg = g_tel.isFastCharging;
        g_prevFastWatts = g_tel.displayFastW;
        return;
    }
    if (!g_prevInit) {
        g_prevInit = true;
        g_prevCharging = g_tel.isCharging;
        g_prevFastChg = g_tel.isFastCharging;
        g_prevFastWatts = g_tel.displayFastW;
        return;
    }

    // Plugged in -> clean "充电中"
    if (!g_prevCharging && g_tel.isCharging) {
        ShowOsd(OSD_CHARGING, L"充电中", true, false, 3200, false);
    }

    // Fast-charge handshake -> smooth morph to "XXW 快充"
    if (g_tel.isCharging &&
        ((!g_prevFastChg && g_tel.isFastCharging) ||
         (g_tel.isFastCharging && g_tel.displayFastW >= g_prevFastWatts + 10))) {
        int w = std::max(g_tel.displayFastW, 18);
        wchar_t label[32];
        swprintf_s(label, L"%dW 快充", w);
        ShowOsd(OSD_FASTCHG, label, false, true, 2800, true);
    }

    // Unplugged
    if (g_prevCharging && !g_tel.isCharging) {
        ShowOsd(OSD_UNPLUG, L"已断开电源", false, false, 1800, false);
    }

    g_prevCharging  = g_tel.isCharging;
    g_prevFastChg   = g_tel.isFastCharging;
    g_prevFastWatts = g_tel.displayFastW;
}

static void StepOsdAnimation() {
    if (g_osd.kind == OSD_HIDDEN) {
        KillTimer(g_hwndMain, TIMER_OSD_ANIM);
        return;
    }
    ULONGLONG now = GetTickCount64();

    if (!g_osd.fadingOut) {
        float inT = EaseOutCubic((float)(now - g_osd.showStartMs) / 200.0f);
        g_osd.alpha  = inT;
        g_osd.slideY = (1.0f - inT) * 14.0f;
        if (g_osd.morphing) {
            g_osd.morphT = EaseOutCubic((float)(now - g_osd.morphStartMs) / 340.0f);
            if (g_osd.morphT >= 1.0f) g_osd.morphing = false;
        }
        if (now >= g_osd.holdEndMs) {
            g_osd.fadingOut   = true;
            g_osd.fadeStartMs = now;
        }
    } else {
        float outT = EaseOutCubic((float)(now - g_osd.fadeStartMs) / 240.0f);
        g_osd.alpha  = 1.0f - outT;
        g_osd.slideY = outT * 10.0f;
        if (outT >= 1.0f) {
            g_osd.kind = OSD_HIDDEN;
            ShowWindow(g_hwndOsd, SW_HIDE);
            KillTimer(g_hwndMain, TIMER_OSD_ANIM);
            return;
        }
    }
    RenderOsdPill();
}

static void DrawLightningIcon(ID2D1RenderTarget *rt, float cx, float cy, float r, ID2D1Brush *brush) {
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(g_d2dFactory->CreatePathGeometry(&geo))) return;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(cx + r * 0.14f, cy - r * 0.94f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(cx - r * 0.56f, cy + r * 0.08f));
        sink->AddLine(D2D1::Point2F(cx - r * 0.02f, cy + r * 0.08f));
        sink->AddLine(D2D1::Point2F(cx - r * 0.18f, cy + r * 0.94f));
        sink->AddLine(D2D1::Point2F(cx + r * 0.58f, cy - r * 0.10f));
        sink->AddLine(D2D1::Point2F(cx + r * 0.04f, cy - r * 0.10f));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
        rt->FillGeometry(geo, brush);
    }
    geo->Release();
}

static void RenderOsdPill() {
    if (!g_hwndOsd || !g_d2dFactory || !g_osdRT) return;

    HMONITOR mon = MonitorFromWindow(g_hwndMain ? g_hwndMain : g_hwndOsd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    float scale = GetDpiScale(g_hwndOsd);
    float curW = g_osd.morphing
                 ? (g_osd.prevWidth + (g_osd.targetWidth - g_osd.prevWidth) * g_osd.morphT)
                 : g_osd.targetWidth;
    const float logicalH = 44.0f;
    const float pad      = 12.0f;
    int pxW = (int)std::ceil((curW + pad * 2.0f) * scale);
    int pxH = (int)std::ceil((logicalH + pad * 2.0f) * scale);

    int posX = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - pxW) / 2;
    int posY = mi.rcWork.bottom - pxH - (int)(8.0f * scale) + (int)(g_osd.slideY * scale);

    HDC scrDC = GetDC(nullptr);
    HDC memDC = CreateCompatibleDC(scrDC);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = pxW;
    bmi.bmiHeader.biHeight      = -pxH;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(memDC, hBmp);

    RECT rcBind = { 0, 0, pxW, pxH };
    if (SUCCEEDED(g_osdRT->BindDC(memDC, &rcBind))) {
        g_osdRT->SetDpi(96.0f * scale, 96.0f * scale);
        g_osdRT->BeginDraw();
        g_osdRT->Clear(D2D1::ColorF(0, 0, 0, 0));

        D2D1_COLOR_F accentCol = g_osd.useAmber ? g_pal.fastAmber
                               : (g_osd.useGreen ? g_pal.success : g_pal.accent);

        ID2D1SolidColorBrush *brShadow = nullptr, *brBg = nullptr, *brBorder = nullptr;
        ID2D1SolidColorBrush *brAccent = nullptr;
        g_osdRT->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, g_pal.dark ? 0.32f : 0.14f), &brShadow);
        g_osdRT->CreateSolidColorBrush(g_pal.pillBg, &brBg);
        g_osdRT->CreateSolidColorBrush(g_pal.pillBorder, &brBorder);
        g_osdRT->CreateSolidColorBrush(accentCol, &brAccent);

        // Soft shadow + exact Windows 11 bottom pill shape (no progress bar!)
        D2D1_ROUNDED_RECT sh = D2D1::RoundedRect(D2D1::RectF(pad, pad + 3.0f, pad + curW, pad + logicalH + 3.0f), 10.0f, 10.0f);
        g_osdRT->FillRoundedRectangle(sh, brShadow);

        D2D1_RECT_F card = D2D1::RectF(pad, pad, pad + curW, pad + logicalH);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(card, 9.0f, 9.0f);
        g_osdRT->FillRoundedRectangle(rr, brBg);

        if (g_osd.useAmber) {
            ID2D1SolidColorBrush *brGlow = nullptr;
            float ga = 0.20f + 0.25f * (1.0f - g_osd.morphT);
            g_osdRT->CreateSolidColorBrush(D2D1::ColorF(g_pal.fastAmber.r, g_pal.fastAmber.g, g_pal.fastAmber.b, ga), &brGlow);
            g_osdRT->DrawRoundedRectangle(rr, brGlow, 1.25f);
            brGlow->Release();
        } else {
            g_osdRT->DrawRoundedRectangle(rr, brBorder, 1.0f);
        }

        // Left crisp glyph
        float iconCx = pad + 24.0f;
        float iconCy = pad + logicalH * 0.5f;
        if (g_osd.kind == OSD_CHARGING || g_osd.kind == OSD_FASTCHG || g_osd.kind == OSD_UNPLUG) {
            float pulse = g_osd.morphing ? (1.0f + 0.22f * std::sin(g_osd.morphT * 3.14159f)) : 1.0f;
            DrawLightningIcon(g_osdRT, iconCx, iconCy, 8.2f * pulse, brAccent);
        } else {
            g_osdRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 4.0f, 4.0f), brAccent);
        }

        // Clean single-line text with smooth vertical cross-fade transition on morph ("充电中" -> "45W 快充")
        D2D1_RECT_F clipRc = D2D1::RectF(pad + 38.0f, pad + 2.0f, pad + curW - 14.0f, pad + logicalH - 2.0f);
        g_osdRT->PushAxisAlignedClip(clipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (g_osd.morphing) {
            // Outgoing text slides up & fades out
            float outA = std::max(0.0f, 1.0f - g_osd.morphT * 1.4f);
            float outY = -g_osd.morphT * 12.0f;
            ID2D1SolidColorBrush *brOut = nullptr;
            g_osdRT->CreateSolidColorBrush(D2D1::ColorF(g_pal.textPrimary.r, g_pal.textPrimary.g, g_pal.textPrimary.b, outA), &brOut);
            g_osdRT->DrawTextW(g_osd.prevText.c_str(), (UINT32)g_osd.prevText.size(), g_fmtOsd,
                               D2D1::RectF(clipRc.left + 4.0f, pad + outY, clipRc.right, pad + logicalH + outY), brOut);
            brOut->Release();

            // Incoming fast-charge text slides up into place & fades in
            float inA = std::clamp((g_osd.morphT - 0.15f) / 0.85f, 0.0f, 1.0f);
            float inY = (1.0f - g_osd.morphT) * 12.0f;
            D2D1_COLOR_F tc = g_osd.useAmber ? g_pal.fastAmber : g_pal.textPrimary;
            ID2D1SolidColorBrush *brIn = nullptr;
            g_osdRT->CreateSolidColorBrush(D2D1::ColorF(tc.r, tc.g, tc.b, inA), &brIn);
            g_osdRT->DrawTextW(g_osd.curText.c_str(), (UINT32)g_osd.curText.size(), g_fmtOsd,
                               D2D1::RectF(clipRc.left + 4.0f, pad + inY, clipRc.right, pad + logicalH + inY), brIn);
            brIn->Release();
        } else {
            D2D1_COLOR_F tc = g_osd.useAmber ? g_pal.fastAmber : g_pal.textPrimary;
            ID2D1SolidColorBrush *brIn = nullptr;
            g_osdRT->CreateSolidColorBrush(tc, &brIn);
            g_osdRT->DrawTextW(g_osd.curText.c_str(), (UINT32)g_osd.curText.size(), g_fmtOsd,
                               D2D1::RectF(clipRc.left + 4.0f, pad, clipRc.right, pad + logicalH), brIn);
            brIn->Release();
        }

        g_osdRT->PopAxisAlignedClip();

        brShadow->Release(); brBg->Release(); brBorder->Release(); brAccent->Release();
        g_osdRT->EndDraw();
    }

    POINT ptDst = { posX, posY };
    POINT ptSrc = { 0, 0 };
    SIZE  sz    = { pxW, pxH };
    BLENDFUNCTION bf{};
    bf.BlendOp             = AC_SRC_OVER;
    bf.SourceConstantAlpha = (BYTE)std::clamp((int)(g_osd.alpha * 255.0f), 0, 255);
    bf.AlphaFormat         = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_hwndOsd, scrDC, &ptDst, &sz, memDC, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(memDC, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDC);
    ReleaseDC(nullptr, scrDC);
}

// ============================================================================
// Low-Level Keyboard Hook
// ============================================================================

static void SendChord(const std::vector<WORD> &vks) {
    std::vector<INPUT> in;
    in.reserve(vks.size() * 2);
    for (WORD vk : vks) {
        INPUT i{}; i.type = INPUT_KEYBOARD; i.ki.wVk = vk; in.push_back(i);
    }
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
        INPUT i{}; i.type = INPUT_KEYBOARD; i.ki.wVk = *it; i.ki.dwFlags = KEYEVENTF_KEYUP; in.push_back(i);
    }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}

static void SendSingleVk(WORD vk, bool keyUp) {
    INPUT i{}; i.type = INPUT_KEYBOARD; i.ki.wVk = vk; i.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &i, sizeof(INPUT));
}

static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const KBDLLHOOKSTRUCT *kb = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lParam);
        if ((kb->flags & LLKHF_INJECTED) == 0) {
            bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            bool isUp   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

            if (g_captureMode != 0 && isDown) {
                if (g_captureMode == 1 || g_captureMode == 3) {
                    if (IsModifierVk(kb->vkCode)) {
                        return CallNextHookEx(g_kbdHook, nCode, wParam, lParam);
                    }
                    uint32_t mods = QueryCurrentMods();
                    if (kb->vkCode == VK_ESCAPE && mods == 0) {
                        g_captureMode = 0;
                        g_rebindRuleIdx = -1;
                        PostMessageW(g_hwndMain, WM_REMAP_CAPTURED, 0, 0);
                        return 1;
                    }
                    uint32_t captured = mods | (kb->vkCode & RULE_VK_MASK);
                    int mode = g_captureMode;
                    g_captureMode = 0;
                    PostMessageW(g_hwndMain, WM_REMAP_CAPTURED, (WPARAM)mode, (LPARAM)captured);
                    return 1;
                }
                int mode = g_captureMode;
                g_captureMode = 0;
                PostMessageW(g_hwndMain, WM_REMAP_CAPTURED, (WPARAM)mode, (LPARAM)(kb->vkCode & RULE_VK_MASK));
                return 1;
            }
            if (g_cfg.remapEnabled && (isDown || isUp)) {
                uint32_t curMods = QueryCurrentMods();
                const KeyRemapRule *matched = nullptr;
                /* Pass 1: exact modifier-combo match; Pass 2: plain single-key match. */
                for (int pass = 0; pass < 2 && matched == nullptr; ++pass) {
                    for (const auto &r : g_cfg.rules) {
                        if (!r.enabled || RuleVk(r.srcVk) != kb->vkCode) continue;
                        uint32_t reqMods = RuleMods(r.srcVk);
                        if (pass == 0) {
                            if (reqMods != 0 && curMods == reqMods) {
                                matched = &r;
                                break;
                            }
                        } else {
                            if (reqMods == 0) {
                                matched = &r;
                                break;
                            }
                        }
                    }
                }
                if (matched != nullptr) {
                    if (matched->actType == REMAP_KEY) {
                        SendSingleVk((WORD)RuleVk(matched->dstVk), isUp);
                        return 1;
                    } else if (isDown) {
                        switch (matched->actType) {
                            case REMAP_SCREENSHOT:  SendChord({ VK_LWIN, VK_LSHIFT, 'S' }); break;
                            case REMAP_TASKVIEW:    SendChord({ VK_LWIN, VK_TAB });         break;
                            case REMAP_DESKTOP:     SendChord({ VK_LWIN, 'D' });            break;
                            case REMAP_MUTE:        SendChord({ VK_VOLUME_MUTE });          break;
                            case REMAP_PLAYPAUSE:   SendChord({ VK_MEDIA_PLAY_PAUSE });     break;
                            case REMAP_NEXTTRACK:   SendChord({ VK_MEDIA_NEXT_TRACK });     break;
                            case REMAP_PREVTRACK:   SendChord({ VK_MEDIA_PREV_TRACK });     break;
                            case REMAP_KBD_BL_UP:
                                PostMessageW(g_hwndMain, WM_KBD_BACKLIGHT_STEP, (WPARAM)UKE_KBD_BL_BTN_INC, 0);
                                break;
                            case REMAP_KBD_BL_DOWN:
                                PostMessageW(g_hwndMain, WM_KBD_BACKLIGHT_STEP, (WPARAM)UKE_KBD_BL_BTN_DEC, 0);
                                break;
                        }
                    }
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_kbdHook, nCode, wParam, lParam);
}

// ============================================================================
// Fluent 2 Drawing Primitives (WinUI 3 Settings Aesthetic)
// ============================================================================

static void AddHit(D2D1_RECT_F r, int id, int param = 0) {
    g_hits.push_back({ r, id, param });
}

static bool IsHovered(int id, int param = 0) {
    return g_hoverId == id && g_hoverParam == param;
}

template <size_t N>
static inline UINT32 SafeWcsLen(const wchar_t (&buf)[N]) {
    return static_cast<UINT32>(wcsnlen(buf, N));
}

static inline UINT32 SafeWcsLen(const wchar_t *s) {
    return s ? static_cast<UINT32>(std::wstring_view(s).size()) : 0u;
}

static void DrawGlyph(ID2D1RenderTarget *rt, wchar_t ch, D2D1_RECT_F r, ID2D1Brush *br, bool smallIcon = false) {
    wchar_t s[2] = { ch, 0 };
    rt->DrawTextW(s, 1, smallIcon ? g_fmtIconSm : g_fmtIcon, r, br);
}

static void DrawRingArc(ID2D1RenderTarget *rt, float cx, float cy, float radius, float strokeW,
                        float frac, ID2D1Brush *brTrack, ID2D1Brush *brFill) {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brTrack, strokeW);
    frac = std::clamp(frac, 0.01f, 0.999f);
    float startRad = -1.5707963f; // 12 o'clock
    float endRad   = startRad + frac * 6.2831853f;
    D2D1_POINT_2F p0 = D2D1::Point2F(cx + radius * std::cos(startRad), cy + radius * std::sin(startRad));
    D2D1_POINT_2F p1 = D2D1::Point2F(cx + radius * std::cos(endRad),   cy + radius * std::sin(endRad));

    ID2D1PathGeometry *geo = nullptr;
    if (SUCCEEDED(g_d2dFactory->CreatePathGeometry(&geo))) {
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink))) {
            sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc{};
            arc.point          = p1;
            arc.size           = D2D1::SizeF(radius, radius);
            arc.rotationAngle  = 0.0f;
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize        = (frac > 0.5f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
            sink->AddArc(arc);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
            rt->DrawGeometry(geo, brFill, strokeW, g_roundCap);
        }
        geo->Release();
    }
}

static void DrawToggleSwitch(ID2D1RenderTarget *rt, float x, float y, bool on, bool hovered,
                             ID2D1Brush *brAccent, ID2D1Brush *brTrack, ID2D1Brush *brBorder,
                             ID2D1Brush *brKnobOn, ID2D1Brush *brKnobOff) {
    D2D1_RECT_F r = D2D1::RectF(x, y, x + 40.0f, y + 20.0f);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10.0f, 10.0f);
    if (on) {
        rt->FillRoundedRectangle(rr, brAccent);
    } else {
        rt->FillRoundedRectangle(rr, brTrack);
        rt->DrawRoundedRectangle(rr, brBorder, 1.0f);
    }
    float kx = on ? (x + 30.0f) : (x + 10.0f);
    float kr = hovered ? 6.8f : 6.0f;
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, y + 10.0f), kr, kr), on ? brKnobOn : brKnobOff);
}

static void DrawFluentButton(ID2D1RenderTarget *rt, D2D1_RECT_F r, const wchar_t *label,
                             bool primary, bool hovered,
                             ID2D1Brush *brAccent, ID2D1Brush *brAccentHov, ID2D1Brush *brAccentText,
                             ID2D1Brush *brCtrl, ID2D1Brush *brCtrlHov, ID2D1Brush *brBorder, ID2D1Brush *brText) {
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 5.0f, 5.0f);
    if (primary) {
        rt->FillRoundedRectangle(rr, hovered ? brAccentHov : brAccent);
    } else {
        rt->FillRoundedRectangle(rr, hovered ? brCtrlHov : brCtrl);
        rt->DrawRoundedRectangle(rr, brBorder, 1.0f);
    }
    g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    rt->DrawTextW(label, SafeWcsLen(label), g_fmtBody, r, primary ? brAccentText : brText);
    g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
}

static void DrawKeycap(ID2D1RenderTarget *rt, float x, float y, float h, const std::wstring &txt,
                       ID2D1Brush *brBg, ID2D1Brush *brBorder, ID2D1Brush *brText, float &outRight) {
    float tw = MeasureTextWidth(txt, g_fmtBodySemi);
    float w = std::max(44.0f, tw + 20.0f);
    D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, 5.0f, 5.0f), brBg);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 5.0f, 5.0f), brBorder, 1.0f);
    g_fmtBodySemi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    rt->DrawTextW(txt.c_str(), (UINT32)txt.size(), g_fmtBodySemi, r, brText);
    g_fmtBodySemi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    outRight = x + w;
}

static void EnsureMainRenderTarget() {
    if (g_mainRT || !g_hwndMain || !g_d2dFactory) return;
    RECT rc{};
    GetClientRect(g_hwndMain, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU((UINT32)std::max<LONG>(1, rc.right - rc.left),
                                 (UINT32)std::max<LONG>(1, rc.bottom - rc.top));
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)
    );
    g_d2dFactory->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(g_hwndMain, sz), &g_mainRT);
}

static void RenderMainWindow() {
    EnsureMainRenderTarget();
    if (!g_mainRT) return;

    float scale = GetDpiScale(g_hwndMain);
    g_mainRT->SetDpi(96.0f * scale, 96.0f * scale);
    RECT rc{};
    GetClientRect(g_hwndMain, &rc);
    float W = (rc.right - rc.left) / scale;
    float H = (rc.bottom - rc.top) / scale;

    g_hits.clear();
    g_mainRT->BeginDraw();
    g_mainRT->Clear(D2D1::ColorF(0, 0, 0, 0));

    ID2D1SolidColorBrush *brText    = nullptr, *brSub     = nullptr, *brMuted   = nullptr;
    ID2D1SolidColorBrush *brLayer   = nullptr, *brCard    = nullptr, *brCardSec = nullptr;
    ID2D1SolidColorBrush *brCtrl    = nullptr, *brCtrlHov = nullptr, *brBorder  = nullptr;
    ID2D1SolidColorBrush *brDiv     = nullptr, *brNavSel  = nullptr, *brNavHov  = nullptr;
    ID2D1SolidColorBrush *brTrack   = nullptr, *brAccent  = nullptr, *brAccHov  = nullptr;
    ID2D1SolidColorBrush *brAccTxt  = nullptr, *brSuccess = nullptr, *brAmber   = nullptr;
    ID2D1SolidColorBrush *brDanger  = nullptr, *brKeycap  = nullptr, *brKnobOn  = nullptr;

    g_mainRT->CreateSolidColorBrush(g_pal.textPrimary,   &brText);
    g_mainRT->CreateSolidColorBrush(g_pal.textSecondary, &brSub);
    g_mainRT->CreateSolidColorBrush(g_pal.textMuted,     &brMuted);
    g_mainRT->CreateSolidColorBrush(g_pal.layerBg,       &brLayer);
    g_mainRT->CreateSolidColorBrush(g_pal.cardFill,      &brCard);
    g_mainRT->CreateSolidColorBrush(g_pal.cardSecondary, &brCardSec);
    g_mainRT->CreateSolidColorBrush(g_pal.ctrlFill,      &brCtrl);
    g_mainRT->CreateSolidColorBrush(g_pal.ctrlHover,     &brCtrlHov);
    g_mainRT->CreateSolidColorBrush(g_pal.cardBorder,    &brBorder);
    g_mainRT->CreateSolidColorBrush(g_pal.divider,       &brDiv);
    g_mainRT->CreateSolidColorBrush(g_pal.navSelected,   &brNavSel);
    g_mainRT->CreateSolidColorBrush(g_pal.navHover,      &brNavHov);
    g_mainRT->CreateSolidColorBrush(g_pal.trackBg,       &brTrack);
    g_mainRT->CreateSolidColorBrush(g_pal.accent,        &brAccent);
    g_mainRT->CreateSolidColorBrush(g_pal.accentHover,   &brAccHov);
    g_mainRT->CreateSolidColorBrush(g_pal.accentText,    &brAccTxt);
    g_mainRT->CreateSolidColorBrush(g_pal.success,       &brSuccess);
    g_mainRT->CreateSolidColorBrush(g_pal.fastAmber,     &brAmber);
    g_mainRT->CreateSolidColorBrush(g_pal.danger,        &brDanger);
    g_mainRT->CreateSolidColorBrush(g_pal.keycapBg,      &brKeycap);
    g_mainRT->CreateSolidColorBrush(g_pal.dark ? D2D1::ColorF(0.05f, 0.05f, 0.06f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brKnobOn);

    // ---- Left Navigation Rail (Mica Transparent, Win11 Settings Style) ----
    const float navW = 212.0f;

    // App identity header
    D2D1_RECT_F badge = D2D1::RectF(18, 18, 48, 48);
    g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(badge, 8.0f, 8.0f), brAccent);
    DrawGlyph(g_mainRT, L'\xE70A', badge, brAccTxt, false); // Tablet icon
    g_mainRT->DrawTextW(L"Pad 7 Hub", 9, g_fmtSection, D2D1::RectF(58, 16, navW - 12, 36), brText);
    g_mainRT->DrawTextW(L"Snapdragon 7+ Gen 3", 19, g_fmtCaption, D2D1::RectF(58, 35, navW - 12, 50), brMuted);

    const wchar_t *navLabels[4] = { L"概览与充电", L"手写笔设置", L"键盘映射", L"平板增强" };
    const wchar_t  navGlyphs[4] = { L'\xE945',     L'\xEE56',     L'\xE765',   L'\xE706'   };
    const int      navHits[4]   = { HIT_NAV_OVERVIEW, HIT_NAV_PEN, HIT_NAV_REMAP, HIT_NAV_EXTRAS };
    for (int i = 0; i < 4; ++i) {
        D2D1_RECT_F nr = D2D1::RectF(12.0f, 70.0f + i * 44.0f, navW - 12.0f, 108.0f + i * 44.0f);
        AddHit(nr, navHits[i]);
        if (g_page == i) {
            g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(nr, 6.0f, 6.0f), brNavSel);
            g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(nr.left + 1.0f, nr.top + 10.0f, nr.left + 4.0f, nr.bottom - 10.0f), 1.5f, 1.5f), brAccent);
        } else if (IsHovered(navHits[i])) {
            g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(nr, 6.0f, 6.0f), brNavHov);
        }
        DrawGlyph(g_mainRT, navGlyphs[i], D2D1::RectF(nr.left + 12.0f, nr.top, nr.left + 36.0f, nr.bottom),
                  (g_page == i) ? brAccent : brSub, true);
        g_mainRT->DrawTextW(navLabels[i], SafeWcsLen(navLabels[i]),
                            (g_page == i) ? g_fmtBodySemi : g_fmtBody,
                            D2D1::RectF(nr.left + 42.0f, nr.top, nr.right - 8.0f, nr.bottom), brText);
    }

    // Subtle live footer pill in nav rail
    {
        D2D1_RECT_F fr = D2D1::RectF(14.0f, H - 52.0f, navW - 14.0f, H - 16.0f);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), brBorder, 1.0f);
        wchar_t mini[64];
        swprintf_s(mini, L"电量 %d%%  ·  %.0f°C", g_tel.socPct, g_tel.cpuTempMilliC / 1000.0);
        g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        g_mainRT->DrawTextW(mini, SafeWcsLen(mini), g_fmtCaption, fr, brSub);
        g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    // ---- Elevated Fluent Layer Canvas (Win11 Settings Right Pane) ----
    D2D1_RECT_F paneRc = D2D1::RectF(navW, 8.0f, W - 8.0f, H - 8.0f);
    g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(paneRc, 10.0f, 10.0f), brLayer);
    g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(paneRc, 10.0f, 10.0f), brBorder, 1.0f);

    float cx = paneRc.left + 28.0f;
    float cw = std::max(380.0f, (paneRc.right - paneRc.left) - 56.0f);
    float y  = paneRc.top + 22.0f;

    auto drawCard = [&](float top, float height) -> D2D1_RECT_F {
        D2D1_RECT_F r = D2D1::RectF(cx, top, cx + cw, top + height);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 8.0f, 8.0f);
        g_mainRT->FillRoundedRectangle(rr, brCard);
        g_mainRT->DrawRoundedRectangle(rr, brBorder, 1.0f);
        return r;
    };

    auto drawDivider = [&](float left, float right, float yy) {
        g_mainRT->DrawLine(D2D1::Point2F(left, yy), D2D1::Point2F(right, yy), brDiv, 1.0f);
    };

    if (g_page == 0) {
        // ==================== PAGE 0: OVERVIEW & CHARGING ====================
        g_mainRT->DrawTextW(L"概览与充电", 5, g_fmtTitle, D2D1::RectF(cx, y, cx + cw, y + 36), brText);
        y += 48.0f;

        // 1. Hero Card with Fluent Battery Ring + OEM Decimal SoC & Handshake Protocol
        D2D1_RECT_F hero = drawCard(y, 134.0f);
        ID2D1Brush *stateBr = g_tel.isFastCharging ? (ID2D1Brush *)brAmber
                            : (g_tel.isCharging ? (ID2D1Brush *)brSuccess : (ID2D1Brush *)brAccent);

        float ringCx = hero.left + 68.0f;
        float ringCy = hero.top + 67.0f;
        DrawRingArc(g_mainRT, ringCx, ringCy, 42.0f, 6.0f, g_tel.socPct / 100.0f, brTrack, stateBr);

        wchar_t socStr[24];
        if (g_tel.isFastCharging && g_tel.socPct < 100 && g_tel.socDecimal > 0) {
            swprintf_s(socStr, L"%d.%02d%%", g_tel.socPct, g_tel.socDecimal);
        } else {
            swprintf_s(socStr, L"%d%%", g_tel.socPct);
        }
        g_fmtBodySemi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        g_mainRT->DrawTextW(socStr, SafeWcsLen(socStr), g_fmtBodySemi,
                            D2D1::RectF(ringCx - 38, ringCy - 14, ringCx + 38, ringCy + 14), brText);
        g_fmtBodySemi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        float hx = hero.left + 136.0f;
        wchar_t headline[80];
        if (g_tel.chargeLimitPaused != 0 && g_tel.isCharging) {
            swprintf_s(headline, L"已达 %d%% 上限 · 暂停充电", g_cfg.chgLimitPct);
        } else if (g_tel.isFastCharging) {
            swprintf_s(headline, L"%s · %dW 快充", UsbRealTypeName(g_tel.usbRealType, g_tel.pdVerified), g_tel.displayFastW);
        } else if (g_tel.isCharging) {
            swprintf_s(headline, L"%s · %.1f W", UsbRealTypeName(g_tel.usbRealType, g_tel.pdVerified), g_tel.liveWatts);
        } else {
            swprintf_s(headline, L"电池供电 · %.1f W", g_tel.liveWatts);
        }
        g_mainRT->DrawTextW(headline, SafeWcsLen(headline), g_fmtHeroNum,
                            D2D1::RectF(hx, hero.top + 18, hero.right - 154, hero.top + 54), stateBr);

        wchar_t sub1[160];
        swprintf_s(sub1, L"电芯 %.2f V (OCV %.2f V) · %d mA · %.1f°C · 温控 L%d (%d mA)",
                   g_tel.vbatMv / 1000.0, (g_tel.ocvMv ? g_tel.ocvMv : g_tel.vbatMv) / 1000.0,
                   g_tel.ibatMa, g_tel.battTempCentiC / 100.0, g_tel.thermalLevel, g_tel.chgCtrlLimMa);
        g_mainRT->DrawTextW(sub1, SafeWcsLen(sub1), g_fmtBody,
                            D2D1::RectF(hx, hero.top + 60, hero.right - 18, hero.top + 82), brSub);

        wchar_t sub2[180];
        if (g_tel.isCharging) {
            wchar_t svidBuf[24] = L"";
            if (g_tel.adapterSvid != 0) swprintf_s(svidBuf, L" · SVID 0x%04X", g_tel.adapterSvid);
            wchar_t cpBuf[32] = L"";
            if (g_tel.cpValidMask != 0) swprintf_s(cpBuf, L" · 电荷泵 M%d", g_tel.cpMode);
            swprintf_s(sub2, L"适配器 %.2f V / %d mA (APDO %dW)%s%s · %s",
                       g_tel.adapterMv / 1000.0, g_tel.adapterMa, g_tel.apdoMaxWatts,
                       svidBuf, cpBuf, g_tel.pdVerified ? L"MI 认证通过" : L"标准 PD/PPS");
        } else {
            swprintf_s(sub2, L"剩余 %d / %d mAh (设计 %d mAh) · SOH %d%% · %d 次循环",
                       g_tel.chargeMah, g_tel.fullMah, g_tel.designMah, g_tel.sohPct, g_tel.cycles);
        }
        g_mainRT->DrawTextW(sub2, SafeWcsLen(sub2), g_fmtCaption,
                            D2D1::RectF(hx, hero.top + 88, hero.right - 18, hero.top + 110), brMuted);

        D2D1_RECT_F btnDemo = D2D1::RectF(hero.right - 144, hero.top + 22, hero.right - 20, hero.top + 54);
        AddHit(btnDemo, HIT_DEMO_OSD);
        DrawFluentButton(g_mainRT, btnDemo, L"预览充电胶囊", true, IsHovered(HIT_DEMO_OSD),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);
        y += 146.0f;

        // 2. Three Balanced Hardware Metric Tiles
        float gap = 12.0f;
        float tw = (cw - gap * 2.0f) / 3.0f;
        float th = 88.0f;

        // Tile 1: SoC Thermal
        D2D1_RECT_F t1 = D2D1::RectF(cx, y, cx + tw, y + th);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(t1, 8.0f, 8.0f), brCard);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(t1, 8.0f, 8.0f), brBorder, 1.0f);
        g_mainRT->DrawTextW(L"SoC 核心温度", 8, g_fmtCaption, D2D1::RectF(t1.left + 16, t1.top + 10, t1.right - 12, t1.top + 26), brSub);
        wchar_t cpuV[32], gpuV[64];
        swprintf_s(cpuV, L"%.1f°C", g_tel.cpuTempMilliC / 1000.0);
        swprintf_s(gpuV, L"GPU %.1f°C · DDR %.1f°C", g_tel.gpuTempMilliC / 1000.0, g_tel.ddrTempMilliC / 1000.0);
        g_mainRT->DrawTextW(cpuV, SafeWcsLen(cpuV), g_fmtTileVal, D2D1::RectF(t1.left + 16, t1.top + 28, t1.right - 12, t1.top + 58), brText);
        g_mainRT->DrawTextW(gpuV, SafeWcsLen(gpuV), g_fmtCaption, D2D1::RectF(t1.left + 16, t1.top + 62, t1.right - 12, t1.top + 80), brMuted);

        // Tile 2: Fast-Charge Handshake & Battery Health
        D2D1_RECT_F t2 = D2D1::RectF(cx + tw + gap, y, cx + tw * 2.0f + gap, y + th);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(t2, 8.0f, 8.0f), brCard);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(t2, 8.0f, 8.0f), brBorder, 1.0f);
        g_mainRT->DrawTextW(L"快充握手与健康", 7, g_fmtCaption, D2D1::RectF(t2.left + 16, t2.top + 10, t2.right - 12, t2.top + 26), brSub);
        wchar_t capV[40], capS[80];
        if (g_tel.isCharging) {
            swprintf_s(capV, L"%s", UsbRealTypeName(g_tel.usbRealType, g_tel.pdVerified));
            swprintf_s(capS, L"CC%d · APDO %dW · SOH %d%%", g_tel.ccOrientation, g_tel.apdoMaxWatts, g_tel.sohPct);
        } else {
            swprintf_s(capV, L"%d mAh", g_tel.fullMah);
            swprintf_s(capS, L"设计 %d mAh · %d 次循环", g_tel.designMah, g_tel.cycles);
        }
        g_mainRT->DrawTextW(capV, SafeWcsLen(capV), g_fmtTileVal, D2D1::RectF(t2.left + 16, t2.top + 28, t2.right - 12, t2.top + 58), brText);
        g_mainRT->DrawTextW(capS, SafeWcsLen(capS), g_fmtCaption, D2D1::RectF(t2.left + 16, t2.top + 62, t2.right - 12, t2.top + 80), brMuted);

        // Tile 3: Pogo Keyboard + One-Click Restart
        D2D1_RECT_F t3 = D2D1::RectF(cx + (tw + gap) * 2.0f, y, cx + cw, y + th);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(t3, 8.0f, 8.0f), brCard);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(t3, 8.0f, 8.0f), brBorder, 1.0f);
        g_mainRT->DrawTextW(L"Pogo 磁吸键盘", 9, g_fmtCaption, D2D1::RectF(t3.left + 16, t3.top + 10, t3.right - 44, t3.top + 26), brSub);

        D2D1_RECT_F btnPogo = D2D1::RectF(t3.right - 38, t3.top + 8, t3.right - 10, t3.top + 34);
        AddHit(btnPogo, HIT_RESTART_POGO);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(btnPogo, 5.0f, 5.0f), IsHovered(HIT_RESTART_POGO) ? brCtrlHov : brCtrl);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(btnPogo, 5.0f, 5.0f), brBorder, 1.0f);
        DrawGlyph(g_mainRT, L'\xE72C', btnPogo, brText, true);

        const wchar_t *pogoState = (g_tel.pogoRawStatus == 0x23 || g_tel.pogoIsrCount > 0) ? L"已连接" : L"待机";
        g_mainRT->DrawTextW(pogoState, SafeWcsLen(pogoState), g_fmtTileVal,
                            D2D1::RectF(t3.left + 16, t3.top + 28, t3.right - 12, t3.top + 58),
                            (g_tel.pogoRawStatus == 0x23 || g_tel.pogoIsrCount > 0) ? brSuccess : brSub);
        wchar_t pogoS[64];
        swprintf_s(pogoS, L"固件 v%d · 点击右上角重启", g_tel.pogoKbdVer);
        g_mainRT->DrawTextW(pogoS, SafeWcsLen(pogoS), g_fmtCaption, D2D1::RectF(t3.left + 16, t3.top + 62, t3.right - 12, t3.top + 80), brMuted);
        y += th + 12.0f;

        // 3. Fast-Charge & Battery Protection Policy Card (Live IOCTL to uke_battery)
        D2D1_RECT_F polCard = drawCard(y, 186.0f);

        // Row 3a: Charging Thermal Speed Profile
        DrawGlyph(g_mainRT, L'\xE945', D2D1::RectF(polCard.left + 16, polCard.top, polCard.left + 42, polCard.top + 62), brAmber, false);
        g_mainRT->DrawTextW(L"快充温控策略", 6, g_fmtBodySemi,
                            D2D1::RectF(polCard.left + 50, polCard.top + 11, polCard.left + 260, polCard.top + 33), brText);
        g_mainRT->DrawTextW(L"通过 ADSP mi,thermal 调节充电电流上限（始终保留高温硬保护）", 31, g_fmtCaption,
                            D2D1::RectF(polCard.left + 50, polCard.top + 34, polCard.right - 260, polCard.top + 52), brSub);

        const wchar_t *spdNames[3] = { L"低温慢充", L"原厂智能", L"极速快充" };
        float spW = 240.0f, spL = polCard.right - 20.0f - spW, spT = polCard.top + 15.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(spL, spT, spL + spW, spT + 32.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(spL, spT, spL + spW, spT + 32.0f), 6.0f, 6.0f), brBorder, 1.0f);
        float ssw = spW / 3.0f;
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F br = D2D1::RectF(spL + i * ssw + 2, spT + 2, spL + (i + 1) * ssw - 2, spT + 30);
            AddHit(br, HIT_CHG_SPEED, i);
            bool sel = (g_cfg.chgSpeedMode == i);
            if (sel) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            else if (IsHovered(HIT_CHG_SPEED, i)) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(spdNames[i], SafeWcsLen(spdNames[i]), g_fmtBody, br, sel ? brAccTxt : brText);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 3b: Battery Health Charge Limit (80% / 90% / 100%)
        float limY = polCard.top + 62.0f;
        drawDivider(polCard.left + 16, polCard.right - 16, limY);
        DrawGlyph(g_mainRT, L'\xEBAA', D2D1::RectF(polCard.left + 16, limY, polCard.left + 42, limY + 62), brSuccess, false);
        g_mainRT->DrawTextW(L"电池健康充电上限", 8, g_fmtBodySemi,
                            D2D1::RectF(polCard.left + 50, limY + 11, polCard.left + 260, limY + 33), brText);
        g_mainRT->DrawTextW(L"达到上限后通过原厂 NIGHT_CHARGING / 旁路暂停充入（回落 3% 恢复）", 35, g_fmtCaption,
                            D2D1::RectF(polCard.left + 50, limY + 34, polCard.right - 260, limY + 52), brSub);

        const wchar_t *limNames[3] = { L"80% 保护", L"90% 均衡", L"100% 充满" };
        const int limVals[3] = { 80, 90, 0 };
        float lmW = 240.0f, lmL = polCard.right - 20.0f - lmW, lmT = limY + 15.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(lmL, lmT, lmL + lmW, lmT + 32.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(lmL, lmT, lmL + lmW, lmT + 32.0f), 6.0f, 6.0f), brBorder, 1.0f);
        float lsw = lmW / 3.0f;
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F br = D2D1::RectF(lmL + i * lsw + 2, lmT + 2, lmL + (i + 1) * lsw - 2, lmT + 30);
            AddHit(br, HIT_CHG_LIMIT, limVals[i]);
            bool sel = (g_cfg.chgLimitPct == limVals[i]);
            if (sel) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            else if (IsHovered(HIT_CHG_LIMIT, limVals[i])) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(limNames[i], SafeWcsLen(limNames[i]), g_fmtBody, br, sel ? brAccTxt : brText);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 3c: Charging Pill Toggle Row
        float osdY = polCard.top + 124.0f;
        drawDivider(polCard.left + 16, polCard.right - 16, osdY);
        DrawGlyph(g_mainRT, L'\xE7F4', D2D1::RectF(polCard.left + 16, osdY, polCard.left + 42, osdY + 62), brAccent, false);
        g_mainRT->DrawTextW(L"底部充电状态胶囊", 8, g_fmtBodySemi,
                            D2D1::RectF(polCard.left + 50, osdY + 11, polCard.right - 80, osdY + 33), brText);
        g_mainRT->DrawTextW(L"接入电源提示“充电中”，握手快充后平滑切换为协议瓦数并自动隐去", 31, g_fmtCaption,
                            D2D1::RectF(polCard.left + 50, osdY + 34, polCard.right - 80, osdY + 52), brSub);
        D2D1_RECT_F swOsd = D2D1::RectF(polCard.right - 60, osdY + 21, polCard.right - 20, osdY + 41);
        AddHit(swOsd, HIT_TOGGLE_OSD);
        DrawToggleSwitch(g_mainRT, swOsd.left, swOsd.top, g_cfg.osdEnabled, IsHovered(HIT_TOGGLE_OSD),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);
    } else if (g_page == 1) {
        // ==================== PAGE 1: FOCUS PEN & PEN PRO SETTINGS ====================
        g_mainRT->DrawTextW(L"手写笔设置", 5, g_fmtTitle, D2D1::RectF(cx, y, cx + cw, y + 36), brText);
        y += 46.0f;

        // 1. Pen Live Status Hero Card
        D2D1_RECT_F pHero = drawCard(y, 92.0f);
        DrawGlyph(g_mainRT, L'\xEE56', D2D1::RectF(pHero.left + 16, pHero.top + 16, pHero.left + 54, pHero.top + 58),
                  g_tel.penBleConnected ? brAccent : brMuted, false);
        std::wstring pTitle = g_tel.penBleConnected
            ? (g_tel.penModel.empty() ? L"Xiaomi Focus Pen Pro (P81c)" : g_tel.penModel)
            : (g_tel.penDocked ? L"手写笔已磁吸充电（待蓝牙连接）" : L"未检测到已连接的焦点触控笔");
        g_mainRT->DrawTextW(pTitle.c_str(), (UINT32)pTitle.size(), g_fmtSection,
                            D2D1::RectF(pHero.left + 60, pHero.top + 14, pHero.right - 140, pHero.top + 38),
                            g_tel.penBleConnected ? brText : brSub);

        int effPenBatt = (g_tel.penBleBattPct >= 0) ? g_tel.penBleBattPct : g_tel.penDockSoc;
        wchar_t pSub1[160];
        if (effPenBatt >= 0) {
            swprintf_s(pSub1, L"电量 %d%%%s · 固件 %s · 能力 0x%04X · FE11 同步 0x%02X",
                       effPenBatt, g_tel.penDocked ? L" (磁吸充电中)" : L"",
                       g_tel.penFwVersion.empty() ? L"--" : g_tel.penFwVersion.c_str(),
                       g_tel.penCapFlags, g_tel.penAckMask);
        } else {
            swprintf_s(pSub1, L"请确认 Focus Pen / Pro 已蓝牙配对并唤醒（UkePenProRadio 常驻同步）");
        }
        g_mainRT->DrawTextW(pSub1, SafeWcsLen(pSub1), g_fmtCaption,
                            D2D1::RectF(pHero.left + 60, pHero.top + 42, pHero.right - 140, pHero.top + 60), brSub);

        std::wstring pSub2 = g_tel.penLastGesture.empty()
            ? L"最近触发：等待轻捏 / 双击 / 上下滑手势（左键切换映射，右键反向切换）"
            : (L"最近触发：" + g_tel.penLastGesture);
        g_mainRT->DrawTextW(pSub2.c_str(), (UINT32)pSub2.size(), g_fmtCaption,
                            D2D1::RectF(pHero.left + 60, pHero.top + 64, pHero.right - 140, pHero.top + 82), brMuted);

        D2D1_RECT_F btnFind = D2D1::RectF(pHero.right - 128, pHero.top + 28, pHero.right - 18, pHero.top + 60);
        AddHit(btnFind, HIT_PEN_FIND);
        DrawFluentButton(g_mainRT, btnFind, L"查找振动", g_tel.penBleConnected, IsHovered(HIT_PEN_FIND),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);
        y += 104.0f;

        // 2. Focus Pen Pro Hardware FE11 Config Card (Squeeze 5-Level, Haptic 0..5, Writing Texture, Double-Tap & Slide)
        D2D1_RECT_F hwCard = drawCard(y, 198.0f);

        // Row 2a: Squeeze 5-level sensitivity (5C 04)
        g_mainRT->DrawTextW(L"轻捏灵敏度 (5C)", 10, g_fmtBodySemi,
                            D2D1::RectF(hwCard.left + 18, hwCard.top + 13, hwCard.left + 170, hwCard.top + 37), brText);
        const wchar_t *sqzNames[6] = { L"关闭", L"极弱", L"弱", L"中", L"强", L"极强" };
        float sqW = 360.0f, sqL = hwCard.right - 18.0f - sqW, sqT = hwCard.top + 10.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, sqT, sqL + sqW, sqT + 30.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, sqT, sqL + sqW, sqT + 30.0f), 6.0f, 6.0f), brBorder, 1.0f);
        float qbw = sqW / 6.0f;
        int curSqzIdx = g_cfg.pen.squeezeEnable ? (g_cfg.pen.squeezeLevel + 1) : 0;
        for (int i = 0; i < 6; ++i) {
            D2D1_RECT_F br = D2D1::RectF(sqL + i * qbw + 2, sqT + 2, sqL + (i + 1) * qbw - 2, sqT + 28);
            AddHit(br, HIT_PEN_SQUEEZE, i);
            bool sel = (curSqzIdx == i);
            if (sel) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            else if (IsHovered(HIT_PEN_SQUEEZE, i)) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(sqzNames[i], SafeWcsLen(sqzNames[i]), g_fmtCaption, br, sel ? brAccTxt : brText);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 2b: Haptic strength 0..5 (5A / 5E)
        float hRowY = hwCard.top + 50.0f;
        drawDivider(hwCard.left + 16, hwCard.right - 16, hRowY);
        g_mainRT->DrawTextW(L"触觉振动强度 (5A)", 11, g_fmtBodySemi,
                            D2D1::RectF(hwCard.left + 18, hRowY + 13, hwCard.left + 170, hRowY + 37), brText);
        const wchar_t *hapNames[6] = { L"关闭", L"1 档", L"2 档", L"3 档", L"4 档", L"5 档" };
        float hpT = hRowY + 10.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, hpT, sqL + sqW, hpT + 30.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, hpT, sqL + sqW, hpT + 30.0f), 6.0f, 6.0f), brBorder, 1.0f);
        for (int i = 0; i < 6; ++i) {
            D2D1_RECT_F br = D2D1::RectF(sqL + i * qbw + 2, hpT + 2, sqL + (i + 1) * qbw - 2, hpT + 28);
            AddHit(br, HIT_PEN_HAPTIC, i);
            bool sel = (g_cfg.pen.hapticLevel == i);
            if (sel) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            else if (IsHovered(HIT_PEN_HAPTIC, i)) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(hapNames[i], SafeWcsLen(hapNames[i]), g_fmtCaption, br, sel ? brAccTxt : brText);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 2c: Writing texture motor (59 02)
        float tRowY = hwCard.top + 100.0f;
        drawDivider(hwCard.left + 16, hwCard.right - 16, tRowY);
        g_mainRT->DrawTextW(L"书写质感马达 (59)", 11, g_fmtBodySemi,
                            D2D1::RectF(hwCard.left + 18, tRowY + 13, hwCard.left + 170, tRowY + 37), brText);
        const wchar_t *texNames[5] = { L"关闭", L"铅笔", L"橡皮", L"圆珠笔", L"钢笔" };
        float txT = tRowY + 10.0f, tbw = sqW / 5.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, txT, sqL + sqW, txT + 30.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqL, txT, sqL + sqW, txT + 30.0f), 6.0f, 6.0f), brBorder, 1.0f);
        for (int i = 0; i < 5; ++i) {
            D2D1_RECT_F br = D2D1::RectF(sqL + i * tbw + 2, txT + 2, sqL + (i + 1) * tbw - 2, txT + 28);
            AddHit(br, HIT_PEN_TEXTURE, i);
            bool sel = (g_cfg.pen.writeTexture == i);
            if (sel) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            else if (IsHovered(HIT_PEN_TEXTURE, i)) g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(texNames[i], SafeWcsLen(texNames[i]), g_fmtCaption, br, sel ? brAccTxt : brText);
            g_fmtCaption->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 2d: Hardware Gesture Toggles (5F Double-Tap + 63 Slide)
        float gRowY = hwCard.top + 150.0f;
        drawDivider(hwCard.left + 16, hwCard.right - 16, gRowY);
        g_mainRT->DrawTextW(L"双击手势硬件启用 (5F)", 13, g_fmtBody,
                            D2D1::RectF(hwCard.left + 18, gRowY + 13, hwCard.left + 210, gRowY + 37), brText);
        D2D1_RECT_F swDbl = D2D1::RectF(hwCard.left + 215, gRowY + 14, hwCard.left + 255, gRowY + 34);
        AddHit(swDbl, HIT_PEN_DBLTAP);
        DrawToggleSwitch(g_mainRT, swDbl.left, swDbl.top, g_cfg.pen.doubleTapEnable, IsHovered(HIT_PEN_DBLTAP),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);

        g_mainRT->DrawTextW(L"上下滑手势硬件启用 (63)", 14, g_fmtBody,
                            D2D1::RectF(hwCard.left + 300, gRowY + 13, hwCard.right - 70, gRowY + 37), brText);
        D2D1_RECT_F swSld = D2D1::RectF(hwCard.right - 58, gRowY + 14, hwCard.right - 18, gRowY + 34);
        AddHit(swSld, HIT_PEN_SLIDE);
        DrawToggleSwitch(g_mainRT, swSld.left, swSld.top, g_cfg.pen.slideEnable, IsHovered(HIT_PEN_SLIDE),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);
        y += 210.0f;

        // 3. Gesture & Button Action Mapping Card (Focus Pen Pro + Focus Pen)
        D2D1_RECT_F mapCard = drawCard(y, 198.0f);
        g_mainRT->DrawTextW(L"笔身手势与按键功能映射（点击右侧按钮切换 Windows 快捷动作）", 33, g_fmtBodySemi,
                            D2D1::RectF(mapCard.left + 18, mapCard.top + 10, mapCard.right - 80, mapCard.top + 34), brText);
        D2D1_RECT_F swMap = D2D1::RectF(mapCard.right - 58, mapCard.top + 12, mapCard.right - 18, mapCard.top + 32);
        AddHit(swMap, HIT_PEN_MAP_EN);
        DrawToggleSwitch(g_mainRT, swMap.left, swMap.top, g_cfg.pen.mappingEnabled, IsHovered(HIT_PEN_MAP_EN),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);
        drawDivider(mapCard.left + 16, mapCard.right - 16, mapCard.top + 42.0f);

        struct PenSlot { const wchar_t *label; int act; };
        const PenSlot slots[7] = {
            { L"Pro 轻捏 (0x6E)",   g_cfg.pen.actProSqueeze   },
            { L"Pro 双击 (0x58)",   g_cfg.pen.actProDoubleTap },
            { L"Pro 上滑 (0x61)",   g_cfg.pen.actProSlideUp   },
            { L"Pro 下滑 (0x5B)",   g_cfg.pen.actProSlideDown },
            { L"焦点笔 · 焦点键",   g_cfg.pen.actM80pFocus    },
            { L"焦点笔 · 截屏键",   g_cfg.pen.actM80pShot     },
            { L"焦点笔 · 书写键",   g_cfg.pen.actM80pWrite    },
        };
        float colW = (cw - 48.0f) * 0.5f;
        for (int i = 0; i < 7; ++i) {
            int col = i % 2;
            int row = i / 2;
            float rx = mapCard.left + 18.0f + col * (colW + 12.0f);
            float ry = mapCard.top + 50.0f + row * 36.0f;
            g_mainRT->DrawTextW(slots[i].label, SafeWcsLen(slots[i].label), g_fmtCaption,
                                D2D1::RectF(rx, ry + 4, rx + colW - 122, ry + 26),
                                g_cfg.pen.mappingEnabled ? brText : brMuted);
            D2D1_RECT_F bAct = D2D1::RectF(rx + colW - 118, ry + 2, rx + colW, ry + 28);
            AddHit(bAct, HIT_PEN_ACT, i);
            DrawFluentButton(g_mainRT, bAct, PenActionName(slots[i].act), false, IsHovered(HIT_PEN_ACT, i),
                             brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder,
                             g_cfg.pen.mappingEnabled ? brAccent : brMuted);
        }
    } else if (g_page == 2) {
        // ==================== PAGE 2: KEYBOARD REMAPPING ====================
        g_mainRT->DrawTextW(L"键盘映射", 4, g_fmtTitle, D2D1::RectF(cx, y, cx + cw, y + 36), brText);
        y += 48.0f;

        // Master Switch Card
        D2D1_RECT_F mCard = drawCard(y, 64.0f);
        DrawGlyph(g_mainRT, L'\xE765', D2D1::RectF(mCard.left + 16, mCard.top, mCard.left + 42, mCard.bottom), brAccent, false);
        g_mainRT->DrawTextW(L"启用全局自定义改键", 9, g_fmtBodySemi,
                            D2D1::RectF(mCard.left + 50, mCard.top + 12, mCard.right - 80, mCard.top + 34), brText);
        g_mainRT->DrawTextW(L"托盘后台常驻生效，同时支持 Pogo 键盘与外接蓝牙/USB 键盘", 30, g_fmtCaption,
                            D2D1::RectF(mCard.left + 50, mCard.top + 35, mCard.right - 80, mCard.top + 53), brSub);
        D2D1_RECT_F swM = D2D1::RectF(mCard.right - 60, mCard.top + 22, mCard.right - 20, mCard.top + 42);
        AddHit(swM, HIT_TOGGLE_REMAP);
        DrawToggleSwitch(g_mainRT, swM.left, swM.top, g_cfg.remapEnabled, IsHovered(HIT_TOGGLE_REMAP),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);
        y += 78.0f;

        // Rule Composer Card
        D2D1_RECT_F edCard = drawCard(y, 114.0f);
        const wchar_t *edHint = L"新建或修改映射（支持单键或 Win/Ctrl/Alt/Shift 组合键；点击下方规则按键可直接改键）";
        g_mainRT->DrawTextW(edHint, SafeWcsLen(edHint), g_fmtCaption,
                            D2D1::RectF(edCard.left + 18, edCard.top + 12, edCard.right - 18, edCard.top + 30), brSub);

        std::wstring srcTxt = (g_captureMode == 1) ? L"请按下键/组合键..." : KeyComboToName(g_editSrcVk);
        D2D1_RECT_F bSrc = D2D1::RectF(edCard.left + 18, edCard.top + 36, edCard.left + 162, edCard.top + 68);
        AddHit(bSrc, HIT_CAP_SRC);
        DrawFluentButton(g_mainRT, bSrc, srcTxt.c_str(), g_captureMode == 1, IsHovered(HIT_CAP_SRC),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);

        g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        g_mainRT->DrawTextW(L"→", 1, g_fmtBody, D2D1::RectF(bSrc.right, bSrc.top, bSrc.right + 28, bSrc.bottom), brMuted);
        g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        D2D1_RECT_F bAct = D2D1::RectF(bSrc.right + 28, edCard.top + 36, bSrc.right + 138, edCard.top + 68);
        AddHit(bAct, HIT_ACT_CYCLE);
        DrawFluentButton(g_mainRT, bAct, (g_editActType == REMAP_KEY) ? L"映射按键" : L"系统动作",
                         false, IsHovered(HIT_ACT_CYCLE), brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);

        std::wstring dstTxt = (g_captureMode == 2) ? L"请按下目标键..." : ActionToName(g_editActType, g_editDstVk);
        D2D1_RECT_F bDst = D2D1::RectF(bAct.right + 10, edCard.top + 36, edCard.right - 96, edCard.top + 68);
        AddHit(bDst, (g_editActType == REMAP_KEY) ? HIT_CAP_DST : HIT_ACT_CYCLE);
        DrawFluentButton(g_mainRT, bDst, dstTxt.c_str(), g_captureMode == 2, IsHovered(HIT_CAP_DST),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);

        D2D1_RECT_F bAdd = D2D1::RectF(edCard.right - 86, edCard.top + 36, edCard.right - 18, edCard.top + 68);
        AddHit(bAdd, HIT_ADD_RULE);
        DrawFluentButton(g_mainRT, bAdd, L"添加", true, IsHovered(HIT_ADD_RULE),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);

        // Clean preset chips
        D2D1_RECT_F p1 = D2D1::RectF(edCard.left + 18, edCard.top + 78, edCard.left + 186, edCard.top + 102);
        AddHit(p1, HIT_PRESET_CAPS);
        DrawFluentButton(g_mainRT, p1, L"+ CapsLock → Esc", false, IsHovered(HIT_PRESET_CAPS),
                         brAccent, brAccHov, brAccTxt, brCardSec, brCtrlHov, brBorder, brSub);

        D2D1_RECT_F p2 = D2D1::RectF(p1.right + 10, edCard.top + 78, p1.right + 178, edCard.top + 102);
        AddHit(p2, HIT_PRESET_SHOT);
        DrawFluentButton(g_mainRT, p2, L"+ PrtSc → 区域截屏", false, IsHovered(HIT_PRESET_SHOT),
                         brAccent, brAccHov, brAccTxt, brCardSec, brCtrlHov, brBorder, brSub);
        y += 128.0f;

        // Unified Rules List Card
        int maxVis = std::min<int>((int)g_cfg.rules.size(), std::max(0, (int)((paneRc.bottom - 30.0f - y) / 50.0f)));
        if (maxVis > 0) {
            D2D1_RECT_F listCard = drawCard(y, maxVis * 50.0f);
            for (int i = 0; i < maxVis; ++i) {
                const auto &r = g_cfg.rules[i];
                float ry = listCard.top + i * 50.0f;
                if (i > 0) drawDivider(listCard.left + 16, listCard.right - 16, ry);

                float xEnd = 0.0f;
                bool rebindingThis = (g_captureMode == 3 && g_rebindRuleIdx == i);
                std::wstring srcLabel = rebindingThis ? L"请按下新组合键..." : KeyComboToName(r.srcVk);
                DrawKeycap(g_mainRT, listCard.left + 18.0f, ry + 11.0f, 28.0f, srcLabel,
                           rebindingThis ? brAccent : (IsHovered(HIT_RULE_REBIND, i) ? brCtrlHov : brKeycap),
                           brBorder,
                           rebindingThis ? brAccTxt : (r.enabled ? brText : brMuted), xEnd);
                AddHit(D2D1::RectF(listCard.left + 18.0f, ry + 11.0f, xEnd, ry + 39.0f), HIT_RULE_REBIND, i);
                g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                g_mainRT->DrawTextW(L"→", 1, g_fmtBody, D2D1::RectF(xEnd + 4, ry, xEnd + 30, ry + 50), brMuted);
                g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                float xEnd2 = 0.0f;
                DrawKeycap(g_mainRT, xEnd + 34.0f, ry + 11.0f, 28.0f, ActionToName(r.actType, r.dstVk),
                           brKeycap, brBorder, r.enabled ? brAccent : brMuted, xEnd2);

                D2D1_RECT_F swR = D2D1::RectF(listCard.right - 104, ry + 15, listCard.right - 64, ry + 35);
                AddHit(swR, HIT_RULE_TOGGLE, i);
                DrawToggleSwitch(g_mainRT, swR.left, swR.top, r.enabled, IsHovered(HIT_RULE_TOGGLE, i),
                                 brAccent, brTrack, brBorder, brKnobOn, brSub);

                D2D1_RECT_F bDel = D2D1::RectF(listCard.right - 48, ry + 11, listCard.right - 16, ry + 39);
                AddHit(bDel, HIT_RULE_DELETE, i);
                if (IsHovered(HIT_RULE_DELETE, i)) {
                    g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(bDel, 5.0f, 5.0f), brCtrlHov);
                }
                DrawGlyph(g_mainRT, L'\xE74D', bDel, IsHovered(HIT_RULE_DELETE, i) ? brDanger : brMuted, true);
            }
        }
    } else {
        // ==================== PAGE 2: ANDROID-LIKE EXTRAS ====================
        g_mainRT->DrawTextW(L"平板增强", 4, g_fmtTitle, D2D1::RectF(cx, y, cx + cw, y + 36), brText);
        y += 48.0f;

        // Card 1: Display & Visual (Eye Care + Orientation + Caffeine)
        D2D1_RECT_F dCard = drawCard(y, 212.0f);

        // Row 1a: Eye Care + Slider
        DrawGlyph(g_mainRT, L'\xE706', D2D1::RectF(dCard.left + 16, dCard.top + 8, dCard.left + 42, dCard.top + 44), brAmber, false);
        wchar_t eyeLbl[64];
        swprintf_s(eyeLbl, L"护眼模式 · %dK 暖色温", g_cfg.eyeCareKelvin);
        g_mainRT->DrawTextW(eyeLbl, SafeWcsLen(eyeLbl), g_fmtBodySemi,
                            D2D1::RectF(dCard.left + 50, dCard.top + 14, dCard.right - 80, dCard.top + 36), brText);
        D2D1_RECT_F swEye = D2D1::RectF(dCard.right - 60, dCard.top + 16, dCard.right - 20, dCard.top + 36);
        AddHit(swEye, HIT_TOGGLE_EYE);
        DrawToggleSwitch(g_mainRT, swEye.left, swEye.top, g_cfg.eyeCareEnabled, IsHovered(HIT_TOGGLE_EYE),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);

        D2D1_RECT_F slRect = D2D1::RectF(dCard.left + 50, dCard.top + 44, dCard.right - 24, dCard.top + 74);
        AddHit(slRect, HIT_SLIDER_EYE);
        float sy = dCard.top + 58.0f;
        float tEye = std::clamp((float)(6500 - g_cfg.eyeCareKelvin) / 3000.0f, 0.0f, 1.0f);
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(slRect.left, sy - 2.0f, slRect.right, sy + 2.0f), 2, 2), brTrack);
        float kx = slRect.left + (slRect.right - slRect.left) * tEye;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(slRect.left, sy - 2.0f, kx, sy + 2.0f), 2, 2), brAmber);
        g_mainRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, sy), 8.5f, 8.5f), brCtrlHov);
        g_mainRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, sy), 5.0f, 5.0f), brAmber);

        // Row 1b: Quick Orientation (Segmented Pill)
        float r2y = dCard.top + 84.0f;
        drawDivider(dCard.left + 16, dCard.right - 16, r2y);
        DrawGlyph(g_mainRT, L'\xE7AD', D2D1::RectF(dCard.left + 16, r2y, dCard.left + 42, r2y + 64), brSub, false);
        g_mainRT->DrawTextW(L"快速旋转方向", 6, g_fmtBodySemi,
                            D2D1::RectF(dCard.left + 50, r2y + 12, dCard.left + 190, r2y + 34), brText);
        g_mainRT->DrawTextW(L"手动切换横竖屏显示", 9, g_fmtCaption,
                            D2D1::RectF(dCard.left + 50, r2y + 34, dCard.left + 190, r2y + 52), brSub);

        const wchar_t *rotNames[4] = { L"0°", L"90°", L"180°", L"270°" };
        float segW = 224.0f, segL = dCard.right - 20.0f - segW, segT = r2y + 16.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(segL, segT, segL + segW, segT + 32.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(segL, segT, segL + segW, segT + 32.0f), 6.0f, 6.0f), brBorder, 1.0f);
        float sbw = segW / 4.0f;
        for (int i = 0; i < 4; ++i) {
            D2D1_RECT_F br = D2D1::RectF(segL + i * sbw + 2, segT + 2, segL + (i + 1) * sbw - 2, segT + 30);
            AddHit(br, HIT_ROTATE, i);
            if (IsHovered(HIT_ROTATE, i)) {
                g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            }
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(rotNames[i], SafeWcsLen(rotNames[i]), g_fmtBody, br, brText);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 1c: Keep Screen Awake (Caffeine)
        float r3y = dCard.top + 148.0f;
        drawDivider(dCard.left + 16, dCard.right - 16, r3y);
        DrawGlyph(g_mainRT, L'\xE7F4', D2D1::RectF(dCard.left + 16, r3y, dCard.left + 42, r3y + 64), brSub, false);
        g_mainRT->DrawTextW(L"屏幕常亮（咖啡因）", 9, g_fmtBodySemi,
                            D2D1::RectF(dCard.left + 50, r3y + 12, dCard.right - 80, r3y + 34), brText);
        g_mainRT->DrawTextW(L"阅读或演示时阻止系统自动息屏休眠", 16, g_fmtCaption,
                            D2D1::RectF(dCard.left + 50, r3y + 34, dCard.right - 80, r3y + 52), brSub);
        D2D1_RECT_F swAw = D2D1::RectF(dCard.right - 60, r3y + 22, dCard.right - 20, r3y + 42);
        AddHit(swAw, HIT_TOGGLE_AWAKE);
        DrawToggleSwitch(g_mainRT, swAw.left, swAw.top, g_cfg.keepAwake, IsHovered(HIT_TOGGLE_AWAKE),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);
        y += 226.0f;

        // Card 2: System & Hardware (Performance Mode + IR Blaster + Autostart + Dual-Boot Switch)
        D2D1_RECT_F sCard = drawCard(y, 234.0f);

        // Row 2a: Performance Mode Segmented Control
        DrawGlyph(g_mainRT, L'\xEC49', D2D1::RectF(sCard.left + 16, sCard.top, sCard.left + 42, sCard.top + 60), brSub, false);
        g_mainRT->DrawTextW(L"性能模式", 4, g_fmtBodySemi,
                            D2D1::RectF(sCard.left + 50, sCard.top + 10, sCard.left + 180, sCard.top + 32), brText);
        g_mainRT->DrawTextW(L"一键切换 Windows 电源计划", 15, g_fmtCaption,
                            D2D1::RectF(sCard.left + 50, sCard.top + 32, sCard.left + 210, sCard.top + 50), brSub);

        const wchar_t *pmNames[3] = { L"省电", L"均衡", L"性能" };
        float pmW = 216.0f, pmL = sCard.right - 20.0f - pmW, pmT = sCard.top + 14.0f;
        g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pmL, pmT, pmL + pmW, pmT + 32.0f), 6.0f, 6.0f), brCardSec);
        g_mainRT->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pmL, pmT, pmL + pmW, pmT + 32.0f), 6.0f, 6.0f), brBorder, 1.0f);
        float psw = pmW / 3.0f;
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F br = D2D1::RectF(pmL + i * psw + 2, pmT + 2, pmL + (i + 1) * psw - 2, pmT + 30);
            AddHit(br, HIT_POWER_MODE, i);
            bool sel = (g_cfg.powerMode == i);
            if (sel) {
                g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brAccent);
            } else if (IsHovered(HIT_POWER_MODE, i)) {
                g_mainRT->FillRoundedRectangle(D2D1::RoundedRect(br, 4.0f, 4.0f), brCtrlHov);
            }
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            g_mainRT->DrawTextW(pmNames[i], SafeWcsLen(pmNames[i]), g_fmtBody, br, sel ? brAccTxt : brText);
            g_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 2b: IR Blaster
        float irY = sCard.top + 60.0f;
        drawDivider(sCard.left + 16, sCard.right - 16, irY);
        DrawGlyph(g_mainRT, L'\xE957', D2D1::RectF(sCard.left + 16, irY, sCard.left + 42, irY + 58), brSub, false);
        g_mainRT->DrawTextW(L"红外遥控发射", 6, g_fmtBodySemi,
                            D2D1::RectF(sCard.left + 50, irY + 10, sCard.right - 160, irY + 32), brText);
        g_mainRT->DrawTextW(L"直连 QUP0 SE1 · 38kHz NEC 红外发射器", 24, g_fmtCaption,
                            D2D1::RectF(sCard.left + 50, irY + 32, sCard.right - 160, irY + 48), brSub);
        D2D1_RECT_F btnIr = D2D1::RectF(sCard.right - 134, irY + 14, sCard.right - 20, irY + 44);
        AddHit(btnIr, HIT_IR_TEST);
        DrawFluentButton(g_mainRT, btnIr, L"发射测试码", false, IsHovered(HIT_IR_TEST),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);

        // Row 2c: Autostart
        float auY = sCard.top + 118.0f;
        drawDivider(sCard.left + 16, sCard.right - 16, auY);
        DrawGlyph(g_mainRT, L'\xE7E8', D2D1::RectF(sCard.left + 16, auY, sCard.left + 42, auY + 58), brSub, false);
        g_mainRT->DrawTextW(L"开机静默驻留托盘", 8, g_fmtBodySemi,
                            D2D1::RectF(sCard.left + 50, auY + 10, sCard.right - 80, auY + 32), brText);
        g_mainRT->DrawTextW(L"随系统启动以持续提供充电胶囊与全局改键", 19, g_fmtCaption,
                            D2D1::RectF(sCard.left + 50, auY + 32, sCard.right - 80, auY + 48), brSub);
        D2D1_RECT_F swAu = D2D1::RectF(sCard.right - 60, auY + 19, sCard.right - 20, auY + 39);
        AddHit(swAu, HIT_TOGGLE_AUTO);
        DrawToggleSwitch(g_mainRT, swAu.left, swAu.top, g_cfg.autoStart, IsHovered(HIT_TOGGLE_AUTO),
                         brAccent, brTrack, brBorder, brKnobOn, brSub);

        // Row 2d: Dual-Boot A/B Slot Switch (Reboot to Android Slot A)
        float dbY = sCard.top + 176.0f;
        drawDivider(sCard.left + 16, sCard.right - 16, dbY);
        DrawGlyph(g_mainRT, L'\xE777', D2D1::RectF(sCard.left + 16, dbY, sCard.left + 42, dbY + 58), brAccent, false);
        g_mainRT->DrawTextW(L"双系统一键切换", 7, g_fmtBodySemi,
                            D2D1::RectF(sCard.left + 50, dbY + 10, sCard.right - 160, dbY + 32), brText);
        g_mainRT->DrawTextW(L"切换 UFS 活动槽位至 A 并重启进入 Android", 24, g_fmtCaption,
                            D2D1::RectF(sCard.left + 50, dbY + 32, sCard.right - 160, dbY + 48), brSub);
        D2D1_RECT_F btnAndr = D2D1::RectF(sCard.right - 144, dbY + 14, sCard.right - 20, dbY + 44);
        AddHit(btnAndr, HIT_BOOT_ANDROID);
        DrawFluentButton(g_mainRT, btnAndr, L"重启到 Android", true, IsHovered(HIT_BOOT_ANDROID),
                         brAccent, brAccHov, brAccTxt, brCtrl, brCtrlHov, brBorder, brText);
    }

    if (!g_statusNote.empty()) {
        g_mainRT->DrawTextW(g_statusNote.c_str(), (UINT32)g_statusNote.size(), g_fmtCaption,
                            D2D1::RectF(cx, paneRc.bottom - 26, cx + cw, paneRc.bottom - 8), brMuted);
    }

    brText->Release(); brSub->Release(); brMuted->Release(); brLayer->Release(); brCard->Release();
    brCardSec->Release(); brCtrl->Release(); brCtrlHov->Release(); brBorder->Release(); brDiv->Release();
    brNavSel->Release(); brNavHov->Release(); brTrack->Release(); brAccent->Release(); brAccHov->Release();
    brAccTxt->Release(); brSuccess->Release(); brAmber->Release(); brDanger->Release(); brKeycap->Release();
    brKnobOn->Release();

    HRESULT hr = g_mainRT->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        g_mainRT->Release();
        g_mainRT = nullptr;
    }
}

// ============================================================================
// Interactions
// ============================================================================

static void UpdateEyeSlider(float dipX) {
    for (const auto &h : g_hits) {
        if (h.id == HIT_SLIDER_EYE) {
            float t = std::clamp((dipX - h.rect.left) / std::max(1.0f, h.rect.right - h.rect.left), 0.0f, 1.0f);
            g_cfg.eyeCareKelvin = ((int)(6500.0f - t * 3000.0f) / 100) * 100;
            g_cfg.eyeCareEnabled = true;
            ApplyEyeCare(true, g_cfg.eyeCareKelvin);
            SaveConfig();
            InvalidateRect(g_hwndMain, nullptr, FALSE);
            break;
        }
    }
}

static void CyclePenActionSlot(int slot, int delta) {
    int *target = nullptr;
    switch (slot) {
        case 0: target = &g_cfg.pen.actProSqueeze;   break;
        case 1: target = &g_cfg.pen.actProDoubleTap; break;
        case 2: target = &g_cfg.pen.actProSlideUp;   break;
        case 3: target = &g_cfg.pen.actProSlideDown; break;
        case 4: target = &g_cfg.pen.actM80pFocus;    break;
        case 5: target = &g_cfg.pen.actM80pShot;     break;
        case 6: target = &g_cfg.pen.actM80pWrite;    break;
        default: return;
    }
    *target = (*target + delta + 18) % 18;
    SavePenConfig(false);
    g_statusNote = std::wstring(L"手写笔映射已保存 → ") + PenActionName(*target);
}

static void HandleClick(int id, int param, float dipX, bool rightClick = false) {
    switch (id) {
        case HIT_NAV_OVERVIEW: g_page = 0; g_captureMode = 0; break;
        case HIT_NAV_PEN:      g_page = 1; g_captureMode = 0; break;
        case HIT_NAV_REMAP:    g_page = 2; break;
        case HIT_NAV_EXTRAS:   g_page = 3; g_captureMode = 0; break;

        case HIT_CHG_SPEED: {
            static const wchar_t *kLbl[3] = { L"已切换：低温慢充", L"已切换：原厂智能快充", L"已切换：极速快充" };
            if (param >= 0 && param <= 2) {
                g_cfg.chgSpeedMode = param;
                bool ok = ApplyBatteryPolicyToDriver(g_cfg.chgSpeedMode, g_cfg.chgLimitPct);
                ShowOsd(OSD_ACTION, ok ? kLbl[param] : L"请更新 uke_battery 驱动", ok && param == 0, ok && param == 2, 1800);
                g_statusNote = ok ? kLbl[param] : L"写入 \\\\.\\UkeBattery 失败";
            }
            break;
        }
        case HIT_CHG_LIMIT: {
            g_cfg.chgLimitPct = param;
            bool ok = ApplyBatteryPolicyToDriver(g_cfg.chgSpeedMode, g_cfg.chgLimitPct);
            wchar_t msg[48];
            if (param > 0) swprintf_s(msg, L"充电上限已设为 %d%%", param);
            else wcscpy_s(msg, L"已关闭充电上限（100% 充满）");
            ShowOsd(OSD_ACTION, ok ? msg : L"写入电池策略失败", ok, false, 1800);
            g_statusNote = ok ? msg : L"写入 \\\\.\\UkeBattery 失败";
            break;
        }

        case HIT_PEN_FIND:
            SignalNamedEvent(L"Local\\UkePenFindTrigger");
            ShowOsd(OSD_ACTION, L"已下发查找触控笔振动 (60)", true, false, 1800);
            g_statusNote = L"已向 Focus Pen Pro 发送 FE11 60 01 01 查找振动指令";
            break;
        case HIT_PEN_SQUEEZE:
            if (param == 0) {
                g_cfg.pen.squeezeEnable = false;
            } else {
                g_cfg.pen.squeezeEnable = true;
                g_cfg.pen.squeezeLevel = std::clamp(param - 1, 0, 4);
            }
            SavePenConfig(false);
            ShowOsd(OSD_ACTION, param == 0 ? L"轻捏手势已关闭" : L"轻捏灵敏度已下发 (5C)", false, false, 1500);
            g_statusNote = L"已同步 FE11 5C 轻捏压力阈值到 Focus Pen Pro";
            break;
        case HIT_PEN_HAPTIC:
            g_cfg.pen.hapticLevel = std::clamp(param, 0, 5);
            SavePenConfig(param > 0);
            ShowOsd(OSD_ACTION, param == 0 ? L"触觉反馈已关闭" : L"触觉强度已更新并试振", false, false, 1500);
            g_statusNote = L"已同步 FE11 5A 触觉强度并触发 5E 预览振动";
            break;
        case HIT_PEN_TEXTURE:
            g_cfg.pen.writeTexture = std::clamp(param, 0, 4);
            SavePenConfig(false);
            ShowOsd(OSD_ACTION, param == 0 ? L"书写质感马达已关闭" : L"书写质感已下发 (59)", false, false, 1500);
            g_statusNote = L"已同步 FE11 59 书写马达质感";
            break;
        case HIT_PEN_DBLTAP:
            g_cfg.pen.doubleTapEnable = !g_cfg.pen.doubleTapEnable;
            SavePenConfig(false);
            ShowOsd(OSD_ACTION, g_cfg.pen.doubleTapEnable ? L"双击手势已开启 (5F)" : L"双击手势已关闭 (5F)", false, false, 1500);
            break;
        case HIT_PEN_SLIDE:
            g_cfg.pen.slideEnable = !g_cfg.pen.slideEnable;
            SavePenConfig(false);
            ShowOsd(OSD_ACTION, g_cfg.pen.slideEnable ? L"上下滑手势已开启 (63)" : L"上下滑手势已关闭 (63)", false, false, 1500);
            break;
        case HIT_PEN_MAP_EN:
            g_cfg.pen.mappingEnabled = !g_cfg.pen.mappingEnabled;
            SavePenConfig(false);
            ShowOsd(OSD_ACTION, g_cfg.pen.mappingEnabled ? L"已启用手写笔快捷键映射" : L"已暂停手写笔快捷键映射", false, false, 1500);
            break;
        case HIT_PEN_ACT:
            CyclePenActionSlot(param, rightClick ? -1 : 1);
            break;

        case HIT_DEMO_OSD:
            TriggerDemoFastChargeOsd();
            break;
        case HIT_TOGGLE_OSD:
            g_cfg.osdEnabled = !g_cfg.osdEnabled;
            SaveConfig();
            break;
        case HIT_RESTART_POGO:
            RestartPogoKeyboard();
            ShowOsd(OSD_ACTION, L"正在重启 Pogo 键盘", false, false, 2000);
            g_statusNote = L"已触发 Pogo 键盘重新初始化";
            break;

        case HIT_TOGGLE_REMAP:
            g_cfg.remapEnabled = !g_cfg.remapEnabled;
            SyncKbdHotkeyOwnership(g_cfg.remapEnabled);
            SaveConfig();
            ShowOsd(OSD_ACTION, g_cfg.remapEnabled ? L"已开启键盘映射" : L"已暂停键盘映射", false, false, 1600);
            break;
        case HIT_CAP_SRC:
            g_rebindRuleIdx = -1;
            g_captureMode = (g_captureMode == 1) ? 0 : 1;
            break;
        case HIT_CAP_DST:
            g_rebindRuleIdx = -1;
            g_captureMode = (g_captureMode == 2) ? 0 : 2;
            break;
        case HIT_RULE_REBIND:
            if (param >= 0 && param < (int)g_cfg.rules.size()) {
                if (g_captureMode == 3 && g_rebindRuleIdx == param) {
                    g_captureMode = 0;
                    g_rebindRuleIdx = -1;
                } else {
                    g_captureMode = 3;
                    g_rebindRuleIdx = param;
                    g_statusNote = L"请按下新的按键或组合键（Esc 取消）";
                }
            }
            break;
        case HIT_ACT_CYCLE: g_editActType = (g_editActType + 1) % REMAP_ACTION_COUNT; break;
        case HIT_ADD_RULE:
            if (g_editSrcVk != 0 && (g_editActType != REMAP_KEY || g_editDstVk != 0)) {
                g_cfg.rules.push_back({ g_editSrcVk, g_editActType, g_editDstVk, true });
                SaveConfig();
                g_statusNote = L"已添加键盘映射规则";
            }
            break;
        case HIT_PRESET_CAPS:
            g_cfg.rules.push_back({ VK_CAPITAL, REMAP_KEY, VK_ESCAPE, true });
            SaveConfig();
            g_statusNote = L"已添加预设：CapsLock → Esc";
            break;
        case HIT_PRESET_SHOT:
            g_cfg.rules.push_back({ VK_SNAPSHOT, REMAP_SCREENSHOT, 0, true });
            SaveConfig();
            g_statusNote = L"已添加预设：PrtSc → 区域截屏";
            break;
        case HIT_RULE_TOGGLE:
            if (param >= 0 && param < (int)g_cfg.rules.size()) {
                g_cfg.rules[param].enabled = !g_cfg.rules[param].enabled;
                SaveConfig();
            }
            break;
        case HIT_RULE_DELETE:
            if (param >= 0 && param < (int)g_cfg.rules.size()) {
                g_cfg.rules.erase(g_cfg.rules.begin() + param);
                SaveConfig();
            }
            break;

        case HIT_TOGGLE_EYE:
            g_cfg.eyeCareEnabled = !g_cfg.eyeCareEnabled;
            ApplyEyeCare(g_cfg.eyeCareEnabled, g_cfg.eyeCareKelvin);
            SaveConfig();
            ShowOsd(OSD_ACTION, g_cfg.eyeCareEnabled ? L"护眼模式已开启" : L"护眼模式已关闭",
                    false, g_cfg.eyeCareEnabled, 1800);
            break;
        case HIT_SLIDER_EYE:
            g_draggingEye = true;
            SetCapture(g_hwndMain);
            UpdateEyeSlider(dipX);
            break;
        case HIT_ROTATE: {
            static const DWORD kOris[4] = { DMDO_DEFAULT, DMDO_90, DMDO_180, DMDO_270 };
            static const wchar_t *kLbl[4] = { L"已切至横屏 0°", L"已切至竖屏 90°", L"已切至倒置 180°", L"已切至竖屏 270°" };
            if (param >= 0 && param < 4) {
                bool ok = ApplyScreenOrientation(kOris[param]);
                ShowOsd(OSD_ACTION, ok ? kLbl[param] : L"旋转未生效", false, false, 1600);
            }
            break;
        }
        case HIT_POWER_MODE: {
            static const wchar_t *kPm[3] = { L"省电续航模式", L"日常均衡模式", L"性能释放模式" };
            if (param >= 0 && param < 3) {
                g_cfg.powerMode = param;
                ApplyPowerMode(param);
                SaveConfig();
                ShowOsd(OSD_ACTION, kPm[param], param == 0, param == 2, 1700);
            }
            break;
        }
        case HIT_TOGGLE_AWAKE:
            g_cfg.keepAwake = !g_cfg.keepAwake;
            ApplyKeepAwake(g_cfg.keepAwake);
            SaveConfig();
            ShowOsd(OSD_ACTION, g_cfg.keepAwake ? L"屏幕常亮已开启" : L"屏幕常亮已关闭", false, false, 1600);
            break;
        case HIT_TOGGLE_AUTO:
            g_cfg.autoStart = !g_cfg.autoStart;
            SaveConfig();
            break;
        case HIT_IR_TEST: {
            bool ok = SendIrNecTest(0x00, 0x0C);
            ShowOsd(OSD_ACTION, ok ? L"红外测试码已发射" : L"未检测到红外设备", ok, false, 1800);
            g_statusNote = ok ? L"红外 NEC (0x00 / 0x0C) 发射成功" : L"打开 \\\\.\\UkeIr 失败";
            break;
        }
        case HIT_BOOT_ANDROID: {
            LaunchRebootToAndroid(g_hwndMain);
            break;
        }
        default: break;
    }
    InvalidateRect(g_hwndMain, nullptr, FALSE);
}

// ============================================================================
// Window Procedures
// ============================================================================

static void ApplyWindowFluentBackdrop(HWND hwnd) {
    BOOL dark = g_pal.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DWORD backdrop = DWMSBT_MAINWINDOW;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    MARGINS m = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &m);
}

static void ShowTrayMenu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_OPEN,     L"打开 Xiaomi Pad 7 Hub");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_DEMO_OSD, L"预览充电胶囊");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING | (g_cfg.eyeCareEnabled ? MF_CHECKED : 0), ID_TRAY_EYECARE, L"护眼模式");
    AppendMenuW(hMenu, MF_STRING | (g_cfg.keepAwake ? MF_CHECKED : 0),      ID_TRAY_AWAKE,   L"屏幕常亮");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_BOOT_ANDR, L"重启到 Android (槽位 A)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT,     L"退出");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            ApplyWindowFluentBackdrop(hwnd);
            return 0;

        case WM_SIZE:
            if (g_mainRT) {
                D2D1_SIZE_U sz = D2D1::SizeU((UINT32)std::max(1, (int)LOWORD(lParam)),
                                             (UINT32)std::max(1, (int)HIWORD(lParam)));
                g_mainRT->Resize(sz);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_SETTINGCHANGE:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            g_pal = BuildPalette();
            ApplyWindowFluentBackdrop(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (g_hoverId != HIT_NONE) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            RenderMainWindow();
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            float scale = GetDpiScale(hwnd);
            float dx = GET_X_LPARAM(lParam) / scale;
            float dy = GET_Y_LPARAM(lParam) / scale;
            if (g_draggingEye) { UpdateEyeSlider(dx); return 0; }
            int nh = HIT_NONE, np = 0;
            for (const auto &h : g_hits) {
                if (dx >= h.rect.left && dx <= h.rect.right && dy >= h.rect.top && dy <= h.rect.bottom) {
                    nh = h.id; np = h.param; break;
                }
            }
            if (nh != g_hoverId || np != g_hoverParam) {
                g_hoverId = nh; g_hoverParam = np;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            float scale = GetDpiScale(hwnd);
            float dx = GET_X_LPARAM(lParam) / scale;
            float dy = GET_Y_LPARAM(lParam) / scale;
            for (const auto &h : g_hits) {
                if (dx >= h.rect.left && dx <= h.rect.right && dy >= h.rect.top && dy <= h.rect.bottom) {
                    HandleClick(h.id, h.param, dx, false);
                    return 0;
                }
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            float scale = GetDpiScale(hwnd);
            float dx = GET_X_LPARAM(lParam) / scale;
            float dy = GET_Y_LPARAM(lParam) / scale;
            for (const auto &h : g_hits) {
                if (dx >= h.rect.left && dx <= h.rect.right && dy >= h.rect.top && dy <= h.rect.bottom) {
                    if (h.id == HIT_PEN_ACT) {
                        HandleClick(h.id, h.param, dx, true);
                    }
                    return 0;
                }
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (g_draggingEye) { g_draggingEye = false; ReleaseCapture(); }
            return 0;

        case WM_REMAP_CAPTURED:
            if (wParam == 1) {
                g_editSrcVk = (uint32_t)lParam;
            } else if (wParam == 2) {
                g_editDstVk = (uint32_t)lParam;
            } else if (wParam == 3 && g_rebindRuleIdx >= 0 && g_rebindRuleIdx < (int)g_cfg.rules.size()) {
                g_cfg.rules[g_rebindRuleIdx].srcVk = (uint32_t)lParam;
                SaveConfig();
                g_statusNote = L"已更新快捷键：" + KeyComboToName((uint32_t)lParam);
                g_rebindRuleIdx = -1;
            } else {
                g_rebindRuleIdx = -1;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_KBD_BACKLIGHT_STEP: {
            uint32_t btnMask = (uint32_t)wParam;
            if (TriggerKbdBacklight(btnMask)) {
                ShowOsd(OSD_ACTION, (btnMask == UKE_KBD_BL_BTN_INC) ? L"键盘背光调亮" : L"键盘背光调暗",
                        false, false, 1100);
            }
            return 0;
        }

        case WM_TIMER:
            if (wParam == TIMER_TELEMETRY) {
                if (g_cfg.remapEnabled && g_kbdCtlHandle == INVALID_HANDLE_VALUE) {
                    SyncKbdHotkeyOwnership(true);
                }
                PollTelemetry();
                CheckChargingOsdTransitions();
                if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wParam == TIMER_OSD_ANIM) {
                StepOsdAnimation();
            } else if (wParam == TIMER_DEMO_MORPH) {
                KillTimer(hwnd, TIMER_DEMO_MORPH);
                int w = g_tel.displayFastW >= 15 ? g_tel.displayFastW : 45;
                wchar_t label[32];
                swprintf_s(label, L"%dW 快充", w);
                ShowOsd(OSD_FASTCHG, label, false, true, 2600, true);
            }
            return 0;

        case WM_TRAYICON:
            if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd, SW_SHOW);
                ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
            } else if (lParam == WM_RBUTTONUP) {
                ShowTrayMenu(hwnd);
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case ID_TRAY_OPEN:
                    ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); SetForegroundWindow(hwnd); break;
                case ID_TRAY_DEMO_OSD: TriggerDemoFastChargeOsd(); break;
                case ID_TRAY_EYECARE:   HandleClick(HIT_TOGGLE_EYE, 0, 0); break;
                case ID_TRAY_AWAKE:     HandleClick(HIT_TOGGLE_AWAKE, 0, 0); break;
                case ID_TRAY_BOOT_ANDR: HandleClick(HIT_BOOT_ANDROID, 0, 0); break;
                case ID_TRAY_EXIT:      DestroyWindow(hwnd); break;
            }
            return 0;

        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;

        case WM_DESTROY:
            SyncKbdHotkeyOwnership(false);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            ApplyEyeCare(false, 6500);
            ApplyKeepAwake(false);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK OsdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// Graphics Init & Entry Point
// ============================================================================

static bool InitGraphics() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2dFactory))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown **>(&g_dwFactory)))) return false;

    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND
    );
    g_d2dFactory->CreateStrokeStyle(sp, nullptr, 0, &g_roundCap);

    D2D1_RENDER_TARGET_PROPERTIES dcProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)
    );
    if (FAILED(g_d2dFactory->CreateDCRenderTarget(&dcProps, &g_osdRT))) return false;

    auto mkFmt = [&](const wchar_t *font, DWRITE_FONT_WEIGHT w, float sz, IDWriteTextFormat **out, bool center = false) {
        g_dwFactory->CreateTextFormat(font, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", out);
        if (*out) {
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (center) (*out)->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    };
    const wchar_t *kFont = L"Microsoft YaHei UI";
    const wchar_t *kIcon = L"Segoe Fluent Icons";
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 26.0f, &g_fmtTitle);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 16.0f, &g_fmtSection);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_NORMAL,    13.5f, &g_fmtBody);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f, &g_fmtBodySemi);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_NORMAL,    11.5f, &g_fmtCaption);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 24.0f, &g_fmtHeroNum);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 20.0f, &g_fmtTileVal);
    mkFmt(kIcon, DWRITE_FONT_WEIGHT_NORMAL,    18.0f, &g_fmtIcon,   true);
    mkFmt(kIcon, DWRITE_FONT_WEIGHT_NORMAL,    15.0f, &g_fmtIconSm, true);
    mkFmt(kFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.5f, &g_fmtOsd);
    return true;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\UkePad7HubSingleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(L"UkePadHubMainClass", nullptr)) {
            ShowWindow(existing, SW_SHOW);
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return 0;
    }

    g_hInst = hInstance;
    g_pal   = BuildPalette();
    LoadConfig();
    LoadPenConfig();
    SyncKbdHotkeyOwnership(g_cfg.remapEnabled);
    SyncBatteryPolicyFromDriver();
    PollTelemetry();
    if (g_cfg.eyeCareEnabled) ApplyEyeCare(true, g_cfg.eyeCareKelvin);
    if (g_cfg.keepAwake)      ApplyKeepAwake(true);

    if (!InitGraphics()) return 1;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"UkePadHubMainClass";
    RegisterClassExW(&wc);

    WNDCLASSEXW wcOsd{};
    wcOsd.cbSize        = sizeof(wcOsd);
    wcOsd.lpfnWndProc   = OsdWndProc;
    wcOsd.hInstance     = hInstance;
    wcOsd.lpszClassName = L"UkePadHubOsdClass";
    RegisterClassExW(&wcOsd);

    float scale = GetDpiScale(nullptr);
    int winW = (int)(920.0f * scale);
    int winH = (int)(665.0f * scale);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    g_hwndMain = CreateWindowExW(
        0, L"UkePadHubMainClass", L"Xiaomi Pad 7 Hub",
        WS_OVERLAPPEDWINDOW, sx, sy, winW, winH,
        nullptr, nullptr, hInstance, nullptr
    );
    g_hwndOsd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"UkePadHubOsdClass", L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, hInstance, nullptr
    );

    g_nid.cbSize           = sizeof(g_nid);
    g_nid.hWnd             = g_hwndMain;
    g_nid.uID              = 1;
    g_nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon            = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"Xiaomi Pad 7 Hub");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    g_kbdHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInstance, 0);
    SetTimer(g_hwndMain, TIMER_TELEMETRY, 800, nullptr);

    bool startMinimized = (lpCmdLine && wcsstr(lpCmdLine, L"--minimized") != nullptr);
    if (!startMinimized) {
        ShowWindow(g_hwndMain, nCmdShow);
        UpdateWindow(g_hwndMain);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_kbdHook) UnhookWindowsHookEx(g_kbdHook);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}
