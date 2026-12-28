#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace cat {

enum class MouseEventKind : uint8_t {
    None = 0,
    LeftDown,
    LeftUp,
    RightDown,
    MiddleDown,
    Wheel,
    HWheel,
};

struct MouseEvent {
    MouseEventKind kind = MouseEventKind::None;
    int32_t x = 0;
    int32_t y = 0;
    int32_t delta = 0;
    DWORD tick = 0;
    bool injected = false;
};

// Dedicated-thread low-level mouse hook (WH_MOUSE_LL — mouse-only, zero DLL injection,
// zero keyboard hooking). Runs on its own message pump with an O(1) lock-free SPSC ring
// buffer so mouse & Precision Touchpad clicks/taps/drags/wheels never stutter even during
// CPU SDF rendering.
class MouseInputHook {
public:
    static constexpr size_t kQueueCap = 128;  // Power of 2
    static constexpr size_t kQueueMask = kQueueCap - 1;

    MouseInputHook() = default;
    ~MouseInputHook() { Stop(); }

    MouseInputHook(const MouseInputHook&) = delete;
    MouseInputHook& operator=(const MouseInputHook&) = delete;

    bool Start(HWND wakeHwnd, UINT wakeMsg, std::atomic<uint32_t>* lastMouseTick) {
        if (thread_) return active_.load();
        wakeHwnd_ = wakeHwnd;
        wakeMsg_ = wakeMsg;
        lastMouseTick_ = lastMouseTick;
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        active_.store(false, std::memory_order_relaxed);
        readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!readyEvent_) return false;

        s_instance_.store(this, std::memory_order_release);
        thread_ = CreateThread(nullptr, 0, &ThreadProc, this, 0, &threadId_);
        if (!thread_) {
            CloseHandle(readyEvent_);
            readyEvent_ = nullptr;
            s_instance_.store(nullptr, std::memory_order_release);
            return false;
        }

        WaitForSingleObject(readyEvent_, 2000);
        CloseHandle(readyEvent_);
        readyEvent_ = nullptr;
        return active_.load(std::memory_order_acquire);
    }

    void Stop() {
        if (!thread_) return;
        if (threadId_ != 0) {
            PostThreadMessageW(threadId_, WM_QUIT, 0, 0);
        }
        WaitForSingleObject(thread_, 1500);
        CloseHandle(thread_);
        thread_ = nullptr;
        threadId_ = 0;
        active_.store(false, std::memory_order_release);
        MouseInputHook* expected = this;
        s_instance_.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }

    bool IsActive() const {
        return active_.load(std::memory_order_acquire);
    }

    bool Pop(MouseEvent& out) {
        size_t head = head_.load(std::memory_order_relaxed);
        size_t tail = tail_.load(std::memory_order_acquire);
        if (head == tail) return false;
        out = queue_[head & kQueueMask];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

private:
    void Push(const MouseEvent& ev) {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t head = head_.load(std::memory_order_acquire);
        if ((tail - head) >= kQueueCap) {
            // Drop oldest if main thread was stalled; never block inside WH_MOUSE_LL.
            return;
        }
        queue_[tail & kQueueMask] = ev;
        tail_.store(tail + 1, std::memory_order_release);
        if (wakeHwnd_ && wakeMsg_ != 0) {
            PostMessageW(wakeHwnd_, wakeMsg_, 0, 0);
        }
    }

    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
        if (nCode == HC_ACTION && lParam != 0) {
            MouseInputHook* self = s_instance_.load(std::memory_order_acquire);
            if (self) {
                const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
                const DWORD nowTick = GetTickCount();
                if (self->lastMouseTick_) {
                    self->lastMouseTick_->store(nowTick, std::memory_order_relaxed);
                }
                const bool injected = ((ms->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) != 0);

                MouseEvent ev{};
                ev.x = ms->pt.x;
                ev.y = ms->pt.y;
                ev.tick = nowTick;
                ev.injected = injected;

                switch (wParam) {
                    case WM_LBUTTONDOWN:
                        ev.kind = MouseEventKind::LeftDown;
                        self->Push(ev);
                        break;
                    case WM_LBUTTONUP:
                        ev.kind = MouseEventKind::LeftUp;
                        self->Push(ev);
                        break;
                    case WM_RBUTTONDOWN:
                        ev.kind = MouseEventKind::RightDown;
                        self->Push(ev);
                        break;
                    case WM_MBUTTONDOWN:
                        ev.kind = MouseEventKind::MiddleDown;
                        self->Push(ev);
                        break;
                    case WM_MOUSEWHEEL:
                        ev.kind = MouseEventKind::Wheel;
                        ev.delta = static_cast<int32_t>(static_cast<SHORT>(HIWORD(ms->mouseData)));
                        if (ev.delta != 0) self->Push(ev);
                        break;
                    case WM_MOUSEHWHEEL:
                        ev.kind = MouseEventKind::HWheel;
                        ev.delta = static_cast<int32_t>(static_cast<SHORT>(HIWORD(ms->mouseData)));
                        if (ev.delta != 0) self->Push(ev);
                        break;
                    default:
                        break;
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    static DWORD WINAPI ThreadProc(LPVOID param) {
        auto* self = static_cast<MouseInputHook*>(param);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        // Ensure message queue exists before signaling readiness.
        MSG msg{};
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

        HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, &LowLevelMouseProc, GetModuleHandleW(nullptr), 0);
        self->active_.store(hook != nullptr, std::memory_order_release);
        if (self->readyEvent_) SetEvent(self->readyEvent_);

        if (!hook) return 1;

        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        UnhookWindowsHookEx(hook);
        self->active_.store(false, std::memory_order_release);
        return 0;
    }

    static inline std::atomic<MouseInputHook*> s_instance_{nullptr};

    HANDLE thread_ = nullptr;
    DWORD threadId_ = 0;
    HANDLE readyEvent_ = nullptr;
    HWND wakeHwnd_ = nullptr;
    UINT wakeMsg_ = 0;
    std::atomic<uint32_t>* lastMouseTick_ = nullptr;
    std::atomic<bool> active_{false};

    MouseEvent queue_[kQueueCap]{};
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};

}  // namespace cat
