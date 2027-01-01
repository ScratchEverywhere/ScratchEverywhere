#include "inputHandler.hpp"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <input.hpp>
#include <vector>

namespace UI {

static uint32_t nowMs() {
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

static bool repeats(int held) {
    constexpr int RepeatDelayFrames = 18;
    constexpr int RepeatIntervalFrames = 4;
    return held == 1 || (held > RepeatDelayFrames && (held - RepeatDelayFrames) % RepeatIntervalFrames == 0);
}

bool InputHandler::Keys::up() {
    return repeats(Input::keyHeldDuration["up arrow"]) || repeats(Input::keyHeldDuration["u"]);
}

bool InputHandler::Keys::down() {
    return repeats(Input::keyHeldDuration["down arrow"]) || repeats(Input::keyHeldDuration["h"]);
}

bool InputHandler::Keys::left() {
    return repeats(Input::keyHeldDuration["left arrow"]) || repeats(Input::keyHeldDuration["g"]);
}

bool InputHandler::Keys::right() {
    return repeats(Input::keyHeldDuration["right arrow"]) || repeats(Input::keyHeldDuration["j"]);
}

bool InputHandler::Keys::select() {
    for (const char *key : {"a", "space", "enter"}) {
        const auto held = Input::keyHeldDuration[key];
        if (held == 1 || held > 20) return true;
    }
    return false;
}

bool InputHandler::Keys::selectHeld() {
    return Input::keyHeldDuration["a"] > 0 || Input::keyHeldDuration["space"] > 0 || Input::keyHeldDuration["enter"] > 0;
}

std::optional<Direction> InputHandler::Keys::direction() {
    if (up()) return Direction::Up;
    if (down()) return Direction::Down;
    if (left()) return Direction::Left;
    if (right()) return Direction::Right;
    return std::nullopt;
}

const std::string InputHandler::Tooltip::l() {
    ControllerType type = Input::getControllerType();
    switch (type) {
    case ControllerType::Wiimote:
    case ControllerType::WiimoteNunchuk:
    case ControllerType::Unknown:
        return "";
    case ControllerType::Xbox:
        return "LB";
    case ControllerType::Playstation:
        return "L1";
    case ControllerType::Nintendo:
        return "L";
    }
    return "";
}

const std::string InputHandler::Tooltip::r() {
    ControllerType type = Input::getControllerType();
    switch (type) {
    case ControllerType::Wiimote:
    case ControllerType::WiimoteNunchuk:
    case ControllerType::Unknown:
        return "";
    case ControllerType::Xbox:
        return "RB";
    case ControllerType::Playstation:
        return "R1";
    case ControllerType::Nintendo:
        return "R";
    }
    return "";
}

void InputHandler::update(Pool &pool, bool keyboardNav, float uiScale) {
    const double dt = std::clamp(frameTimer.getTimeMsDouble(), 1.0, 50.0);
    frameTimer.start();

    const Pointer pointer = readPointer();

    validateFocus(pool);
    refreshFields(pool);
    if (!Keys::selectHeld()) selectBlocked = false;
    if (pointer.active) navMode = false;

    const uint16_t hovered = pool.hitTest(pointer.x, pointer.y, true);

    if (pointer.pressStart) {
        beginPress(pool, pointer);
        beginSlide(pool, pointer);
    }
    updateFieldPointer(pool, pointer);
    updateSlide(pool, pointer);
    updateDrag(pool, pointer, dt);
    bool endedDrag = pointer.released && endPress();
    if (pointer.released && sliding) {
        endedDrag = true;
        sliding = false;
    }
    updateFling(pool, pointer, dt);

    if (!navMode && !dragging && hovered != NONE && hovered != focusedIndex)
        setFocus(pool, hovered);

    processFieldInput(pool);

    uint16_t activate = isEditingText() ? NONE : handleKeys(pool, keyboardNav, hovered, uiScale);

    if (pointer.released && !endedDrag && hovered != NONE &&
        std::abs(pointer.x - pressX) < DRAG_ACTIVATION_PX && std::abs(pointer.y - pressY) < DRAG_ACTIVATION_PX)
        activate = hovered;

    if (activate == NONE && pointer.released && !endedDrag && std::abs(pointer.x - pressX) < DRAG_ACTIVATION_PX && std::abs(pointer.y - pressY) < DRAG_ACTIVATION_PX) {
        const uint16_t modal = pool.modalIndex();
        if (modal != NONE && pool.hitTest(pointer.x, pointer.y, false) == modal) activate = modal;
    }

    updateHighlight(pool, pointer, hovered);
    handleWheel(pool, pointer, uiScale);

    if (activate != NONE && pool.elements[activate].fieldId != NONE) {
        activateField(pool, activate);
        activate = NONE;
    }

    if (activate != NONE && pool.elements[activate].onClickId != NONE) {
        const std::function<void()> callback = pool.callbacks[pool.elements[activate].onClickId];
        callback();
    }
}

void InputHandler::beginSlide(Pool &pool, const Pointer &pointer) {
    sliding = false;

    uint16_t i = pool.hitTest(pointer.x, pointer.y, false);
    while (i != NONE && pool.elements[i].onDragId == NONE)
        i = pool.elements[i].parent;
    if (i == NONE) return;

    sliding = true;
    slideId = pool.elements[i].id;
    dragTarget = NONE;
    flingVel = 0.0f;
}

void InputHandler::updateSlide(Pool &pool, const Pointer &pointer) {
    if (!sliding || !pointer.down) return;

    for (uint16_t i = 0; i < pool.count; i++) {
        const Element &e = pool.elements[i];
        if (e.id != slideId || e.onDragId == NONE) continue;

        const Rect bounds = e.screenRect();
        pool.dragCallbacks[e.onDragId](DragPoint{pointer.x - bounds.x, pointer.y - bounds.y, bounds.w, bounds.h});
        return;
    }
}

void InputHandler::cancelGestures() {
    dragging = false;
    dragTarget = NONE;
    flingTarget = NONE;
    flingVel = 0.0f;
}

InputHandler::Pointer InputHandler::readPointer() {
    Pointer p;
    p.x = Input::mousePointer.rawX;
    p.y = Input::mousePointer.rawY;
    p.down = Input::mousePointer.isPressed;

    const size_t heldFrames = Input::mousePointer.heldFrames;
    p.pressStart = p.down && heldFrames == 1;
    p.released = !p.down && heldFrames == 0 && lastHeldFrames != 0;
    p.active = p.down || p.x != lastX || p.y != lastY;

    lastX = p.x;
    lastY = p.y;
    lastHeldFrames = heldFrames;
    return p;
}

void InputHandler::beginPress(Pool &pool, const Pointer &pointer) {
    pressX = pointer.x;
    pressY = lastDragY = pointer.y;
    dragging = false;
    dragVel = 0.0f;
    sinceMove = 0.0;
    flingVel = 0.0f;

    dragTarget = pool.scrollAncestor(pool.hitTest(pointer.x, pointer.y, false));
    if (dragTarget == NONE) return;

    if (const ScrollState *state = pool.findOrCreateScroll(pool.elements[dragTarget].id)) scrollPos = state->y;
    else dragTarget = NONE;
}

void InputHandler::updateDrag(Pool &pool, const Pointer &pointer, double dt) {
    if (!pointer.down || dragTarget == NONE) return;

    if (!dragging && std::abs(pointer.y - pressY) >= DRAG_ACTIVATION_PX) {
        dragging = true;
        lastDragY = pointer.y;
    }
    if (!dragging) return;

    const float delta = static_cast<float>(lastDragY - pointer.y);
    if (delta != 0.0f) {
        const bool free = pool.scrollTo(dragTarget, scrollPos + delta, scrollPos);
        dragVel = free ? dragVel * 0.6f + (delta / static_cast<float>(dt)) * 0.4f : 0.0f;
        sinceMove = 0.0;
    } else {
        sinceMove += dt;
    }
    lastDragY = pointer.y;
}

bool InputHandler::endPress() {
    const bool wasDragging = dragging;

    if (wasDragging && sinceMove < FLING_WINDOW_MS && std::fabs(dragVel) > STOP_VELOCITY) {
        flingVel = std::clamp(dragVel, -MAX_VELOCITY, MAX_VELOCITY);
        flingTarget = dragTarget;
    }

    dragging = false;
    dragTarget = NONE;
    return wasDragging;
}

void InputHandler::updateFling(Pool &pool, const Pointer &pointer, double dt) {
    if (pointer.down || flingVel == 0.0f || flingTarget == NONE || flingTarget >= pool.count) return;

    const bool free = pool.scrollTo(flingTarget, scrollPos + flingVel * static_cast<float>(dt), scrollPos);
    flingVel *= std::pow(FRICTION, static_cast<float>(dt) / 16.0f);
    if (!free || std::fabs(flingVel) < STOP_VELOCITY) flingVel = 0.0f;
}

void InputHandler::handleWheel(Pool &pool, const Pointer &pointer, float uiScale) {
    if (Input::mouseScrollPrecise == 0.0f) return;
    flingVel = 0.0f;

    const uint16_t target = pool.scrollAncestor(pool.hitTest(pointer.x, pointer.y, false));
    if (target == NONE) return;

    const Element &container = pool.elements[target];
    ScrollState *state = pool.findOrCreateScroll(container.id);
    if (!state) return;

    wheelRemainder -= Input::mouseScrollPrecise * WHEEL_NOTCH_PX * uiScale;
    const int whole = static_cast<int>(wheelRemainder);
    wheelRemainder -= static_cast<float>(whole);

    state->y = static_cast<int16_t>(state->y + whole);
    Pool::clampScroll(container, *state);
    pool.resolveScroll();
}

uint16_t InputHandler::handleKeys(Pool &pool, bool keyboardNav, uint16_t hovered, float uiScale) {
    if (!keyboardNav) return NONE;

    if (const std::optional<Direction> dir = Keys::direction()) {
        navMode = true;
        flingVel = 0.0f;

        const uint16_t next = (focusedIndex == NONE) ? firstFocusable(pool) : findNeighbor(pool, focusedIndex, *dir);
        if (next != NONE) {
            setFocus(pool, next);
            pool.scrollIntoView(next);
        } else if (focusedIndex != NONE && (*dir == Direction::Up || *dir == Direction::Down)) {
            const uint16_t target = pool.scrollAncestor(focusedIndex);
            const ScrollState *state = target == NONE ? nullptr : pool.findOrCreateScroll(pool.elements[target].id);
            float applied;
            if (state) pool.scrollTo(target, state->y + (*dir == Direction::Up ? -KEY_SCROLL_PX : KEY_SCROLL_PX) * uiScale, applied);
        }
        return NONE;
    }

    if (Keys::select() && !selectBlocked) {
        if (navMode) return focusedIndex;
        if (hovered != NONE) return hovered;

        navMode = true;
        if (focusedIndex == NONE) setFocus(pool, firstFocusable(pool));
    }
    return NONE;
}

void InputHandler::updateHighlight(Pool &pool, const Pointer &pointer, uint16_t hovered) {
    for (uint16_t i = 0; i < pool.count; i++) {
        Element &e = pool.elements[i];
        if (e.flags & Flag::Focusable) e.state = StateFlag::Normal;
    }

    const uint16_t lit = dragging ? NONE : (navMode ? focusedIndex : hovered);
    if (lit != NONE) pool.elements[lit].state = StateFlag::Focused;
    if (activeFieldId != 0) {
        const uint16_t editing = findField(pool, activeFieldId);
        if (editing != NONE) pool.elements[editing].state = StateFlag::Focused;
    }

    if (pointer.down && hovered != NONE && !dragging)
        pool.elements[hovered].state = StateFlag::Pressed;
    else if (navMode && focusedIndex != NONE && Keys::selectHeld())
        pool.elements[focusedIndex].state = StateFlag::Pressed;
}

void InputHandler::setFocus(const Pool &pool, uint16_t index) {
    focusedIndex = index;
    focusOrdinal = (index == NONE) ? -1 : ordinalOf(pool, index);
}

void InputHandler::validateFocus(const Pool &pool) {
    if (focusedIndex == NONE) return;
    if (focusedIndex >= pool.count || !canFocus(pool, focusedIndex, pool.modalIndex()))
        setFocus(pool, NONE);
}

bool InputHandler::canFocus(const Pool &pool, uint16_t index, uint16_t modal) const {
    return (pool.elements[index].flags & Flag::Focusable) && (modal == NONE || pool.isInside(index, modal));
}

uint16_t InputHandler::firstFocusable(const Pool &pool) const {
    const uint16_t modal = pool.modalIndex();
    for (uint16_t i = 0; i < pool.count; i++)
        if (canFocus(pool, i, modal)) return i;
    return NONE;
}

int InputHandler::ordinalOf(const Pool &pool, uint16_t index) const {
    const uint16_t modal = pool.modalIndex();
    int n = 0;
    for (uint16_t i = 0; i < pool.count; i++) {
        if (!canFocus(pool, i, modal)) continue;
        if (i == index) return n;
        n++;
    }
    return -1;
}

void InputHandler::restoreFocus(const Pool &pool) {
    focusedIndex = NONE;
    if (focusOrdinal < 0) return;

    const uint16_t modal = pool.modalIndex();
    int n = 0;
    uint16_t last = NONE;
    for (uint16_t i = 0; i < pool.count; i++) {
        if (!canFocus(pool, i, modal)) continue;
        if (n == focusOrdinal) {
            focusedIndex = i;
            return;
        }
        last = i;
        n++;
    }

    // if menu got shorter
    focusedIndex = last;
    focusOrdinal = (last == NONE) ? -1 : n - 1;
}

uint16_t InputHandler::findNeighbor(const Pool &pool, uint16_t from, Direction dir) const {
    const Rect a = pool.elements[from].screenRect();
    const uint16_t modal = pool.modalIndex();
    uint16_t best = NONE;
    int64_t bestScore = INT64_MAX;

    for (uint16_t i = 0; i < pool.count; i++) {
        if (i == from) continue;
        const Element &candidate = pool.elements[i];
        if (!canFocus(pool, i, modal) || candidate.rect.w <= 0 || candidate.rect.h <= 0) continue;
        const Rect b = candidate.screenRect();

        int primary, crossGap, crossCenter;
        switch (dir) {
        case Direction::Up:
            primary = a.y - (b.y + b.h);
            crossGap = Rect::axisGap(a.x, a.w, b.x, b.w);
            crossCenter = std::abs((b.x + b.w / 2) - (a.x + a.w / 2));
            break;
        case Direction::Down:
            primary = b.y - (a.y + a.h);
            crossGap = Rect::axisGap(a.x, a.w, b.x, b.w);
            crossCenter = std::abs((b.x + b.w / 2) - (a.x + a.w / 2));
            break;
        case Direction::Left:
            primary = a.x - (b.x + b.w);
            crossGap = Rect::axisGap(a.y, a.h, b.y, b.h);
            crossCenter = std::abs((b.y + b.h / 2) - (a.y + a.h / 2));
            break;
        case Direction::Right:
            primary = b.x - (a.x + a.w);
            crossGap = Rect::axisGap(a.y, a.h, b.y, b.h);
            crossCenter = std::abs((b.y + b.h / 2) - (a.y + a.h / 2));
            break;
        }

        if (primary < 0) continue; // behind, or overlapping
        const bool horizontalMove = (dir == Direction::Left || dir == Direction::Right);
        if (horizontalMove && crossGap > 0) continue;

        // tie breaking shit
        const int64_t score = (static_cast<int64_t>(primary) + 4 * crossGap) * 4096 + std::min(crossCenter, 4095);
        if (score < bestScore) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

void InputHandler::detachGestures(const Pool &pool) {
    dragArmed = dragTarget != NONE && dragTarget < pool.count;
    if (dragArmed) dragTargetId = pool.elements[dragTarget].id;
    flingArmed = flingTarget != NONE && flingTarget < pool.count;
    if (flingArmed) flingTargetId = pool.elements[flingTarget].id;
    dragTarget = flingTarget = NONE;
}

void InputHandler::reattachGestures(const Pool &pool) {
    auto find = [&](uint16_t id) {
        for (uint16_t i = 0; i < pool.count; i++)
            if ((pool.elements[i].flags & Flag::ScrollY) && pool.elements[i].id == id) return i;
        return NONE;
    };
    if (dragArmed) dragTarget = find(dragTargetId);
    if (flingArmed) flingTarget = find(flingTargetId);
    dragArmed = flingArmed = false;
}

uint16_t InputHandler::findField(const Pool &pool, uint16_t id) const {
    for (uint16_t i = 0; i < pool.count; i++)
        if (pool.elements[i].fieldId != NONE && pool.elements[i].id == id) return i;
    return NONE;
}

void InputHandler::refreshFields(Pool &pool) {
    keyboardOverlayVisible = false;
    for (uint16_t i = 0; i < pool.count; i++) {
        if (pool.elements[i].flags & Flag::KeyboardOverlay) {
            keyboardOverlayVisible = true;
            break;
        }
    }

    for (uint16_t i = 0; i < pool.fieldCount; i++)
        pool.fields[i].active = false;

    if (activeFieldId != 0) {
        const uint16_t index = findField(pool, activeFieldId);
        if (index == NONE) deactivateField();
        else pool.fields[pool.elements[index].fieldId].active = true;
        return;
    }

    if (!Input::isTextInputActive()) return;
    for (uint16_t i = 0; i < pool.count; i++) {
        const uint16_t field = pool.elements[i].fieldId;
        if (field != NONE && pool.fields[field].external) {
            activateField(pool, i);
            return;
        }
    }
}

void InputHandler::activateField(Pool &pool, uint16_t index) {
    const Element &element = pool.elements[index];
    FieldBinding &field = pool.fields[element.fieldId];
    if (activeFieldId == element.id) return;
    if (activeFieldId != 0) deactivateField();

    activeFieldId = element.id;
    activeFieldExternal = field.external;
    field.active = true;

    field.edit->syncExternal(*field.value);
    field.edit->cursor = field.edit->anchor = field.value->size();
    field.edit->lastActivityMs = nowMs();

    Input::textEvents.clear();
    Input::textEditorActive = Input::textEventsNative;
    if (!field.external) {
        Input::inputText = *field.value;
        Input::startTextInput(field.hint);
    }
}

void InputHandler::deactivateField() {
    if (activeFieldId == 0) return;

    const bool external = activeFieldExternal;
    activeFieldId = 0;
    fieldSelecting = false;
    selectBlocked = true;

    Input::textEditorActive = false;
    Input::textEvents.clear();
    if (!external) {
        Input::endTextInput();
        Input::inputText.clear();
    }
}

size_t InputHandler::fieldOffsetAt(const Pool &pool, uint16_t index, int px) const {
    const Element &element = pool.elements[index];
    const FieldBinding &field = pool.fields[element.fieldId];
    const std::string &value = *field.value;

    const float local = static_cast<float>(px - (element.screenRect().x + element.padding.left)) + field.edit->scrollX;
    if (value.empty() || local <= 0.0f) return 0;

    std::vector<size_t> boundaries;
    for (size_t at = 0;; at = TextEdit::nextBoundary(value, at)) {
        boundaries.push_back(at);
        if (at >= value.size()) break;
    }

    size_t lo = 0, hi = boundaries.size() - 1;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (field.widthTo(boundaries[mid]) >= local) hi = mid;
        else lo = mid + 1;
    }
    if (lo > 0 && local - field.widthTo(boundaries[lo - 1]) < field.widthTo(boundaries[lo]) - local) lo--;
    return boundaries[lo];
}

void InputHandler::scrollFieldToCaret(Pool &pool, uint16_t index) {
    const Element &element = pool.elements[index];
    const FieldBinding &field = pool.fields[element.fieldId];
    TextEdit &edit = *field.edit;

    constexpr float MARGIN = 2.0f;
    const float inner = static_cast<float>(element.rect.w - element.padding.left - element.padding.right);
    const float caret = field.widthTo(edit.cursor);

    if (caret - edit.scrollX > inner - MARGIN) edit.scrollX = caret - inner + MARGIN;
    if (caret - edit.scrollX < 0.0f) edit.scrollX = caret;
    edit.scrollX = std::clamp(edit.scrollX, 0.0f, std::max(0.0f, field.widthTo(field.value->size()) - inner + MARGIN));
}

void InputHandler::updateFieldPointer(Pool &pool, const Pointer &pointer) {
    if (pointer.pressStart) {
        const uint16_t hit = pool.hitTest(pointer.x, pointer.y, true);
        if (hit != NONE && pool.elements[hit].fieldId != NONE) {
            dragTarget = NONE;
            activateField(pool, hit);
            if (activeFieldId != pool.elements[hit].id) return;

            FieldBinding &field = pool.fields[pool.elements[hit].fieldId];
            if (field.external) {
                Input::endTextInput();
                Input::startTextInput(field.hint);
            }
            fieldSelecting = field.edit->press(*field.value, fieldOffsetAt(pool, hit, pointer.x), nowMs());
            scrollFieldToCaret(pool, hit);
        } else if (activeFieldId != 0 && !activeFieldExternal) {
            bool onKeyboard = false;
            for (uint16_t i = pool.hitTest(pointer.x, pointer.y, false); i != NONE && !onKeyboard; i = pool.elements[i].parent)
                onKeyboard = (pool.elements[i].flags & Flag::KeyboardOverlay) != 0;
            if (!onKeyboard) deactivateField();
        }
        return;
    }

    if (pointer.released) fieldSelecting = false;
    if (!fieldSelecting || !pointer.down || activeFieldId == 0) return;

    const uint16_t index = findField(pool, activeFieldId);
    if (index == NONE) return;
    FieldBinding &field = pool.fields[pool.elements[index].fieldId];
    field.edit->cursor = fieldOffsetAt(pool, index, pointer.x);
    field.edit->lastActivityMs = nowMs();
    scrollFieldToCaret(pool, index);
}

void InputHandler::processFieldInput(Pool &pool) {
    if (activeFieldId == 0) return;

    const uint16_t index = findField(pool, activeFieldId);
    if (index == NONE) return deactivateField();

    FieldBinding &field = pool.fields[pool.elements[index].fieldId];
    TextEdit &edit = *field.edit;
    std::string &value = *field.value;
    const bool external = field.external;
    const uint16_t id = activeFieldId;

    bool changed = false, moved = false;
    TextEdit::Result ending = TextEdit::Result::None;

    if (&value != &Input::inputText && Input::inputText != value) value = Input::inputText;
    if (edit.syncExternal(value)) changed = true;

    std::vector<TextEvent> events;
    events.swap(Input::textEvents);
    for (const TextEvent &event : events) {
        if (event.type == TextEvent::Type::Text) {
            changed |= edit.insert(value, event.text);
            continue;
        }
        const TextEdit::Result result = edit.key(value, event.key, event.mods);
        changed |= result == TextEdit::Result::Changed;
        moved |= result == TextEdit::Result::Moved;
        if (result == TextEdit::Result::Submit || result == TextEdit::Result::Cancel) {
            ending = result;
            break;
        }
    }

    if (changed || moved) {
        edit.lastActivityMs = nowMs();
        scrollFieldToCaret(pool, index);
    }
    if (changed) {
        if (&value != &Input::inputText) Input::inputText = value;
        rebuildRequested = true;
        if (field.onChange) field.onChange();
        if (activeFieldId != id) return;
    }

    if (ending != TextEdit::Result::None) {
        if (ending == TextEdit::Result::Submit && field.onSubmit) field.onSubmit();
        if (activeFieldId != id) return;
        if (external) Input::endTextInput();
        else deactivateField();
        return;
    }

    if (!Input::isTextInputActive()) deactivateField();
}

} // namespace UI
