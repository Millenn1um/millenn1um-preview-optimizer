#include "../src/preview_core.hpp"
#include <cassert>
#include <iostream>

using namespace millenn1um;

static int count(int src_fps, int target_fps, int seconds) {
    Cadence c;
    int frames = 0;
    for (int i = 0; i < src_fps * seconds; ++i)
        frames += c.tick(1.0 / src_fps, target_fps);
    return frames;
}

int main() {
    for (int input : {30, 60, 120}) {
        for (int target : {1, 5, 10, 15, 20, 24, 30, 50, 60}) {
            const int expected = std::min(input, target) * 120;
            const int actual = count(input, target, 120);
            assert(std::abs(expected - actual) <= 1);
        }
    }
    Cadence c;
    assert(c.tick(1.0/60, 15));
    assert(!c.tick(1.0/60, 15));
    assert(c.tick(1.0/60, 30)); // apply changed FPS immediately
    c.reset();
    assert(c.tick(1.0/60, 1));
    assert(c.tick(10.0, 1));   // no catch-up burst
    assert(!c.tick(0.0, 1));
    assert(!c.tick(1.0/60, 1));

    Rect a = fit_rect(640, 360, 2560, 1440);
    assert(a.x == 0 && a.y == 0 && a.width == 640 && a.height == 360);
    Rect b = fit_rect(800, 600, 1920, 1080);
    assert(b.x == 0 && b.y == 75 && b.width == 800 && b.height == 450);
    Rect d = fit_rect(600, 400, 1080, 1920);
    assert(d.width == 225 && d.height == 400 && d.x == 187);
    assert(fit_rect(0, 500, 100, 100).width == 0);
    std::cout << "Cadence and aspect-fit tests passed.\n";
}
