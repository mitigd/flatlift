#pragma once

#include <algorithm>
#include <cmath>

// Mouse acceleration profiles (linear, power, S-curve, and threshold step).
namespace User32 {
enum class MouseAccelProfile : int {
    Off = 0,
    Linear = 1,
    Power = 2,
    NaturalSCurve = 3,
    JumpThreshold = 4,
};

struct MouseFilterSettings {
    float sensitivity = 1.0f;
    bool smoothing = false;
    float smoothingStrength = 0.5f;   // 0.1..0.95 (0.5 = 50/50 two-sample average)
    int accelProfile = 0;             // MouseAccelProfile
    float accel = 0.25f;              // acceleration strength
    float accelOffset = 0.0f;         // speed threshold (counts/ms) before accel starts
    float accelPower = 2.0f;          // exponent for Power profile
    float accelCap = 0.0f;            // max multiplier (0 = uncapped)
};

struct MouseFilterState {
    float prevSmoothedX = 0.0f;
    float prevSmoothedY = 0.0f;
    float remainderX = 0.0f;
    float remainderY = 0.0f;
    bool hasPrevSample = false;

    void Reset() {
        prevSmoothedX = 0.0f;
        prevSmoothedY = 0.0f;
        remainderX = 0.0f;
        remainderY = 0.0f;
        hasPrevSample = false;
    }
};

inline float ComputeMouseAccelMultiplier(const MouseFilterSettings& s, float speedCountsPerMs) {
    if (s.accelProfile <= 0 || s.accel <= 0.0f) {
        return 1.0f;
    }

    const float offset = std::max(0.0f, s.accelOffset);
    const float excess = std::max(0.0f, speedCountsPerMs - offset);
    float mult = 1.0f;

    switch (static_cast<MouseAccelProfile>(s.accelProfile)) {
    case MouseAccelProfile::Linear:
        mult = 1.0f + excess * s.accel;
        break;
    case MouseAccelProfile::Power:
        if (excess > 0.0f) {
            const float exp = std::max(1.05f, s.accelPower) - 1.0f;
            mult = 1.0f + s.accel * std::pow(excess, exp);
        }
        break;
    case MouseAccelProfile::NaturalSCurve: {
        const float capRange = (s.accelCap > 1.0f) ? (s.accelCap - 1.0f) : 2.0f;
        mult = 1.0f + capRange * std::tanh((s.accel * excess) / capRange);
        break;
    }
    case MouseAccelProfile::JumpThreshold:
        if (speedCountsPerMs > offset) {
            mult = 1.0f + s.accel;
        }
        break;
    case MouseAccelProfile::Off:
    default:
        break;
    }

    if (s.accelCap > 1.0f && s.accelProfile != static_cast<int>(MouseAccelProfile::NaturalSCurve)) {
        mult = std::min(mult, s.accelCap);
    }
    return std::max(0.1f, mult);
}

inline void ProcessMouseMotionDelta(const MouseFilterSettings& s,
                                    MouseFilterState& st,
                                    int rawRelX,
                                    int rawRelY,
                                    float dtMs,
                                    float scaleX,
                                    float scaleY,
                                    int& outDeltaX,
                                    int& outDeltaY) {
    float fx = static_cast<float>(rawRelX);
    float fy = static_cast<float>(rawRelY);

    if (s.smoothing) {
        const float alpha = std::clamp(s.smoothingStrength, 0.0f, 0.95f);
        if (!st.hasPrevSample || dtMs > 100.0f) {
            st.prevSmoothedX = fx;
            st.prevSmoothedY = fy;
            st.hasPrevSample = true;
        } else {
            fx = (1.0f - alpha) * fx + alpha * st.prevSmoothedX;
            fy = (1.0f - alpha) * fy + alpha * st.prevSmoothedY;
            st.prevSmoothedX = fx;
            st.prevSmoothedY = fy;
        }
    } else {
        st.hasPrevSample = false;
    }

    const float clampedDt = std::clamp(dtMs, 0.5f, 100.0f);
    const float speed = std::hypot(fx, fy) / clampedDt;
    const float totalMult = s.sensitivity * ComputeMouseAccelMultiplier(s, speed);

    const float scaledX = fx * totalMult * scaleX + st.remainderX;
    const float scaledY = fy * totalMult * scaleY + st.remainderY;
    outDeltaX = static_cast<int>(std::trunc(scaledX));
    outDeltaY = static_cast<int>(std::trunc(scaledY));
    st.remainderX = scaledX - static_cast<float>(outDeltaX);
    st.remainderY = scaledY - static_cast<float>(outDeltaY);
}
} // namespace User32
