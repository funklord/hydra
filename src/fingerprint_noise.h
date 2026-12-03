#pragma once

#include <QString>
#include <QtGlobal>

// Faint noise in what a page can read about this machine (project.md,
// #fingerprint-noise). The shield's `fingerprinting` feature, blocked by
// default, puts it in every frame of a page.
//
// **What a fingerprint is made of, and what this does to each part.** A
// script draws text and shapes on a canvas and hashes the pixels; renders a
// 3D scene and hashes those; runs a tone through an offline audio graph and
// sums the samples; and reads the screen's size and the space the taskbar
// leaves. Each is stable on one machine and differs between machines, so
// together they recognise a browser without a cookie. Here:
//
// - **Canvas and WebGL pixels** read back (`getImageData`, `toDataURL`,
//   `toBlob`, `convertToBlob`, `readPixels`) have the lowest bit of one colour
//   channel set by the seed in about one pixel in sixteen, never on a
//   transparent pixel. Invisible, and a different hash.
// - **Audio samples** read back (`getChannelData`, `copyFromChannel`, an
//   analyser's float data) move by at most a part in a million. Inaudible, and a
//   different sum.
// - **The graphics card** WebGL names (`WEBGL_debug_renderer_info`) is one
//   of four common ones, and **the core count and memory** one of 2, 4 or 8
//   no larger than the machine's -- both chosen per site.
// - **The screen** reports the window's own size rounded up -- 200 pixels
//   across, 100 down -- with nothing taken for a taskbar, and the window's
//   outer size as its inner one, at the screen's corner.
//
// **The same answer twice, a different one elsewhere.** The noise comes from
// a seed made of a secret drawn once per run of the browser and the frame's
// own host: a page that reads twice to spot random noise gets the same
// reading both times, while two sites -- or one site on two days -- get
// readings that do not match, which is what stops a fingerprint following
// somebody. This is the "farbling" Brave settled on, in preference to the
// two alternatives: random noise per read, which a page detects by reading
// twice, and a blank or fixed answer, which is itself a rare and recognisable
// fingerprint.
//
// **Wrapped so it does not show.** Each method is a Proxy of the engine's own
// and `Function.prototype.toString` answers for it with the original's
// source, as the permissions shim does (permissions_shim.h), so a page
// testing for `[native code]` finds it.
//
// Not covered, and said so in project.md: CSS media queries on the device
// size, `devicePixelRatio`, fonts, and workers -- their canvases and their
// own `navigator` -- which a document-creation script cannot reach.
namespace fingerprint_noise {

// The script, with `secret` as the per-run half of every seed.
QString source(quint64 secret);

// This run's secret: drawn once, the first time it is asked for.
quint64 run_secret();

}  // namespace fingerprint_noise
