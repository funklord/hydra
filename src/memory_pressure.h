#pragma once

#include <QByteArray>

// **Whether the machine is short of memory** (architecture sec 5.4: a tab
// becomes suspended "under memory pressure or an idle timer"). The idle half
// is the live-view cap, which suspends the least-recently-used tab past a
// count; this is the other half, so that a machine running short gets fewer
// live views than the count allows -- the way Firefox unloads tabs only when
// memory is low, rather than on a clock.
//
// Read from `/proc/meminfo`'s MemAvailable over MemTotal, which is the
// kernel's own estimate of what can be had without swapping. Pure, so the
// thresholds can be tested with any text.
namespace memory_pressure {

// The share of memory available, 0..1, or -1 when the text says neither
// figure (not Linux, or a kernel too old for MemAvailable).
double available_share(const QByteArray &meminfo);

// **Low below 8 per cent, recovered above 15**: two figures, so a machine
// hovering at the line does not suspend and restore a tab every tick.
constexpr double k_low       = 0.08;
constexpr double k_recovered = 0.15;

}  // namespace memory_pressure
