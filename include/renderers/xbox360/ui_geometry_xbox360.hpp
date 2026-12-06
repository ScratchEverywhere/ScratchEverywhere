#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace xbox360_ui {
struct Point {
    float x, y;
};
struct Vertex {
    float x, y, z, w;
    float r, g, b, a;
};
static_assert(sizeof(Vertex) == 32 && offsetof(Vertex, r) == 16, "Xbox 360 UI vertex layout");

// Clockwise convex outline, in window pixels. Angles match the shared text API.
inline std::vector<Point> outline(float w, float h, float x, float y, std::array<float, 4> radii, float degrees = 0) {
    if (!std::isfinite(w) || !std::isfinite(h) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(degrees))
        throw std::invalid_argument("Non-finite Xbox 360 UI geometry");
    if (w <= 0 || h <= 0) return {};
    for (float &radius : radii) {
        if (!std::isfinite(radius)) throw std::invalid_argument("Non-finite Xbox 360 UI radius");
        radius = std::max(0.0f, radius);
    }
    float factor = 1;
    const auto fit = [&](float sum, float extent) {
        if (sum > extent) factor = std::min(factor, extent / sum);
    };
    fit(radii[0] + radii[1], w);
    fit(radii[3] + radii[2], w);
    fit(radii[0] + radii[3], h);
    fit(radii[1] + radii[2], h);
    for (float &radius : radii)
        radius *= factor;

    constexpr float pi = 3.14159265358979323846f;
    const float rad = degrees * (pi / 180.0f);
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w * 0.5f, hh = h * 0.5f;
    const Point centers[] = {{-hw + radii[0], -hh + radii[0]}, {hw - radii[1], -hh + radii[1]}, {hw - radii[2], hh - radii[2]}, {-hw + radii[3], hh - radii[3]}};
    const float angles[] = {pi, pi * 1.5f, 0, pi * 0.5f};
    const Point corners[] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    std::vector<Point> points;
    points.reserve(68);
    const auto append = [&](Point p) {
        p = {x + p.x * c - p.y * s, y + p.x * s + p.y * c};
        if (points.empty() || std::hypot(p.x - points.back().x, p.y - points.back().y) > 0.0001f) points.push_back(p);
    };
    for (int corner = 0; corner < 4; ++corner) {
        const float radius = radii[corner];
        if (radius == 0) {
            append(corners[corner]);
            continue;
        }
        const int segments = std::clamp(int(std::ceil(std::sqrt(radius) * 1.2f)), 2, 16);
        for (int i = 0; i <= segments; ++i) {
            const float angle = angles[corner] + pi * 0.5f * i / segments;
            append({centers[corner].x + radius * std::cos(angle), centers[corner].y + radius * std::sin(angle)});
        }
    }
    if (points.size() > 1 && std::hypot(points.front().x - points.back().x, points.front().y - points.back().y) <= 0.0001f)
        points.pop_back();
    return points;
}

// Non-overlapping fill and a one-pixel coverage fringe. No target/MSAA changes.
inline std::vector<Vertex> mesh(const std::vector<Point> &points, int sw, int sh,
                                uint8_t r, uint8_t g, uint8_t b, uint8_t a, bool smooth) {
    if (sw <= 0 || sh <= 0) throw std::invalid_argument("Invalid Xbox 360 UI target dimensions");
    if (points.size() < 3 || a == 0) return {};
    std::vector<Point> inner = points, outer = points;
    std::vector<Point> offsets(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        const Point p = points[i];
        if (!smooth) continue;
        const Point prev = points[(i + points.size() - 1) % points.size()], next = points[(i + 1) % points.size()];
        const float l0 = std::hypot(p.x - prev.x, p.y - prev.y), l1 = std::hypot(next.x - p.x, next.y - p.y);
        if (l0 <= 0 || l1 <= 0) throw std::invalid_argument("Degenerate Xbox 360 UI outline");
        const Point n0{(p.y - prev.y) / l0, -(p.x - prev.x) / l0};
        const Point n1{(next.y - p.y) / l1, -(next.x - p.x) / l1};
        const float denom = 1 + n0.x * n1.x + n0.y * n1.y;
        if (denom <= 0.0001f) throw std::invalid_argument("Non-convex Xbox 360 UI outline");
        offsets[i] = {(n0.x + n1.x) / denom, (n0.y + n1.y) / denom};
    }
    float inset = 0.5f;
    if (smooth) {
        // Keep very thin boxes and small normalized corners convex after inset.
        for (size_t i = 0; i < points.size(); ++i) {
            const size_t next = (i + 1) % points.size();
            const Point edge{points[next].x - points[i].x, points[next].y - points[i].y};
            const float length = std::hypot(edge.x, edge.y);
            const float shrink = ((offsets[next].x - offsets[i].x) * edge.x + (offsets[next].y - offsets[i].y) * edge.y) / length;
            if (shrink > 0) inset = std::min(inset, 0.99f * length / shrink);
        }
        for (size_t i = 0; i < points.size(); ++i) {
            inner[i] = {points[i].x - offsets[i].x * inset, points[i].y - offsets[i].y * inset};
            outer[i] = {points[i].x + offsets[i].x * 0.5f, points[i].y + offsets[i].y * 0.5f};
        }
    }
    Point center{};
    for (const Point &p : inner) {
        center.x += p.x / inner.size();
        center.y += p.y / inner.size();
    }
    std::vector<Vertex> vertices;
    vertices.reserve(points.size() * (smooth ? 9 : 3));
    const auto add = [&](Point p, float coverage) {
        vertices.push_back({2 * (p.x - 0.5f) / sw - 1, 1 - 2 * (p.y - 0.5f) / sh, 0, 1,
                            r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f * coverage});
    };
    for (size_t i = 0; i < points.size(); ++i) {
        const size_t next = (i + 1) % points.size();
        add(center, 1);
        add(inner[i], 1);
        add(inner[next], 1);
        if (smooth) {
            add(inner[i], 1);
            add(outer[i], 0);
            add(outer[next], 0);
            add(inner[i], 1);
            add(outer[next], 0);
            add(inner[next], 1);
        }
    }
    return vertices;
}
} // namespace xbox360_ui
