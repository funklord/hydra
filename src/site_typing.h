#pragma once

// **Typing into a site's editor the way the editor takes text**, shared by
// the capture scripts that write (Messenger's reply, the feed's comment):
// a script of its own, installed ahead of each capture script
// (capture_source), which reach it as window.__hydraTyping -- so both run
// the one copy the suites test, and each blob still parses alone.
//
// Measured on Messenger, 2026-12-04 (project.md #site-app-send): its
// composer is a Lexical editor, which acts on `beforeinput` and puts its
// own state back when the DOM changes under it. `execCommand('insertText')`
// raises no `beforeinput`, so its text was taken out again; a `beforeinput`
// of our own was taken. Facebook's comment box is the same family of
// editor. An editor that does not handle the event -- nothing calls
// preventDefault -- gets execCommand, the browser's own path.
//
// `type_into(box, text, then)` puts `text` in, lines joined by line
// breaks, and calls `then(true)` once the box reads back as the text --
// the editor draws it a moment later, so it is polled, by the clock since
// a hidden page's timers fire at most once a second, for two and a half
// seconds -- or empties the box again and calls `then(false)`.
// `norm(t)` is the comparison: whitespace runs as one space.
inline const char k_site_typing[] = R"JS(
(function () {
  if (window.__hydraTyping) return;
  var norm = function (t) { return String(t || '').replace(/\s+/g, ' ').trim(); };
  var put = function (box, type, data) {
    var e = new InputEvent('beforeinput', { inputType: type, data: data || null,
                                            bubbles: true, cancelable: true, composed: true });
    box.dispatchEvent(e);
    if (e.defaultPrevented) return;
    if (type === 'insertText') document.execCommand('insertText', false, data);
    else if (type === 'insertLineBreak') document.execCommand('insertLineBreak');
    else document.execCommand('delete');
  };
  var clear = function (box) {
    box.focus();
    document.execCommand('selectAll');
    // The editor reads the selection on selectionchange, after this task.
    setTimeout(function () { put(box, 'deleteContentBackward'); }, 0);
  };
  var type_into = function (box, text, then) {
    box.focus();
    var parts = String(text).split('\n');
    for (var j = 0; j < parts.length; ++j) {
      if (j) put(box, 'insertLineBreak');
      if (parts[j]) put(box, 'insertText', parts[j]);
    }
    var until = Date.now() + 2500;
    var check = function () {
      if (norm(box.innerText || box.textContent) === norm(text)) return then(true);
      if (Date.now() < until) return setTimeout(check, 100);
      clear(box);
      then(false);
    };
    setTimeout(check, 0);
  };
  window.__hydraTyping = { norm: norm, type_into: type_into };
})();
)JS";
