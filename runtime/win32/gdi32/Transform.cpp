// Description: Window and viewport origin/extent transforms, coordinate mapping
#include "gdi32.hpp"
#include "internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

namespace Gdi32 {

// ============================================================

int SetWindowOrgEx(void* hdc, int x, int y, void* lppt) {
    LOG_INFO << "[GDI32] SetWindowOrgEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << x << ", y=" << y << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        auto& ctx = s_deviceContexts[dcHandle];
        if (lppt) {
            guest::wr32((uintptr_t)lppt, ctx.windowOrgX);
            guest::wr32((uintptr_t)lppt+4, ctx.windowOrgY);
        }
        ctx.windowOrgX = x;
        ctx.windowOrgY = y;
        return 1;
    }
    return 0;
}

int GetWindowOrgEx(void* hdc, void* lpPoint) {
    LOG_INFO << "[GDI32] GetWindowOrgEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle) && lpPoint) {
        auto& ctx = s_deviceContexts[dcHandle];
        guest::wr32((uintptr_t)lpPoint, ctx.windowOrgX);
        guest::wr32((uintptr_t)lpPoint + 4, ctx.windowOrgY);
        return 1;
    }
    return 0;
}

int SetViewportOrgEx(void* hdc, int x, int y, void* lppt) {
    LOG_INFO << "[GDI32] SetViewportOrgEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << x << ", y=" << y << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        auto& ctx = s_deviceContexts[dcHandle];
        if (lppt) {
            guest::wr32((uintptr_t)lppt, ctx.viewportOrgX);
            guest::wr32((uintptr_t)lppt+4, ctx.viewportOrgY);
        }
        ctx.viewportOrgX = x;
        ctx.viewportOrgY = y;
        return 1;
    }
    return 0;
}

int GetViewportOrgEx(void* hdc, void* lpPoint) {
    LOG_INFO << "[GDI32] GetViewportOrgEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle) && lpPoint) {
        auto& ctx = s_deviceContexts[dcHandle];
        guest::wr32((uintptr_t)lpPoint, ctx.viewportOrgX);
        guest::wr32((uintptr_t)lpPoint + 4, ctx.viewportOrgY);
        return 1;
    }
    return 0;
}

int OffsetViewportOrgEx(void* hdc, int x, int y, void* lppt) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        auto& ctx = s_deviceContexts[dcHandle];
        LOG_INFO << "[GDI32] OffsetViewportOrgEx hdc=0x" << std::hex << dcHandle << std::dec << " dx=" << x << " dy=" << y << std::endl;
        if (lppt) {
            guest::wr32((uintptr_t)lppt, ctx.viewportOrgX);
            guest::wr32((uintptr_t)lppt+4, ctx.viewportOrgY);
        }
        ctx.viewportOrgX += x;
        ctx.viewportOrgY += y;
        return 1;
    }
    return 0;
}

int OffsetWindowOrgEx(void* hdc, int x, int y, void* lppt) {
    LOG_INFO << "[GDI32] OffsetWindowOrgEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << x << ", y=" << y << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        if (lppt) {
            guest::wr32((uintptr_t)lppt, s_deviceContexts[dcHandle].windowOrgX);
            guest::wr32((uintptr_t)lppt + 4, s_deviceContexts[dcHandle].windowOrgY);
        }
        s_deviceContexts[dcHandle].windowOrgX += x;
        s_deviceContexts[dcHandle].windowOrgY += y;
        return 1;
    }
    return 0;
}

int SetWindowExtEx(void* hdc, int nXExtent, int nYExtent, void* lpSize) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    LOG_INFO << "[GDI32] SetWindowExtEx hdc=0x" << std::hex << dcHandle << std::dec << " x=" << nXExtent << " y=" << nYExtent << std::endl;
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;
    if (ctx.mapMode != 7 && ctx.mapMode != 8) { // Fixed map modes: return previous without changing
        if (lpSize) {
            guest::wr32((uintptr_t)lpSize, ctx.windowExtX);
            guest::wr32((uintptr_t)lpSize + 4, ctx.windowExtY);
        }
        return 1;
    }
    if (nXExtent == 0 || nYExtent == 0) return 0;
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, ctx.windowExtX);
        guest::wr32((uintptr_t)lpSize + 4, ctx.windowExtY);
    }
    ctx.windowExtX = nXExtent;
    ctx.windowExtY = nYExtent;
    AdjustIsotropicViewportExt(ctx);
    return 1;
}

int GetWindowExtEx(void* hdc, void* lpSize) {
    LOG_INFO << "[GDI32] GetWindowExtEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        // Default to 1,1 if DC not found
        if (lpSize) {
            guest::wr32((uintptr_t)lpSize, 1);
            guest::wr32((uintptr_t)lpSize+4, 1);
        }
        return 1;
    }
    
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, it->second.windowExtX);
        guest::wr32((uintptr_t)lpSize+4, it->second.windowExtY);
    }
    return 1;
}

int SetViewportExtEx(void* hdc, int nXExtent, int nYExtent, void* lpSize) {
    LOG_INFO << "[GDI32] SetViewportExtEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << nXExtent << ", y=" << nYExtent << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;
    if (ctx.mapMode != 7 && ctx.mapMode != 8) {
        if (lpSize) {
            guest::wr32((uintptr_t)lpSize, ctx.viewportExtX);
            guest::wr32((uintptr_t)lpSize + 4, ctx.viewportExtY);
        }
        return 1;
    }
    if (nXExtent == 0 || nYExtent == 0) return 0;
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, ctx.viewportExtX);
        guest::wr32((uintptr_t)lpSize + 4, ctx.viewportExtY);
    }
    ctx.viewportExtX = nXExtent;
    ctx.viewportExtY = nYExtent;
    AdjustIsotropicViewportExt(ctx);
    return 1;
}

int GetViewportExtEx(void* hdc, void* lpSize) {
    LOG_INFO << "[GDI32] GetViewportExtEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        // Default to 1,1 if DC not found
        if (lpSize) {
            guest::wr32((uintptr_t)lpSize, 1);
            guest::wr32((uintptr_t)lpSize+4, 1);
        }
        return 1;
    }
    
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, it->second.viewportExtX);
        guest::wr32((uintptr_t)lpSize+4, it->second.viewportExtY);
    }
    return 1;
}

int DPtoLP(void* hdc, void* lppt, int c) {
    LOG_INFO << "[GDI32] DPtoLP(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", c=" << c << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || c < 0) return 0;
    if (c == 0) return 1;
    if (!lppt) return 0;
    const auto& ctx = it->second;
    for (int i = 0; i < c; ++i) {
        uintptr_t ptr = (uintptr_t)lppt + i * 8;
        int32_t x = (int32_t)guest::rd32(ptr);
        int32_t y = (int32_t)guest::rd32(ptr + 4);
        TransformDPtoLP(ctx, x, y);
        guest::wr32(ptr, (uint32_t)x);
        guest::wr32(ptr + 4, (uint32_t)y);
    }
    return 1;
}

int LPtoDP(void* hdc, void* lpPoints, int nCount) {
    LOG_INFO << "[GDI32] LPtoDP(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", nCount=" << nCount << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || nCount < 0) return 0;
    if (nCount == 0) return 1;
    if (!lpPoints) return 0;
    const auto& ctx = it->second;
    for (int i = 0; i < nCount; ++i) {
        uintptr_t ptr = (uintptr_t)lpPoints + i * 8;
        int32_t x = (int32_t)guest::rd32(ptr);
        int32_t y = (int32_t)guest::rd32(ptr + 4);
        TransformLPtoDP(ctx, x, y);
        guest::wr32(ptr, (uint32_t)x);
        guest::wr32(ptr + 4, (uint32_t)y);
    }
    return 1;
}

int ScaleViewportExtEx(void* hdc, int xNum, int xDenom, int yNum, int yDenom, void* lpSize) {
    LOG_INFO << "[GDI32] ScaleViewportExtEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", xNum=" << xNum << ", xDenom=" << xDenom << ", yNum=" << yNum << ", yDenom=" << yDenom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, ctx.viewportExtX);
        guest::wr32((uintptr_t)lpSize + 4, ctx.viewportExtY);
    }
    if (ctx.mapMode != 7 && ctx.mapMode != 8) return 1;
    if (xDenom == 0 || yDenom == 0 || xNum == 0 || yNum == 0) return 0;
    int newX = (int)(((int64_t)ctx.viewportExtX * xNum) / xDenom);
    int newY = (int)(((int64_t)ctx.viewportExtY * yNum) / yDenom);
    if (newX == 0 || newY == 0) return 0;
    ctx.viewportExtX = newX;
    ctx.viewportExtY = newY;
    AdjustIsotropicViewportExt(ctx);
    return 1;
}

int ScaleWindowExtEx(void* hdc, int xNum, int xDenom, int yNum, int yDenom, void* lpSize) {
    LOG_INFO << "[GDI32] ScaleWindowExtEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", xNum=" << xNum << ", xDenom=" << xDenom << ", yNum=" << yNum << ", yDenom=" << yDenom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, ctx.windowExtX);
        guest::wr32((uintptr_t)lpSize + 4, ctx.windowExtY);
    }
    if (ctx.mapMode != 7 && ctx.mapMode != 8) return 1;
    if (xDenom == 0 || yDenom == 0 || xNum == 0 || yNum == 0) return 0;
    int newX = (int)(((int64_t)ctx.windowExtX * xNum) / xDenom);
    int newY = (int)(((int64_t)ctx.windowExtY * yNum) / yDenom);
    if (newX == 0 || newY == 0) return 0;
    ctx.windowExtX = newX;
    ctx.windowExtY = newY;
    AdjustIsotropicViewportExt(ctx);
    return 1;
}

} // namespace Gdi32
