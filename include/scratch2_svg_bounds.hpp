#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <lunasvg.h>
#include <memory>
#include <plutovg.h>
#include <ryu/d2s.h>
#include <string>
#include <utility>
#include <vector>

namespace Scratch2Svg {
inline std::string number(double value) {
    char buffer[32];
    d2s_buffered(value, buffer);
    return buffer;
}

inline double strokeWidth(const std::string &text) {
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    return end != text.c_str() && *end == '\0' && std::isfinite(value) ? value : 0.0;
}

inline std::string boundsOfPath(const std::string &data, const lunasvg::Matrix &transform) {
    const std::unique_ptr<plutovg_path_t, decltype(&plutovg_path_destroy)> path(plutovg_path_create(), plutovg_path_destroy);
    plutovg_path_parse(path.get(), data.c_str(), static_cast<int>(data.size()));
    const plutovg_matrix_t matrix = {transform.a, transform.b, transform.c, transform.d, transform.e, transform.f};
    plutovg_path_transform(path.get(), &matrix);

    double low[2] = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    double high[2] = {-low[0], -low[1]};
    double from[2] = {0, 0};
    const auto include = [&](int axis, double value) {
        low[axis] = std::min(low[axis], value);
        high[axis] = std::max(high[axis], value);
    };

    plutovg_path_iterator_t it;
    plutovg_path_iterator_init(&it, path.get());
    while (plutovg_path_iterator_has_next(&it)) {
        plutovg_point_t points[3];
        const auto command = plutovg_path_iterator_next(&it, points);
        const plutovg_point_t &to = points[command == PLUTOVG_PATH_COMMAND_CUBIC_TO ? 2 : 0];
        for (int axis = 0; axis < 2; axis++) {
            const double end = axis == 0 ? to.x : to.y;
            if (command == PLUTOVG_PATH_COMMAND_LINE_TO || command == PLUTOVG_PATH_COMMAND_CUBIC_TO) {
                include(axis, from[axis]);
                include(axis, end);
            }
            if (command == PLUTOVG_PATH_COMMAND_CUBIC_TO) {
                const double p0 = from[axis], p1 = axis == 0 ? points[0].x : points[0].y, p2 = axis == 0 ? points[1].x : points[1].y;
                const double a = end - 3 * p2 + 3 * p1 - p0, b = 2 * (p2 - 2 * p1 + p0), c = p1 - p0;
                const double root = std::sqrt(std::max(0.0, b * b - 4 * a * c));
                const double turns[2] = {std::abs(a) < 1e-9 ? -c / b : (-b + root) / (2 * a), std::abs(a) < 1e-9 ? -1.0 : (-b - root) / (2 * a)};
                for (const double t : turns) {
                    if (!(t > 0 && t < 1) || b * b < 4 * a * c) continue;
                    const double s = 1 - t;
                    include(axis, s * s * s * p0 + 3 * s * s * t * p1 + 3 * s * t * t * p2 + t * t * t * end);
                }
            }
            from[axis] = end;
        }
    }
    if (!(low[0] <= high[0] && low[1] <= high[1])) return "";
    return "M" + number(low[0]) + " " + number(low[1]) + "H" + number(high[0]) + "V" + number(high[1]) + "H" + number(low[0]) + "Z";
}

inline bool hasText(const lunasvg::Element &element) {
    for (const auto &child : element.children())
        if (child.isTextNode()) return true;
    return false;
}

inline double removeStrokes(lunasvg::Element element) {
    double largest = strokeWidth(element.getAttribute("stroke-width"));
    if (!element.getAttribute("stroke").empty()) largest = std::max(largest, 1.0);
    for (const auto &child : element.children())
        if (child.isElement()) largest = std::max(largest, removeStrokes(child.toElement()));
    element.setAttribute("stroke", "none");
    element.setAttribute("clip-path", "none");
    element.setAttribute("mask", "none");
    return largest;
}

inline double prepareForMeasuring(lunasvg::Element element, const lunasvg::Matrix &parent, std::string width, bool stroked,
                                  std::vector<lunasvg::Element> &contents) {
    if (!element.getAttribute("stroke-width").empty()) width = element.getAttribute("stroke-width");
    stroked = stroked || !element.getAttribute("stroke").empty();
    const lunasvg::Matrix transform = parent * element.getLocalMatrix();

    std::vector<lunasvg::Element> children;
    for (const auto &child : element.children())
        if (child.isElement()) children.push_back(child.toElement());
    const bool isGroup = !children.empty() && !hasText(element) && std::none_of(children.begin(), children.end(), hasText);

    double largest = 0;
    if (isGroup) {
        element.setAttribute("transform", "");
        element.setAttribute("clip-path", "none");
        element.setAttribute("mask", "none");
        for (const auto &child : children)
            largest = std::max(largest, prepareForMeasuring(child, transform, width, stroked, contents));
    } else {
        largest = strokeWidth(width);
        const std::string path = element.getAttribute("d");
        if (!path.empty() && largest != 0) {
            const double scaleX = std::hypot(transform.a, transform.b);
            const double scaleY = scaleX != 0 ? (static_cast<double>(transform.a) * transform.d - static_cast<double>(transform.b) * transform.c) / scaleX
                                              : std::hypot(transform.c, transform.d);
            largest *= std::sqrt((scaleX * scaleX + scaleY * scaleY) / 2);
            element.setAttribute("d", boundsOfPath(path, transform));
            element.setAttribute("transform", "");
        } else {
            if (!path.empty()) element.setAttribute("d", boundsOfPath(path, lunasvg::Matrix()));
            element.setAttribute("transform", "matrix(" + number(transform.a) + " " + number(transform.b) + " " + number(transform.c) + " " +
                                                  number(transform.d) + " " + number(transform.e) + " " + number(transform.f) + ")");
        }
        if (stroked) largest = std::max(largest, 1.0);
        largest = std::max(largest, removeStrokes(element));
        contents.push_back(element);
    }
    return largest;
}

inline std::pair<float, float> normalizeMeasurements(lunasvg::Document &document, const std::string &source) {
    const auto copy = lunasvg::Document::loadFromData(source);
    if (!copy) return {0, 0};
    auto measured = copy->documentElement();
    const std::string inherited = measured.hasAttribute("stroke-width") ? measured.getAttribute("stroke-width") : "1";
    std::vector<lunasvg::Element> contents;
    double stroke = 0;
    for (const auto &child : measured.children()) {
        if (child.isElement())
            stroke = std::max(stroke, prepareForMeasuring(child.toElement(), lunasvg::Matrix(), inherited, !measured.getAttribute("stroke").empty(), contents));
    }
    copy->forceLayout();

    contents.erase(std::remove_if(contents.begin(), contents.end(), [](const lunasvg::Element &element) {
                       const auto box = element.getBoundingBox();
                       return box.w > 0 || box.h > 0;
                   }),
                   contents.end());
    for (auto &element : contents)
        element.setAttribute("display", "none");
    copy->forceLayout();

    const auto box = measured.getBoundingBox();
    if (!std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.w) || !std::isfinite(box.h)) return {0, 0};
    if (box.w <= 0 || box.h <= 0) stroke = 0;
    const double x = box.x - stroke / 2, y = box.y - stroke / 2;
    const std::string width = number(std::max(0.0, box.w + stroke)), height = number(std::max(0.0, box.h + stroke));

    auto root = document.documentElement();
    root.setAttribute("width", width);
    root.setAttribute("height", height);
    root.setAttribute("viewBox", number(x) + " " + number(y) + " " + width + " " + height);
    document.forceLayout();
    return {static_cast<float>(x), static_cast<float>(y)};
}
} // namespace Scratch2Svg
