// Shares the new-tab page's settings between Normal and every isolated
// container. localStorage is private to each container, so the real copy lives
// in the browser (<profile>/newtab/newtab.json). This script loads that copy
// into localStorage BEFORE newtab.js runs, and saves every change back.
// If the browser does not answer, the page simply starts with its own data.
(function () {
  'use strict';

  var PREFIX = 'vibrium-newtab:';
  var WAIT_MS = 1500;
  var SAVE_DELAY_MS = 300;

  var pageStarted = false;
  var canWrite = false;
  var saveTimer = null;

  var proto = Storage.prototype;
  var rawSet = proto.setItem;
  var rawRemove = proto.removeItem;
  var rawClear = proto.clear;

  function ask(request, onSuccess, onFailure) {
    if (typeof window.cefQuery !== 'function') { onFailure(); return; }
    try {
      window.cefQuery({
        request: request,
        persistent: false,
        onSuccess: onSuccess,
        onFailure: onFailure
      });
    } catch (e) { onFailure(); }
  }

  function snapshot() {
    var all = {};
    try {
      for (var i = 0; i < localStorage.length; i++) {
        var key = localStorage.key(i);
        all[key] = localStorage.getItem(key);
      }
    } catch (e) { /* storage unavailable */ }
    return JSON.stringify(all);
  }

  function save() {
    if (!canWrite) return;
    ask(PREFIX + 'set:' + snapshot(), function () {}, function () {});
  }

  function scheduleSave() {
    if (!canWrite) return;
    clearTimeout(saveTimer);
    saveTimer = setTimeout(save, SAVE_DELAY_MS);
  }

  // Every change newtab.js makes to localStorage is saved to the shared copy.
  proto.setItem = function (key, value) {
    rawSet.call(this, key, value);
    if (this === window.localStorage) scheduleSave();
  };
  proto.removeItem = function (key) {
    rawRemove.call(this, key);
    if (this === window.localStorage) scheduleSave();
  };
  proto.clear = function () {
    rawClear.call(this);
    if (this === window.localStorage) scheduleSave();
  };

  document.addEventListener('visibilitychange', function () {
    if (document.visibilityState === 'hidden' && saveTimer) {
      clearTimeout(saveTimer);
      saveTimer = null;
      save();
    }
  });

  function startPage() {
    if (pageStarted) return;
    pageStarted = true;
    var script = document.createElement('script');
    script.src = '../js/newtab.js';
    script.async = false;
    document.body.appendChild(script);
  }

  // Replace this container's copy with the shared one.
  function adopt(text) {
    var data;
    try { data = JSON.parse(text); } catch (e) { return false; }
    if (!data || typeof data !== 'object' || Array.isArray(data)) return false;
    try { rawClear.call(window.localStorage); } catch (e) { return false; }
    Object.keys(data).forEach(function (key) {
      if (typeof data[key] !== 'string') return;
      try { rawSet.call(window.localStorage, key, data[key]); } catch (e) { /* quota */ }
    });
    return true;
  }

  setTimeout(startPage, WAIT_MS);  // never leave the page blank

  ask(PREFIX + 'get', function (answer) {
    if (pageStarted) return;  // too late: the page already read its own data
    if (answer && answer.charAt(0) === '{') {
      canWrite = adopt(answer);
    } else if (answer === 'SEED') {
      canWrite = true;  // first run: Normal's current state becomes the shared copy
      save();
    }  // 'NONE': a container before Normal has seeded; keep its own data for now
    startPage();
  }, startPage);
})();