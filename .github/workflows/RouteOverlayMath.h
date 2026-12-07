#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "RouteState.h"

namespace routewalker::overlay {

constexpr std::uint32_t kLineColor = 0xFF00FF00u;
constexpr std::uint32_t kOutlineColor = 0xFF00FF00u;
constexpr std::uint32_t kNumberColor = 0xFFFFFFFFu;
constexpr float kLineThickness = 2.5f;
constexpr float kOutlineThickness = 2.0f;
constexpr int kOutlineBlockYOffset = -1;
constexpr double kNumberHover = 0.6;
constexpr double kNearPlane = 0.05;

struct Camera {
    double x = 0;
    double y = 0;
    double z = 0;
    double yawDeg = 0;
    double pitchDeg = 0;
    double fovYDeg = 70;
    float width = 1920;
    float height = 1080;
};

using CameraProvider = bool (*)(Camera&);

struct Prim {
    float x1 = 0;
    float y1 = 0;
    float x2 = 0;
    float y2 = 0;
    std::uint32_t color = 0;
    float thickness = 1;
};

struct Vec3 {
    double x = 0;
    double y = 0;
    double z = 0;
};

struct Basis {
    Vec3 pos;
    Vec3 f;
    Vec3 r;
    Vec3 u;
    double tanY = 1;
    double aspect = 1;
    float w = 1;
    float h = 1;
};

inline Basis makeBasis(const Camera& c) {
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const double yaw = c.yawDeg * kDeg;
    const double pitch = std::clamp(c.pitchDeg, -89.9, 89.9) * kDeg;
    Basis b;
    b.pos = {c.x, c.y, c.z};
    b.f = {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    b.r = {-std::cos(yaw), 0.0, -std::sin(yaw)};
    b.u = {b.r.y * b.f.z - b.r.z * b.f.y, b.r.z * b.f.x - b.r.x * b.f.z, b.r.x * b.f.y - b.r.y * b.f.x};
    b.tanY = std::tan(std::clamp(c.fovYDeg, 10.0, 150.0) * kDeg * 0.5);
    b.w = std::max(c.width, 1.0f);
    b.h = std::max(c.height, 1.0f);
    b.aspect = static_cast<double>(b.w) / b.h;
    return b;
}

inline Vec3 toCamera(const Basis& b, const Vec3& p) {
    const Vec3 d{p.x - b.pos.x, p.y - b.pos.y, p.z - b.pos.z};
    return {d.x * b.r.x + d.y * b.r.y + d.z * b.r.z,
            d.x * b.u.x + d.y * b.u.y + d.z * b.u.z,
            d.x * b.f.x + d.y * b.f.y + d.z * b.f.z};
}

inline void toScreen(const Basis& b, const Vec3& c, float& sx, float& sy) {
    sx = static_cast<float>(b.w * 0.5 + (c.x / (c.z * b.tanY * b.aspect)) * b.w * 0.5);
    sy = static_cast<float>(b.h * 0.5 - (c.y / (c.z * b.tanY)) * b.h * 0.5);
}

inline bool projectPoint(const Basis& b, const Vec3& p, float& sx, float& sy, double* depth = nullptr) {
    const Vec3 c = toCamera(b, p);
    if (c.z < kNearPlane) return false;
    toScreen(b, c, sx, sy);
    if (depth) *depth = c.z;
    return std::isfinite(sx) && std::isfinite(sy);
}

inline void addSegment(const Basis& b, const Vec3& a, const Vec3& bb, std::uint32_t color, float thickness,
                       std::vector<Prim>& out) {
    Vec3 ca = toCamera(b, a);
    Vec3 cb = toCamera(b, bb);
    if (ca.z < kNearPlane && cb.z < kNearPlane) return;
    if (ca.z < kNearPlane) {
        const double t = (kNearPlane - ca.z) / (cb.z - ca.z);
        ca = {ca.x + (cb.x - ca.x) * t, ca.y + (cb.y - ca.y) * t, kNearPlane};
    } else if (cb.z < kNearPlane) {
        const double t = (kNearPlane - cb.z) / (ca.z - cb.z);
        cb = {cb.x + (ca.x - cb.x) * t, cb.y + (ca.y - cb.y) * t, kNearPlane};
    }
    Prim p;
    toScreen(b, ca, p.x1, p.y1);
    toScreen(b, cb, p.x2, p.y2);
    if (!std::isfinite(p.x1) || !std::isfinite(p.y1) || !std::isfinite(p.x2) || !std::isfinite(p.y2)) return;
    const float m = std::max(b.w, b.h);
    if ((p.x1 < -m && p.x2 < -m) || (p.x1 > b.w + m && p.x2 > b.w + m) ||
        (p.y1 < -m && p.y2 < -m) || (p.y1 > b.h + m && p.y2 > b.h + m))
        return;
    p.color = color;
    p.thickness = thickness;
    out.push_back(p);
}

inline void addOutline(const Basis& b, int bx, int by, int bz, std::vector<Prim>& out) {
    static const int kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                      {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    Vec3 c[8];
    for (int i = 0; i < 8; ++i)
        c[i] = {static_cast<double>(bx + (i & 1)), static_cast<double>(by + ((i >> 2) & 1)),
                static_cast<double>(bz + ((i >> 1) & 1))};
    for (const auto& e : kEdges) addSegment(b, c[e[0]], c[e[1]], kOutlineColor, kOutlineThickness, out);
}

inline void addNumber(int value, float cx, float cy, float h, std::uint32_t color, float thickness,
                      std::vector<Prim>& out) {
    static const unsigned kMask[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    value = std::clamp(value, 0, 99);
    int digits[2];
    int count = 0;
    if (value >= 10) digits[count++] = value / 10;
    digits[count++] = value % 10;
    const float w = h * 0.55f;
    const float gap = w * 0.35f;
    const float total = count * w + (count - 1) * gap;
    float x0 = cx - total * 0.5f;
    const float y0 = cy - h * 0.5f;
    const float ym = y0 + h * 0.5f;
    const float y1 = y0 + h;
    auto seg = [&](float ax, float ay, float bx, float by) {
        out.push_back(Prim{ax, ay, bx, by, color, thickness});
    };
    for (int i = 0; i < count; ++i) {
        const unsigned m = kMask[digits[i]];
        const float x1 = x0 + w;
        if (m & 0x01) seg(x0, y0, x1, y0);
        if (m & 0x02) seg(x1, y0, x1, ym);
        if (m & 0x04) seg(x1, ym, x1, y1);
        if (m & 0x08) seg(x0, y1, x1, y1);
        if (m & 0x10) seg(x0, ym, x0, y1);
        if (m & 0x20) seg(x0, y0, x0, ym);
        if (m & 0x40) seg(x0, ym, x1, ym);
        x0 += w + gap;
    }
}

inline std::vector<Prim> build(const Camera& cam, const std::vector<Position>& positions, bool showLine) {
    std::vector<Prim> out;
    if (positions.empty()) return out;
    const Basis b = makeBasis(cam);
    if (showLine) {
        for (size_t i = 0; i + 1 < positions.size(); ++i) {
            const Position& a = positions[i];
            const Position& c = positions[i + 1];
            addSegment(b, {a.x, a.y, a.z}, {c.x, c.y, c.z}, kLineColor, kLineThickness, out);
        }
        return out;
    }
    for (size_t i = 0; i < positions.size(); ++i) {
        const Position& p = positions[i];
        const int bx = static_cast<int>(std::floor(p.x));
        const int by = static_cast<int>(std::floor(p.y)) + kOutlineBlockYOffset;
        const int bz = static_cast<int>(std::floor(p.z));
        addOutline(b, bx, by, bz, out);
        float sx = 0;
        float sy = 0;
        double depth = 0;
        if (!projectPoint(b, {bx + 0.5, by + 1.0 + kNumberHover, bz + 0.5}, sx, sy, &depth)) continue;
        const float h = std::clamp(static_cast<float>(b.h * 0.35 / std::max(depth, 0.5)), b.h * 0.02f, b.h * 0.07f);
        addNumber(static_cast<int>(i) + 1, sx, sy, h, kNumberColor, std::max(1.5f, h * 0.12f), out);
    }
    return out;
}

}  // namespace routewalker::overlay
