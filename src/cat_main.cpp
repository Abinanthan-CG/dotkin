#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "creature_roster.hpp"            // before windows.h, which turns the words near and far into nothing

#include <memory>
#include <array>
#include <windows.h>
#include <dwmapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#pragma comment(lib, "wtsapi32.lib")
#include "island_window.hpp"
#include <shellscalingapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "mouse_hook.hpp"
#include "toast_hud.hpp"
#include "touchpad_input.hpp"

#ifndef OCR_NORMAL
#define OCR_NORMAL 32512
#endif

#ifndef CURSOR_CREATION_SCALING_NONE
#define CURSOR_CREATION_SCALING_NONE 0x0001
#endif

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace {

constexpr int kBaseOverlaySize = 240;
constexpr int kMaxOverlaySize = 512;
constexpr float kAnchorYRatio = 158.0f / 240.0f;
constexpr int kDotSize = 32;
constexpr int kDotHotspot = 16;

constexpr int kHotkeyTogglePause = 2;
constexpr int kHotkeyPanicExit = 3;
constexpr int kHotkeyToggleCapture = 5;

constexpr UINT kMsgTray = WM_APP + 10;
constexpr UINT kMsgPingExisting = WM_APP + 11;
constexpr UINT kMsgHookInput = WM_APP + 12;
constexpr UINT kTrayId = 1;

constexpr wchar_t kSingleInstanceMutex[] = L"Local\\Dotkin_SingleInstance_Mutex";
constexpr wchar_t kOverlayClassName[] = L"DotkinLiveOverlay";
constexpr wchar_t kRunRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Dotkin";

constexpr UINT kCmdPtrClassic = 1040;
constexpr UINT kCmdPtrMinimal = 1041;
constexpr UINT kCmdPtrCrosshair = 1042;
constexpr UINT kCmdPtrArrow = 1043;
constexpr UINT kCmdSizeSmall = 1010;
constexpr UINT kCmdSizeMedium = 1011;
constexpr UINT kCmdSizeLarge = 1012;
constexpr UINT kCmdHideOnType = 1015;
constexpr UINT kCmdPauseFullscreen = 1016;
constexpr UINT kCmdHideFromCapture = 1026;
constexpr UINT kCmdStartWithWindows = 1017;
constexpr UINT kCmdPauseCurrentApp = 1018;
constexpr UINT kCmdClearPausedApps = 1019;
constexpr UINT kCmdOpenDataFolder = 1025;
constexpr UINT kCmdPause = 1020;
constexpr UINT kCmdExit = 1099;
constexpr UINT kCmdIsland = 1001;
constexpr UINT kCmdCast = 1100;   // and one more for every other animal
constexpr UINT kCmdWear = 1200;   // plus the number in kWardrobe
constexpr UINT kCmdColour = 1300; // plus the number of the colour set

std::atomic<bool> g_running{true};
std::atomic<bool> g_paused{false};
std::atomic<bool> g_hideOnType{true};
std::atomic<bool> g_pauseFullscreen{true};
std::atomic<bool> g_hideFromCapture{false};
std::atomic<bool> g_typingHidden{false};
std::atomic<bool> g_cursorSwapped{false};
std::atomic<bool> g_displayChanged{false};
std::atomic<bool> g_powerResumed{false};
bool g_locked = false;   // the screen is locked: nobody sees it
std::atomic<int> g_pointerStyle{0};     // 0=Classic Dot, 1=Minimal Dot, 2=Crosshair, 3=Native Arrow
std::atomic<int> g_sizePreset{1};       // 0=Small(0.50), 1=Medium(0.65), 2=Large(0.82)
std::atomic<uint32_t> g_lastRawMouseTick{0};
DWORD g_lastTouchpadScrollTick = 0;
bool g_hasTouchpadScroll = false;
DWORD g_lastPhysicalWheelTick = 0;
bool g_hasPhysicalWheel = false;
bool g_nonIslandPaused = false;
bool g_islandDragHeld = false;
bool g_wasIslandPaused = false;
bool g_needFreshRender = false;
bool g_catLeftHeld = false;
DWORD g_lastLeftDownTick = 0;

POINT g_typingHidePt{0, 0};
HANDLE g_guardPipe = INVALID_HANDLE_VALUE;
HWND g_hwnd = nullptr;
UINT g_msgTaskbarCreated = 0;
NOTIFYICONDATAW g_nid{};
HICON g_trayIcon = nullptr;
std::wstring g_dataDir;
std::wstring g_logPath;
std::wstring g_settingsPath;
std::wstring g_lastForegroundApp;
std::set<std::wstring> g_pausedApps;
// Everybody in the roster; each is made when it is needed for the first time.
constexpr int kCastCount = cat::creature::kRosterCount;
std::array<std::unique_ptr<cat::creature::OnScreen>, kCastCount> g_cast;
// How each one is dressed: numbers in kWardrobe (-1 = nothing) and in its colour sets (0 = its own).
struct Dressing {
    std::array<int, cat::creature::kPlaces> wear{-1, -1, -1};
    int colour = 0;
};
std::array<Dressing, kCastCount> g_dressing;
void Dress(int n) {
    if (auto& who = g_cast[static_cast<size_t>(n)]) {
        who->Wear(g_dressing[static_cast<size_t>(n)].wear);
        who->Colour(g_dressing[static_cast<size_t>(n)].colour);
    }
}
cat::creature::OnScreen* CastMember(int n) {
    auto& who = g_cast[static_cast<size_t>(n)];
    if (!who) {
        who.reset(cat::creature::kRoster[n].make(static_cast<int>(GetTickCount64() & 0xFFFF)));
        Dress(n);
    }
    return who.get();
}
std::wstring CastName(int n) {   // the names in the roster are plain letters
    const std::string name = cat::creature::kRoster[n].name;
    return std::wstring(name.begin(), name.end());
}
int g_castMember = 0;
cat::creature::OnScreen* g_cat = CastMember(0);   // whoever is the cursor now
cat::MouseInputHook g_mouseHook;
cat::TouchpadScrollDetector g_touchpad;
cat::ToastHud g_toast;

void LogLine(const std::string& line) {
    OutputDebugStringA((line + "\n").c_str());
    if (g_logPath.empty()) return;
    std::ofstream out(g_logPath, std::ios::app);
    if (out) out << line << "\n";
}

std::wstring GetExePath() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::wstring(buf, n);
}

std::wstring GetExeDirectory() {
    std::wstring path = GetExePath();
    size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? L"." : path.substr(0, slash);
}

std::wstring ResolveDataDir() {
    wchar_t localAppData[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::wstring dir = std::wstring(localAppData, len) + L"\\Dotkin";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    return GetExeDirectory();
}

std::wstring ToLowerAscii(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

cat::island::Window g_island;
bool g_onboarded = false;   // the island has shown people around once
std::vector<std::pair<std::string, std::string>> g_preservedSettings;   // retired/unknown keys kept across saves
bool IsStartWithWindowsEnabled();
bool ApplySetting(const std::string& key, const std::string& val);

// The settings as settings.ini holds them. The island page speaks in the same lines.
std::string SettingsText() {
    std::ostringstream out;
    out << "animal=" << cat::creature::kRoster[g_castMember].key << "\n";
    out << "pointer=" << std::clamp(g_pointerStyle.load(), 0, 3) << "\n";
    out << "size=" << std::clamp(g_sizePreset.load(), 0, 2) << "\n";
    out << "ghost_on_type=" << (g_hideOnType.load() ? 1 : 0) << "\n";
    out << "pause_fullscreen=" << (g_pauseFullscreen.load() ? 1 : 0) << "\n";
    out << "hide_from_capture=" << (g_hideFromCapture.load() ? 1 : 0) << "\n";
    for (int i = 0; i < kCastCount; ++i) {
        const auto& kind = cat::creature::kRoster[i];
        const Dressing& d = g_dressing[static_cast<size_t>(i)];
        std::string worn;
        for (int item : d.wear) {
            if (item < 0) continue;
            if (!worn.empty()) worn += ',';
            worn += cat::creature::kWardrobe[static_cast<size_t>(item)].key;
        }
        if (!worn.empty()) out << "wear." << kind.key << "=" << worn << "\n";
        if (d.colour > 0 && d.colour < kind.colourCount) out << "colour." << kind.key << "=" << kind.colours[d.colour].key << "\n";
    }
    out << "onboarded=" << (g_onboarded ? 1 : 0) << "\n";
    out << "paused_apps=";
    bool first = true;
    for (const auto& app : g_pausedApps) {
        if (!first) out << ',';
        out << WideToUtf8(app);
        first = false;
    }
    out << "\n";
    return out.str();
}

void TellIsland() {
    if (!g_island.hwnd.load()) return;
    g_island.Say(SettingsText() + "paused=" + (g_paused.load() ? "1" : "0") + "\nstart_with_windows=" + (IsStartWithWindowsEnabled() ? "1" : "0") + "\n");
}

void SaveSettings() {
    if (g_settingsPath.empty()) return;
    std::ofstream out(g_settingsPath, std::ios::trunc);
    if (!out) return;
    out << SettingsText();
    for (const auto& [k, v] : g_preservedSettings) {
        out << k << "=" << v << "\n";
    }
    out.close();
    TellIsland();
}

void LoadSettings() {
    if (g_settingsPath.empty()) return;
    std::ifstream in(g_settingsPath);
    if (!in) return;
    g_preservedSettings.clear();
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = TrimAscii(line.substr(0, eq));
        const std::string val = TrimAscii(line.substr(eq + 1));
        if (key.empty()) continue;
        if (!ApplySetting(key, val)) {
            auto it = std::find_if(g_preservedSettings.begin(), g_preservedSettings.end(),
                                   [&](const auto& kv) { return kv.first == key; });
            if (it != g_preservedSettings.end()) it->second = val;
            else g_preservedSettings.emplace_back(key, val);
        }
    }
}

bool ApplySetting(const std::string& key, const std::string& val) {
        if (key == "onboarded") {
            g_onboarded = val == "1";
            return true;
        } else if (key == "animal") {
            for (int i = 0; i < kCastCount; ++i) if (val == cat::creature::kRoster[i].key) g_castMember = i;
            g_cat = CastMember(g_castMember);
            return true;
        } else if (key.rfind("wear.", 0) == 0 || key.rfind("colour.", 0) == 0) {
            const bool wear = key[0] == 'w';
            const std::string pet = key.substr(wear ? 5 : 7);
            for (int i = 0; i < kCastCount; ++i) {
                const auto& kind = cat::creature::kRoster[i];
                if (pet != kind.key) continue;
                Dressing& d = g_dressing[static_cast<size_t>(i)];
                if (wear) {
                    d.wear = {-1, -1, -1};
                    std::stringstream ss(val);
                    std::string item;
                    while (std::getline(ss, item, ',')) {
                        const std::string name = TrimAscii(item);
                        for (int n = 0; n < static_cast<int>(cat::creature::kWardrobe.size()); ++n) {
                            const auto& it = cat::creature::kWardrobe[static_cast<size_t>(n)];
                            if (name == it.key) d.wear[static_cast<size_t>(it.place)] = n;
                        }
                    }
                } else {
                    for (int n = 0; n < kind.colourCount; ++n) if (val == kind.colours[n].key) d.colour = n;
                }
                Dress(i);
                return true;
            }
            return false;
        } else if (key == "pointer") {
            if (val == "1") g_pointerStyle.store(1);
            else if (val == "2") g_pointerStyle.store(2);
            else if (val == "3") g_pointerStyle.store(3);
            else g_pointerStyle.store(0);
            return true;
        } else if (key == "size") {
            if (val == "0") g_sizePreset.store(0);
            else if (val == "2") g_sizePreset.store(2);
            else g_sizePreset.store(1);
            return true;
        } else if (key == "ghost_on_type") {
            g_hideOnType.store(val != "0");
            return true;
        } else if (key == "pause_fullscreen") {
            g_pauseFullscreen.store(val != "0");
            return true;
        } else if (key == "hide_from_capture") {
            g_hideFromCapture.store(val == "1");
            return true;
        } else if (key == "paused_apps") {
            g_pausedApps.clear();
            std::stringstream ss(val);
            std::string item;
            while (std::getline(ss, item, ',')) {
                std::string t = TrimAscii(item);
                if (!t.empty()) {
                    g_pausedApps.insert(ToLowerAscii(Utf8ToWide(t)));
                }
            }
            return true;
        }
        return false;
}

bool IsStartWithWindowsEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = 0;
    LONG rc = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &cb);
    RegCloseKey(hKey);
    return (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cb > sizeof(wchar_t));
}

bool SetStartWithWindows(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG rc = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + GetExePath() + L"\"";
        rc = RegSetValueExW(
            hKey, kRunValueName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(hKey, kRunValueName);
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

int DesiredOverlaySize(float baseScale) {
    int raw = static_cast<int>(std::ceil(std::max(static_cast<float>(kBaseOverlaySize), baseScale * 300.0f)));
    int aligned = ((raw + 31) / 32) * 32;
    return std::clamp(aligned, kBaseOverlaySize, kMaxOverlaySize);
}

struct OverlaySurface {
    HDC hdcScreen = nullptr;
    HDC hdcMem = nullptr;
    HBITMAP hDib = nullptr;
    HGDIOBJ hOldBmp = nullptr;
    uint32_t* pixels = nullptr;
    int size = 0;
    int anchorX = 0;
    int anchorY = 0;
    RECT used{};   // where the last picture has something in it

    bool Init() {
        hdcScreen = GetDC(nullptr);
        if (!hdcScreen) return false;
        hdcMem = CreateCompatibleDC(hdcScreen);
        return hdcMem != nullptr;
    }

    bool Resize(int newSize) {
        if (newSize == size && hDib && pixels) return true;
        if (!hdcScreen || !hdcMem) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = newSize;
        bmi.bmiHeader.biHeight = -newSize;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP nextDib = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!nextDib || !bits) {
            if (nextDib) DeleteObject(nextDib);
            return false;
        }

        HGDIOBJ prev = SelectObject(hdcMem, nextDib);
        if (!hOldBmp) hOldBmp = prev;
        if (hDib) DeleteObject(hDib);

        hDib = nextDib;
        pixels = static_cast<uint32_t*>(bits);
        size = newSize;
        used = {};
        anchorX = newSize / 2;
        anchorY = static_cast<int>(std::lround(static_cast<float>(newSize) * kAnchorYRatio));
        return true;
    }

    void Clear() {
        for (LONG y = used.top; y < used.bottom; ++y) {
            std::memset(pixels + static_cast<size_t>(y) * size + used.left, 0, static_cast<size_t>(used.right - used.left) * sizeof(uint32_t));
        }
    }

    // Finds out where the new picture has something in it. Gives back the part that has changed since the last one.
    RECT Measure() {
        RECT now{size, size, 0, 0};
        for (int y = 0; y < size; ++y) {
            const uint32_t* row = pixels + static_cast<size_t>(y) * size;
            int a = 0, b = size;
            const auto empty = [&](int x) {   // four pixels at once
                return _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x)), _mm_setzero_si128())) == 0xFFFF;
            };
            while (a + 4 <= size && empty(a)) a += 4;
            while (a < size && row[a] == 0) ++a;
            if (a == size) continue;
            while (b - 4 > a && empty(b - 4)) b -= 4;
            while (row[b - 1] == 0) --b;
            now = {std::min<LONG>(now.left, a), std::min<LONG>(now.top, y), std::max<LONG>(now.right, b), y + 1};
        }
        if (now.right == 0) now = {};
        RECT changed = now;
        if (used.right > 0) changed = now.right > 0 ? RECT{std::min(now.left, used.left), std::min(now.top, used.top), std::max(now.right, used.right), std::max(now.bottom, used.bottom)} : used;
        used = now;
        return changed;
    }

    // Puts the picture on the screen at (x, y). changed = nullptr: all of it.
    void Show(HWND hwnd, int x, int y, uint8_t alpha, const RECT* changed) {
        POINT to{x, y}, from{0, 0};
        SIZE sz{size, size};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
        UPDATELAYEREDWINDOWINFO info{};
        info.cbSize = sizeof(info);
        info.hdcDst = hdcScreen;
        info.pptDst = &to;
        info.psize = &sz;
        info.hdcSrc = hdcMem;
        info.pptSrc = &from;
        info.pblend = &bf;
        info.dwFlags = ULW_ALPHA;
        info.prcDirty = changed;
        if (!UpdateLayeredWindowIndirect(hwnd, &info) && changed) {
            info.prcDirty = nullptr;
            UpdateLayeredWindowIndirect(hwnd, &info);
        }
    }

    void Destroy() {
        if (hdcMem) {
            if (hOldBmp) SelectObject(hdcMem, hOldBmp);
            if (hDib) DeleteObject(hDib);
            DeleteDC(hdcMem);
        }
        if (hdcScreen) ReleaseDC(nullptr, hdcScreen);
        hdcScreen = nullptr;
        hdcMem = nullptr;
        hDib = nullptr;
        hOldBmp = nullptr;
        pixels = nullptr;
        size = 0;
    }
};

// When the next picture is due.
struct Pace {
    static constexpr double kCalmMs = 1000.0 / 30.0;   // breath and tail
    static constexpr double kShare = 0.6;              // at most so much of the time goes into drawing
    double refreshMs = 1000.0 / 60.0;                  // how often the screen shows something new
    double costMs = 0.0;                               // what a picture takes on this computer
    HANDLE timer = nullptr;
    int early = 0;

    void Init() {
        timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);   // before Windows 10 1803: a little less exact
        AskScreen();
    }
    void AskScreen() {
        DWM_TIMING_INFO info{};
        info.cbSize = sizeof(info);
        if (FAILED(DwmGetCompositionTimingInfo(nullptr, &info)) || info.rateRefresh.uiNumerator == 0) return;
        const double ms = 1000.0 * info.rateRefresh.uiDenominator / info.rateRefresh.uiNumerator;
        if (ms > 1.5 && ms < 50.0) refreshMs = ms;
    }
    void Took(double ms) { costMs = costMs == 0.0 ? ms : costMs + (ms - costMs) * (ms > costMs ? 0.3 : 0.05); }
    bool Due(bool calm, double sinceMs) const {
        return sinceMs >= std::max(calm ? kCalmMs : 0.0, costMs / kShare) - 0.5 * refreshMs;
    }
    // Sleeps for so long, or until something comes in from the mouse or Windows. True if something did.
    bool Nap(double ms) {
        if (ms < 1.0) return false;
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(ms * 10000.0);
        if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            return MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(ms), QS_ALLINPUT, MWMO_INPUTAVAILABLE) != WAIT_TIMEOUT;
        }
        return MsgWaitForMultipleObjectsEx(1, &timer, static_cast<DWORD>(ms) + 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1;
    }
    // Until the screen has shown the last picture. With the monitor asleep Windows does not wait at all; then a pause does.
    void WaitForScreen() {
        LARGE_INTEGER f{}, a{}, b{};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const bool ok = SUCCEEDED(DwmFlush());
        QueryPerformanceCounter(&b);
        early = 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart) < 0.05 ? early + 1 : 0;
        if (!ok || early > 8) Sleep(8);
    }
    void Destroy() {
        if (timer) CloseHandle(timer);
        timer = nullptr;
    }
};

float BaseScaleForPreset(int preset) {
    switch (preset) {
        case 0: return 0.50f;
        case 2: return 0.82f;
        default: return 0.65f;
    }
}

float GetMonitorDpiScaleAt(POINT pt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return static_cast<float>(dpiX) / 96.0f;
    }
    return 1.0f;
}

void LogSecurityContext() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return;

    DWORD uiAccess = 0, cb = sizeof(uiAccess);
    if (GetTokenInformation(hToken, TokenUIAccess, &uiAccess, cb, &cb)) {
        LogLine("[token] TokenUIAccess = " + std::to_string(uiAccess));
    }
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenIntegrityLevel, nullptr, 0, &needed);
    if (needed > 0) {
        std::vector<uint8_t> buf(needed);
        if (GetTokenInformation(hToken, TokenIntegrityLevel, buf.data(), needed, &needed)) {
            auto* til = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf.data());
            PUCHAR subCount = GetSidSubAuthorityCount(til->Label.Sid);
            if (subCount && *subCount > 0) {
                DWORD rid = *GetSidSubAuthority(til->Label.Sid, static_cast<DWORD>(*subCount - 1));
                std::ostringstream oss;
                oss << "[token] IntegrityLevel = 0x" << std::hex << rid;
                LogLine(oss.str());
            }
        }
    }
    CloseHandle(hToken);
}

using GetWindowBandFn = BOOL(WINAPI*)(HWND, DWORD*);
GetWindowBandFn g_pGetWindowBand = nullptr;
DWORD g_overlayBand = 1;

void LogWindowBand(HWND hwnd) {
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    g_pGetWindowBand = hUser32
        ? reinterpret_cast<GetWindowBandFn>(GetProcAddress(hUser32, "GetWindowBand"))
        : nullptr;
    if (!g_pGetWindowBand) return;
    DWORD band = 0;
    if (g_pGetWindowBand(hwnd, &band)) {
        g_overlayBand = band;
        LogLine("[band] GetWindowBand = " + std::to_string(band) +
                (band == 2 ? " (ZBID_UIACCESS)" : band == 1 ? " (ZBID_DESKTOP)" : ""));
    }
}

// In standard (ZBID_DESKTOP) builds, right-click context menus and popup dropdowns spawn
// as new WS_EX_TOPMOST windows above our overlay without changing the foreground window.
// Re-assert HWND_TOPMOST whenever a visible same-band window sits above us, skipping
// higher Z-bands. A window that comes back again and again is only tried ten times a second, so that two programs
// do not wrestle all the time; but he never gives up, or he would stay under it until it closes.
void EnsureTopmostInBand(HWND self) {
    static HWND s_lastTriedAbove = nullptr;
    static int s_sameAboveStrikes = 0;
    static ULONGLONG s_nextTryMs = 0;

    if (!self) return;
    const DWORD selfPid = GetCurrentProcessId();
    HWND blocker = nullptr;
    int hops = 0;   // most windows above him are invisible ones, and with time they become many
    for (HWND h = GetWindow(self, GW_HWNDPREV); h && hops < 1000; h = GetWindow(h, GW_HWNDPREV), ++hops) {
        if (!IsWindowVisible(h)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == selfPid) continue;
        if (g_pGetWindowBand) {
            DWORD band = 0;
            if (g_pGetWindowBand(h, &band) && band != g_overlayBand) continue;
        }
        RECT rc{};
        if (!GetWindowRect(h, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) continue;
        blocker = h;
        break;
    }

    if (!blocker) {
        s_lastTriedAbove = nullptr;
        s_sameAboveStrikes = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (blocker != s_lastTriedAbove) {
        s_lastTriedAbove = blocker;
        s_sameAboveStrikes = 0;
    } else if (s_sameAboveStrikes >= 3 && now < s_nextTryMs) {
        return;
    }
    ++s_sameAboveStrikes;
    s_nextTryMs = now + 100;
    SetWindowPos(self, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool BuildCurrentUserMediumIlPipeSd(PSECURITY_DESCRIPTOR* outSd) {
    *outSd = nullptr;
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
    std::vector<uint8_t> buf(needed);
    bool ok = needed > 0 && GetTokenInformation(hToken, TokenUser, buf.data(), needed, &needed);
    CloseHandle(hToken);
    if (!ok) return false;
    auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(tu->User.Sid, &sidStr)) return false;
    std::wstring sddl = L"D:(A;;GRGW;;;" + std::wstring(sidStr) + L")S:(ML;;NW;;;ME)";
    LocalFree(sidStr);
    return ConvertStringSecurityDescriptorToSecurityDescriptorW(
               sddl.c_str(), SDDL_REVISION_1, outSd, nullptr) != FALSE;
}

void RestoreSystemCursorsOnly() {
    if (g_cursorSwapped.exchange(false)) {
        SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
    }
}

void RestoreSystemCursorsAndNotifyGuard() {
    RestoreSystemCursorsOnly();
    if (g_guardPipe != INVALID_HANDLE_VALUE) {
        const char cleanByte = 'C';
        OVERLAPPED writeOv{};
        writeOv.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD written = 0;
        BOOL wok = WriteFile(g_guardPipe, &cleanByte, 1, &written, &writeOv);
        if (!wok && GetLastError() == ERROR_IO_PENDING && writeOv.hEvent) {
            if (WaitForSingleObject(writeOv.hEvent, 500) == WAIT_OBJECT_0) {
                GetOverlappedResult(g_guardPipe, &writeOv, &written, FALSE);
            } else {
                CancelIo(g_guardPipe);
            }
        }
        if (writeOv.hEvent) CloseHandle(writeOv.hEvent);
        CloseHandle(g_guardPipe);
        g_guardPipe = INVALID_HANDLE_VALUE;
    }
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS*) {
    RestoreSystemCursorsOnly();
    return EXCEPTION_CONTINUE_SEARCH;
}

HCURSOR CreateDotCursor(int style) {
    using SetScalingFn = UINT(WINAPI*)(UINT);
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    auto pSetScaling = hUser32
        ? reinterpret_cast<SetScalingFn>(GetProcAddress(hUser32, "SetThreadCursorCreationScaling"))
        : nullptr;

    UINT prevScaling = 0;
    bool changedScaling = false;
    if (pSetScaling) {
        prevScaling = pSetScaling(CURSOR_CREATION_SCALING_NONE);
        changedScaling = (prevScaling != 0);
    }

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kDotSize;
    bi.bV5Height = -kDotSize;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdcScreen = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(
        hdcScreen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdcScreen);
    if (!hColor || !bits) {
        if (changedScaling && pSetScaling) pSetScaling(prevScaling);
        return nullptr;
    }

    auto* pixels = static_cast<uint32_t*>(bits);
    std::memset(pixels, 0, kDotSize * kDotSize * sizeof(uint32_t));
    constexpr int maskStride = ((kDotSize + 31) / 32) * 4;
    uint8_t maskBytes[maskStride * kDotSize];
    std::memset(maskBytes, 0xFF, sizeof(maskBytes));

    for (int y = 0; y < kDotSize; ++y) {
        for (int x = 0; x < kDotSize; ++x) {
            float dx = static_cast<float>(x) - kDotHotspot;
            float dy = static_cast<float>(y) - kDotHotspot;
            float d = cat::FastHypot(dx, dy);
            uint32_t px = 0;
            if (style == 2) {
                // Precision mini crosshair with crisp white halo and center sight dot
                float ax = std::abs(dx), ay = std::abs(dy);
                bool inArmH = (ay <= 2.0f && ax >= 2.0f && ax <= 8.5f);
                bool inArmV = (ax <= 2.0f && ay >= 2.0f && ay <= 8.5f);
                bool inCoreH = (ay <= 0.75f && ax >= 3.0f && ax <= 7.5f);
                bool inCoreV = (ax <= 0.75f && ay >= 3.0f && ay <= 7.5f);
                if (inArmH || inArmV) cat::BlendPremul(px, 246, 246, 243, 0.96f);
                if (inCoreH || inCoreV) cat::BlendPremul(px, 16, 16, 20, 1.0f);
                float centerHalo = cat::Clamp(2.2f - d, 0.0f, 1.0f);
                if (centerHalo > 0.0f) cat::BlendPremul(px, 246, 246, 243, centerHalo);
                float centerDot = cat::Clamp(1.25f - d, 0.0f, 1.0f);
                if (centerDot > 0.0f) cat::BlendPremul(px, 16, 16, 20, centerDot);
            } else if (style == 1) {
                // Minimal subtle dot
                float rim = cat::Clamp(4.7f - d, 0.0f, 1.0f);
                if (rim > 0.0f) cat::BlendPremul(px, 20, 20, 20, rim * 0.38f);
                float halo = cat::Clamp(3.9f - d, 0.0f, 1.0f);
                if (halo > 0.0f) cat::BlendPremul(px, 246, 246, 243, halo);
                float core = cat::Clamp(2.2f - d, 0.0f, 1.0f);
                if (core > 0.0f) cat::BlendPremul(px, 14, 14, 16, core);
            } else {
                // Classic dot
                float rim = cat::Clamp(6.4f - d, 0.0f, 1.0f);
                if (rim > 0.0f) cat::BlendPremul(px, 20, 20, 20, rim * 0.42f);
                float halo = cat::Clamp(5.5f - d, 0.0f, 1.0f);
                if (halo > 0.0f) cat::BlendPremul(px, 246, 246, 243, halo);
                float core = cat::Clamp(3.3f - d, 0.0f, 1.0f);
                if (core > 0.0f) cat::BlendPremul(px, 14, 14, 16, core);
            }
            pixels[y * kDotSize + x] = px;
            if (((px >> 24) & 0xFF) > 0) {
                maskBytes[y * maskStride + (x / 8)] &= static_cast<uint8_t>(~(0x80 >> (x % 8)));
            }
        }
    }

    HBITMAP hMask = CreateBitmap(kDotSize, kDotSize, 1, 1, maskBytes);
    ICONINFO ii{};
    ii.fIcon = FALSE;
    ii.xHotspot = kDotHotspot;
    ii.yHotspot = kDotHotspot;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HCURSOR hCursor = reinterpret_cast<HCURSOR>(CreateIconIndirect(&ii));
    DeleteObject(hMask);
    DeleteObject(hColor);
    if (changedScaling && pSetScaling) pSetScaling(prevScaling);
    return hCursor;
}

bool ApplyHardwareDot() {
    int style = g_pointerStyle.load();
    if (style == 3) {
        RestoreSystemCursorsOnly();
        return true;
    }
    if (g_cursorSwapped.load()) return true;
    HCURSOR hDot = CreateDotCursor(style);
    if (!hDot) return false;
    if (!SetSystemCursor(hDot, OCR_NORMAL)) {
        DestroyCursor(hDot);
        return false;
    }
    g_cursorSwapped.store(true);
    return true;
}

void ReapplyHardwarePointerStyle() {
    RestoreSystemCursorsOnly();
    if (!g_paused.load() && g_pointerStyle.load() != 3) {
        ApplyHardwareDot();
    }
}

HICON CreateTrayIcon() {
    constexpr int kSz = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kSz;
    bi.bV5Height = -kSz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) return LoadIconW(nullptr, IDI_APPLICATION);

    auto* px = static_cast<uint32_t*>(bits);
    std::memset(px, 0, kSz * kSz * sizeof(uint32_t));
    g_cat->Icon(px, kSz);

    HBITMAP hMask = CreateBitmap(kSz, kSz, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    DeleteObject(hColor);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

bool LaunchAndArmGuard() {
    DWORD pid = GetCurrentProcessId();
    ULONGLONG tick = GetTickCount64();
    std::wstring pipeName = L"\\\\.\\pipe\\dotkin-guard-" + std::to_wstring(pid) +
                            L"-" + std::to_wstring(tick);

    PSECURITY_DESCRIPTOR pSd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    SECURITY_ATTRIBUTES* pSa = nullptr;
    if (BuildCurrentUserMediumIlPipeSd(&pSd)) {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = pSd;
        sa.bInheritHandle = FALSE;
        pSa = &sa;
    }

    HANDLE hPipe = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1, 64, 64, 0, pSa);
    if (pSd) LocalFree(pSd);
    if (hPipe == INVALID_HANDLE_VALUE) return false;

    HANDLE hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED ov{};
    ov.hEvent = hEvent;
    BOOL connected = ConnectNamedPipe(hPipe, &ov);
    DWORD connErr = GetLastError();
    bool pending = false;
    if (!connected) {
        if (connErr == ERROR_IO_PENDING) pending = true;
        else if (connErr != ERROR_PIPE_CONNECTED) {
            CloseHandle(hEvent); CloseHandle(hPipe); return false;
        }
    }

    std::wstring dir = GetExeDirectory();
    std::wstring launcher = dir + L"\\dotkin-launch-guard.exe";
    std::wstring guard = dir + L"\\dotkin-guard.exe";
    std::wstring cmd = L"\"" + launcher + L"\" \"" + guard + L"\" \"" + pipeName + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(launcher.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(hEvent); CloseHandle(hPipe); return false;
    }
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (pending) {
        if (WaitForSingleObject(hEvent, 3000) != WAIT_OBJECT_0) {
            CancelIo(hPipe); CloseHandle(hEvent); CloseHandle(hPipe); return false;
        }
        DWORD dummy = 0;
        if (!GetOverlappedResult(hPipe, &ov, &dummy, FALSE)) {
            CloseHandle(hEvent); CloseHandle(hPipe); return false;
        }
    }

    ResetEvent(hEvent);
    OVERLAPPED readOv{};
    readOv.hEvent = hEvent;
    char ack = 0;
    DWORD got = 0;
    BOOL rok = ReadFile(hPipe, &ack, 1, &got, &readOv);
    if (!rok) {
        if (GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(hEvent, 3000) != WAIT_OBJECT_0 ||
                !GetOverlappedResult(hPipe, &readOv, &got, FALSE)) {
                CancelIo(hPipe); CloseHandle(hEvent); CloseHandle(hPipe); return false;
            }
        } else {
            CloseHandle(hEvent); CloseHandle(hPipe); return false;
        }
    }
    CloseHandle(hEvent);
    if (got != 1 || ack != 'R') {
        CloseHandle(hPipe); return false;
    }
    g_guardPipe = hPipe;
    LogLine("[guard] Detached dotkin-guard.exe armed");
    return true;
}

void UpdateTrayTooltip() {
    if (!g_hwnd) return;
    const wchar_t* tip = g_paused.load()
        ? L"Dotkin v2.0.0 [PAUSED] (Ctrl+Alt+Shift+P to resume)"
        : L"Dotkin v2.0.0 (P pause / H capture / C exit)";
    wcscpy_s(g_nid.szTip, tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void TogglePauseAndToast() {
    bool next = !g_paused.load();
    g_paused.store(next);
    UpdateTrayTooltip();
    if (next) {
        g_toast.Show(L"Dotkin  \u2022  Paused", 170, 170, 178);
    } else {
        g_typingHidden.store(false);
        g_toast.Show(L"Dotkin  \u2022  Resumed", 98, 216, 132);
    }
    TellIsland();
}

bool ApplyCaptureVisibility() {
    bool hide = g_hideFromCapture.load();
    DWORD affinity = hide ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
    bool ok = true;
    if (g_hwnd) {
        if (!SetWindowDisplayAffinity(g_hwnd, affinity)) {
            LogLine("[capture] Warning: SetWindowDisplayAffinity(" + std::to_string(affinity) +
                    ") failed, err=" + std::to_string(GetLastError()));
            ok = false;
        }
    }
    if (g_toast.HasWindow() && !g_toast.SetExcludeFromCapture(hide)) {
        LogLine("[capture] Warning: Toast SetWindowDisplayAffinity(" + std::to_string(affinity) +
                ") failed, err=" + std::to_string(GetLastError()));
        ok = false;
    }
    return ok;
}

bool SetCaptureVisibility(bool want, bool toastOnError) {
    const bool prev = g_hideFromCapture.load();
    g_hideFromCapture.store(want);
    if (ApplyCaptureVisibility()) return true;
    g_hideFromCapture.store(prev);
    ApplyCaptureVisibility();
    if (toastOnError) {
        g_toast.Show(want
            ? L"Dotkin  \u2022  Capture hide unsupported on this Windows build"
            : L"Dotkin  \u2022  Could not change capture visibility", 235, 95, 95);
    }
    return false;
}

void ToggleCaptureVisibilityAndToast() {
    bool next = !g_hideFromCapture.load();
    bool ok = SetCaptureVisibility(next, true);
    SaveSettings();
    if (!ok) return;
    if (next) {
        g_toast.Show(L"Dotkin  \u2022  Hidden from screenshots & OBS", 122, 184, 255);
    } else {
        g_toast.Show(L"Dotkin  \u2022  Visible in screenshots & OBS", 98, 216, 132);
    }
}

void RefreshTrayIcon() {
    if (HICON icon = CreateTrayIcon()) {
        g_nid.hIcon = icon;
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        g_trayIcon = icon;
    }
}

// Another animal is the cursor from now on.
void BecomeCastMember(int member) {
    if (member < 0 || member >= kCastCount || member == g_castMember) return;
    g_castMember = member;
    g_cat = CastMember(member);
    POINT pt{};
    GetCursorPos(&pt);
    g_cat->Reset(static_cast<float>(pt.x), static_cast<float>(pt.y));
    SaveSettings();
    RefreshTrayIcon();
    g_toast.Show(std::wstring(L"Dotkin  \u2022  ") + CastName(member));
}

void OpenIsland() {
    if (!g_island.Open(g_hwnd, g_dataDir)) g_toast.Show(L"Dotkin  \u2022  The island needs Microsoft Edge WebView2", 238, 184, 59);
}

// What the island page says: "hello", "quit", "add" (the app used last gets no pet) or "set" and all its settings.
void HearIsland(const std::string& said) {
    if (said == "quit") {
        g_running.store(false);
        PostQuitMessage(0);
        return;
    }
    if (said == "add") {
        if (!g_lastForegroundApp.empty()) g_pausedApps.insert(g_lastForegroundApp);
        SaveSettings();
        return;
    }
    if (said.rfind("set\n", 0) != 0) {
        TellIsland();
        return;
    }
    const int oldMember = g_castMember, oldPointer = g_pointerStyle.load();
    const bool oldCapture = g_hideFromCapture.load(), starts = IsStartWithWindowsEnabled();
    bool paused = g_paused.load();
    g_dressing = {};
    g_pausedApps.clear();
    std::istringstream in(said);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = TrimAscii(line.substr(0, eq)), val = TrimAscii(line.substr(eq + 1));
        if (key == "paused") paused = val == "1";
        else if (key == "start_with_windows") {
            if ((val == "1") != starts) SetStartWithWindows(val == "1");
        } else ApplySetting(key, val);
    }
    for (int i = 0; i < kCastCount; ++i) Dress(i);
    const int wanted = g_castMember;
    g_castMember = oldMember;
    g_cat = CastMember(oldMember);
    if (wanted != oldMember) BecomeCastMember(wanted);
    else RefreshTrayIcon();
    if (g_pointerStyle.load() != oldPointer) ReapplyHardwarePointerStyle();
    const bool wantCapture = g_hideFromCapture.load();
    if (wantCapture != oldCapture) {
        g_hideFromCapture.store(oldCapture);
        SetCaptureVisibility(wantCapture, true);
    }
    if (paused != g_paused.load()) TogglePauseAndToast();
    SaveSettings();
}

void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, L"Dotkin v2.0.0");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // Who is the cursor
    HMENU castMenu = CreatePopupMenu();
    for (int i = 0; i < kCastCount; ++i) {
        AppendMenuW(castMenu, MF_STRING | (i == g_castMember ? MF_CHECKED : 0), kCmdCast + static_cast<UINT>(i), CastName(i).c_str());
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(castMenu), L"Character");
    AppendMenuW(menu, MF_STRING, kCmdIsland, L"Open the island");

    const Dressing& dressing = g_dressing[static_cast<size_t>(g_castMember)];
    HMENU wearMenu = CreatePopupMenu();
    for (int place = 0; place < cat::creature::kPlaces; ++place) {
        if (place > 0) AppendMenuW(wearMenu, MF_SEPARATOR, 0, nullptr);
        for (int n = 0; n < static_cast<int>(cat::creature::kWardrobe.size()); ++n) {
            const auto& it = cat::creature::kWardrobe[static_cast<size_t>(n)];
            if (it.place != place) continue;
            AppendMenuW(wearMenu, MF_STRING | (dressing.wear[static_cast<size_t>(place)] == n ? MF_CHECKED : 0),
                        kCmdWear + static_cast<UINT>(n), Utf8ToWide(it.name).c_str());
        }
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(wearMenu), L"Accessories");
    const auto& kind = cat::creature::kRoster[g_castMember];
    if (kind.colourCount > 0) {
        HMENU colourMenu = CreatePopupMenu();
        for (int n = 0; n < kind.colourCount; ++n) {
            AppendMenuW(colourMenu, MF_STRING | (dressing.colour == n ? MF_CHECKED : 0),
                        kCmdColour + static_cast<UINT>(n), Utf8ToWide(kind.colours[n].name).c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(colourMenu), L"Colour");
    }

    // Pointer style submenu
    HMENU ptrMenu = CreatePopupMenu();
    int ptrStyle = g_pointerStyle.load();
    AppendMenuW(ptrMenu, MF_STRING | (ptrStyle == 0 ? MF_CHECKED : 0), kCmdPtrClassic, L"Classic Dot (Default)");
    AppendMenuW(ptrMenu, MF_STRING | (ptrStyle == 1 ? MF_CHECKED : 0), kCmdPtrMinimal, L"Minimal Dot");
    AppendMenuW(ptrMenu, MF_STRING | (ptrStyle == 2 ? MF_CHECKED : 0), kCmdPtrCrosshair, L"Precision Crosshair");
    AppendMenuW(ptrMenu, MF_STRING | (ptrStyle == 3 ? MF_CHECKED : 0), kCmdPtrArrow, L"Native Windows Arrow");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(ptrMenu), L"Pointer Style");

    // Size submenu
    HMENU sizeMenu = CreatePopupMenu();
    int sz = g_sizePreset.load();
    AppendMenuW(sizeMenu, MF_STRING | (sz == 0 ? MF_CHECKED : 0), kCmdSizeSmall, L"Small");
    AppendMenuW(sizeMenu, MF_STRING | (sz == 1 ? MF_CHECKED : 0), kCmdSizeMedium, L"Medium (Default)");
    AppendMenuW(sizeMenu, MF_STRING | (sz == 2 ? MF_CHECKED : 0), kCmdSizeLarge, L"Large");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sizeMenu), L"Size");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (g_hideOnType.load() ? MF_CHECKED : 0), kCmdHideOnType, L"Ghost while typing (22%)");
    AppendMenuW(menu, MF_STRING | (g_pauseFullscreen.load() ? MF_CHECKED : 0), kCmdPauseFullscreen, L"Auto-pause in fullscreen");
    AppendMenuW(menu, MF_STRING | (g_hideFromCapture.load() ? MF_CHECKED : 0), kCmdHideFromCapture, L"Hide from screenshots && OBS  [Ctrl+Alt+Shift+H]");
    AppendMenuW(menu, MF_STRING | (IsStartWithWindowsEnabled() ? MF_CHECKED : 0), kCmdStartWithWindows, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    if (!g_lastForegroundApp.empty()) {
        bool appPaused = (g_pausedApps.find(g_lastForegroundApp) != g_pausedApps.end());
        std::wstring label = L"Pause in " + g_lastForegroundApp;
        AppendMenuW(menu, MF_STRING | (appPaused ? MF_CHECKED : 0), kCmdPauseCurrentApp, label.c_str());
    }
    if (!g_pausedApps.empty()) {
        std::wstring clearLabel = L"Clear paused apps (" + std::to_wstring(g_pausedApps.size()) + L")";
        AppendMenuW(menu, MF_STRING, kCmdClearPausedApps, clearLabel.c_str());
    }
    AppendMenuW(menu, MF_STRING, kCmdOpenDataFolder, L"Open Settings && Logs Folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (g_paused.load() ? MF_CHECKED : 0), kCmdPause,
                g_paused.load() ? L"Resume [Ctrl+Alt+Shift+P]" : L"Pause [Ctrl+Alt+Shift+P]");
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Restore Cursor && Exit [Ctrl+Alt+Shift+C]");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd >= kCmdCast && cmd < kCmdCast + static_cast<UINT>(kCastCount)) BecomeCastMember(static_cast<int>(cmd - kCmdCast));

    const int wearItem = static_cast<int>(cmd) - static_cast<int>(kCmdWear);
    if (wearItem >= 0 && wearItem < static_cast<int>(cat::creature::kWardrobe.size())) {
        int& on = g_dressing[static_cast<size_t>(g_castMember)].wear[static_cast<size_t>(cat::creature::kWardrobe[static_cast<size_t>(wearItem)].place)];
        on = on == wearItem ? -1 : wearItem;
        Dress(g_castMember);
        SaveSettings();
    }
    const int colour = static_cast<int>(cmd) - static_cast<int>(kCmdColour);
    if (colour >= 0 && colour < cat::creature::kRoster[g_castMember].colourCount) {
        g_dressing[static_cast<size_t>(g_castMember)].colour = colour;
        Dress(g_castMember);
        SaveSettings();
        RefreshTrayIcon();
    }
    switch (cmd) {
        case kCmdPtrClassic:
            g_pointerStyle.store(0); SaveSettings(); ReapplyHardwarePointerStyle();
            g_toast.Show(L"Dotkin  \u2022  Pointer: Classic Dot"); break;
        case kCmdPtrMinimal:
            g_pointerStyle.store(1); SaveSettings(); ReapplyHardwarePointerStyle();
            g_toast.Show(L"Dotkin  \u2022  Pointer: Minimal Dot"); break;
        case kCmdPtrCrosshair:
            g_pointerStyle.store(2); SaveSettings(); ReapplyHardwarePointerStyle();
            g_toast.Show(L"Dotkin  \u2022  Pointer: Precision Crosshair"); break;
        case kCmdPtrArrow:
            g_pointerStyle.store(3); SaveSettings(); ReapplyHardwarePointerStyle();
            g_toast.Show(L"Dotkin  \u2022  Pointer: Native Arrow"); break;
        case kCmdSizeSmall:   g_sizePreset.store(0); SaveSettings(); g_toast.Show(L"Dotkin  \u2022  Size: Small"); break;
        case kCmdSizeMedium:  g_sizePreset.store(1); SaveSettings(); g_toast.Show(L"Dotkin  \u2022  Size: Medium"); break;
        case kCmdSizeLarge:   g_sizePreset.store(2); SaveSettings(); g_toast.Show(L"Dotkin  \u2022  Size: Large"); break;
        case kCmdHideOnType: {
            bool next = !g_hideOnType.load();
            g_hideOnType.store(next);
            if (!next) g_typingHidden.store(false);
            SaveSettings();
            g_toast.Show(next ? L"Dotkin  \u2022  Ghost while typing: ON" : L"Dotkin  \u2022  Ghost while typing: OFF");
            break;
        }
        case kCmdPauseFullscreen: {
            bool next = !g_pauseFullscreen.load();
            g_pauseFullscreen.store(next);
            SaveSettings();
            g_toast.Show(next ? L"Dotkin  \u2022  Fullscreen auto-pause: ON" : L"Dotkin  \u2022  Fullscreen auto-pause: OFF");
            break;
        }
        case kCmdHideFromCapture:
            ToggleCaptureVisibilityAndToast();
            break;
        case kCmdStartWithWindows: {
            bool next = !IsStartWithWindowsEnabled();
            if (SetStartWithWindows(next)) {
                TellIsland();
                g_toast.Show(next ? L"Dotkin  \u2022  Start with Windows: ON" : L"Dotkin  \u2022  Start with Windows: OFF");
            } else {
                g_toast.Show(L"Dotkin  \u2022  Could not update startup setting", 235, 95, 95);
            }
            break;
        }
        case kCmdPauseCurrentApp: {
            if (!g_lastForegroundApp.empty()) {
                auto it = g_pausedApps.find(g_lastForegroundApp);
                if (it != g_pausedApps.end()) {
                    g_pausedApps.erase(it);
                    SaveSettings();
                    g_toast.Show(L"Dotkin  \u2022  Enabled in " + g_lastForegroundApp, 98, 216, 132);
                } else {
                    g_pausedApps.insert(g_lastForegroundApp);
                    SaveSettings();
                    g_toast.Show(L"Dotkin  \u2022  Paused in " + g_lastForegroundApp, 170, 170, 178);
                }
            }
            break;
        }
        case kCmdClearPausedApps:
            g_pausedApps.clear();
            SaveSettings();
            g_toast.Show(L"Dotkin  \u2022  Cleared paused apps", 98, 216, 132);
            break;
        case kCmdOpenDataFolder:
            if (!g_dataDir.empty()) {
                ShellExecuteW(nullptr, L"open", g_dataDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            break;
        case kCmdIsland:
            OpenIsland();
            break;
        case kCmdPause:
            TogglePauseAndToast();
            break;
        case kCmdExit:
            g_running.store(false);
            PostQuitMessage(0);
            break;
    }
}

struct OsCursorHandles {
    HCURSOR wait = nullptr;
    HCURSOR appStarting = nullptr;
    HCURSOR ibeam = nullptr;
    HCURSOR hand = nullptr;
    HCURSOR cross = nullptr;
    HCURSOR sizeNWSE = nullptr;
    HCURSOR sizeNESW = nullptr;
    HCURSOR sizeWE = nullptr;
    HCURSOR sizeNS = nullptr;
    HCURSOR sizeAll = nullptr;

    void Load() {
        wait = LoadCursorW(nullptr, IDC_WAIT);
        appStarting = LoadCursorW(nullptr, IDC_APPSTARTING);
        ibeam = LoadCursorW(nullptr, IDC_IBEAM);
        hand = LoadCursorW(nullptr, IDC_HAND);
        cross = LoadCursorW(nullptr, IDC_CROSS);
        sizeNWSE = LoadCursorW(nullptr, IDC_SIZENWSE);
        sizeNESW = LoadCursorW(nullptr, IDC_SIZENESW);
        sizeWE = LoadCursorW(nullptr, IDC_SIZEWE);
        sizeNS = LoadCursorW(nullptr, IDC_SIZENS);
        sizeAll = LoadCursorW(nullptr, IDC_SIZEALL);
    }
};

std::wstring GetWindowExeName(HWND hwnd) {
    if (!hwnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t path[MAX_PATH]{};
    DWORD len = MAX_PATH;
    bool ok = (QueryFullProcessImageNameW(hProc, 0, path, &len) != FALSE);
    CloseHandle(hProc);
    if (!ok || len == 0) return {};
    std::wstring full(path, len);
    size_t slash = full.find_last_of(L"\\/");
    return ToLowerAscii((slash == std::wstring::npos) ? full : full.substr(slash + 1));
}

bool IsShellOverlayExe(const std::wstring& exeLower) {
    return exeLower == L"explorer.exe" ||
           exeLower == L"shellexperiencehost.exe" ||
           exeLower == L"startmenuexperiencehost.exe" ||
           exeLower == L"searchhost.exe" ||
           exeLower == L"searchapp.exe";
}

bool IsBorderlessFullscreenWindow(HWND fg) {
    if (!fg || fg == g_hwnd || !IsWindowVisible(fg) || IsIconic(fg)) return false;

    wchar_t cls[64]{};
    if (GetClassNameW(fg, cls, 64) > 0) {
        if (wcscmp(cls, L"Progman") == 0 ||
            wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"Shell_TrayWnd") == 0 ||
            wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            wcscmp(cls, L"MultitaskingViewFrame") == 0) {
            return false;
        }
    }

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    bool hasStandardFrame = ((style & (WS_CAPTION | WS_THICKFRAME)) == (WS_CAPTION | WS_THICKFRAME));
    if (hasStandardFrame || ((style & WS_MAXIMIZE) != 0 && (style & WS_CAPTION) != 0)) {
        return false;
    }

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (!mon) return false;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(fg, &rc)) return false;
    }
    return rc.left <= mi.rcMonitor.left + 2 &&
           rc.top <= mi.rcMonitor.top + 2 &&
           rc.right >= mi.rcMonitor.right - 2 &&
           rc.bottom >= mi.rcMonitor.bottom - 2;
}

bool IsFullscreenAppActive(HWND fg) {
    if (!g_pauseFullscreen.load()) return false;
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_BUSY) {
            return true;
        }
    }
    return IsBorderlessFullscreenWindow(fg);
}

bool IsOverPopupMenu(POINT pt) {
    HWND hPt = WindowFromPoint(pt);
    if (!hPt || hPt == g_hwnd) return false;
    HWND hRoot = GetAncestor(hPt, GA_ROOT);
    if (!hRoot) hRoot = hPt;
    if (hRoot == g_hwnd) return false;

    wchar_t cls[64]{};
    int clsLen = GetClassNameW(hRoot, cls, 64);
    if (clsLen > 0) {
        if (wcscmp(cls, L"Progman") == 0 ||
            wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"Shell_TrayWnd") == 0 ||
            wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(cls, L"tooltips_class32") == 0 ||
            wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
            return false;
        }
        // Known native & framework popup menu window classes
        if (wcscmp(cls, L"#32768") == 0 ||
            wcscmp(cls, L"ComboLBox") == 0 ||
            wcscmp(cls, L"Xaml_WindowedPopupClass") == 0 ||
            wcscmp(cls, L"MozillaDropShadowWindowClass") == 0 ||
            wcscmp(cls, L"MsoCommandBarPopup") == 0) {
            return true;
        }
    }

    // Active Win32 menu loop on the hovered window's thread
    DWORD tid = GetWindowThreadProcessId(hRoot, nullptr);
    if (tid != 0) {
        GUITHREADINFO gti{};
        gti.cbSize = sizeof(gti);
        if (GetGUIThreadInfo(tid, &gti) &&
            (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) != 0) {
            return true;
        }
    }

    // Chromium / Edge / Electron / Qt / WPF borderless popup menus & dropdowns
    LONG_PTR style = GetWindowLongPtrW(hRoot, GWL_STYLE);
    LONG_PTR exStyle = GetWindowLongPtrW(hRoot, GWL_EXSTYLE);
    bool isBorderlessPopup =
        ((style & WS_POPUP) != 0) &&
        ((style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0);
    if (!isBorderlessPopup) return false;

    bool hasPopupName = (clsLen > 0) && (wcsstr(cls, L"Popup") != nullptr || wcsstr(cls, L"Menu") != nullptr);
    bool hasOwnerOrPopupEx =
        (GetWindow(hRoot, GW_OWNER) != nullptr) ||
        ((exStyle & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0);
    if (!hasPopupName && !hasOwnerOrPopupEx) return false;

    RECT rc{};
    if (!GetWindowRect(hRoot, &rc)) return false;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 60 || h < 44) return false;

    HMONITOR mon = MonitorFromWindow(hRoot, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (w >= (monW * 75) / 100 || h >= (monH * 92) / 100) {
            return false;
        }
    }
    return true;
}

bool IsShortcutModifierHeld() {
    return ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) ||
           ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ||
           ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
           ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
}

bool IsLogicalLeftButtonDown() {
    const int vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool IsPointInIsland(HWND h, POINT cur) {
    if (!h || !IsWindowVisible(h) || IsIconic(h)) return false;
    RECT islRc{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &islRc, sizeof(islRc)))) {
        if (!GetWindowRect(h, &islRc)) return false;
    }
    if (!PtInRect(&islRc, cur)) return false;
    // Ensure no other visible, non-click-through window covers the island at cur (skip our own overlay/toast).
    const DWORD selfPid = GetCurrentProcessId();
    int hops = 0;
    for (HWND w = GetWindow(h, GW_HWNDPREV); w && hops < 500; w = GetWindow(w, GW_HWNDPREV), ++hops) {
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == selfPid) continue;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if ((ex & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) continue;
        RECT wr{};
        if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr)))) {
            if (!GetWindowRect(w, &wr)) continue;
        }
        if (wr.right > wr.left && wr.bottom > wr.top && PtInRect(&wr, cur)) return false;
    }
    return true;
}

bool IsInputPausedAt(POINT cur) {
    if (g_paused.load() || g_nonIslandPaused || g_island.film.load()) return true;
    if (g_islandDragHeld && IsLogicalLeftButtonDown()) return true;
    return IsPointInIsland(g_island.hwnd.load(), cur);
}

void DrainMouseHookEvents() {
    cat::MouseEvent ev{};
    while (g_mouseHook.Pop(ev)) {
        g_lastRawMouseTick.store(ev.tick);
        if (ev.kind == cat::MouseEventKind::LeftUp) {
            g_islandDragHeld = false;
            g_catLeftHeld = false;
            g_cat->LeftUp();
            continue;
        }
        const POINT evPt{ev.x, ev.y};
        if (ev.kind == cat::MouseEventKind::LeftDown) {
            g_islandDragHeld = !g_nonIslandPaused && !g_paused.load() && !g_island.film.load() &&
                               IsPointInIsland(g_island.hwnd.load(), evPt);
        }
        if (IsInputPausedAt(evPt)) continue;
        if (g_wasIslandPaused) {
            g_wasIslandPaused = false;
            g_needFreshRender = true;
            g_cat->Reset(static_cast<float>(ev.x), static_cast<float>(ev.y));
        }

        g_typingHidden.store(false);
        switch (ev.kind) {
            case cat::MouseEventKind::LeftDown:
                g_catLeftHeld = true;
                g_lastLeftDownTick = ev.tick;
                g_cat->LeftDown(static_cast<float>(ev.x), static_cast<float>(ev.y));
                break;
            case cat::MouseEventKind::RightDown:
                g_cat->RightDown(static_cast<float>(ev.x), static_cast<float>(ev.y));
                break;
            case cat::MouseEventKind::MiddleDown:
                g_cat->MiddleDown(static_cast<float>(ev.x), static_cast<float>(ev.y));
                break;
            case cat::MouseEventKind::Wheel:
            case cat::MouseEventKind::HWheel:
                // Avoid double-boosting when Precision Touchpad HID already emitted this scroll tick,
                // without suppressing a real physical mouse wheel or underflowing across tick order.
                if (cat::ShouldDeliverHookWheel(ev.tick, g_hasTouchpadScroll, g_lastTouchpadScrollTick,
                                                g_hasPhysicalWheel, g_lastPhysicalWheelTick)) {
                    g_cat->Wheel(static_cast<float>(ev.delta) / 120.0f);
                }
                break;
            default:
                break;
        }
    }
}

void HandleRawInput(HRAWINPUT hRaw) {
    alignas(8) uint8_t stackBuf[512];
    std::vector<uint8_t> heapBuf;
    uint8_t* buf = stackBuf;
    UINT size = sizeof(stackBuf);
    if (GetRawInputData(hRaw, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return;
        size = 0;
        if (GetRawInputData(hRaw, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1) || size == 0) {
            return;
        }
        heapBuf.resize(size);
        buf = heapBuf.data();
        if (GetRawInputData(hRaw, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
            return;
        }
    }

    auto* raw = reinterpret_cast<RAWINPUT*>(buf);
    if (raw->header.dwType == RIM_TYPEHID) {
        DWORD nowTick = GetTickCount();
        bool isTouchpad = false;
        int tpWheel = g_touchpad.ProcessRawHid(raw, nowTick, &isTouchpad);
        if (isTouchpad) {
            g_lastRawMouseTick.store(nowTick);
        }
        POINT cur{};
        const bool pausedNow = g_paused.load() || g_nonIslandPaused || g_island.film.load() ||
                               (g_islandDragHeld && IsLogicalLeftButtonDown()) ||
                               (GetCursorPos(&cur) && IsPointInIsland(g_island.hwnd.load(), cur));
        if (pausedNow) {
            g_touchpad.Reset();
            return;
        }
        if (tpWheel != 0) {
            if (g_wasIslandPaused && GetCursorPos(&cur)) {
                g_wasIslandPaused = false;
                g_needFreshRender = true;
                g_cat->Reset(static_cast<float>(cur.x), static_cast<float>(cur.y));
            }
            g_lastTouchpadScrollTick = nowTick;
            g_hasTouchpadScroll = true;
            g_typingHidden.store(false);
            g_cat->Wheel(static_cast<float>(tpWheel) / 120.0f);
        }
        return;
    }
    if (raw->header.dwType != RIM_TYPEMOUSE) return;

    const DWORD nowTick = GetTickCount();
    const USHORT flags = raw->data.mouse.usButtonFlags;
    if (flags != 0 || raw->data.mouse.lLastX != 0 || raw->data.mouse.lLastY != 0) {
        g_lastRawMouseTick.store(nowTick);
        if (raw->header.hDevice != nullptr) {
            g_mouseHook.NoteRawMouseActivity(nowTick);
            if (flags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) {
                g_lastPhysicalWheelTick = nowTick;
                g_hasPhysicalWheel = true;
            }
        }
    }
    // Where the hand goes, also when the pointer is stopped by the edge of the screen. Pens and remote desktop send places instead.
    if (!(raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
        g_cat->Hand(static_cast<float>(raw->data.mouse.lLastX), static_cast<float>(raw->data.mouse.lLastY));
    }

    // When the dedicated low-level mouse hook is active and healthy, it handles all mouse + Precision Touchpad
    // clicks/taps/drags/wheels uniformly without duplicating events. Keep Raw Input as live fallback.
    if (g_mouseHook.IsActive()) return;

    if (flags & RI_MOUSE_LEFT_BUTTON_UP) {
        g_islandDragHeld = false;
        g_catLeftHeld = false;
        g_cat->LeftUp();
    }
    if (flags == 0) return;

    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    if (flags & RI_MOUSE_LEFT_BUTTON_DOWN) {
        g_islandDragHeld = !g_nonIslandPaused && !g_paused.load() && !g_island.film.load() &&
                           IsPointInIsland(g_island.hwnd.load(), pt);
    }
    if (IsInputPausedAt(pt)) return;
    if (g_wasIslandPaused) {
        g_wasIslandPaused = false;
        g_needFreshRender = true;
        g_cat->Reset(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }

    // Any mouse click or scroll wakes the cat immediately from typing-ghost.
    g_typingHidden.store(false);

    if (flags & RI_MOUSE_LEFT_BUTTON_DOWN) {
        g_catLeftHeld = true;
        g_lastLeftDownTick = nowTick;
        g_cat->LeftDown(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }
    if (flags & RI_MOUSE_RIGHT_BUTTON_DOWN) {
        g_cat->RightDown(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }
    if (flags & RI_MOUSE_MIDDLE_BUTTON_DOWN) {
        g_cat->MiddleDown(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }
    if (flags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) {
        SHORT wheelDelta = static_cast<SHORT>(raw->data.mouse.usButtonData);
        g_cat->Wheel(static_cast<float>(wheelDelta) / 120.0f);
    }
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_INPUT:
            HandleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
            return 0;
        case kMsgHookInput:
            DrainMouseHookEvents();
            return 0;
        case WM_SETTINGCHANGE:
            g_touchpad.ReloadScrollDirection();
            return 0;
        case WM_HOTKEY:
            if (wParam == kHotkeyTogglePause) {
                TogglePauseAndToast();
            } else if (wParam == kHotkeyToggleCapture) {
                ToggleCaptureVisibilityAndToast();
            } else if (wParam == kHotkeyPanicExit) {
                g_running.store(false);
                PostQuitMessage(0);
            }
            return 0;
        case kMsgTray:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowTrayMenu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                OpenIsland();
            }
            return 0;
        case cat::island::kMsgIsland: {
            std::string said;
            while (g_island.Pop(said)) {
                HearIsland(said);
            }
            return 0;
        }
        case cat::island::kMsgIslandFailed:
            LogLine("[island] WebView2 initialization failed");
            g_toast.Show(L"Dotkin  \u2022  Could not open the island (WebView2 error)", 235, 95, 95);
            return 0;
        case kMsgPingExisting:
            g_toast.Show(L"Dotkin  \u2022  Already running (check tray)", 238, 184, 59);
            return 0;
        case WM_DISPLAYCHANGE:
            g_displayChanged.store(true);
            return 0;
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND || wParam == PBT_APMRESUMECRITICAL) {
                g_powerResumed.store(true);
            }
            return TRUE;
        case WM_WTSSESSION_CHANGE:
            if (wParam == WTS_SESSION_LOCK) {
                g_locked = true;
                g_nonIslandPaused = true;
                g_islandDragHeld = false;
                g_catLeftHeld = false;
                g_cat->LeftUp();
            }
            if (wParam == WTS_SESSION_UNLOCK) {
                g_locked = false;
                g_powerResumed.store(true);
            }
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam) RestoreSystemCursorsAndNotifyGuard();
            return 0;
        case WM_CLOSE:
        case WM_DESTROY:
            g_running.store(false);
            PostQuitMessage(0);
            return 0;
        default:
            if (g_msgTaskbarCreated != 0 && msg == g_msgTaskbarCreated) {
                Shell_NotifyIconW(NIM_ADD, &g_nid);
                UpdateTrayTooltip();
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int ExportAppIcon(const std::wstring& icoPath) {
    // Writes a clean multi-resolution 32-bit BGRA Windows .ico (16, 32, 48, 64, 128, 256)
    constexpr int kSizes[6] = {16, 32, 48, 64, 128, 256};
    struct IconImg { int sz; std::vector<uint8_t> dib; };
    std::vector<IconImg> imgs;
    imgs.reserve(6);

    for (int sz : kSizes) {
        std::vector<uint32_t> px(static_cast<size_t>(sz * sz), 0u);
        cat::creature::void_eater::DrawIcon(px.data(), sz);

        const uint32_t maskStride = ((static_cast<uint32_t>(sz) + 31u) / 32u) * 4u;
        const uint32_t colorBytes = static_cast<uint32_t>(sz * sz * 4);
        const uint32_t maskBytes = maskStride * static_cast<uint32_t>(sz);
        std::vector<uint8_t> dib(40u + colorBytes + maskBytes, 0u);

        // BITMAPINFOHEADER (biHeight = 2*sz for ICO XOR+AND masks)
        uint32_t biSize = 40u;
        int32_t biW = sz;
        int32_t biH = sz * 2;
        uint16_t planes = 1u, bpp = 32u;
        uint32_t imgSize = colorBytes + maskBytes;
        std::memcpy(dib.data() + 0, &biSize, 4);
        std::memcpy(dib.data() + 4, &biW, 4);
        std::memcpy(dib.data() + 8, &biH, 4);
        std::memcpy(dib.data() + 12, &planes, 2);
        std::memcpy(dib.data() + 14, &bpp, 2);
        std::memcpy(dib.data() + 20, &imgSize, 4);

        // Bottom-up straight BGRA (un-premultiply premultiplied pixels for clean Explorer alpha)
        uint8_t* dstColor = dib.data() + 40u;
        uint8_t* dstMask = dstColor + colorBytes;
        std::memset(dstMask, 0xFF, maskBytes);
        for (int y = 0; y < sz; ++y) {
            int srcY = sz - 1 - y;
            for (int x = 0; x < sz; ++x) {
                uint32_t c = px[static_cast<size_t>(srcY * sz + x)];
                uint32_t a = (c >> 24) & 0xFFu;
                uint32_t r = (c >> 16) & 0xFFu;
                uint32_t g = (c >> 8) & 0xFFu;
                uint32_t b = c & 0xFFu;
                if (a > 0u && a < 255u) {
                    r = std::min(255u, (r * 255u + a / 2u) / a);
                    g = std::min(255u, (g * 255u + a / 2u) / a);
                    b = std::min(255u, (b * 255u + a / 2u) / a);
                }
                size_t off = static_cast<size_t>((y * sz + x) * 4);
                dstColor[off + 0] = static_cast<uint8_t>(b);
                dstColor[off + 1] = static_cast<uint8_t>(g);
                dstColor[off + 2] = static_cast<uint8_t>(r);
                dstColor[off + 3] = static_cast<uint8_t>(a);
                if (a > 0u) {
                    dstMask[static_cast<size_t>(y) * maskStride + static_cast<size_t>(x / 8)] &= static_cast<uint8_t>(~(0x80u >> (x % 8)));
                }
            }
        }
        imgs.push_back({sz, std::move(dib)});
    }

    std::ofstream out(icoPath, std::ios::binary | std::ios::trunc);
    if (!out) return 1;
    uint16_t hdr[3] = {0u, 1u, static_cast<uint16_t>(imgs.size())};
    out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));

    uint32_t offset = 6u + static_cast<uint32_t>(imgs.size()) * 16u;
    for (const auto& img : imgs) {
        uint8_t ent[16]{};
        ent[0] = (img.sz >= 256) ? 0u : static_cast<uint8_t>(img.sz);
        ent[1] = (img.sz >= 256) ? 0u : static_cast<uint8_t>(img.sz);
        uint16_t planes = 1u, bpp = 32u;
        uint32_t bytes = static_cast<uint32_t>(img.dib.size());
        std::memcpy(ent + 4, &planes, 2);
        std::memcpy(ent + 6, &bpp, 2);
        std::memcpy(ent + 8, &bytes, 4);
        std::memcpy(ent + 12, &offset, 4);
        out.write(reinterpret_cast<const char*>(ent), sizeof(ent));
        offset += bytes;
    }
    for (const auto& img : imgs) {
        out.write(reinterpret_cast<const char*>(img.dib.data()), static_cast<std::streamsize>(img.dib.size()));
    }
    return out.good() ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && std::wstring(argv[1]) == L"--export-icon") {
        std::wstring outPath = argv[2];
        LocalFree(argv);
        return ExportAppIcon(outPath);
    }
    if (argv) LocalFree(argv);

    HANDLE hInstanceMutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutex);
    if (hInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kOverlayClassName, nullptr)) {
            PostMessageW(existing, kMsgPingExisting, 0, 0);
        }
        CloseHandle(hInstanceMutex);
        return 0;
    }

    g_dataDir = ResolveDataDir();
    g_logPath = g_dataDir + L"\\dotkin.log";
    g_settingsPath = g_dataDir + L"\\settings.ini";
    { std::ofstream clear(g_logPath, std::ios::trunc); }
    LogLine("=== Dotkin starting ===");
    LogSecurityContext();

    LoadSettings();

    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
    SetUnhandledExceptionFilter(CrashFilter);

    if (!LaunchAndArmGuard()) {
        MessageBoxW(nullptr, L"Failed to arm detached dotkin-guard.exe.\nSystem cursor was NOT modified.",
                    L"Dotkin", MB_ICONERROR);
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        return 1;
    }

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kOverlayClassName;
    if (!RegisterClassExW(&wc)) {
        RestoreSystemCursorsAndNotifyGuard();
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        return 2;
    }

    POINT startPt{};
    GetCursorPos(&startPt);
    g_cat->Reset(static_cast<float>(startPt.x), static_cast<float>(startPt.y));

    float startDpiScale = GetMonitorDpiScaleAt(startPt);
    int initialOverlaySize = DesiredOverlaySize(BaseScaleForPreset(g_sizePreset.load()) * startDpiScale);
    int initialAnchorX = initialOverlaySize / 2;
    int initialAnchorY = static_cast<int>(std::lround(static_cast<float>(initialOverlaySize) * kAnchorYRatio));

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                    WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    g_hwnd = CreateWindowExW(
        exStyle, wc.lpszClassName, L"Dotkin", WS_POPUP,
        startPt.x - initialAnchorX, startPt.y - initialAnchorY,
        initialOverlaySize, initialOverlaySize,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        RestoreSystemCursorsAndNotifyGuard();
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        return 3;
    }
    LogWindowBand(g_hwnd);
    WTSRegisterSessionNotification(g_hwnd, NOTIFY_FOR_THIS_SESSION);
    g_toast.Create(hInst);
    const bool wantCapture = g_hideFromCapture.load();
    g_hideFromCapture.store(false);
    if (wantCapture) {
        if (!SetCaptureVisibility(true, false)) SaveSettings();
    }
    LogLine(std::string("[capture] Screenshot/OBS visibility = ") +
            (g_hideFromCapture.load() ? "HIDDEN (WDA_EXCLUDEFROMCAPTURE)" : "VISIBLE (WDA_NONE)"));

    // Register Raw Input for mouse + Windows Precision Touchpad (never registers a global keyboard sink).
    RAWINPUTDEVICE ridMouse{};
    ridMouse.usUsagePage = 0x01;
    ridMouse.usUsage = 0x02;  // mouse
    ridMouse.dwFlags = RIDEV_INPUTSINK;
    ridMouse.hwndTarget = g_hwnd;
    if (!RegisterRawInputDevices(&ridMouse, 1, sizeof(RAWINPUTDEVICE))) {
        LogLine("[input] Warning: RegisterRawInputDevices(mouse) failed, err=" + std::to_string(GetLastError()));
    }

    RAWINPUTDEVICE ridTouchpad{};
    ridTouchpad.usUsagePage = 0x0D;
    ridTouchpad.usUsage = 0x05;  // Precision Touchpad (two-finger scroll)
    ridTouchpad.dwFlags = RIDEV_INPUTSINK;
    ridTouchpad.hwndTarget = g_hwnd;
    if (!RegisterRawInputDevices(&ridTouchpad, 1, sizeof(RAWINPUTDEVICE))) {
        LogLine("[input] Info: RegisterRawInputDevices(touchpad) skipped, err=" + std::to_string(GetLastError()));
    } else {
        LogLine("[input] Precision Touchpad Raw Input active");
    }

    if (g_mouseHook.Start(g_hwnd, kMsgHookInput, &g_lastRawMouseTick)) {
        LogLine("[input] Low-level mouse hook active (mouse + touchpad taps/clicks)");
    } else {
        LogLine("[input] Warning: MouseInputHook failed; falling back to Raw Input mouse buttons");
    }

    OverlaySurface surface{};
    if (!surface.Init() || !surface.Resize(initialOverlaySize)) {
        surface.Destroy();
        g_toast.Destroy();
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        RestoreSystemCursorsAndNotifyGuard();
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        return 4;
    }

    RegisterHotKey(g_hwnd, kHotkeyTogglePause, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'P');
    RegisterHotKey(g_hwnd, kHotkeyPanicExit, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'C');
    RegisterHotKey(g_hwnd, kHotkeyToggleCapture, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'H');

    g_trayIcon = CreateTrayIcon();
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = kTrayId;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = kMsgTray;
    g_nid.hIcon = g_trayIcon;
    UpdateTrayTooltip();
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    OsCursorHandles osCursors;
    osCursors.Load();

    if (!ApplyHardwareDot()) {
        LogLine("[cursor] Failed to apply hardware dot");
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        g_toast.Destroy();
        surface.Destroy();
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        RestoreSystemCursorsAndNotifyGuard();
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        return 4;
    }
    LogLine("[cursor] Live cursor active");
    if (!g_onboarded && cat::island::Window::Possible()) OpenIsland();   // the first start

    Pace pace;
    pace.Init();
    LogLine("[screen] " + std::to_string(1000.0 / pace.refreshMs) + " pictures a second");
    bool overlayVisible = false;
    float currentOpacity = 1.0f;
    uint8_t lastUploadedAlpha = 255;
    int lastWinX = startPt.x - surface.anchorX;
    int lastWinY = startPt.y - surface.anchorY;
    bool hasRenderedOnce = false;
    std::string lastDoing;
    bool calm = false;
    bool cursorGone = false;   // a game or a video has put the pointer away

    LARGE_INTEGER freq{}, lastTime{}, lastRasterTime{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&lastTime);
    lastRasterTime = lastTime;

    ULONGLONG lastFsCheckMs = 0;
    ULONGLONG lastMenuCheckMs = 0;
    ULONGLONG lastFgChangeMs = 0;
    HWND lastFgHwnd = nullptr;
    bool fullscreenPaused = false;
    bool appPaused = false;
    bool islandPaused = false;
    bool onPopupMenu = false;

    POINT prevPollPt = startPt;
    g_lastRawMouseTick.store(GetTickCount());
    LASTINPUTINFO initLii{};
    initLii.cbSize = sizeof(initLii);
    uint32_t lastInputTick = GetLastInputInfo(&initLii) ? initLii.dwTime : GetTickCount();
    bool pendingTypeActive = false;
    uint32_t pendingTypeTick = 0;
    ULONGLONG pendingTypeDetectedMs = 0;

    int perfSamples = 0;
    double perfRenderSumMs = 0.0;
    double perfRenderMaxMs = 0.0;

    MSG msg{};
    auto pumpAllInput = [&]() -> bool {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_running.store(false); return false; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!g_running.load()) return false;
        DrainMouseHookEvents();
        return true;
    };

    auto isCursorInIsland = [&]() -> bool {
        HWND h = g_island.hwnd.load();
        if (!h || !IsWindowVisible(h) || IsIconic(h)) {
            g_islandDragHeld = false;
            return false;
        }
        if (g_island.film.load()) return true;
        if (g_islandDragHeld) {
            if (IsLogicalLeftButtonDown()) return true;
            g_islandDragHeld = false;
        }
        POINT cur{};
        if (!GetCursorPos(&cur)) return false;
        return IsPointInIsland(h, cur);
    };

    while (g_running.load()) {
        if (!pumpAllInput()) break;

        if (g_displayChanged.exchange(false)) {
            osCursors.Load();
            pace.AskScreen();
            hasRenderedOnce = false;
        }
        if (g_powerResumed.exchange(false)) {
            osCursors.Load();
            g_cursorSwapped.store(false);
            if (!IsLogicalLeftButtonDown()) {
                g_islandDragHeld = false;
                g_catLeftHeld = false;
                g_cat->LeftUp();
            }
            QueryPerformanceCounter(&lastTime);
            hasRenderedOnce = false;
        }

        g_toast.Update();

        g_nonIslandPaused = g_paused.load() || fullscreenPaused || appPaused || g_locked;
        islandPaused = isCursorInIsland();
        bool contextPaused = g_nonIslandPaused || islandPaused;
        if (contextPaused && !g_toast.IsActive()) {
            // While hovering inside the island, poll at ~60 Hz so leaving wakes the pet immediately without waking on every raw mouse tick.
            const DWORD waitMs = islandPaused ? 16 : 250;
            const DWORD wakeMask = islandPaused
                ? (QS_POSTMESSAGE | QS_HOTKEY | QS_SENDMESSAGE | QS_TIMER)
                : (g_island.running.load() ? QS_ALLINPUT : QS_POSTMESSAGE | QS_HOTKEY | QS_SENDMESSAGE | QS_TIMER);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, wakeMask);
        } else if (cursorGone && !g_toast.IsActive()) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_POSTMESSAGE | QS_HOTKEY | QS_SENDMESSAGE | QS_TIMER);
        } else if (calm && !g_toast.IsActive()) {
            // He only breathes: sleep until his next picture is nearly due. The mouse wakes him at once.
            LARGE_INTEGER t{};
            QueryPerformanceCounter(&t);
            const double since = static_cast<double>(t.QuadPart - lastRasterTime.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
            if (!pace.Nap(Pace::kCalmMs - since - pace.refreshMs)) pace.WaitForScreen();
        } else {
            pace.WaitForScreen();
        }

        // Drain any WM_INPUT (mouse/touchpad HID) and WH_MOUSE_LL hook events that arrived
        // during DwmFlush/MsgWait BEFORE sampling GetLastInputInfo, so touchpad taps never
        // race ahead of g_lastRawMouseTick and falsely trigger typing-ghost shrink.
        if (!pumpAllInput()) break;

        ULONGLONG nowMs = GetTickCount64();
        if (nowMs - lastFsCheckMs > 250) {
            lastFsCheckMs = nowMs;
            HWND fg = GetForegroundWindow();
            if (fg != lastFgHwnd) {
                lastFgHwnd = fg;
                lastFgChangeMs = nowMs;
                if (overlayVisible) {
                    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
            std::wstring fgExe = GetWindowExeName(fg);
            if (!fgExe.empty() && !IsShellOverlayExe(fgExe) && fg != g_island.hwnd.load()) {
                g_lastForegroundApp = fgExe;
            }
            appPaused = (!fgExe.empty() && g_pausedApps.find(fgExe) != g_pausedApps.end());
            fullscreenPaused = g_island.film.load() || IsFullscreenAppActive(fg);
            g_nonIslandPaused = g_paused.load() || fullscreenPaused || appPaused || g_locked;
            pace.AskScreen();
        }

        POINT pt{};
        if (!GetCursorPos(&pt)) continue;

        if (pt.x != prevPollPt.x || pt.y != prevPollPt.y) {
            prevPollPt = pt;
            g_lastRawMouseTick.store(GetTickCount());
        }

        // Wake from typing-ghost as soon as the mouse moves > 8 px (DPI-scaled).
        if (g_typingHidden.load()) {
            float dpiScaleWake = GetMonitorDpiScaleAt(pt);
            float movedFromHide = cat::FastHypot(
                static_cast<float>(pt.x - g_typingHidePt.x),
                static_cast<float>(pt.y - g_typingHidePt.y));
            if (movedFromHide > 8.0f * dpiScaleWake) {
                g_typingHidden.store(false);
            }
        }

        // Keylogger-free typing activity detection via GetLastInputInfo (compares session input tick vs last mouse/touchpad tick).
        // Uses a 55ms confirmation window so Precision Touchpad taps (whose GetLastInputInfo tick can lead WM_INPUT by a few ms)
        // never falsely trigger typing-ghost shrink before the click lands.
        const DWORD nowTick32 = GetTickCount();
        // Reconcile missed LeftUp (e.g., released on lock screen or UAC secure desktop).
        if (g_catLeftHeld && !IsLogicalLeftButtonDown() && static_cast<DWORD>(nowTick32 - g_lastLeftDownTick) > 100) {
            g_catLeftHeld = false;
            g_cat->LeftUp();
        }

        LASTINPUTINFO lii{};
        lii.cbSize = sizeof(lii);
        if (GetLastInputInfo(&lii)) {
            const uint32_t mouseTick = g_lastRawMouseTick.load();
            if (lii.dwTime != lastInputTick) {
                const bool nonMouseInput = cat::IsNewNonMouseInput(lii.dwTime, lastInputTick, mouseTick, nowTick32);
                bool fgJustChanged = (nowMs - lastFgChangeMs) < 150;
                if (nonMouseInput && !fgJustChanged && !IsShortcutModifierHeld()) {
                    if (!pendingTypeActive) {
                        pendingTypeActive = true;
                        pendingTypeTick = lii.dwTime;
                        pendingTypeDetectedMs = nowMs;
                    } else {
                        pendingTypeTick = lii.dwTime;
                    }
                } else {
                    pendingTypeActive = false;
                }
            }
        }
        if (pendingTypeActive) {
            uint32_t mouseTick = g_lastRawMouseTick.load();
            const uint32_t mouseAge = static_cast<uint32_t>(nowTick32 - mouseTick);
            const bool mouseCaughtUp = (mouseAge < 1000u && static_cast<int32_t>(pendingTypeTick - mouseTick) <= 35);
            if (mouseCaughtUp || IsShortcutModifierHeld()) {
                pendingTypeActive = false;
            } else if ((nowMs - pendingTypeDetectedMs) >= 55) {
                pendingTypeActive = false;
                if (!g_typingHidden.exchange(true)) {
                    g_typingHidePt = pt;
                }
            }
        }

        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        bool hasCi = (GetCursorInfo(&ci) != FALSE);
        bool osCursorVisible = !hasCi || ((ci.flags & CURSOR_SHOWING) != 0);
        bool typingActive = g_typingHidden.load();
        // Windows SPI_SETMOUSEVANISH clears CURSOR_SHOWING while typing; keep the cat visible as a ghost instead of vanishing it.
        bool vanishedByTyping = !osCursorVisible && typingActive;
        g_nonIslandPaused = g_paused.load() || fullscreenPaused || appPaused || g_locked;
        islandPaused = isCursorInIsland();
        contextPaused = g_nonIslandPaused || islandPaused;
        bool hardHidden = contextPaused || (!osCursorVisible && !vanishedByTyping);

        cursorGone = hardHidden && !contextPaused;
        if (hardHidden) {
            if (overlayVisible) {
                ShowWindow(g_hwnd, SW_HIDE);
                overlayVisible = false;
            }
            if (contextPaused) {
                RestoreSystemCursorsOnly();
            }
            g_wasIslandPaused = islandPaused;
            calm = false;
            g_cat->ForgetHand();
            QueryPerformanceCounter(&lastTime);
            continue;
        }
        if (g_wasIslandPaused) {
            g_wasIslandPaused = false;
            g_typingHidden.store(false);
            g_cat->Reset(static_cast<float>(pt.x), static_cast<float>(pt.y));
            hasRenderedOnce = false;
            lastDoing.clear();
        }
        if (g_needFreshRender) {
            g_needFreshRender = false;
            hasRenderedOnce = false;
            lastDoing.clear();
        }

        if (g_pointerStyle.load() != 3 && !g_cursorSwapped.load()) {
            ApplyHardwareDot();
        }

        bool onIBeam = false;
        bool ghostWhileTyping = typingActive && g_hideOnType.load();
        if (nowMs - lastMenuCheckMs >= 40) {
            lastMenuCheckMs = nowMs;
            onPopupMenu = IsOverPopupMenu(pt);
        }
        if (overlayVisible) {
            EnsureTopmostInBand(g_hwnd);   // every round: it costs a thousandth of a millisecond, and a menu opens right where he is
        }
        if (hasCi) {
            HCURSOR hc = ci.hCursor;
            onIBeam = (hc == osCursors.ibeam);
            g_cat->SetBusy(hc == osCursors.wait || hc == osCursors.appStarting);
            g_cat->SetSmall(
                onPopupMenu || ghostWhileTyping || onIBeam || hc == osCursors.cross ||
                hc == osCursors.sizeNWSE || hc == osCursors.sizeNESW ||
                hc == osCursors.sizeWE || hc == osCursors.sizeNS || hc == osCursors.sizeAll);
        } else {
            g_cat->SetSmall(onPopupMenu || ghostWhileTyping);
        }

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(static_cast<double>(now.QuadPart - lastTime.QuadPart) /
                                      static_cast<double>(freq.QuadPart));
        lastTime = now;
        dt = cat::Clamp(dt, 0.0005f, 0.05f);

        // Target opacity: 22% ghost while typing or resting over a text I-beam, 100% otherwise.
        float targetOpacity = 1.0f;
        if (ghostWhileTyping) {
            targetOpacity = 0.22f;
        } else if (onIBeam && g_cat->StillFor() > 0.35f) {
            targetOpacity = 0.22f;
        }
        float fadeTau = (targetOpacity < currentOpacity) ? 0.045f : 0.055f;
        currentOpacity += (targetOpacity - currentOpacity) * (1.0f - std::exp(-dt / fadeTau));
        if (std::abs(currentOpacity - targetOpacity) < 0.015f) currentOpacity = targetOpacity;

        if (currentOpacity <= 0.01f) {
            if (overlayVisible) {
                ShowWindow(g_hwnd, SW_HIDE);
                overlayVisible = false;
            }
            continue;
        }

        float dpiScale = GetMonitorDpiScaleAt(pt);
        float baseScale = BaseScaleForPreset(g_sizePreset.load()) * dpiScale;
        int wantSize = DesiredOverlaySize(baseScale);
        if (wantSize != surface.size) {
            if (surface.Resize(wantSize)) {
                hasRenderedOnce = false;
            }
        }
        g_cat->Update(dt, static_cast<float>(pt.x), static_cast<float>(pt.y), baseScale, dpiScale);

        int winX = static_cast<int>(std::lround(g_cat->X())) - surface.anchorX;
        int winY = static_cast<int>(std::lround(g_cat->Y())) - surface.anchorY;
        uint8_t byteAlpha = static_cast<uint8_t>(std::clamp(std::lround(currentOpacity * 255.0f), 1L, 255L));

        // He moves with every refresh of the screen, and there is a new picture of him for every one of them too, as far
        // as this computer can draw that fast. A change of what he does is always drawn at once.
        const double sinceRasterMs = static_cast<double>(now.QuadPart - lastRasterTime.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
        calm = g_cat->Calm() && currentOpacity == targetOpacity;
        const bool changed = lastDoing != g_cat->DoingNow();
        const bool alphaChanged = (byteAlpha != lastUploadedAlpha);

        if (!hasRenderedOnce || changed || pace.Due(calm, sinceRasterMs)) {
            LARGE_INTEGER rStart{}, rEnd{};
            QueryPerformanceCounter(&rStart);
            surface.Clear();
            g_cat->Render(surface.pixels, surface.size, surface.size, static_cast<float>(surface.anchorX), static_cast<float>(surface.anchorY));
            const RECT dirty = surface.Measure();
            surface.Show(g_hwnd, winX, winY, byteAlpha, hasRenderedOnce && !alphaChanged ? &dirty : nullptr);
            QueryPerformanceCounter(&rEnd);
            const double ms = static_cast<double>(rEnd.QuadPart - rStart.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
            pace.Took(ms);
            if (perfSamples < 120) {
                perfRenderSumMs += ms;
                if (ms > perfRenderMaxMs) perfRenderMaxMs = ms;
                ++perfSamples;
                if (perfSamples == 120) {
                    std::ostringstream oss;
                    oss << "[perf] 120-frame render mean=" << (perfRenderSumMs / 120.0)
                        << " ms, max=" << perfRenderMaxMs << " ms (scale=" << g_cat->Scale()
                        << ", canvas=" << surface.size << "px)";
                    LogLine(oss.str());
                }
            }
            lastRasterTime = now;
            lastUploadedAlpha = byteAlpha;
            lastWinX = winX;
            lastWinY = winY;
            lastDoing = g_cat->DoingNow();
            hasRenderedOnce = true;
        } else if (alphaChanged) {
            surface.Show(g_hwnd, winX, winY, byteAlpha, nullptr);
            lastUploadedAlpha = byteAlpha;
            lastWinX = winX;
            lastWinY = winY;
        } else if (winX != lastWinX || winY != lastWinY) {
            SetWindowPos(g_hwnd, nullptr, winX, winY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            lastWinX = winX;
            lastWinY = winY;
        }

        if (!overlayVisible) {
            SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
            overlayVisible = true;
        }
    }

    RestoreSystemCursorsOnly();
    g_island.Close();
    g_mouseHook.Stop();
    UnregisterHotKey(g_hwnd, kHotkeyTogglePause);
    UnregisterHotKey(g_hwnd, kHotkeyPanicExit);
    UnregisterHotKey(g_hwnd, kHotkeyToggleCapture);
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    g_toast.Destroy();

    pace.Destroy();
    surface.Destroy();
    WTSUnRegisterSessionNotification(g_hwnd);
    DestroyWindow(g_hwnd);
    g_hwnd = nullptr;

    RestoreSystemCursorsAndNotifyGuard();
    if (hInstanceMutex) CloseHandle(hInstanceMutex);
    LogLine("=== Dotkin exited cleanly ===");
    return 0;
}
