#pragma once

// VOID EATER walks out of his doorway in the dark, for the intro.
//
// He is small and round, so his power has to show in how he is seen and in what he does to the world: we look up at him
// from the floor, he takes his time, and his last step hangs in the air before it comes down.
//
// This file only says where he is and measures him (see Measured); the big picture is drawn by the graphics card.

#include "creature_void_eater_liquid.hpp"
#include "creature_void_eater_walk.hpp"

namespace cat {
namespace creature {
namespace void_eater {

// Where we look from. Everywhere else we look down on him by 22 degrees; low = how many degrees lower we are here. It turns
// the whole cat towards us or away, which is the same thing, so nothing else has to know.
inline RootTransform SeenFrom(float yaw, float low) {
    const float a = -low * kDegToRad;
    const auto turned = [&](const Vec3& v) { return RotateRPY(v.x, v.y, v.z, 0.0f, 0.0f, yaw); };
    const auto tipped = [&](const Vec3& v) { return RotateRPY(v.x, v.y, v.z, 0.0f, a, 0.0f); };
    const Vec3 x = tipped(turned({1.0f, 0.0f, 0.0f})), y = tipped(turned({0.0f, 1.0f, 0.0f})), z = tipped(turned({0.0f, 0.0f, 1.0f}));
    RootTransform f{};
    f.yaw = std::atan2(z.x, z.z);
    f.pitch = std::atan2(-z.y, std::sqrt(z.x * z.x + z.z * z.z));
    f.roll = std::atan2(x.y, y.y);
    // A tipped cat has no level floor to be pressed flat on, so the floor goes out of reach.
    f.lift = std::min(60.0f, 4.0f * std::abs(low));
    f.origin.y = -f.lift;
    return f;
}

// The big moment: he stands and looks at you, chin up, his tail like a banner. proud: 0 = just his walk or his idle, 1 =
// all of that. dip = how far he sinks into his legs, in units.
inline void Proud(Rest& m, float yaw, float clock, float proud, float dip) {
    m.yaw -= 0.85f * proud * Clamp(yaw, -60.0f * kDegToRad, 60.0f * kDegToRad);
    m.pitch -= 4.0f * kDegToRad * proud;
    m.head.y += 1.8f * proud - 0.7f * dip;
    m.body.y -= dip;
    m.face.eyeOpen = Lerp(m.face.eyeOpen, 1.0f, proud);
    for (size_t i = 1; i < m.tail.size(); ++i) m.tail[i] = Mix(m.tail[i], StrollTail(0.22f * clock, 0.45f, AlongTail(i)), proud);
}

// Seen from the front, a tail straight up behind his head looks like a third ear. So it stands out to one side in one
// long curve. out: 0 to 1.
inline void Banner(Rest& m, float out) {
    for (size_t i = 1; i < m.tail.size(); ++i) {
        TailBit& b = m.tail[i];
        b.side += 1.2f * out;
        b.hook = Lerp(b.hook, 0.2f, out);
        b.tall = Lerp(b.tall, 0.35f, out);
    }
}

// His last step: the paw goes up like the paw of the lion on a coat of arms, out to its side, so that you see it against
// the dark and not against his black chest. up: 0 to 1.
inline void Raise(Rest& m, size_t n, float up) {
    const float side = n % 2 == 0 ? 1.0f : -1.0f;
    m.tread[n] = m.tread[n] + Vec3{11.0f * side, 20.0f, 9.0f} * up;
    m.point[n] *= 1.0f - up;
    m.body.x -= 2.0f * side * up;   // his weight goes over to the other paw
    m.body.y += 1.6f * up;
    m.head.y += 1.0f * up;
}

// Home and tiny, t seconds after he got there: he stands for a moment, then he smiles (that is when he says mew), and then
// he goes on with his idle. clock is the time that never stops, for his breath and his tail.
inline constexpr float kSmileAt = 0.08f;
inline Rest AtHome(float t, float clock) {
    Rest m{};
    const float s = t - kSmileAt, all = kActSeconds[kSmile] + kTailAfter;
    if (s >= all) Things(m, false, 0, s - all);
    else if (s >= 0.0f) Do(m, kSmile, s);
    Alive(m, clock);
    return m;
}

struct Came {
    Measured shape;
    Vec2 head{};              // the middle of his head, y up from the floor
    std::vector<uint8_t> line;   // his cel lines: kLineScale to a unit, and only around his body
};
inline constexpr float kLineScale = 4.0f, kLineWide = 120.0f, kLineTall = 120.0f, kLineX = 60.0f, kLineY = 108.0f;   // where his feet are in it

// w, h: how much room, in units; ox, oy: where his feet are in it.
inline void MeasureBorn(Came& out, int w, int h, float ox, float oy, float yaw, float low, const Rest& m) {
    static thread_local Shapes s;
    const FourLeg c = Shape(yaw, yaw + m.yaw);
    const Stance st = StanceOf(c, m);
    s.Begin(SeenFrom(yaw, low));
    s.Lifted(kLegFL, m.tread[0].y > 15.0f);
    s.Lifted(kLegFR, m.tread[1].y > 15.0f);
    Build(s, c, st);
    RenderOpts o;
    o.scale = kLineScale;
    o.originX = kLineX * kLineScale;
    o.originY = kLineY * kLineScale;
    o.drawShadow = false;
    auto look = Coat();
    look.fill = {0, 0, 0};
    look.line = {255, 255, 255};
    const int lw = static_cast<int>(kLineWide * kLineScale), lh = static_cast<int>(kLineTall * kLineScale);
    static thread_local std::vector<uint32_t> px;
    px.assign(static_cast<size_t>(lw) * static_cast<size_t>(lh), 0u);
    s.Render(px.data(), lw, lh, o, look);
    out.line.resize(px.size());
    for (int y = 0; y < lh; ++y) for (int x = 0; x < lw; ++x) {
        const size_t i = static_cast<size_t>(y * lw + x);
        const float skin = s.Skin((static_cast<float>(x) + 0.5f) / kLineScale - kLineX, (static_cast<float>(y) + 0.5f) / kLineScale - kLineY);
        out.line[i] = skin > -0.4f ? 0 : static_cast<uint8_t>(px[i] & 255u);
    }
    Measured& a = out.shape;
    a.w = w;
    a.h = h;
    a.x0 = -ox;
    a.y0 = -oy;
    a.far.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) a.far[static_cast<size_t>(y * w + x)] = Clamp(s.Skin(a.x0 + static_cast<float>(x), a.y0 + static_cast<float>(y)), -8.0f, 6.0f);
    const auto on = [&](const Vec3& p) { const ProjPoint q = ProjectIso(s.Place(p)); return Vec2{q.u, -q.v}; };
    out.head = on(st.head);
    a.eye = {};
    for (const float side : {1.0f, -1.0f}) {
        const auto turned = [&](const Vec3& p) { return s.Turn(st.headTurn * p); };
        if (Normalize(turned({side * std::sin(kEyeOut), 0.0f, std::cos(kEyeOut)})).z < 0.10f) continue;   // facing away
        // as in DrawEyes: his eyes are painted on the picture, so they are seen the way his head faces us
        const Vec3 right = turned({std::cos(kEyeOut), 0.0f, -side * std::sin(kEyeOut)}), up = turned({0.0f, 1.0f, 0.0f});
        a.eye[side > 0.0f ? 0 : 1] = {on(st.head + st.headTurn * (Vec3{side * kEyeAt.x, kEyeAt.y, kEyeAt.z} * c.size)), {right.x, right.y}, {up.x, up.y},
                                     m.face.eyeOpen * st.lid[side > 0.0f ? 0 : 1], m.face.eyeHappy, m.face.eyeLookX, m.face.eyeLookY, true};
    }
}

}  // namespace void_eater
}  // namespace creature
}  // namespace cat
