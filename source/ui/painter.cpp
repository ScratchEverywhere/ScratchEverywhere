#include "painter.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace UI {

static float animSeconds() {
    using namespace std::chrono;
    return static_cast<float>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count() % 3600000) / 1000.0f;
}

static float wave(float hz) {
    return std::sin(2.0f * static_cast<float>(M_PI) * hz * animSeconds());
}

void Painter::render(const Pool *pool) {
    Renderer *renderer = Render::getGlobalRenderer();
    Rect activeClip = {-1, -1, -1, -1};
    renderer->setEdgeSmoothing(true);

    for (uint16_t i = 0; i < pool->count; i++) {
        const Element &e = pool->elements[i];
        const Rect bounds = e.screenRect();
        const Rect clip = pool->visibleArea(e.clipOwner);

        if (isCulled(*pool, e, bounds, clip)) continue;

        if (!(activeClip.x == clip.x && activeClip.y == clip.y && activeClip.w == clip.w && activeClip.h == clip.h)) {
            renderer->setClip(clip.x, clip.y, clip.w, clip.h);
            activeClip = clip;
        }

        switch (e.kind) {
        case ElementKind::Box:
            drawBox(renderer, e, bounds);
            if (e.fieldId != NONE) drawField(*pool, renderer, e, bounds, clip);
            break;
        case ElementKind::Text:
            drawText(*pool, e, bounds);
            break;
        case ElementKind::Image:
            drawImage(*pool, e, bounds, clip);
            break;
        }
    }

    drawScrollbars(renderer, *pool);
    renderer->clearClip();
    renderer->setEdgeSmoothing(false);
}

bool Painter::isCulled(const Pool &pool, const Element &e, const Rect &bounds, const Rect &clip) {
    if (e.parent == NONE)
        return bounds.x + bounds.w < 0 || bounds.y + bounds.h < 0 || bounds.x > pool.viewport.w || bounds.y > pool.viewport.h;
    return !bounds.overlaps(clip);
}

Color Painter::fade(const Element &e, Color &shown, Color target, uint32_t nowMs, float fadeMs) {
    if (!e.hasShown || fadeMs <= 0.0f) {
        shown = target;
        return shown;
    }

    const float t = 1.0f - std::exp(-static_cast<float>(nowMs - e.shownAtMs) / fadeMs);
    auto step = [t](uint8_t from, uint8_t to) {
        const float v = static_cast<float>(from) + (static_cast<float>(to) - static_cast<float>(from)) * t;
        const int next = static_cast<int>(std::lround(v));
        if (next == from && from != to) return static_cast<uint8_t>(from + (to > from ? 1 : -1)); // don't stall on rounding
        return static_cast<uint8_t>(next);
    };
    if (shown.a == 0) shown = {target.r, target.g, target.b, 0};
    const Color rgb = (target.a == 0) ? shown : target;
    shown = {step(shown.r, rgb.r), step(shown.g, rgb.g), step(shown.b, rgb.b), step(shown.a, target.a)};
    return shown;
}

void Painter::fillBox(Renderer *renderer, const Rect &bounds, int grow, const Color &color, const CornerRadii &round) {
    const int w = bounds.w + grow;
    const int h = bounds.h + grow;
    const int centerX = bounds.x + bounds.w / 2;
    const int centerY = bounds.y + bounds.h / 2;

    if (round.isZero()) renderer->drawBox(w, h, centerX, centerY, color.r, color.g, color.b, color.a);
    else renderer->drawRoundedBox(w, h, centerX, centerY, round, color.r, color.g, color.b, color.a);
}

void Painter::drawBox(Renderer *renderer, const Element &e, const Rect &bounds) {
    const Style &theme = Theme::get(e.style);
    const StateStyle &style = theme.get(e.state);
    const Color target = (e.style == StyleId::None || theme.tint) ? e.color : style.color;

    const uint32_t nowMs = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                     std::chrono::steady_clock::now().time_since_epoch())
                                                     .count());
    const Color color = fade(e, e.shownColor, target, nowMs, theme.fadeMs);
    const Color border = fade(e, e.shownBorder, style.borderColor, nowMs, theme.fadeMs);
    e.shownAtMs = nowMs;
    e.hasShown = true;
    if (color.a == 0 && !(style.borderThickness > 0 && border.a > 0)) return;

    if (theme.borderInside && style.borderThickness > 0 && border.a > 0) {
        const int inset = style.borderThickness / 2;
        const CornerRadii &r = style.round;
        const CornerRadii inner = {std::max(0, r.topLeft - inset), std::max(0, r.topRight - inset), std::max(0, r.bottomRight - inset), std::max(0, r.bottomLeft - inset)};
        fillBox(renderer, bounds, 0, border, style.round);
        if (color.a > 0) fillBox(renderer, bounds, -2 * inset, color, inner);
        return;
    }
    if (style.borderThickness > 0) fillBox(renderer, bounds, style.borderThickness, border, style.round);
    if (color.a > 0) fillBox(renderer, bounds, 0, color, style.round);
}

void Painter::drawField(const Pool &pool, Renderer *renderer, const Element &e, const Rect &bounds, const Rect &clip) {
    const FieldBinding &field = pool.fields[e.fieldId];
    const TextEdit &edit = *field.edit;
    const std::string &value = *field.value;

    const Rect inner = {
        static_cast<int16_t>(bounds.x + e.padding.left), static_cast<int16_t>(bounds.y + e.padding.up),
        static_cast<int16_t>(std::max(0, bounds.w - e.padding.left - e.padding.right)),
        static_cast<int16_t>(std::max(0, bounds.h - e.padding.up - e.padding.down))};
    const Rect visible = inner.intersect(clip);
    if (visible.w <= 0 || visible.h <= 0) return;
    renderer->setClip(visible.x, visible.y, visible.w, visible.h);

    const int textHeight = static_cast<int>(std::lround(field.hintText->getStringSize("Ag")[1]));
    const int textY = inner.y + (inner.h - textHeight) / 2;
    const int textX = inner.x - static_cast<int>(std::lround(edit.scrollX));

    if (value.empty()) {
        field.hintText->render(inner.x, textY);
    } else {
        if (field.active && edit.hasSelection()) {
            const int from = textX + static_cast<int>(std::lround(field.widthTo(edit.selStart())));
            const int to = textX + static_cast<int>(std::lround(field.widthTo(edit.selEnd())));
            const Color &c = field.selectionColor;
            renderer->drawBox(to - from, textHeight, (from + to) / 2, textY + textHeight / 2, c.r, c.g, c.b, c.a);
        }
        field.valueText->render(textX, textY);
    }

    const uint32_t now = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    constexpr uint32_t BLINK_MS = 530;
    if (field.active && !edit.hasSelection() && ((now - edit.lastActivityMs) / BLINK_MS) % 2 == 0) {
        const int caretWidth = std::max(1, textHeight / 14);
        const int caretX = textX + static_cast<int>(std::lround(field.widthTo(edit.cursor)));
        const Color &c = field.caretColor;
        renderer->drawBox(caretWidth, textHeight, caretX + caretWidth / 2, textY + textHeight / 2, c.r, c.g, c.b, c.a);
    }

    renderer->setClip(clip.x, clip.y, clip.w, clip.h);
}

static Color resolveTextColor(const Pool &pool, const Element &e, const Color &base) {
    for (uint16_t p = e.parent; p != NONE; p = pool.elements[p].parent) {
        const Element &parent = pool.elements[p];
        if (parent.style == StyleId::None) continue;
        const StateStyle &style = Theme::get(parent.style).get(parent.state);
        return style.textColor.a > 0 ? style.textColor : base;
    }
    return base;
}

void Painter::drawText(const Pool &pool, const Element &e, const Rect &bounds) {
    const auto &text = pool.texts[e.payloadId];

    const Color wanted = resolveTextColor(pool, e, e.color);
    if (!e.hasShown) {
        e.shownColor = e.color;
        e.hasShown = true;
    }
    if (wanted.r != e.shownColor.r || wanted.g != e.shownColor.g || wanted.b != e.shownColor.b || wanted.a != e.shownColor.a) {
        text->setColor(Math::color(wanted.r, wanted.g, wanted.b, wanted.a));
        e.shownColor = wanted;
    }
    const Anim &anim = pool.textAnims[e.payloadId];
    if (!anim.active()) {
        text->render(bounds.x, bounds.y);
        return;
    }

    text->setScale(pool.textBaseScale[e.payloadId] * (1.0f + anim.pulse * wave(anim.pulseHz)));
    text->rotation = anim.tiltDeg + anim.swingDeg * wave(anim.swingHz);
    text->setCenterAligned(true);
    const int cx = bounds.x + bounds.w / 2;
    const int cy = bounds.y + bounds.h / 2 + static_cast<int>(std::lround(anim.bobPx * wave(anim.bobHz)));

    if (anim.label.a > 0) {
        const auto size = text->getSize();
        const int labelW = static_cast<int>(size[0] + size[1] * 1.0f);
        const int labelH = static_cast<int>(size[1] * 1.45f);
        Render::getGlobalRenderer()->drawRotatedBox(labelW, labelH, cx, cy, text->rotation, anim.label.r, anim.label.g, anim.label.b, anim.label.a);
    }
    text->render(cx, cy);
}

void Painter::drawImage(const Pool &pool, const Element &e, const Rect &bounds, const Rect &clip) {
    const ImageProps &props = pool.images[e.payloadId];

    const auto it = pool.imageData.find(props.imagePath);
    if (it == pool.imageData.end()) return;

    float scale = props.scale;
    float centerX = static_cast<float>(bounds.x) + static_cast<float>(bounds.w) / 2.0f;
    float centerY = static_cast<float>(bounds.y) + static_cast<float>(bounds.h) / 2.0f;
    Rect square;
    if (props.fitBox) {
        Image *image = it->second.get();
        if (image->getWidth() <= 0 || image->getHeight() <= 0 || bounds.w <= 0 || bounds.h <= 0) return;
        const int side = std::min<int>(bounds.w, bounds.h);
        square.w = square.h = static_cast<int16_t>(side);
        square.x = static_cast<int16_t>(props.hAlign == Align::Start ? bounds.x : props.hAlign == Align::End ? bounds.x + bounds.w - side
                                                                                                             : bounds.x + (bounds.w - side) / 2);
        square.y = static_cast<int16_t>(bounds.y + (bounds.h - side) / 2);
        scale = std::max(static_cast<float>(side) / static_cast<float>(image->getWidth()), static_cast<float>(side) / static_cast<float>(image->getHeight()));
        centerX = static_cast<float>(square.x) + static_cast<float>(side) / 2.0f;
        centerY = static_cast<float>(square.y) + static_cast<float>(side) / 2.0f;
    }

    ImageRenderParams params = {
        .x = centerX,
        .y = centerY + props.anim.bobPx * wave(props.anim.bobHz),
        .scale = scale * (1.0f + props.anim.pulse * wave(props.anim.pulseHz)),
        .centered = true,
    };
    if (props.anim.active()) params.rotation = 0.001f;
    if (props.mono && Theme::palette.monochrome) {
        const Color tint = resolveTextColor(pool, e, Theme::palette.text);
        params.brightness = (tint.r * 77 + tint.g * 151 + tint.b * 28) >> 8 >= 128 ? 100 : -100;
    }

    if (!props.fitBox) {
        it->second->render(params);
        return;
    }

    const Rect visible = square.intersect(clip);
    if (visible.w <= 0 || visible.h <= 0) return;
    Renderer *renderer = Render::getGlobalRenderer();
    renderer->setClip(visible.x, visible.y, visible.w, visible.h);
    it->second->render(params);
    renderer->setClip(clip.x, clip.y, clip.w, clip.h);
}

void Painter::drawScrollbars(Renderer *renderer, const Pool &pool) {
    for (uint16_t i = 0; i < pool.count; i++) {
        const Element &e = pool.elements[i];
        if (!(e.flags & Flag::ScrollY)) continue;

        const ScrollState *state = pool.findScroll(e.id);
        const int viewHeight = e.rect.h;
        if (!state || viewHeight <= 0 || state->extentH <= viewHeight) continue; // nothing to scroll

        const Rect bounds = e.screenRect();
        const Rect clip = pool.visibleArea(e.clipOwner);
        if (!bounds.overlaps(clip)) continue;

        renderer->setClip(clip.x, clip.y, clip.w, clip.h);

        const int maxScroll = state->extentH - viewHeight;
        const int thumbHeight = std::min(viewHeight, std::max(SCROLLBAR_MIN_THUMB, viewHeight * viewHeight / state->extentH));
        const int travel = viewHeight - thumbHeight;
        const int thumbTop = bounds.y + (state->y * travel) / maxScroll;

        const int centerX = bounds.x + bounds.w - SCROLLBAR_MARGIN - SCROLLBAR_WIDTH + SCROLLBAR_WIDTH / 2;
        const int centerY = thumbTop + thumbHeight / 2;

        renderer->drawRoundedBox(SCROLLBAR_WIDTH, thumbHeight, centerX, centerY, SCROLLBAR_WIDTH / 2, Theme::palette.scrollbar.r, Theme::palette.scrollbar.g, Theme::palette.scrollbar.b, Theme::palette.scrollbar.a);
    }
}

} // namespace UI
