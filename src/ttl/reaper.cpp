#include "reaper.h"

Reaper::Reaper(ICache* cache, int interval_ms) : cache_(cache), interval_ms_(interval_ms) {}

Reaper::~Reaper() {
    stop();
}

void Reaper::start() {
    // Stub for Phase 2. Full implementation in Phase 4.
}

void Reaper::stop() {
    // Stub for Phase 2. Full implementation in Phase 4.
}

void Reaper::run() {
    // Stub for Phase 2. Full implementation in Phase 4.
}
