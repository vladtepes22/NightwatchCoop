// SPDX-License-Identifier: GPL-3.0-or-later
// The matrices of the reflection pass against a camera of our own: a point drawn with the jitter must come back
// to itself from the moved pixel, project onto the moved pixel, and find itself in the last frame's picture.
#include "gpu/shadps4/video_core/renderer_vulkan/ssr_jitter.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace J = Vulkan::SsrJitter;

namespace {
int g_failed = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++g_failed;
    }
}

using Vec4 = std::array<double, 4>;
using Mat = std::array<double, 16>;

Vec4 Mul(const Mat& m, const Vec4& v) {
    Vec4 r{};
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) r[i] += m[i * 4 + k] * v[k];
    return r;
}
Mat Mul(const Mat& a, const Mat& b) {
    Mat r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
    return r;
}

constexpr double kNear = 0.1, kFar = 3000.0, kSx = 1.3, kSy = 2.3;
constexpr double kA = kFar / (kFar - kNear), kB = -kNear * kFar / (kFar - kNear);
constexpr Mat kProj{kSx, 0, 0, 0, 0, kSy, 0, 0, 0, 0, kA, kB, 0, 0, 1, 0};
constexpr Mat kInvProj{1 / kSx, 0, 0, 0, 0, 1 / kSy, 0, 0, 0, 0, 0, 1, 0, 0, 1 / kB, -kA / kB};
// The camera of the frame before stood a little to the side, turned by a small angle.
const double kC = std::cos(0.02), kS = std::sin(0.02);
const Mat kToPrevious{kC, 0, kS, 0.05, 0, 1, 0, -0.02, -kS, 0, kC, 0.1, 0, 0, 0, 1};

J::Constants Game() {
    J::Constants c{};
    const Mat previous = Mul(Mul(kProj, kToPrevious), kInvProj);
    for (int i = 0; i < 16; ++i) {
        c[i] = float(kInvProj[i]);
        c[16 + i] = float(kProj[i]);
        c[32 + i] = float(i);
        c[48 + i] = float(previous[i]);
        c[64 + i] = float(100 + i);
    }
    return c;
}

Vec4 Row4(const J::Constants& c, int first, const Vec4& v) {
    Mat m;
    for (int i = 0; i < 16; ++i) m[i] = c[first + i];
    return Mul(m, v);
}

constexpr double kW = 1920, kH = 1080;
/// The pixel (x right, y down) a view position is drawn at.
std::array<double, 2> Pixel(const Vec4& view) {
    const Vec4 clip = Mul(kProj, view);
    return {(0.5 + 0.5 * clip[0] / clip[3]) * kW, (0.5 - 0.5 * clip[1] / clip[3]) * kH};
}
Vec4 ClipAt(std::array<double, 2> pixel, double depth) {
    return {pixel[0] / kW * 2 - 1, 1 - pixel[1] / kH * 2, depth, 1};
}

struct Errors {
    double position, projection, picture;
};

/// The largest errors over some points, as the pass (ssr.frag) uses the constants; pixels and metres.
Errors Measure(const J::Constants& c, std::array<double, 2> now, std::array<double, 2> before) {
    Errors e{};
    for (const Vec4 view : {Vec4{0.5, -1.6, 12, 1}, Vec4{-3, -1.6, 30, 1}, Vec4{2, 1, 4, 1}}) {
        const Vec4 clip = Mul(kProj, view);
        auto pixel = Pixel(view);
        pixel = {pixel[0] + now[0], pixel[1] + now[1]};
        const Vec4 at = ClipAt(pixel, clip[2] / clip[3]);
        const Vec4 back = Row4(c, 0, at);
        for (int i = 0; i < 3; ++i) e.position = std::max(e.position, std::abs(back[i] / back[3] - view[i]) / view[2]);
        const Vec4 out = Row4(c, 16, view); // the shader divides by the view's z
        e.projection = std::max({e.projection, std::abs(out[0] / view[2] - at[0]) * kW / 2,
                                 std::abs(out[1] / view[2] - at[1]) * kH / 2});
        auto old = Pixel(Mul(kToPrevious, view));
        old = {old[0] + before[0], old[1] + before[1]};
        const Vec4 p = Row4(c, 48, at);
        e.picture = std::max({e.picture, std::abs((0.5 + 0.5 * p[0] / p[3]) * kW - old[0]),
                              std::abs((0.5 - 0.5 * p[1] / p[3]) * kH - old[1])});
    }
    return e;
}

bool Good(const Errors& e) {
    return e.position < 2e-5 && e.projection < 0.02 && e.picture < 0.03;
}

J::Shift Clip(std::array<double, 2> px) {
    return J::FromPixels({float(px[0]), float(px[1])}, float(kW), float(-kH));
}

void TestMatrices() {
    constexpr std::array<double, 2> none{0, 0};
    Check(Good(Measure(Game(), none, none)), "the test's camera agrees with the game's layout");
    for (const std::array<double, 2> now : {std::array{0.4, -0.3}, std::array{-0.45, 0.45}, std::array{0.0, 0.5}}) {
        for (const std::array<double, 2> before : {none, std::array{-0.25, 0.4}}) {
            Check(!Good(Measure(Game(), now, before)), "the game's matrices miss with jitter");
            auto c = Game();
            Check(J::Apply(c, Clip(now), Clip(before)) == J::Result::Changed, "changed with jitter");
            Check(Good(Measure(c, now, before)), "the changed matrices fit depth and picture");
            for (int i = 0; i < 80; ++i) {
                const bool matrix = i < 24 || (i >= 48 && i < 64);
                Check(matrix || c[i] == Game()[i], "depth row, w, view and parameters stay");
            }
            auto wrong = Game();
            (void)J::Apply(wrong, Clip({-now[0], -now[1]}), Clip(before));
            Check(!Good(Measure(wrong, now, before)), "the other sign misses");
        }
    }
    auto c = Game(); // the upscaler was switched off: only the last picture was jittered
    Check(J::Apply(c, {}, Clip({0.3, 0.3})) == J::Result::Changed && Good(Measure(c, none, {0.3, 0.3})),
          "the last picture alone");
}

void TestUntouched() {
    const auto same = [](const J::Constants& a, const J::Constants& b) {
        return std::memcmp(a.data(), b.data(), sizeof(a)) == 0;
    };
    auto c = Game();
    Check(J::Apply(c, {}, {}) == J::Result::Unchanged && same(c, Game()), "no jitter: not a bit changes");
    auto odd = Game();
    odd[30] = 0.0f;
    auto copy = odd;
    Check(J::Apply(odd, {0.1f, 0.1f}, {}) == J::Result::Unexpected && same(odd, copy), "another layout: left alone");
    auto nan = Game();
    nan[5] = std::numeric_limits<float>::quiet_NaN();
    copy = nan;
    Check(J::Apply(nan, {0.1f, 0.1f}, {}) == J::Result::Unexpected && same(nan, copy), "not finite: left alone");
}

void TestPixels() {
    const auto s = J::FromPixels({0.5f, 0.5f}, 1000.0f, 500.0f);
    Check(std::abs(s.x - 0.001f) < 1e-7f && std::abs(s.y + 0.002f) < 1e-7f, "right is +x, down is -y");
    const auto flipped = J::FromPixels({0.5f, 0.5f}, 1000.0f, -500.0f);
    Check(flipped.x == s.x && flipped.y == s.y, "the viewport's y direction does not matter");
    Check(J::FromPixels({0.5f, 0.5f}, 0.0f, 500.0f).None(), "no viewport: no shift");
    Check(J::FromPixels({0.0f, 0.0f}, 1000.0f, 500.0f).None(), "no jitter: no shift");
}

void TestTracker() {
    J::Tracker t;
    t.scene = {0.1f, 0.2f};
    t.PictureRead(0x1000);
    Check(t.picture.None(), "a picture never seen drawn: no shift");
    t.PictureDrawn(true);
    t.NewFrame();
    Check(t.scene.None() && t.picture.x == 0.1f, "the picture keeps its own frame's shift");
    t.scene = {0.3f, 0.4f};
    t.PictureRead(0x1000);
    Check(t.picture.x == 0.1f && t.scene.x == 0.3f, "read before this frame's copy");
    t.PictureDrawn(false);
    Check(t.picture.None(), "copied after the upscaler resolved the scene: no shift");
    t.PictureDrawn(true);
    t.PictureRead(0x2000);
    Check(t.picture.None(), "another picture: no shift until it is drawn");
}
} // namespace

int main() {
    TestMatrices();
    TestUntouched();
    TestPixels();
    TestTracker();
    std::printf(g_failed ? "%d checks failed\n" : "ssr jitter: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
