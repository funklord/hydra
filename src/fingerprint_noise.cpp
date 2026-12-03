#include "fingerprint_noise.h"

#include <QRandomGenerator>

namespace {

// **Idempotent on pixels, once on samples**, and both for one reason: a page
// can read, write back and read again. Flipping a bit would undo itself on the
// second read and hand back the true value; adding one would drift a little
// further at every round trip of a photo editor. Setting the lowest bit to a
// value the seed chooses gives the same answer however often it is applied,
// and the true bit is gone. An audio buffer hands back the same array every
// time it is asked, so it is marked, and moved once.
const char *k_source = R"JS(
(function () {
  'use strict';
  if (typeof Proxy !== 'function' || typeof Reflect !== 'object' ||
      typeof WeakMap !== 'function' || typeof WeakSet !== 'function')
    return;

  var host = '';
  try { host = location.hostname; } catch (e) {}
  if (!host) { try { host = parent.location.hostname; } catch (e) {} }
  if (!host) host = 'opaque';
  var key = '/*SECRET*/|' + host, seed = 0x811c9dc5;
  for (var i = 0; i < key.length; i++) {
    seed ^= key.charCodeAt(i);
    seed = Math.imul(seed, 0x01000193) >>> 0;
  }
  function rng(s) {
    s = s >>> 0;
    return function () {
      s = (s + 0x6D2B79F5) >>> 0;
      var t = s;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  // The engine's source for every wrapper, as the permissions shim answers.
  var real_of = new WeakMap();
  var source_of = Function.prototype.toString;
  var answer = new Proxy(source_of, {
    apply: function (t, self, args) {
      var f = self;
      while (real_of.has(f)) f = real_of.get(f);
      return Reflect.apply(t, f, args);
    }
  });
  real_of.set(answer, source_of);
  try { Function.prototype.toString = answer; } catch (e) { return; }

  function wrap(proto, name, apply) {
    if (!proto) return;
    var d = Object.getOwnPropertyDescriptor(proto, name);
    if (!d || typeof d.value !== 'function') return;
    var p = new Proxy(d.value, { apply: apply });
    real_of.set(p, d.value);
    d.value = p;
    try { Object.defineProperty(proto, name, d); } catch (e) {}
  }
  function wrap_get(obj, name, get) {
    if (!obj) return;
    var d = Object.getOwnPropertyDescriptor(obj, name);
    if (!d || typeof d.get !== 'function' || !d.configurable) return;
    var p = new Proxy(d.get, {
      apply: function (t, self, args) {
        var real = Reflect.apply(t, self, args);   // throws as the engine's would
        return get(real, self);
      }
    });
    real_of.set(p, d.get);
    d.get = p;
    try { Object.defineProperty(obj, name, d); } catch (e) {}
  }

  // About one pixel in sixteen chosen, its lowest bit in one colour set by
  // the seed; transparent pixels left alone.
  function noise_pixels(data, w, h) {
    if (!data || !data.length) return;
    var r = rng(seed ^ Math.imul(w | 0, 65537) ^ (h | 0));
    var n = data.length >> 2;
    for (var p = Math.floor(r() * 16); p < n; p += 1 + Math.floor(r() * 31)) {
      var o = (p << 2) + Math.floor(r() * 3);
      var bit = r() < 0.5 ? 0 : 1;
      if (data[(p << 2) + 3] !== 0) data[o] = (data[o] & 0xFE) | bit;
    }
  }

  // --- canvas ---------------------------------------------------------
  function read_wrap(t, self, args) {
    var img = Reflect.apply(t, self, args);
    if (img && img.data) noise_pixels(img.data, img.width, img.height);
    return img;
  }
  var kinds = [];
  if (window.CanvasRenderingContext2D)
    kinds.push({ ctx: CanvasRenderingContext2D.prototype,
                 make: function (w, h) {
                   var c = document.createElement('canvas');
                   c.width = w; c.height = h;
                   return c;
                 } });
  if (window.OffscreenCanvasRenderingContext2D && window.OffscreenCanvas)
    kinds.push({ ctx: OffscreenCanvasRenderingContext2D.prototype,
                 make: function (w, h) { return new OffscreenCanvas(w, h); } });
  kinds.forEach(function (k) {
    k.get = k.ctx.getImageData;
    k.put = k.ctx.putImageData;
    k.draw = k.ctx.drawImage;
  });
  // What an export writes: a copy of the canvas, noised. Null where a copy
  // cannot be read -- a canvas another origin drew on, or no canvas at all
  // -- and the engine's own call then answers, or refuses, as it would.
  function noised_copy(canvas, k) {
    if (!k) return null;
    try {
      var w = canvas.width, h = canvas.height;
      if (!w || !h || w * h > 16777216) return null;
      var c = k.make(w, h);
      var x = c.getContext('2d');
      k.draw.call(x, canvas, 0, 0);
      var img = k.get.call(x, 0, 0, w, h);
      noise_pixels(img.data, w, h);
      k.put.call(x, img, 0, 0);
      return c;
    } catch (e) { return null; }
  }
  kinds.forEach(function (k) { wrap(k.ctx, 'getImageData', read_wrap); });
  if (window.HTMLCanvasElement) {
    var export_wrap = function (t, self, args) {
      return Reflect.apply(t, noised_copy(self, kinds[0]) || self, args);
    };
    wrap(HTMLCanvasElement.prototype, 'toDataURL', export_wrap);
    wrap(HTMLCanvasElement.prototype, 'toBlob', export_wrap);
  }
  if (window.OffscreenCanvas && kinds.length > 1)
    wrap(OffscreenCanvas.prototype, 'convertToBlob', function (t, self, args) {
      return Reflect.apply(t, noised_copy(self, kinds[1]) || self, args);
    });

  // --- WebGL ----------------------------------------------------------
  function gl_wrap(t, self, args) {
    var out = Reflect.apply(t, self, args);
    var px = args[6];
    if (px && px.BYTES_PER_ELEMENT === 1 && args[4] === 0x1908)   // RGBA bytes
      noise_pixels(px, args[2], args[3]);
    return out;
  }
  if (window.WebGLRenderingContext)
    wrap(WebGLRenderingContext.prototype, 'readPixels', gl_wrap);
  if (window.WebGL2RenderingContext)
    wrap(WebGL2RenderingContext.prototype, 'readPixels', gl_wrap);

  // The graphics card's name, which WEBGL_debug_renderer_info hands out
  // under two enums: one of a few common ones, chosen per site. Common, so
  // it says nothing rare; per site, so it does not follow anybody either.
  var cards = [
    ['Google Inc. (Intel)', 'ANGLE (Intel, Mesa Intel(R) UHD Graphics 620 (KBL GT2), OpenGL 4.6)'],
    ['Google Inc. (Intel)', 'ANGLE (Intel, Mesa Intel(R) Xe Graphics (TGL GT2), OpenGL 4.6)'],
    ['Google Inc. (AMD)', 'ANGLE (AMD, AMD Radeon Graphics (radeonsi, renoir, LLVM 15.0.7, DRM 3.49, 6.1.0), OpenGL 4.6)'],
    ['Google Inc. (NVIDIA Corporation)', 'ANGLE (NVIDIA Corporation, NVIDIA GeForce GTX 1650/PCIe/SSE2, OpenGL 4.5.0)']
  ];
  var card = cards[Math.floor(rng(seed ^ 0x9e3779b9)() * cards.length)];
  function param_wrap(t, self, args) {
    if (args[0] === 0x9245) { Reflect.apply(t, self, args); return card[0]; }   // UNMASKED_VENDOR_WEBGL
    if (args[0] === 0x9246) { Reflect.apply(t, self, args); return card[1]; }   // UNMASKED_RENDERER_WEBGL
    return Reflect.apply(t, self, args);
  }
  if (window.WebGLRenderingContext)
    wrap(WebGLRenderingContext.prototype, 'getParameter', param_wrap);
  if (window.WebGL2RenderingContext)
    wrap(WebGL2RenderingContext.prototype, 'getParameter', param_wrap);

  // Cores and memory: a common value no larger than the machine's, per
  // site. Never larger, so a page sizing its workers by it asks for no more
  // than there is.
  function at_most(real, choices, salt) {
    var fit = choices.filter(function (c) { return c <= real; });
    if (!fit.length) return real;
    return fit[Math.floor(rng(seed ^ salt)() * fit.length)];
  }
  if (window.Navigator) {
    wrap_get(Navigator.prototype, 'hardwareConcurrency', function (real) {
      return at_most(real, [2, 4, 8], 0x85ebca6b);
    });
    wrap_get(Navigator.prototype, 'deviceMemory', function (real) {
      return at_most(real, [2, 4, 8], 0xc2b2ae35);
    });
  }

  // --- audio ----------------------------------------------------------
  var moved = new WeakSet();
  function noise_samples(a) {
    if (!a || moved.has(a)) return;
    moved.add(a);
    var r = rng(seed ^ a.length);
    for (var i = 0; i < a.length; i++) a[i] = a[i] * (1 + (r() - 0.5) * 2e-6);
  }
  if (window.AudioBuffer) {
    var channel = AudioBuffer.prototype.getChannelData;
    wrap(AudioBuffer.prototype, 'getChannelData', function (t, self, args) {
      var a = Reflect.apply(t, self, args);
      noise_samples(a);
      return a;
    });
    wrap(AudioBuffer.prototype, 'copyFromChannel', function (t, self, args) {
      try { noise_samples(channel.call(self, args[1] | 0)); } catch (e) {}
      return Reflect.apply(t, self, args);
    });
  }
  if (window.AnalyserNode) {
    var analysed = function (scale) {
      return function (t, self, args) {
        var out = Reflect.apply(t, self, args);
        var a = args[0];
        if (a && a.BYTES_PER_ELEMENT === 4) {
          var r = rng(seed ^ a.length ^ scale);
          for (var i = 0; i < a.length; i++)
            a[i] = scale ? a[i] + (r() - 0.5) * 1e-4 : a[i] * (1 + (r() - 0.5) * 2e-6);
        }
        return out;
      };
    };
    wrap(AnalyserNode.prototype, 'getFloatFrequencyData', analysed(1));
    wrap(AnalyserNode.prototype, 'getFloatTimeDomainData', analysed(0));
  }

  // --- the screen -----------------------------------------------------
  // The top window's size where this frame may read it, so the frames of
  // one page agree; a frame from another site gets its own.
  function inner(which) {
    var v = 0;
    try { v = window.top[which]; } catch (e) {}
    return v || window[which] || 0;
  }
  function round_up(v, step) { return Math.max(step, Math.ceil(v / step) * step); }
  if (window.Screen) {
    var S = Screen.prototype;
    var across = function () { return round_up(inner('innerWidth'), 200); };
    var down = function () { return round_up(inner('innerHeight'), 100); };
    var zero = function () { return 0; };
    wrap_get(S, 'width', across);
    wrap_get(S, 'availWidth', across);
    wrap_get(S, 'height', down);
    wrap_get(S, 'availHeight', down);
    wrap_get(S, 'availLeft', zero);
    wrap_get(S, 'availTop', zero);
  }
  wrap_get(window, 'outerWidth', function () { return window.innerWidth; });
  wrap_get(window, 'outerHeight', function () { return window.innerHeight; });
  ['screenX', 'screenY', 'screenLeft', 'screenTop'].forEach(function (n) {
    wrap_get(window, n, function () { return 0; });
  });
})();
)JS";

}  // namespace

namespace fingerprint_noise {

QString source(quint64 secret) {
	return QString::fromLatin1(k_source)
	  .replace(QLatin1String("/*SECRET*/"), QString::number(secret, 16));
}

quint64 run_secret() {
	static const quint64 secret = QRandomGenerator::system()->generate64();
	return secret;
}

}  // namespace fingerprint_noise
