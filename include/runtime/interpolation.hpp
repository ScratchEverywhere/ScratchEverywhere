#pragma once

namespace Interpolation {

void refresh();

bool enabled();

void reset();

bool stepDue();

void beginStep();
void endStep();

bool extraFrameDue();

double msUntilWake();

void apply();
void restore();

} // namespace Interpolation
