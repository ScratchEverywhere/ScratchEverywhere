#pragma once
#include <js/context.hpp>

class Sprite;

namespace jsext::vm {

int idFor(Sprite *sprite);

Sprite *spriteFor(int id);

void pruneHandles();

void runDeferred();

void reset();

void registerNatives(js::Context &context);

} // namespace jsext::vm
