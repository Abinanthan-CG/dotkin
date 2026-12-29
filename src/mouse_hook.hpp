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
        missedLeftUp_.store(false, std::memory_order_relaxed);
        lastCallbackTick_.store(GetTickCount(), std::memory_order_relaxed);
        lastObservedCb_ = 0;
        firstMissedRawTick_ = 0;
        hasMissedRaw_ = false;
        rawFallbackActive_.store(false, std::memory_order_relaxed);
        lastRehookTick_ = 0;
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
        rawFallbackActive_.store(false, std::memory_order_release);
        MouseInputHook* expected = this;
        s_instance_.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }

    bool IsActive() const {
        return active_.load(std::memory_order_acquire) && !rawFallbackActive_.load(std::memory_order_acquire);
    }

    bool IsRawFallbackActive() const {
        return rawFallbackActive_.load(std::memory_order_acquire);
    }

    // Detects Windows silently dropping WH_MOUSE_LL after a low-level hook timeout:
    // if Raw Input keeps seeing real mouse packets for >= 300 ms with zero hook callbacks,
    // immediately enable Raw Input button/wheel fallback and ask the hook thread to re-register.
    void NoteRawMouseActivity(DWORD nowTick) {
        if (!active_.load(std::memory_order_acquire)) return;
        const DWORD lastCb = lastCallbackTick_.load(std::memory_order_acquire);
        const DWORD sinceCb = static_cast<DWORD>(nowTick - lastCb);
        if (sinceCb < 250) {
            hasMissedRaw_ = false;
            rawFallbackActive_.store(false, std::memory_order_release);
            return;
        }
        if (!hasMissedRaw_ || lastCb != lastObservedCb_) {
            lastObservedCb_ = lastCb;
            firstMissedRawTick_ = nowTick;
            hasMissedRaw_ = true;
            return;
        }
        if (static_cast<DWORD>(nowTick - firstMissedRawTick_) >= 300) {
            rawFallbackActive_.store(true, std::memory_order_release);
            if (threadId_ != 0 && (lastRehookTick_ == 0 || static_cast<DWORD>(nowTick - lastRehookTick_) >= 5000)) {
                lastRehookTick_ = nowTick;
                PostThreadMessageW(threadId_, kMsgRehook, 0, 0);
            }
        }
    }

    // Exposed for deterministic unit tests (also called by LowLevelMouseProc).
    void NoteHookCallback(DWORD nowTick) {
        lastCallbackTick_.store(nowTick, std::memory_order_release);
        rawFallbackActive_.store(false, std::memory_order_release);
    }

    void PushForTest(const MouseEvent& ev) { Push(ev); }
    void SetActiveForTest(bool active, DWORD initTick) {
        active_.store(active, std::memory_order_release);
        lastCallbackTick_.store(initTick, std::memory_order_release);
        lastObservedCb_ = 0;
        hasMissedRaw_ = false;
        rawFallbackActive_.store(false, std::memory_order_release);
    }

    bool Pop(MouseEvent& out) {
        size_t head = head_.load(std::memory_order_relaxed);
        size_t tail = tail_.load(std::memory_order_acquire);
        if (head == tail) {
            if (missedLeftUp_.exchange(false, std::memory_order_acq_rel)) {
                out = MouseEvent{};
                out.kind = MouseEventKind::LeftUp;
                out.tick = GetTickCount();
                return true;
            }
            return false;
        }
        out = queue_[head & kQueueMask];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

private:
    static constexpr UINT kMsgRehook = WM_APP + 1;

    void Push(const MouseEvent& ev) {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t head = head_.load(std::memory_order_acquire);
        if ((tail - head) >= kQueueCap) {
            // Never permanently lose a LeftUp on queue overflow: latch it so Pop() delivers it once drained.
            if (ev.kind == MouseEventKind::LeftUp) {
                missedLeftUp_.store(true, std::memory_order_release);
                if (wakeHwnd_ && wakeMsg_ != 0) {
                    PostMessageW(wakeHwnd_, wakeMsg_, 0, 0);
                }
            }
            return;
        }
        if (ev.kind == MouseEventKind::LeftDown) {
            missedLeftUp_.store(false, std::memory_order_relaxed);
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
                self->NoteHookCallback(nowTick);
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
            if (msg.hwnd == nullptr && msg.message == kMsgRehook) {
                if (hook) UnhookWindowsHookEx(hook);
                hook = SetWindowsHookExW(WH_MOUSE_LL, &LowLevelMouseProc, GetModuleHandleW(nullptr), 0);
                self->active_.store(hook != nullptr, std::memory_order_release);
                if (!hook) break;
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (hook) UnhookWindowsHookEx(hook);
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
    std::atomic<bool> rawFallbackActive_{false};
    std::atomic<uint32_t> lastCallbackTick_{0};
    std::atomic<bool> missedLeftUp_{false};
    DWORD lastObservedCb_ = 0;
    DWORD firstMissedRawTick_ = 0;
    bool hasMissedRaw_ = false;
    DWORD lastRehookTick_ = 0;

    MouseEvent queue_[kQueueCap]{};
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};

// Returns true if a WH_MOUSE_LL wheel event should be delivered to the pet.
// Suppresses Windows-synthesized Precision Touchpad duplicates (even if the hook
// stamped tick T slightly before Raw Input HID stamped T+1) while never dropping
// a real physical mouse wheel turned shortly after a touchpad swipe.
inline bool ShouldDeliverHookWheel(DWORD evTick,
                                   bool hasTouchpadScroll,
                                   DWORD lastTouchpadTick,
                                   bool hasPhysicalWheel,
                                   DWORD lastPhysicalWheelTick) {
    if (hasPhysicalWheel) {
        const int32_t physDelta = static_cast<int32_t>(evTick - lastPhysicalWheelTick);
        if (physDelta >= -25 && physDelta <= 25) return true;
    }
    if (!hasTouchpadScroll) return true;
    const int32_t tpDelta = static_cast<int32_t>(evTick - lastTouchpadTick);
    return tpDelta < -25 || tpDelta >= 75;
}

// Safe across 32-bit GetTickCount() rollover and >24.9-day idle stretches:
// checks whether liiTime represents new non-mouse session input.
inline bool IsNewNonMouseInput(uint32_t liiTime,
                               uint32_t& lastInputTick,
                               uint32_t mouseTick,
                               uint32_t nowTick) {
    if (liiTime == lastInputTick) return false;
    lastInputTick = liiTime;
    const uint32_t mouseAge = static_cast<uint32_t>(nowTick - mouseTick);
    const uint32_t inputAge = static_cast<uint32_t>(nowTick - liiTime);
    if (mouseAge >= 1000u && inputAge < 1000u) return true;
    const int32_t delta = static_cast<int32_t>(liiTime - mouseTick);
    return delta > 35;
}

}  // namespace cat
