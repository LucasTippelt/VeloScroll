#ifndef VELOSCROLL_DAEMON_H
#define VELOSCROLL_DAEMON_H

#include "config.h"

namespace veloscroll {

// Per-device reader thread target: grab, sync the virtual mouse, and pump events until
// released by the supervisor (stop flag) or the device fd dies.
void run(const std::string& path);

// The 250 Hz scroll-rate loop: recomputes the smoothed rate and emits wheel events while held.
void ticker();

// The supervisor loop: hot-reloads config, scans for matching devices, and starts/releases readers.
void supervisor();

// Emit one hi-res wheel step (and the accumulated coarse wheel) — the ticker's only emitter.
void emitScroll(int hi, bool horizontal);

// (Re)create the virtual mouse advertising the grabbed device's USB ID.
void syncVirtualDevice(const DeviceInfo& info);

} // namespace veloscroll

#endif // VELOSCROLL_DAEMON_H
