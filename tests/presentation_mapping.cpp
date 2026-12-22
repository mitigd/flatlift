#include "presentation/VulkanPresenter.h"
#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    VulkanPresenter::ContentMapping m;
    float x, y, wx, wy;
    assert(!m.WindowToCanvas(1280, 720, 640, 480, 0, 0, x, y));
    m.valid = true; m.frameW = m.srcW = 640; m.frameH = m.srcH = 480;
    m.outputW = 1280; m.outputH = 720;
    for (int mode = 0; mode < 4; ++mode) {
        m.srcX = m.srcY = 0; m.srcW = 640; m.srcH = 480;
        if (mode == 0) { m.dstX = 160; m.dstY = 0; m.dstW = 960; m.dstH = 720; } // aspect
        if (mode == 1) { m.dstX = 320; m.dstY = 120; m.dstW = 640; m.dstH = 480; } // integer
        if (mode == 2) { m.dstX = m.dstY = 0; m.dstW = 1280; m.dstH = 720; } // stretch
        if (mode == 3) { m.srcX = 160; m.srcY = 120; m.srcW = 320; m.srcH = 240; } // cropped zoom
        for (int dpi : {1, 2}) {
            m.outputW = 1280 * dpi; m.outputH = 720 * dpi;
            auto scaled = m;
            scaled.dstX *= dpi; scaled.dstY *= dpi; scaled.dstW *= dpi; scaled.dstH *= dpi;
            for (float cx : {200.0f, 320.0f, 470.0f}) {
                assert(scaled.CanvasToWindow(1280, 720, 640, 480, cx, 200, wx, wy));
                assert(scaled.WindowToCanvas(1280, 720, 640, 480, wx, wy, x, y));
                assert(std::abs(x - cx) < 0.001f && std::abs(y - 200) < 0.001f);
            }
        }
    }
    puts("Presentation: aspect, integer, stretch, zoom and high-DPI pointer round trips passed");
}
