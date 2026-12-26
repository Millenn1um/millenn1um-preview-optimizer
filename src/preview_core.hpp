#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace millenn1um {
struct Rect { int x, y, width, height; };

// Fit a source without distortion. Calculations avoid floating-point and overflow.
inline Rect fit_rect(int dst_w, int dst_h, int src_w, int src_h) {
    if (dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0)
        return {0, 0, 0, 0};
    int w = dst_w, h = dst_h;
    if (int64_t(dst_w) * src_h > int64_t(dst_h) * src_w)
        w = std::max(1, int(int64_t(dst_h) * src_w / src_h));
    else
        h = std::max(1, int(int64_t(dst_w) * src_h / src_w));
    return {(dst_w - w) / 2, (dst_h - h) / 2, w, h};
}

// Called once per OBS video tick, on its video thread. No timers, locks,
// allocations, busy-waiting or catch-up rendering. The first frame displays
// immediately. Fractional phase supports limits such as 24 from a 60 Hz feed.
class Cadence {
    int fps_ = 0;
    double phase_ = 0.0;
public:
    bool tick(double seconds, int requested_fps) noexcept {
        const int fps = std::clamp(requested_fps, 1, 60);
        if (fps != fps_) {
            fps_ = fps;
            phase_ = 0.0;
            return true;
        }
        if (!std::isfinite(seconds) || seconds <= 0.0)
            return false;
        phase_ += std::min(seconds, 1.0) * fps_;
        constexpr double epsilon = 1e-6;
        if (phase_ + epsilon < 1.0)
            return false;
        phase_ = std::max(0.0, phase_ - std::floor(phase_ + epsilon));
        return true;
    }
    void reset() noexcept { fps_ = 0; phase_ = 0.0; }
};
} // namespace millenn1um
