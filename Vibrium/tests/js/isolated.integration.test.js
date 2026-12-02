'use strict';
// Guard the wiring between the designed picker, the new-tab document, the
// three-dots menu, the Isolation settings page and CEF.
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

test('only websites in a container get a hover picker; original-only shortcut still navigates', () => {
  assert.match(picker, /tile\.classList\.toggle\('has-iso', list\.length > 0\)/);
  assert.match(picker, /hasContainers: function \(url\) \{ return containersFor\(url\)\.length > 0; \}/);
  assert.match(page, /if\(window\.vibriumIsolated && window\.vibriumIsolated\.hasContainers\(url\)\)return;/);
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

test('the tile context menu says Isolated and opens the container card', () => {
  assert.doesNotMatch(page, /vibrium:\/\/parallel\/menu/);
  assert.match(page, /window\.vibriumIsolated\.openFor/);
  assert.match(html, /onclick="ctxIsolated\(\)"> Isolated </);
  assert.match(page, /function ctxIsolated\(\)/);
});

test('native backend sends containers to new-tab pages and handles picker actions', () => {
  assert.match(native, /window\.vibriumIsolated\)\{window\.vibriumIsolated\.update\(/);
  assert.match(native, /PushIsolatedContainersToTab\(tabId\)/);
  assert.match(native, /QueueIsolatedAction\(popupUrl\)/);
  for (const action of ['new', 'adopt', 'rename', 'removesite', 'manage', 'open']) {
    assert.ok(native.includes('action == L"' + action + '"'), action + ' action');
  }
  assert.ok(!native.includes('action == L"delete"'), 'deleting containers happens in Settings');
  assert.ok(native.includes('\\"sites\\":['), 'each container is sent with its websites');
});

const read = (...parts) => fs.readFileSync(path.join(root, ...parts), 'utf8');
const search = read('c++', 'searchengine.cc');
const settingsPage = read('c++', 'settings_page.cc');
const isolation = read('c++', 'settings', 'settings_isolation.cc');
const cmake = read('CMakeLists.txt');

test('the three-dots menu has an "Isolation" row that expands to the containers', () => {
  assert.match(search, /label = L"Isolation"/);
  assert.match(search, /MF_OWNERDRAW \| MF_POPUP/, 'Isolation is a real submenu');
  assert.ok(native.includes('New isolated container\\u2026'));
  assert.ok(native.includes('Manage containers\\u2026'));
  assert.match(native, /SetIsolatedMenu\(/);
  // A popup row's id is a menu handle, so the parent must be recognised by tag
  // before any "id >= base" test is applied to it.
  assert.ok(search.indexOf('IsIsolatedParent(item->itemData)') <
            search.indexOf('item->itemID >= kIsolatedItemBase'));
});

test('Settings has an Isolation page with every container action', () => {
  assert.match(settingsPage, /IsolationSection/);
  assert.match(settingsPage, /L"isolated\.png"/);
  for (const label of ['New isolated container', 'Rename', 'Clear cookies', 'Delete\\u2026',
                       'Remove', 'Move\\u2026', 'Add website']) {
    assert.ok(isolation.includes(label), 'button: ' + label);
  }
  // Delete and Move let the user choose what is affected.
  for (const text of ['What should be deleted?', 'What should move?', 'Cookies and sign-ins',
                      'Saved passwords', 'A new isolated container']) {
    assert.ok(isolation.includes(text), text);
  }
  assert.match(cmake, /settings_isolation\.cc/);
  assert.match(cmake, /themed_dialog\.cc/);
});

test('nothing user-facing or internal is still called Parallel', () => {
  const files = [];
  const walk = (dir) => {
    for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, entry.name);
      if (entry.isDirectory()) {
        if (!['adblock', 'tests', 'node_modules', 'icons', 'rust'].includes(entry.name)) walk(full);
      } else if (/\.(cc|h|js|css|html|in|txt)$/.test(entry.name)) files.push(full);
    }
  };
  for (const dir of ['c++', 'js', 'css', 'html']) walk(path.join(root, dir));
  assert.ok(files.length > 20, 'the scan actually found the sources');
  for (const file of files) {
    const name = path.relative(root, file);
    // The old on-disk names are still recognised so existing data migrates.
    const migration = name.endsWith('isolated_containers.h');
    fs.readFileSync(file, 'utf8').split('\n').forEach((line, i) => {
      if (/parallel/i.test(line) && !migration && !/parallel to sections_/.test(line)) {
        assert.fail(name + ':' + (i + 1) + ' still says Parallel: ' + line.trim());
      }
    });
  }
});
