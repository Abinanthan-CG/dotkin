#pragma once

#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace cat {

// Keylogger-free Windows Precision Touchpad (HID Usage Page 0x0D, Usage 0x05)
// two-finger scroll detector using Raw Input (RIDEV_INPUTSINK).
// Rejects 1-finger moves, 3+ finger gestures, palm contacts (Confidence=0),
// and pinch-to-zoom while staying silky smooth on slow quantized scroll frames.
class TouchpadScrollDetector {
public:
    struct ActiveContact {
        ULONG id = 0;
        float x = 0.0f;
        float y = 0.0f;
    };

    TouchpadScrollDetector() {
        ReloadScrollDirection();
    }

    void ReloadScrollDirection() {
        // Windows Precision Touchpad default (0): "Down motion scrolls up" (natural scrolling).
        // Value 1: "Down motion scrolls down" (classic scrolling).
        DWORD val = 0;
        DWORD sz = sizeof(val);
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad",
                L"ScrollDirection",
                RRF_RT_REG_DWORD,
                nullptr,
                &val,
                &sz) == ERROR_SUCCESS) {
            naturalScroll_ = (val == 0);
        } else {
            naturalScroll_ = true;
        }
    }

    void SetNaturalScrollForTest(bool natural) {
        naturalScroll_ = natural;
    }

    // Processes a RIM_TYPEHID RAWINPUT packet.
    // Returns equivalent Win32 mouse-wheel delta (positive = scroll up, negative = scroll down, 0 = none).
    // If outIsTouchpad is non-null, sets it to true whenever the packet came from a Precision Touchpad.
    int ProcessRawHid(const RAWINPUT* raw, DWORD nowTick, bool* outIsTouchpad = nullptr) {
        if (outIsTouchpad) *outIsTouchpad = false;
        if (!raw || raw->header.dwType != RIM_TYPEHID) return 0;
        const RAWHID& hid = raw->data.hid;
        if (hid.dwSizeHid == 0 || hid.dwCount == 0) return 0;

        const DeviceCaps* dev = GetOrLoadDevice(raw->header.hDevice);
        if (!dev || !dev->isTouchpad) return 0;
        if (outIsTouchpad) *outIsTouchpad = true;

        int totalWheelDelta = 0;
        const BYTE* base = hid.bRawData;
        for (DWORD r = 0; r < hid.dwCount; ++r) {
            const BYTE* report = base + static_cast<size_t>(r) * hid.dwSizeHid;
            totalWheelDelta += ProcessReport(*dev, report, hid.dwSizeHid, nowTick);
        }
        return totalWheelDelta;
    }

    // Direct contact-frame entrypoint (used both by ProcessReport and unit tests).
    int ProcessContacts(const ActiveContact* contacts, int count, DWORD nowTick) {
        if (count != 2 || !contacts) {
            ResetGesture();
            return 0;
        }

        const ActiveContact& a = contacts[0];
        const ActiveContact& b = contacts[1];
        if (a.id == b.id) {
            ResetGesture();
            return 0;
        }

        int wheelDelta = 0;
        if (hasPrevPair_ && (nowTick - prevPairTick_ <= 180)) {
            const ActiveContact* p0 = nullptr;
            const ActiveContact* p1 = nullptr;
            if (prevPair_[0].id == a.id && prevPair_[1].id == b.id) {
                p0 = &prevPair_[0];
                p1 = &prevPair_[1];
            } else if (prevPair_[0].id == b.id && prevPair_[1].id == a.id) {
                p0 = &prevPair_[1];
                p1 = &prevPair_[0];
            }

            if (p0 && p1) {
                float dx1 = a.x - p0->x;
                float dy1 = a.y - p0->y;
                float dx2 = b.x - p1->x;
                float dy2 = b.y - p1->y;

                float avgDx = 0.5f * (dx1 + dx2);
                float avgDy = 0.5f * (dy1 + dy2);
                float moveMag = std::hypot(avgDx, avgDy);

                float curDist = std::hypot(a.x - b.x, a.y - b.y);
                float prevDist = std::hypot(p0->x - p1->x, p0->y - p1->y);
                float dDist = std::abs(curDist - prevDist);

                // Track cumulative gesture travel vs cumulative pinch spread so quantization
                // on slow 125 Hz frames never drops scroll ticks, while real pinch-to-zoom is rejected.
                gesturePanX_ += avgDx;
                gesturePanY_ += avgDy;
                float totalPan = std::hypot(gesturePanX_, gesturePanY_);
                float totalPinch = std::abs(curDist - startPairDist_);

                if (!gestureLockedPinch_ && totalPinch > 0.030f && totalPinch > totalPan * 1.15f) {
                    gestureLockedPinch_ = true;
                }
                if (!gestureLockedScroll_ && totalPan > 0.012f && totalPan >= totalPinch * 1.20f) {
                    gestureLockedScroll_ = true;
                }

                // Reject jump artifacts and active pinch-to-zoom gestures.
                const bool frameLooksPinch = !gestureLockedScroll_ && (dDist > moveMag * 1.65f + 0.0028f);
                const bool isPinch = gestureLockedPinch_ || frameLooksPinch;
                if (!isPinch && moveMag > 0.0003f && moveMag < 0.25f) {
                    float signedDelta = 0.0f;
                    if (std::abs(avgDy) >= std::abs(avgDx) * 0.65f) {
                        // Vertical two-finger scroll: Y increases downward on pad.
                        // Natural scroll (default): swipe up (avgDy < 0) => scroll down (wheelDelta < 0).
                        signedDelta = naturalScroll_ ? avgDy : -avgDy;
                    } else {
                        // Horizontal two-finger scroll also triggers roll smoothly.
                        signedDelta = naturalScroll_ ? avgDx : -avgDx;
                    }

                    // Convert normalized pad travel into equivalent Win32 wheel units (~120 per 3.0% pad travel).
                    accumScroll_ += signedDelta * 4000.0f;
                    constexpr float kMinEmit = 16.0f;
                    if (std::abs(accumScroll_) >= kMinEmit) {
                        wheelDelta = static_cast<int>(std::trunc(accumScroll_));
                        accumScroll_ -= static_cast<float>(wheelDelta);
                    }
                }
            } else {
                // Different contact IDs started a new 2-finger gesture.
                StartNewGesture(a, b);
            }
        } else {
            StartNewGesture(a, b);
        }

        prevPair_[0] = a;
        prevPair_[1] = b;
        prevPairTick_ = nowTick;
        hasPrevPair_ = true;
        return wheelDelta;
    }

    void Reset() {
        ResetGesture();
        pendingRemaining_ = 0;
        pendingCount_ = 0;
    }

private:
    struct ContactSlot {
        USHORT linkCol = 0;
        LONG xMin = 0, xMax = 1;
        LONG yMin = 0, yMax = 1;
        bool hasId = false;
        bool hasTip = false;
        bool hasConfidence = false;
    };

    struct DeviceCaps {
        bool isTouchpad = false;
        std::vector<BYTE> preparsed;
        bool hasContactCount = false;
        USHORT contactCountCol = 0;
        std::vector<ContactSlot> slots;
    };

    void StartNewGesture(const ActiveContact& a, const ActiveContact& b) {
        startPairDist_ = std::hypot(a.x - b.x, a.y - b.y);
        gesturePanX_ = 0.0f;
        gesturePanY_ = 0.0f;
        gestureLockedPinch_ = false;
        gestureLockedScroll_ = false;
        accumScroll_ = 0.0f;
    }

    void ResetGesture() {
        hasPrevPair_ = false;
        accumScroll_ = 0.0f;
        gesturePanX_ = 0.0f;
        gesturePanY_ = 0.0f;
        gestureLockedPinch_ = false;
        gestureLockedScroll_ = false;
    }

    const DeviceCaps* GetOrLoadDevice(HANDLE hDev) {
        auto it = devices_.find(hDev);
        if (it != devices_.end()) return &it->second;

        DeviceCaps caps{};
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT infoSize = sizeof(info);
        if (GetRawInputDeviceInfoW(hDev, RIDI_DEVICEINFO, &info, &infoSize) == static_cast<UINT>(-1) ||
            info.dwType != RIM_TYPEHID ||
            info.hid.usUsagePage != 0x000D ||
            info.hid.usUsage != 0x0005) {
            auto [ins, _] = devices_.emplace(hDev, std::move(caps));
            return &ins->second;
        }

        UINT ppSize = 0;
        if (GetRawInputDeviceInfoW(hDev, RIDI_PREPARSEDDATA, nullptr, &ppSize) == static_cast<UINT>(-1) ||
            ppSize == 0) {
            auto [ins, _] = devices_.emplace(hDev, std::move(caps));
            return &ins->second;
        }
        caps.preparsed.resize(ppSize);
        if (GetRawInputDeviceInfoW(hDev, RIDI_PREPARSEDDATA, caps.preparsed.data(), &ppSize) == static_cast<UINT>(-1)) {
            caps.preparsed.clear();
            auto [ins, _] = devices_.emplace(hDev, std::move(caps));
            return &ins->second;
        }

        PHIDP_PREPARSED_DATA ppd = reinterpret_cast<PHIDP_PREPARSED_DATA>(caps.preparsed.data());
        HIDP_CAPS hidCaps{};
        if (HidP_GetCaps(ppd, &hidCaps) != HIDP_STATUS_SUCCESS) {
            auto [ins, _] = devices_.emplace(hDev, std::move(caps));
            return &ins->second;
        }

        std::unordered_map<USHORT, ContactSlot> slotMap;

        USHORT vcLen = hidCaps.NumberInputValueCaps;
        if (vcLen > 0) {
            std::vector<HIDP_VALUE_CAPS> vcs(vcLen);
            if (HidP_GetValueCaps(HidP_Input, vcs.data(), &vcLen, ppd) == HIDP_STATUS_SUCCESS) {
                for (USHORT i = 0; i < vcLen; ++i) {
                    const auto& v = vcs[i];
                    if (v.IsRange) continue;
                    const USHORT usage = v.NotRange.Usage;
                    if (v.UsagePage == 0x000D && usage == 0x0054) {
                        caps.hasContactCount = true;
                        caps.contactCountCol = v.LinkCollection;
                    } else if (v.LinkCollection > 0) {
                        auto& sl = slotMap[v.LinkCollection];
                        sl.linkCol = v.LinkCollection;
                        if (v.UsagePage == 0x000D && usage == 0x0051) {
                            sl.hasId = true;
                        } else if (v.UsagePage == 0x0001 && usage == 0x0030) {
                            sl.xMin = v.LogicalMin;
                            sl.xMax = (v.LogicalMax > v.LogicalMin) ? v.LogicalMax : (v.LogicalMin + 1);
                        } else if (v.UsagePage == 0x0001 && usage == 0x0031) {
                            sl.yMin = v.LogicalMin;
                            sl.yMax = (v.LogicalMax > v.LogicalMin) ? v.LogicalMax : (v.LogicalMin + 1);
                        }
                    }
                }
            }
        }

        USHORT bcLen = hidCaps.NumberInputButtonCaps;
        if (bcLen > 0) {
            std::vector<HIDP_BUTTON_CAPS> bcs(bcLen);
            if (HidP_GetButtonCaps(HidP_Input, bcs.data(), &bcLen, ppd) == HIDP_STATUS_SUCCESS) {
                for (USHORT i = 0; i < bcLen; ++i) {
                    const auto& b = bcs[i];
                    if (b.LinkCollection == 0 || b.UsagePage != 0x000D) continue;
                    auto itSlot = slotMap.find(b.LinkCollection);
                    if (itSlot == slotMap.end()) continue;
                    const USHORT uMin = b.IsRange ? b.Range.UsageMin : b.NotRange.Usage;
                    const USHORT uMax = b.IsRange ? b.Range.UsageMax : b.NotRange.Usage;
                    if (0x0042 >= uMin && 0x0042 <= uMax) itSlot->second.hasTip = true;
                    if (0x0047 >= uMin && 0x0047 <= uMax) itSlot->second.hasConfidence = true;
                }
            }
        }

        for (auto& kv : slotMap) {
            if (kv.second.hasId && kv.second.hasTip && kv.second.xMax > kv.second.xMin && kv.second.yMax > kv.second.yMin) {
                caps.slots.push_back(kv.second);
            }
        }
        std::sort(caps.slots.begin(), caps.slots.end(), [](const ContactSlot& a, const ContactSlot& b) {
            return a.linkCol < b.linkCol;
        });
        caps.isTouchpad = !caps.slots.empty();

        auto [ins, _] = devices_.emplace(hDev, std::move(caps));
        return &ins->second;
    }

    int ProcessReport(const DeviceCaps& dev, const BYTE* report, DWORD reportSize, DWORD nowTick) {
        PHIDP_PREPARSED_DATA ppd = reinterpret_cast<PHIDP_PREPARSED_DATA>(const_cast<BYTE*>(dev.preparsed.data()));
        PCHAR rep = const_cast<PCHAR>(reinterpret_cast<const CHAR*>(report));

        ULONG contactCount = 0;
        bool hasCount = false;
        if (dev.hasContactCount) {
            if (HidP_GetUsageValue(HidP_Input, 0x000D, dev.contactCountCol, 0x0054,
                                   &contactCount, ppd, rep, reportSize) == HIDP_STATUS_SUCCESS) {
                hasCount = true;
            }
        }

        // In Windows Precision Touchpad Parallel/Hybrid mode:
        // - First report of a frame has ContactCount = total contacts in frame (or 0 when all fingers lifted).
        // - Continuation reports (only when total > slots.size()) have ContactCount = 0 while pendingRemaining_ > 0.
        if (!hasCount || contactCount > 0 || pendingRemaining_ <= 0 || (nowTick - lastReportTick_ > 80)) {
            pendingCount_ = 0;
            pendingRemaining_ = hasCount ? static_cast<int>(contactCount) : static_cast<int>(dev.slots.size());
        }
        lastReportTick_ = nowTick;

        if (!hasCount || pendingRemaining_ > 0) {
            const int slotCount = static_cast<int>(dev.slots.size());
            for (int i = 0; i < slotCount; ++i) {
                const ContactSlot& sl = dev.slots[i];

                USAGE usages[16]{};
                ULONG usageLen = 16;
                bool tipDown = false;
                bool confident = !sl.hasConfidence;
                if (HidP_GetUsages(HidP_Input, 0x000D, sl.linkCol, usages, &usageLen, ppd, rep, reportSize) == HIDP_STATUS_SUCCESS) {
                    for (ULONG u = 0; u < usageLen; ++u) {
                        if (usages[u] == 0x0042) tipDown = true;
                        if (usages[u] == 0x0047) confident = true;
                    }
                }

                if (tipDown && confident) {
                    ULONG cid = 0, ux = 0, uy = 0;
                    if (HidP_GetUsageValue(HidP_Input, 0x000D, sl.linkCol, 0x0051, &cid, ppd, rep, reportSize) == HIDP_STATUS_SUCCESS &&
                        HidP_GetUsageValue(HidP_Input, 0x0001, sl.linkCol, 0x0030, &ux, ppd, rep, reportSize) == HIDP_STATUS_SUCCESS &&
                        HidP_GetUsageValue(HidP_Input, 0x0001, sl.linkCol, 0x0031, &uy, ppd, rep, reportSize) == HIDP_STATUS_SUCCESS) {
                        if (pendingCount_ < 8) {
                            float nx = static_cast<float>(static_cast<LONG>(ux) - sl.xMin) /
                                       static_cast<float>(sl.xMax - sl.xMin);
                            float ny = static_cast<float>(static_cast<LONG>(uy) - sl.yMin) /
                                       static_cast<float>(sl.yMax - sl.yMin);
                            pending_[pendingCount_++] = {cid, nx, ny};
                        }
                    }
                }
            }
            if (hasCount) {
                pendingRemaining_ -= slotCount;
                if (pendingRemaining_ > 0) {
                    // Hybrid multi-report touchpad: wait for continuation reports before evaluating frame.
                    return 0;
                }
                pendingRemaining_ = 0;
            }
        }

        return ProcessContacts(pending_, pendingCount_, nowTick);
    }

    std::unordered_map<HANDLE, DeviceCaps> devices_;
    ActiveContact pending_[8]{};
    int pendingCount_ = 0;
    int pendingRemaining_ = 0;
    DWORD lastReportTick_ = 0;

    ActiveContact prevPair_[2]{};
    DWORD prevPairTick_ = 0;
    bool hasPrevPair_ = false;
    float startPairDist_ = 0.0f;
    float gesturePanX_ = 0.0f;
    float gesturePanY_ = 0.0f;
    bool gestureLockedPinch_ = false;
    bool gestureLockedScroll_ = false;
    float accumScroll_ = 0.0f;
    bool naturalScroll_ = true;
};

}  // namespace cat
