'use strict';
// Guard the wiring between the designed picker, the new-tab document and CEF.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..', '..');
const html = fs.readFileSync(path.join(root, 'html', 'newtab.html'), 'utf8');
const page = fs.readFileSync(path.join(root, 'js', 'newtab.js'), 'utf8');
const picker = fs.readFileSync(path.join(root, 'js', 'isolated.js'), 'utf8');
const native = fs.readFileSync(path.join(root, 'c++', 'main.cc'), 'utf8');

test('new-tab page loads the isolated picker stylesheet and script', () => {
  assert.match(html, /\.\.\/css\/isolated\.css/);
  assert.match(html, /\.\.\/js\/isolated\.js/);
  assert.ok(html.indexOf('../js/newtab.js') < html.indexOf('../js/isolated.js'),
    'tile rendering must run before the picker attaches');
});

test('shortcut tiles expose their website URL and label to the picker', () => {
  assert.match(page, /el\.dataset\.url\s*=\s*app\.url/);
  assert.match(page, /el\.dataset\.name\s*=\s*app\.name/);
  assert.match(picker, /querySelectorAll\('\.app-item'\)/);
});

test('only sites with isolated profiles get a hover picker; original-only shortcut still navigates', () => {
  assert.match(picker, /tile\.classList\.toggle\('has-iso', list\.length > 0\)/);
  assert.match(picker, /hasSessions: function \(url\) \{ return sessionsFor\(url\)\.length > 0; \}/);
  assert.match(page, /if\(window\.vibriumIsolated && window\.vibriumIsolated\.hasSessions\(url\)\)return;/);
  assert.match(page, /window\.location\.href=url/);
});

test('once isolated profiles exist, Original and isolated nodes are clickable branches', () => {
  assert.match(picker, /\[\{ original: true \}\]\.concat\(list\.map/);
  assert.match(picker, /el\('span', 'iso-name', 'Original'\)/);
  assert.match(picker, /branch\.original \? '#22c55e'/);
  assert.match(picker, /node\.addEventListener\('click', function \(\) \{ api\.navigate\(view\.url\); \}\)/);
  assert.doesNotMatch(picker, /main\.addEventListener\('click'/);
  assert.match(picker, /layoutFlow\(branches\.length, 3\)/);
});

test('the legacy parallel context menu is no longer the picker action', () => {
  assert.doesNotMatch(page, /vibrium:\/\/parallel\/menu/);
  assert.match(page, /window\.vibriumIsolated\.openFor/);
});

test('native backend sends stored sessions to new-tab pages and handles picker actions', () => {
  assert.match(native, /window\.vibriumIsolated\)\{window\.vibriumIsolated\.update\(/);
  assert.match(native, /PushIsolatedSessionsToTab\(tabId\)/);
  assert.match(native, /QueueIsolatedAction\(popupUrl\)/);
  assert.match(native, /action == L"new"/);
  assert.match(native, /action == L"rename"/);
  assert.match(native, /action == L"delete"/);
  assert.match(native, /action == L"open"/);
});
