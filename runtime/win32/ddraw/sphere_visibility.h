#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace DDraw {

// Direct3D's row-vector clip volume: -w <= x,y <= w and 0 <= z <= w.
// Pull its planes into model space so nonuniform world scaling and perspective
// do not require approximating the transformed sphere's radius.
class SphereFrustum {
public:
    bool Initialize(const float (&world)[4][4], const float (&view)[4][4],
                    const float (&projection)[4][4]) {
        enabledPlanes = 0x3f;
        double worldView[4][4] = {}, clip[4][4] = {};
        for (unsigned r = 0; r < 4; ++r)
            for (unsigned c = 0; c < 4; ++c)
                for (unsigned k = 0; k < 4; ++k)
                    worldView[r][c] += double(world[r][k]) * view[k][c];
        for (unsigned r = 0; r < 4; ++r)
            for (unsigned c = 0; c < 4; ++c)
                for (unsigned k = 0; k < 4; ++k)
                    clip[r][c] += worldView[r][k] * projection[k][c];

        // ComputeSphereVisibility requires an invertible combined transform.
        double reduced[4][4];
        for (unsigned r = 0; r < 4; ++r)
            for (unsigned c = 0; c < 4; ++c) {
                if (!std::isfinite(clip[r][c])) return false;
                reduced[r][c] = clip[r][c];
            }
        for (unsigned c = 0; c < 4; ++c) {
            unsigned pivot = c;
            for (unsigned r = c + 1; r < 4; ++r)
                if (std::abs(reduced[r][c]) > std::abs(reduced[pivot][c])) pivot = r;
            if (reduced[pivot][c] == 0.0) return false;
            for (unsigned k = c; k < 4; ++k) std::swap(reduced[c][k], reduced[pivot][k]);
            for (unsigned r = c + 1; r < 4; ++r) {
                const double factor = reduced[r][c] / reduced[c][c];
                for (unsigned k = c + 1; k < 4; ++k) reduced[r][k] -= factor * reduced[c][k];
            }
        }

        // D3DVIS plane order: left, right, top, bottom, near, far.
        for (unsigned r = 0; r < 4; ++r) {
            planes[0][r] = clip[r][3] + clip[r][0];
            planes[1][r] = clip[r][3] - clip[r][0];
            planes[2][r] = clip[r][3] - clip[r][1];
            planes[3][r] = clip[r][3] + clip[r][1];
            planes[4][r] = clip[r][2];
            planes[5][r] = clip[r][3] - clip[r][2];
        }
        for (unsigned i = 0; i < 6; ++i) Normalize(planes[i]);
        return true;
    }

    void SetUserPlane(unsigned index, const float (&plane)[4]) {
        if (index >= 6) return;
        for (unsigned c = 0; c < 4; ++c) planes[index + 6][c] = plane[c];
        Normalize(planes[index + 6]);
        enabledPlanes |= 1u << (index + 6);
    }

    uint32_t Classify(const float (&center)[3], float radius, bool legacy = false) const {
        uint32_t result = 0, summary = 0;
        for (unsigned i = 0; i < (legacy ? 6u : 12u); ++i) {
            if (!(enabledPlanes & (1u << i))) continue;
            const auto& p = planes[i];
            const double distance = p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3];
            const bool atInfinity = p[0] == 0.0 && p[1] == 0.0 && p[2] == 0.0;
            const double extent = atInfinity ? 0.0 : radius;
            const bool intersects = legacy ? std::abs(distance) <= extent : std::abs(distance) < extent;
            const uint32_t visibility = intersects ? 1u : (distance < -extent ? 2u : 0u);
            if (legacy) {
                result |= visibility << (2 * (i + 1));
                summary = std::max(summary, visibility);
            } else {
                // D3D7 returns D3DSTATUS clip-union/intersection bits, NOT
                // D3D3's D3DVIS flags. Games test bits 12..23 to skip objects.
                if (visibility) result |= 1u << i;
                if (visibility == 2) result |= 0x1000u << i;
            }
        }
        return result | summary;
    }

    // For the in-guest classifier (D3DGuestState): the same planes and
    // enable mask, plus which planes have no normal (tested with radius 0).
    void Export(double (&out)[12][4], uint32_t& mask, uint32_t& atInfinity) const {
        atInfinity = 0;
        for (unsigned i = 0; i < 12; ++i) {
            for (unsigned c = 0; c < 4; ++c) out[i][c] = planes[i][c];
            if (planes[i][0] == 0.0 && planes[i][1] == 0.0 && planes[i][2] == 0.0) atInfinity |= 1u << i;
        }
        mask = enabledPlanes;
    }

private:
    static void Normalize(double (&plane)[4]) {
        const double length = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
        // A plane at infinity has no normal (e.g. an infinite far plane).
        if (length != 0.0)
            for (double& component : plane) component /= length;
    }
    double planes[12][4] = {};
    uint32_t enabledPlanes = 0x3f;
};

int ComputeSphereVisibility(uint32_t deviceAddr, uint32_t centersAddr,
                            uint32_t radiiAddr, uint32_t count, uint32_t resultsAddr, bool legacy = false);

} // namespace DDraw
