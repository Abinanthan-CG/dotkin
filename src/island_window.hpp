#pragma once

// The island in a window of the app: the page of src/home in Microsoft's WebView2. It has a thread of its own, so moving,
// loading or closing it never holds up the pet, and everything it needs is in memory only while it is open.
// The page and the app talk in lines like those of settings.ini. Payloads live in synchronized queues owned by Window;
// kMsgIsland and kMsgSay only wake the receiving thread (lParam is unused and ignored).

#include <windows.h>
#include <objbase.h>

#pragma warning(push, 0)
#include <wrl.h>
#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"
#pragma warning(pop)

#include <atomic>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

namespace cat {
namespace island {

constexpr UINT kMsgIsland = WM_APP + 30;         // to the owner: pending message in inbox queue
constexpr UINT kMsgSay = WM_APP + 31;            // to the island: pending message in outbox queue
constexpr UINT kMsgIslandFailed = WM_APP + 32;   // to the owner: island/WebView2 initialization failed
constexpr int kPageResource = 201;
constexpr int kIntroResource = 202;        // the film of the first start
constexpr wchar_t kClass[] = L"DotkinIsland";
constexpr wchar_t kHome[] = L"https://dotkin.example/";

struct Window {
    std::atomic<HWND> hwnd{nullptr};
    std::atomic<bool> running{false};
    std::atomic<bool> closing{false};
    std::atomic<bool> film{false};   // the intro plays over the whole screen: the pet stays away
    WINDOWPLACEMENT before{sizeof(WINDOWPLACEMENT)};
    std::thread thread;
    HWND owner = nullptr;
    std::wstring data;   // the app's data folder
    std::mutex stateMu;
    std::mutex inMu;
    std::deque<std::string> inbox;
    std::mutex outMu;
    std::deque<std::string> outbox;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> view;

    static std::wstring Wide(const std::string& s) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring out(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
        return out;
    }

    static std::string Narrow(const wchar_t* s) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1) return {};
        std::string out(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
        out.resize(static_cast<size_t>(n - 1));
        return out;
    }

    // Is the part of Windows that shows the page there at all?
    static bool Possible() {
        LPWSTR version = nullptr;
        const bool ok = SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) && version;
        CoTaskMemFree(version);
        return ok;
    }

    // Opens the window, or brings it to the front. False: this computer cannot show it.
    bool Open(HWND app, const std::wstring& dataDir) {
        if (running.load() && !closing.load()) {
            HWND h = nullptr;
            { std::lock_guard<std::mutex> lk(stateMu); h = hwnd.load(); }
            if (h) {
                ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(h);
            }
            return true;
        }
        if (thread.joinable()) thread.join();
        if (!Possible()) return false;
        {
            std::lock_guard<std::mutex> lkIn(inMu);
            inbox.clear();
        }
        {
            std::lock_guard<std::mutex> lkOut(outMu);
            outbox.clear();
        }
        owner = app;
        data = dataDir;
        closing.store(false);
        running.store(true);
        thread = std::thread([this] { Run(); });
        return true;
    }

    void Say(const std::string& lines) {
        {
            std::lock_guard<std::mutex> lk(outMu);
            if (outbox.size() >= 64) outbox.pop_front();
            outbox.push_back(lines);
        }
        HWND h = nullptr;
        { std::lock_guard<std::mutex> lk(stateMu); h = hwnd.load(); }
        if (h) PostMessageW(h, kMsgSay, 0, 0);
    }

    bool Pop(std::string& out) {
        std::lock_guard<std::mutex> lk(inMu);
        if (inbox.empty()) return false;
        out = std::move(inbox.front());
        inbox.pop_front();
        return true;
    }

    void FlushOutbox() {
        if (!view) return;
        for (;;) {
            std::string text;
            {
                std::lock_guard<std::mutex> lk(outMu);
                if (outbox.empty()) break;
                text = std::move(outbox.front());
                outbox.pop_front();
            }
            view->PostWebMessageAsString(Wide(text).c_str());
        }
    }

    void FailInit(HWND window) {
        const bool wasClosing = closing.exchange(true);
        if (window && IsWindow(window)) PostMessageW(window, WM_CLOSE, 0, 0);
        if (!wasClosing && owner) PostMessageW(owner, kMsgIslandFailed, 0, 0);
    }

    void Close() {
        HWND h = nullptr;
        {
            std::lock_guard<std::mutex> lk(stateMu);
            closing.store(true);
            h = hwnd.load();
        }
        if (h) PostMessageW(h, WM_CLOSE, 0, 0);
        if (thread.joinable()) thread.join();
    }

    // The page and the intro are inside the program; WebView2 wants them as files.
    bool WritePage() const {
        Unpack(kIntroResource, L"intro.mp4");   // without it the guide simply starts at once
        return Unpack(kPageResource, L"index.html");
    }

    bool Unpack(int resource, const wchar_t* name) const {
        const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));   // 10 = RCDATA
        const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
        if (!loaded) return false;
        CreateDirectoryW((data + L"\\island").c_str(), nullptr);
        std::ofstream out(data + L"\\island\\" + name, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(LockResource(loaded)), SizeofResource(nullptr, found));
        return out.good();
    }

    // Over the whole screen while the intro plays, and back to where it was.
    void Film(bool on) {
        const HWND h = hwnd.load();
        if (!h || film.load() == on) return;
        const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        MONITORINFO screen{sizeof(MONITORINFO)};
        if (on) {
            if (!GetWindowPlacement(h, &before) || !GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &screen)) return;
            film.store(true);
            const RECT& r = screen.rcMonitor;
            SetWindowLongPtrW(h, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            SetWindowPos(h, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            film.store(false);
            SetWindowLongPtrW(h, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
            SetWindowPlacement(h, &before);
            SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    }

    void Fit() const {
        if (!controller) return;
        RECT r{};
        GetClientRect(hwnd.load(), &r);
        controller->put_Bounds(r);
    }

    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self) return DefWindowProcW(h, msg, wParam, lParam);
        switch (msg) {
            case kMsgSay:
                self->FlushOutbox();
                return 0;
            case WM_SIZE:
                if (self->controller) self->controller->put_IsVisible(wParam != SIZE_MINIMIZED);
                self->Fit();
                return 0;
            case WM_ACTIVATE:   // the page draws only while it has the focus
                if (LOWORD(wParam) != WA_INACTIVE && self->controller) self->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                return 0;
            case WM_GETMINMAXINFO: {
                const UINT dpi = GetDpiForWindow(h);
                reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {MulDiv(760, dpi, 96), MulDiv(560, dpi, 96)};
                return 0;
            }
            case WM_DESTROY:
                if (self->controller) self->controller->Close();
                self->view.Reset();
                self->controller.Reset();
                self->film.store(false);
                {
                    std::lock_guard<std::mutex> lk(self->stateMu);
                    self->hwnd.store(nullptr);
                }
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(h, msg, wParam, lParam);
    }

    bool Made(ICoreWebView2Controller* made) {
        using Microsoft::WRL::Callback;
        controller = made;
        controller->get_CoreWebView2(&view);
        Microsoft::WRL::ComPtr<ICoreWebView2_3> three;
        if (!view || FAILED(view.As(&three))) {
            controller->Close();
            view.Reset();
            controller.Reset();
            return false;
        }
        three->SetVirtualHostNameToFolderMapping(L"dotkin.example", (data + L"\\island").c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
        Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
        view->get_Settings(&settings);
        if (settings) {
            settings->put_AreDevToolsEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
        }
        EventRegistrationToken token{};
        view->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>([this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            LPWSTR said = nullptr;
            if (SUCCEEDED(args->TryGetWebMessageAsString(&said)) && said) {
                std::string text = Narrow(said);
                if (text == "film on" || text == "film off") {
                    Film(text == "film on");
                } else if (owner) {
                    {
                        std::lock_guard<std::mutex> lk(inMu);
                        if (inbox.size() >= 64) inbox.pop_front();
                        inbox.push_back(std::move(text));
                    }
                    PostMessageW(owner, kMsgIsland, 0, 0);
                }
            }
            CoTaskMemFree(said);
            return S_OK;
        }).Get(), &token);
        // Nothing but our own page: no links out, no other windows.
        view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            if (!uri || wcsncmp(uri, kHome, wcslen(kHome)) != 0) args->put_Cancel(TRUE);
            CoTaskMemFree(uri);
            return S_OK;
        }).Get(), &token);
        view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            args->put_Handled(TRUE);
            return S_OK;
        }).Get(), &token);
        view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>([this](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
            COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_UNKNOWN_PROCESS_EXITED;
            if (args) args->get_ProcessFailedKind(&kind);
            const bool fatal =
                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE;
            if (fatal || film.load()) {
                Film(false);
            }
            if (fatal) {
                const HWND h = hwnd.load();
                if (h && IsWindow(h)) PostMessageW(h, WM_CLOSE, 0, 0);
            }
            return S_OK;
        }).Get(), &token);
        Fit();
        view->Navigate((std::wstring(kHome) + L"index.html").c_str());
        controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        FlushOutbox();
        return true;
    }

    void Run() {
        using Microsoft::WRL::Callback;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const HINSTANCE app = GetModuleHandleW(nullptr);
        if (FAILED(com) || closing.load()) {
            if (FAILED(com) && !closing.load() && owner) PostMessageW(owner, kMsgIslandFailed, 0, 0);
            running.store(false);
            return;
        }
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Proc;
        wc.hInstance = app;
        wc.hIcon = wc.hIconSm = LoadIconW(app, MAKEINTRESOURCEW(101));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(191, 220, 221));   // the sky of the page, while it loads
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const UINT dpi = GetDpiForSystem();
        const int w = (std::min)(MulDiv(1150, dpi, 96), static_cast<int>(work.right - work.left)), h = (std::min)(MulDiv(780, dpi, 96), static_cast<int>(work.bottom - work.top));
        const HWND made = CreateWindowExW(0, kClass, L"Dotkin", WS_OVERLAPPEDWINDOW, work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
                                          nullptr, nullptr, app, this);
        const bool unpacked = made && !closing.load() && WritePage();
        bool shouldRun = false;
        if (unpacked) {
            std::lock_guard<std::mutex> lk(stateMu);
            if (!closing.load()) {
                hwnd.store(made);
                shouldRun = true;
            }
        }
        if (shouldRun) {
            ShowWindow(made, SW_SHOW);
            SetForegroundWindow(made);
            // The first switch lets the page draw on a computer without a usable graphics card.
            auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
            if (options) options->put_AdditionalBrowserArguments(L"--enable-unsafe-swiftshader --autoplay-policy=no-user-gesture-required");
            const HRESULT envStart = CreateCoreWebView2EnvironmentWithOptions(nullptr, (data + L"\\webview").c_str(), options.Get(),
                Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this](HRESULT envHr, ICoreWebView2Environment* env) -> HRESULT {
                    const HWND window = hwnd.load();
                    if (closing.load() || !window) return S_OK;
                    if (FAILED(envHr) || !env) {
                        FailInit(window);
                        return S_OK;
                    }
                    const HRESULT ctrlStart = env->CreateCoreWebView2Controller(window, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([this](HRESULT ctrlHr, ICoreWebView2Controller* c) -> HRESULT {
                        const HWND wnd = hwnd.load();
                        if (closing.load() || !wnd) {
                            if (c) c->Close();
                            return S_OK;
                        }
                        if (FAILED(ctrlHr) || !c || !Made(c)) FailInit(wnd);
                        return S_OK;
                    }).Get());
                    if (FAILED(ctrlStart)) FailInit(window);
                    return S_OK;
                }).Get());
            if (FAILED(envStart)) FailInit(made);
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else {
            if (made) DestroyWindow(made);
            if (!closing.load() && owner) PostMessageW(owner, kMsgIslandFailed, 0, 0);
        }
        UnregisterClassW(kClass, app);
        DeleteObject(wc.hbrBackground);
        CoUninitialize();
        running.store(false);
    }
};

}  // namespace island
}  // namespace cat
