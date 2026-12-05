'use strict';
// The new-tab page's settings (shortcuts, theme, background...) are shared by
// Normal and every isolated container through one profile-wide copy.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.join(__dirname, '..', '..');
const read = (...parts) => fs.readFileSync(path.join(root, ...parts), 'utf8');
const syncSource = read('js', 'newtab-sync.js');
const html = read('html', 'newtab.html');
const native = read('c++', 'main.cc');
const handler = read('c++', 'newtab_state.h');
const cmake = read('CMakeLists.txt');

class FakeStorage {
  constructor() { this.m = new Map(); }
  get length() { return this.m.size; }
  key(i) { return [...this.m.keys()][i] ?? null; }
  getItem(k) { return this.m.has(k) ? this.m.get(k) : null; }
  setItem(k, v) { this.m.set(k, String(v)); }
  removeItem(k) { this.m.delete(k); }
  clear() { this.m.clear(); }
}

// Runs js/newtab-sync.js against a fake page. `answer(request)` plays the browser.
function run({ local = {}, answer, noBridge = false } = {}) {
  const localStorage = new FakeStorage();
  for (const [k, v] of Object.entries(local)) localStorage.setItem(k, v);
  const timers = [];
  const requests = [];
  const injected = [];
  const sandbox = {
    Storage: FakeStorage,
    localStorage,
    setTimeout: (fn) => { timers.push(fn); return timers.length; },
    clearTimeout: (id) => { if (timers[id - 1]) timers[id - 1] = null; },
    document: {
      visibilityState: 'visible',
      addEventListener() {},
      createElement: () => ({}),
      body: { appendChild: (el) => injected.push(el.src) },
    },
  };
  sandbox.window = sandbox;
  if (!noBridge) {
    sandbox.cefQuery = (q) => {
      requests.push(q.request);
      const reply = answer ? answer(q.request) : undefined;
      if (reply === undefined) q.onFailure(1, 'none');
      else q.onSuccess(reply);
    };
  }
  vm.createContext(sandbox);
  vm.runInContext(syncSource, sandbox);
  const flush = () => { for (const fn of timers.splice(0)) if (fn) fn(); };
  return { localStorage, requests, injected, flush };
}

const snapshotOf = (request) => JSON.parse(request.slice('vibrium-newtab:set:'.length));

test('the page loads newtab.js only through newtab-sync.js', () => {
  assert.match(html, /<script src="\.\.\/js\/newtab-sync\.js"><\/script>/);
  assert.doesNotMatch(html, /<script src="\.\.\/js\/newtab\.js"><\/script>/);
  assert.match(syncSource, /script\.src = '\.\.\/js\/newtab\.js'/);
  assert.ok(fs.existsSync(path.join(root, 'js', 'newtab.js')));
});

test('a container adopts the shared settings before the page starts, and saves changes back', () => {
  const env = run({
    local: { appsV2: '[]', junk: 'x' },
    answer: (req) => (req === 'vibrium-newtab:get'
      ? '{"appsV2":"[{\\"n\\":1}]","dark":"1"}' : 'OK'),
  });
  assert.equal(env.localStorage.getItem('appsV2'), '[{"n":1}]');
  assert.equal(env.localStorage.getItem('dark'), '1');
  assert.equal(env.localStorage.getItem('junk'), null, 'old per-container data is replaced');
  assert.deepEqual(env.injected, ['../js/newtab.js'], 'newtab.js starts after the shared copy is loaded');

  env.localStorage.setItem('dark', '0');
  env.flush();
  const sets = env.requests.filter((r) => r.startsWith('vibrium-newtab:set:'));
  assert.equal(sets.length, 1);
  assert.equal(snapshotOf(sets[0]).dark, '0');
  assert.equal(snapshotOf(sets[0]).appsV2, '[{"n":1}]');
});

test('Normal seeds the shared copy the first time', () => {
  const env = run({
    local: { appsV2: '[1,2]' },
    answer: (req) => (req === 'vibrium-newtab:get' ? 'SEED' : 'OK'),
  });
  const sets = env.requests.filter((r) => r.startsWith('vibrium-newtab:set:'));
  assert.equal(sets.length, 1);
  assert.equal(snapshotOf(sets[0]).appsV2, '[1,2]');
  assert.deepEqual(env.injected, ['../js/newtab.js']);
});

test('a container never creates the first shared copy', () => {
  const env = run({
    local: { appsV2: '[9]' },
    answer: (req) => (req === 'vibrium-newtab:get' ? 'NONE' : 'OK'),
  });
  env.localStorage.setItem('dark', '1');
  env.flush();
  assert.equal(env.requests.filter((r) => r.startsWith('vibrium-newtab:set:')).length, 0);
  assert.equal(env.localStorage.getItem('appsV2'), '[9]');
  assert.deepEqual(env.injected, ['../js/newtab.js']);
});

test('without a browser answer the page still starts with its own data', () => {
  const noBridge = run({ local: { dark: '1' }, noBridge: true });
  assert.deepEqual(noBridge.injected, ['../js/newtab.js']);
  assert.equal(noBridge.localStorage.getItem('dark'), '1');

  const failing = run({ local: { dark: '1' }, answer: () => undefined });
  assert.deepEqual(failing.injected, ['../js/newtab.js']);
  failing.localStorage.setItem('dark', '0');
  failing.flush();
  assert.equal(failing.requests.filter((r) => r.startsWith('vibrium-newtab:set:')).length, 0);
});

test('the browser serves the shared copy only to its own new-tab page', () => {
  assert.match(handler, /<profile>\/newtab\/newtab\.json/);
  assert.match(handler, /ProfileStorage\(root\)\.NewTabState\(\)/);
  assert.match(handler, /if \(!frame->IsMain\(\)\) return false;/);
  assert.match(handler, /IsNewTabPage\(frame->GetURL\(\)\.ToWString\(\)\)/);
  assert.match(handler, /\/html\/newtab\.html/);
  assert.match(handler, /if \(!exists && !isNormal\)/, 'only Normal creates the first copy');
  assert.match(handler, /MoveFileExW/, 'the copy is replaced atomically');
  assert.match(native, /#include "newtab_state\.h"/);
  assert.match(native, /AddQueryHandler\(newTabStateHandler_\.get\(\)\)/);
  assert.match(native, /RemoveQueryHandler\(\s*self->newTabStateHandler_\.get\(\)\)/);
  assert.match(cmake, /c\+\+\/newtab_state\.h/);
});