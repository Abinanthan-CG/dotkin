#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "cat_math.hpp"

namespace cat {

// Lightweight click-through, non-activating pill toast in the same UIAccess band.
// Never steals focus, never triggers notification sounds, never clutters Action Center.
class ToastHud {
public:
    bool Create(HINSTANCE hInst) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"DotkinToastHud";
        RegisterClassExW(&wc);

        DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        hwnd_ = CreateWindowExW(
            exStyle, wc.lpszClassName, L"", WS_POPUP,
            0, 0, 10, 10, nullptr, nullptr, hInst, nullptr);
        return hwnd_ != nullptr;
    }

    bool HasWindow() const { return hwnd_ != nullptr; }

    bool SetExcludeFromCapture(bool exclude) {
        if (!hwnd_) return false;
        constexpr DWORD kWdaNone = 0x00000000;
        constexpr DWORD kWdaExcludeFromCapture = 0x00000011;
        return SetWindowDisplayAffinity(hwnd_, exclude ? kWdaExcludeFromCapture : kWdaNone) != FALSE;
    }

    void Destroy() {
        ReleaseSurface();
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    void Show(const std::wstring& text, uint8_t dotR = 238, uint8_t dotG = 184, uint8_t dotB = 59) {
        if (!hwnd_) return;
        text_ = text;
        dotR_ = dotR; dotG_ = dotG; dotB_ = dotB;
        startMs_ = GetTickCount64();
        active_ = true;
        dirty_ = true;
        lastAlpha_ = 0;
    }

    bool IsActive() const { return active_; }

    void Update() {
        if (!active_ || !hwnd_) return;
        ULONGLONG elapsed = GetTickCount64() - startMs_;
        constexpr ULONGLONG kFadeInMs = 110;
        constexpr ULONGLONG kHoldMs = 1250;
        constexpr ULONGLONG kFadeOutMs = 240;
        constexpr ULONGLONG kTotalMs = kFadeInMs + kHoldMs + kFadeOutMs;

        if (elapsed >= kTotalMs) {
            active_ = false;
            if (visible_) {
                ShowWindow(hwnd_, SW_HIDE);
                visible_ = false;
            }
            return;
        }

        float alphaF = 1.0f;
        if (elapsed < kFadeInMs) {
            alphaF = static_cast<float>(elapsed) / static_cast<float>(kFadeInMs);
        } else if (elapsed > kFadeInMs + kHoldMs) {
            alphaF = 1.0f - static_cast<float>(elapsed - kFadeInMs - kHoldMs) / static_cast<float>(kFadeOutMs);
        }
        uint8_t byteAlpha = static_cast<uint8_t>(std::clamp(std::lround(alphaF * 255.0f), 0L, 255L));

        if (dirty_) {
            RebuildBitmap();
            dirty_ = false;
        }

        if (byteAlpha != lastAlpha_ || !visible_) {
            HDC hdcScreen = GetDC(nullptr);
            POINT ptDst{posX_, posY_};
            POINT ptSrc{0, 0};
            SIZE sz{width_, height_};
            BLENDFUNCTION bf{AC_SRC_OVER, 0, byteAlpha, AC_SRC_ALPHA};
            UpdateLayeredWindow(hwnd_, hdcScreen, &ptDst, &sz, hdcMem_, &ptSrc, 0, &bf, ULW_ALPHA);
            ReleaseDC(nullptr, hdcScreen);
            if (!visible_) {
                ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
                visible_ = true;
            }
            lastAlpha_ = byteAlpha;
        }
    }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void ReleaseSurface() {
        if (hdcMem_) {
            if (hOldBmp_) SelectObject(hdcMem_, hOldBmp_);
            if (hDib_) DeleteObject(hDib_);
            DeleteDC(hdcMem_);
            hdcMem_ = nullptr;
            hDib_ = nullptr;
            hOldBmp_ = nullptr;
            bits_ = nullptr;
        }
    }

    void RebuildBitmap() {
        POINT cursorPt{};
        GetCursorPos(&cursorPt);
        HMONITOR mon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);

        // Estimate scale from monitor height (1080 -> ~1.0, 1440+ -> ~1.25)
        UINT dpiX = 96, dpiY = 96;
        using GetDpiForMonFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        HMODULE hShcore = GetModuleHandleW(L"shcore.dll");
        auto pGetDpi = hShcore ? reinterpret_cast<GetDpiForMonFn>(GetProcAddress(hShcore, "GetDpiForMonitor")) : nullptr;
        if (pGetDpi && mon) pGetDpi(mon, 0, &dpiX, &dpiY);
        float dpiScale = std::max(1.0f, static_cast<float>(dpiX) / 96.0f);

        int fontPx = static_cast<int>(std::lround(15.0f * dpiScale));
        HFONT hFont = CreateFontW(
            -fontPx, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        HDC hdcScreen = GetDC(nullptr);
        HDC hdcText = CreateCompatibleDC(hdcScreen);
        HGDIOBJ oldFont = SelectObject(hdcText, hFont);
        RECT textRc{0, 0, 0, 0};
        DrawTextW(hdcText, text_.c_str(), static_cast<int>(text_.size()), &textRc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);

        int padL = static_cast<int>(std::lround(34.0f * dpiScale));
        int padR = static_cast<int>(std::lround(18.0f * dpiScale));
        int padY = static_cast<int>(std::lround(10.0f * dpiScale));
        int textW = textRc.right - textRc.left;
        int textH = textRc.bottom - textRc.top;
        width_ = std::max(static_cast<int>(std::lround(150.0f * dpiScale)), textW + padL + padR);
        height_ = textH + padY * 2;

        // Render crisp white text onto a separate black scratch DIB to recover clean AA alpha.
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width_;
        bmi.bmiHeader.biHeight = -height_;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* textBits = nullptr;
        HBITMAP hTextBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &textBits, nullptr, 0);
        HGDIOBJ oldTextBmp = SelectObject(hdcText, hTextBmp);
        std::memset(textBits, 0, width_ * height_ * sizeof(uint32_t));
        SetBkMode(hdcText, TRANSPARENT);
        SetTextColor(hdcText, RGB(255, 255, 255));
        RECT drawRc{padL, padY, width_ - padR, height_ - padY};
        DrawTextW(hdcText, text_.c_str(), static_cast<int>(text_.size()), &drawRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();

        // Recreate target layered DIB
        ReleaseSurface();
        hdcMem_ = CreateCompatibleDC(hdcScreen);
        hDib_ = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits_, nullptr, 0);
        hOldBmp_ = SelectObject(hdcMem_, hDib_);

        auto* dst = static_cast<uint32_t*>(bits_);
        auto* srcText = static_cast<uint32_t*>(textBits);
        std::memset(dst, 0, width_ * height_ * sizeof(uint32_t));

        const float halfW = width_ * 0.5f;
        const float halfH = height_ * 0.5f;
        const float radius = halfH - 2.0f;
        const float boxX = halfW - radius - 2.0f;
        const float dotCx = 17.5f * dpiScale;
        const float dotCy = halfH;
        const float dotR = 4.6f * dpiScale;

        for (int y = 0; y < height_; ++y) {
            float py = static_cast<float>(y) + 0.5f;
            float dy = std::abs(py - halfH);
            for (int x = 0; x < width_; ++x) {
                float px = static_cast<float>(x) + 0.5f;
                float dx = std::max(0.0f, std::abs(px - halfW) - boxX);
                float dPill = FastHypot(dx, dy) - radius;
                if (dPill > 1.5f) continue;

                uint32_t pxOut = 0;
                float pillCov = Clamp(0.6f - dPill, 0.0f, 1.0f);
                if (pillCov > 0.0f) {
                    // Crisp subtle light border + dark pill fill
                    BlendPremul(pxOut, 246, 246, 243, pillCov * 0.22f);
                    float innerCov = Clamp(-0.9f - dPill, 0.0f, 1.0f);
                    if (innerCov > 0.0f) {
                        BlendPremul(pxOut, 18, 18, 22, innerCov * 0.92f);
                    }
                }

                // Amber / status accent dot
                float dDot = FastHypot(px - dotCx, py - dotCy) - dotR;
                float dotCov = Clamp(0.65f - dDot, 0.0f, 1.0f);
                if (dotCov > 0.0f) {
                    BlendPremul(pxOut, dotR_, dotG_, dotB_, dotCov);
                }

                // Composite anti-aliased text luminance as alpha
                uint32_t tpx = srcText[y * width_ + x];
                uint8_t lum = static_cast<uint8_t>((tpx >> 8) & 0xFF);
                if (lum > 0) {
                    BlendPremul(pxOut, 246, 246, 243, static_cast<float>(lum) / 255.0f);
                }
                dst[y * width_ + x] = pxOut;
            }
        }

        SelectObject(hdcText, oldTextBmp);
        SelectObject(hdcText, oldFont);
        DeleteObject(hTextBmp);
        DeleteObject(hFont);
        DeleteDC(hdcText);
        ReleaseDC(nullptr, hdcScreen);

        // Anchor bottom-center of the active monitor's work area (just above taskbar)
        int workW = mi.rcWork.right - mi.rcWork.left;
        posX_ = mi.rcWork.left + (workW - width_) / 2;
        posY_ = mi.rcWork.bottom - height_ - static_cast<int>(std::lround(26.0f * dpiScale));
    }

    HWND hwnd_ = nullptr;
    HDC hdcMem_ = nullptr;
    HBITMAP hDib_ = nullptr;
    HGDIOBJ hOldBmp_ = nullptr;
    void* bits_ = nullptr;

    std::wstring text_;
    uint8_t dotR_ = 238, dotG_ = 184, dotB_ = 59;
    ULONGLONG startMs_ = 0;
    bool active_ = false;
    bool visible_ = false;
    bool dirty_ = false;
    uint8_t lastAlpha_ = 0;
    int width_ = 0;
    int height_ = 0;
    int posX_ = 0;
    int posY_ = 0;
};

}  // namespace cat
