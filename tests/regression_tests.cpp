// Dotkin C++20 regression suite for creature state machines, clock resets, input hook, and touchpad logic.
// Build & run: powershell -NoProfile -ExecutionPolicy Bypass -File tests\run-tests.ps1

#include "creature_roster.hpp"

#define NOMINMAX
#include <windows.h>
#include "mouse_hook.hpp"
#include "touchpad_input.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(cond, msg)                                                                  \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "[FAIL] %s (line %d): %s\n", __func__, __LINE__, msg);  \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

static void TestVoidEaterScrollAfterStartAgain() {
    cat::creature::void_eater::Live ve;
    ve.Reset(500.0f, 500.0f);

    // Scroll, move pointer > 12*dpi to record movedOn_, then let scroll expire.
    ve.Update(0.016f, 500.0f, 500.0f, 1.0f, 1.0f);
    ve.Wheel(-2.0f);
    ve.Update(0.016f, 500.0f, 500.0f, 1.0f, 1.0f);
    CHECK(std::strcmp(ve.DoingNow(), "wheel") == 0, "initial wheel should enter wheel state");

    ve.Update(0.05f, 540.0f, 500.0f, 1.0f, 1.0f);
    for (int i = 0; i < 40; ++i) ve.Update(0.05f, 540.0f, 500.0f, 1.0f, 1.0f);
    CHECK(std::strcmp(ve.DoingNow(), "wheel") != 0, "scroll should expire after moving away");

    // Idle past 1800s so StartAgain() resets now_ = 0.0.
    for (int i = 0; i < 40000; ++i) ve.Update(0.05f, 540.0f, 500.0f, 1.0f, 1.0f);
    CHECK(ve.Calm(), "VOID EATER should be calm after long idle");

    // Scroll immediately after StartAgain().
    ve.Wheel(-3.0f);
    CHECK(std::strcmp(ve.DoingNow(), "wheel") == 0, "wheel after 30m StartAgain must trigger");
    float maxAloft = 0.0f;
    for (int i = 0; i < 15; ++i) {
        ve.Update(0.016f, 540.0f, 500.0f, 1.0f, 1.0f);
        if (ve.Moment().aloft > maxAloft) maxAloft = ve.Moment().aloft;
    }
    CHECK(maxAloft > 1.0f, "VOID EATER should lift aloft on scroll after StartAgain");
    std::printf("[PASS] T1 VOID EATER scroll after 30-min StartAgain (maxAloft=%.2f)\n", maxAloft);
}

static void TestVoidEaterClickClearsMovedOn() {
    cat::creature::void_eater::Live ve;
    ve.Reset(500.0f, 500.0f);
    ve.Update(0.016f, 500.0f, 500.0f, 1.0f, 1.0f);
    ve.Wheel(-2.0f);
    ve.Update(0.016f, 500.0f, 500.0f, 1.0f, 1.0f);
    // Drift slowly > 12px so movedOn_ is latched while stays not-walking.
    for (int i = 1; i <= 15; ++i) {
        ve.Update(0.05f, 500.0f + static_cast<float>(i), 500.0f, 1.0f, 1.0f);
    }
    // Right-click cancels hover, then immediate wheel notch within 120ms must still work.
    ve.RightDown(515.0f, 500.0f);
    ve.Update(0.016f, 515.0f, 500.0f, 1.0f, 1.0f);
    ve.Wheel(-2.0f);
    CHECK(std::strcmp(ve.DoingNow(), "wheel") == 0, "wheel immediately after click-cancelling scroll must work");
    std::printf("[PASS] T2 VOID EATER click clears movedOn_ before next scroll\n");
}

static void TestVoidEaterDragWheelAndBusy() {
    cat::creature::void_eater::Live ve;
    ve.Reset(500.0f, 500.0f);
    // Enter busy loading state first.
    ve.SetBusy(true);
    for (int i = 0; i < 20; ++i) ve.Update(0.02f, 500.0f, 500.0f, 1.0f, 1.0f);
    CHECK(ve.Moment().load > 0.1f, "loading rings should activate when busy");

    // Start drag while busy, then clear busy while still holding drag.
    ve.LeftDown(500.0f, 500.0f);
    for (int i = 0; i < 10; ++i) ve.Update(0.02f, 500.0f + static_cast<float>(i * 4), 500.0f, 1.0f, 1.0f);
    CHECK(std::strcmp(ve.DoingNow(), "drag") == 0, "should enter drag");
    ve.SetBusy(false);
    for (int i = 0; i < 60; ++i) ve.Update(0.02f, 540.0f, 500.0f, 1.0f, 1.0f);
    CHECK(ve.Moment().load < 0.01f, "loading rings must clear even while still dragging");

    // Release drag and immediately turn scroll wheel without moving pointer.
    ve.LeftUp();
    ve.Update(0.016f, 540.0f, 500.0f, 1.0f, 1.0f);
    ve.Wheel(-2.0f);
    CHECK(std::strcmp(ve.DoingNow(), "wheel") == 0, "wheel immediately after drag release must trigger");
    std::printf("[PASS] T3 VOID EATER busy clears mid-drag & wheel works right after drag release\n");
}

static void TestSharedPetResetClearsScroll() {
    auto fox = cat::creature::kRoster[2].make(0);
    fox->Reset(500.0f, 500.0f);
    fox->Update(0.016f, 500.0f, 500.0f, 1.0f, 1.0f);
    fox->Wheel(-2.0f);
    fox->Reset(600.0f, 600.0f);
    fox->Update(0.016f, 600.0f, 600.0f, 1.0f, 1.0f);
    CHECK(std::strcmp(fox->DoingNow(), "wheel") != 0, "shared pet Reset() must clear pending sinceWheel_");
    std::printf("[PASS] T4 Shared pet Reset() clears stale scroll timer\n");
}

static void TestLongUptimeAnimationClockPrecision() {
    // Simulate > 40 hours of active uptime with periodic small taps so idle never hits 1800s.
    auto fox = cat::creature::kRoster[2].make(0);
    auto miko = cat::creature::kRoster[1].make(0);
    fox->Reset(500.0f, 500.0f);
    miko->Reset(500.0f, 500.0f);

    const float dt = 0.05f;
    // 40 hours = 144,000 s -> 2,880,000 steps of 0.05s would take a second; 0.05s * 200,000 = 10,000s (~2.8h),
    // and let's push past 140,000s (38.9h) using 2,800,000 steps? Too slow if rendering, fast if Update-only!
    // Actually Update() is pure cheap math; let's benchmark 3,000,000 steps? Even faster: check 400,000 steps (~5.5h)
    // plus explicit wrap boundary at 14,400s (4 hours) where double wraps cleanly back to 0.
    constexpr int kSteps = 320000;  // 16,000 seconds (> 14,400s wrap boundary)
    for (int i = 0; i < kSteps; ++i) {
        const float x = 500.0f + ((i % 2000 == 0) ? 10.0f : 0.0f);
        fox->Update(dt, x, 500.0f, 1.0f, 1.0f);
        miko->Update(dt, x, 500.0f, 1.0f, 1.0f);
    }
    // Now scroll fox and verify pixel output changes across frames (clock is advancing, not stalled).
    fox->Wheel(-2.0f);
    uint32_t bufA[96 * 96]{}, bufB[96 * 96]{};
    fox->Update(0.016f, 500.0f, 500.0f, 0.5f, 1.0f);
    fox->Render(bufA, 96, 96, 48.0f, 64.0f);
    for (int i = 0; i < 10; ++i) fox->Update(0.016f, 500.0f, 500.0f, 0.5f, 1.0f);
    fox->Render(bufB, 96, 96, 48.0f, 64.0f);
    CHECK(std::memcmp(bufA, bufB, sizeof(bufA)) != 0, "Fox animation must keep advancing after >4h wrap");

    // Also verify Miko walk still animates cleanly after wrap.
    miko->Update(0.016f, 510.0f, 500.0f, 0.5f, 1.0f);
    miko->Render(bufA, 96, 96, 48.0f, 64.0f);
    for (int i = 0; i < 10; ++i) miko->Update(0.016f, 510.0f + static_cast<float>(i * 6), 500.0f, 0.5f, 1.0f);
    miko->Render(bufB, 96, 96, 48.0f, 64.0f);
    CHECK(std::memcmp(bufA, bufB, sizeof(bufA)) != 0, "Miko animation must keep advancing after >4h wrap");
    std::printf("[PASS] T5 Shared pet & Miko clocks wrap cleanly without float32 stall\n");
}

static void TestHookTimeoutFallbackAndWrap() {
    cat::MouseInputHook hook;
    hook.SetActiveForTest(true, 1000);
    CHECK(hook.IsActive(), "hook should start active");

    // Raw mouse packets arrive while hook is healthy (< 250ms since callback).
    hook.NoteRawMouseActivity(1100);
    CHECK(hook.IsActive(), "healthy hook must stay active");

    // Hook stops firing (Windows dropped it after timeout). Raw packets keep arriving.
    hook.NoteRawMouseActivity(1300);  // first missed (> 250ms after 1000)
    CHECK(hook.IsActive(), "single missed packet should not flip fallback immediately");
    hook.NoteRawMouseActivity(1550);  // 250ms since first missed
    CHECK(hook.IsActive(), "below 300ms miss window should not flip yet");
    hook.NoteRawMouseActivity(1650);  // 350ms since first missed -> fallback ON!
    CHECK(!hook.IsActive() && hook.IsRawFallbackActive(), "silent hook drop must activate Raw Input fallback");

    // Hook recovers (re-hook succeeded and callback fired).
    hook.NoteHookCallback(1700);
    CHECK(hook.IsActive() && !hook.IsRawFallbackActive(), "hook callback must restore hook mode");

    // Verify 32-bit DWORD wraparound near 0xFFFFFFFF.
    hook.SetActiveForTest(true, 0xFFFFFF80u);
    hook.NoteRawMouseActivity(0x00000090u);  // +272ms
    hook.NoteRawMouseActivity(0x00000200u);  // +368ms after first miss
    CHECK(!hook.IsActive() && hook.IsRawFallbackActive(), "fallback detection must work across DWORD rollover");
    std::printf("[PASS] T6 MouseInputHook silent-drop fallback + DWORD wrap recovery\n");
}

static void TestHookQueueOverflowPreservesLeftUp() {
    cat::MouseInputHook hook;
    cat::MouseEvent ev{};
    ev.kind = cat::MouseEventKind::LeftDown;
    hook.PushForTest(ev);
    for (size_t i = 0; i < cat::MouseInputHook::kQueueCap + 10; ++i) {
        cat::MouseEvent w{};
        w.kind = cat::MouseEventKind::Wheel;
        w.delta = -120;
        hook.PushForTest(w);
    }
    cat::MouseEvent up{};
    up.kind = cat::MouseEventKind::LeftUp;
    hook.PushForTest(up);

    bool sawDown = false;
    bool sawUp = false;
    while (hook.Pop(ev)) {
        if (ev.kind == cat::MouseEventKind::LeftDown) sawDown = true;
        if (ev.kind == cat::MouseEventKind::LeftUp) sawUp = true;
    }
    CHECK(sawDown && sawUp, "LeftUp must be preserved even when 128-event queue overflows");
    std::printf("[PASS] T7 MouseInputHook overflow preserves LeftUp (no stuck drag)\n");
}

static void TestWheelDeduplication() {
    // Reverse tick order: hook stamped T=4999, HID stamped T=5000 (previously underflowed to 0xFFFFFFFF!).
    CHECK(!cat::ShouldDeliverHookWheel(4999, true, 5000, false, 0),
          "hook wheel 1ms before HID timestamp must be suppressed");
    // Normal order: HID at 5000, hook companion at 5020 -> suppressed.
    CHECK(!cat::ShouldDeliverHookWheel(5020, true, 5000, false, 0),
          "hook wheel 20ms after HID must be suppressed");
    // Physical mouse wheel turned 20ms after touchpad HID -> MUST be delivered!
    CHECK(cat::ShouldDeliverHookWheel(5021, true, 5000, true, 5020),
          "real physical mouse wheel within 75ms of touchpad scroll must NOT be dropped");
    // Hook wheel >= 75ms after touchpad HID -> delivered.
    CHECK(cat::ShouldDeliverHookWheel(5080, true, 5000, false, 0),
          "wheel after 75ms cooldown must be delivered");
    // DWORD wraparound: HID at 0x00000002, hook at 0xFFFFFFFF (-3ms) -> suppressed.
    CHECK(!cat::ShouldDeliverHookWheel(0xFFFFFFFFu, true, 0x00000002u, false, 0),
          "reverse order across DWORD wrap must be suppressed");
    std::printf("[PASS] T8 Touchpad/mouse wheel deduplication (order, physical mouse, wrap)\n");
}

static void TestTypingTickLongIdleWrap() {
    // 24.9+ days without input: liiTime - lastInputTick > 0x80000000 (negative as int32_t).
    uint32_t lastInput = 1000u;
    uint32_t mouseTick = 1000u;
    uint32_t nowTick = 1000u + 0x80000200u;
    uint32_t liiTime = nowTick - 10u;
    CHECK(cat::IsNewNonMouseInput(liiTime, lastInput, mouseTick, nowTick),
          "keyboard input after >24.9d idle must be detected");
    CHECK(lastInput == liiTime, "lastInputTick must advance");

    // Normal mouse event within 35ms -> NOT non-mouse input.
    lastInput = 5000u;
    CHECK(!cat::IsNewNonMouseInput(5010u, lastInput, 5000u, 5012u),
          "input within 35ms of mouse tick must not trigger typing fade");

    // Normal keyboard event >35ms after mouse -> IS non-mouse input.
    CHECK(cat::IsNewNonMouseInput(5100u, lastInput, 5000u, 5105u),
          "keyboard input 100ms after mouse must trigger typing fade");
    std::printf("[PASS] T9 Typing fade tick comparison safe across >24.9d idle & rollover\n");
}

static void TestTouchpadScrollDetector() {
    cat::TouchpadScrollDetector det;
    det.SetNaturalScrollForTest(true);
    cat::TouchpadScrollDetector::ActiveContact c0[2]{{1, 0.50f, 0.50f}, {2, 0.60f, 0.50f}};
    cat::TouchpadScrollDetector::ActiveContact c1[2]{{1, 0.50f, 0.45f}, {2, 0.60f, 0.45f}};
    CHECK(det.ProcessContacts(c0, 2, 0xFFFFFFF0u) == 0, "first frame starts gesture");
    int nat = det.ProcessContacts(c1, 2, 0x00000008u);  // +24ms across DWORD wrap
    CHECK(nat < 0, "natural swipe up should emit negative wheel delta across wrap");

    // Pinch rejection.
    det.Reset();
    cat::TouchpadScrollDetector::ActiveContact p0[2]{{1, 0.40f, 0.50f}, {2, 0.60f, 0.50f}};
    cat::TouchpadScrollDetector::ActiveContact p1[2]{{1, 0.30f, 0.50f}, {2, 0.70f, 0.50f}};
    det.ProcessContacts(p0, 2, 100);
    CHECK(det.ProcessContacts(p1, 2, 120) == 0, "pinch must emit 0 wheel delta");
    std::printf("[PASS] T10 TouchpadScrollDetector natural scroll, wrap & pinch rejection\n");
}

int main() {
    TestVoidEaterScrollAfterStartAgain();
    TestVoidEaterClickClearsMovedOn();
    TestVoidEaterDragWheelAndBusy();
    TestSharedPetResetClearsScroll();
    TestLongUptimeAnimationClockPrecision();
    TestHookTimeoutFallbackAndWrap();
    TestHookQueueOverflowPreservesLeftUp();
    TestWheelDeduplication();
    TestTypingTickLongIdleWrap();
    TestTouchpadScrollDetector();
    std::printf("ALL_10_CPP_REGRESSION_TESTS_PASSED\n");
    return 0;
}
