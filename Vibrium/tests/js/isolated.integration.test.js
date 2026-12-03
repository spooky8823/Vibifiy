'use strict';
// Guard the wiring of isolated containers: the container chip in the toolbar,
// how tabs pick their container, the three-dots menu, the Isolation settings
// page and the (removed) new-tab flowchart.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..', '..');
const read = (...parts) => fs.readFileSync(path.join(root, ...parts), 'utf8');
const html = read('html', 'newtab.html');
const page = read('js', 'newtab.js');
const native = read('c++', 'main.cc');
const search = read('c++', 'searchengine.cc');
const searchHeader = read('c++', 'searchengine.h');
const settingsPage = read('c++', 'settings_page.cc');
const isolation = read('c++', 'settings', 'settings_isolation.cc');
const cmake = read('CMakeLists.txt');

test('the new-tab flowchart is gone: no picker script, styles, hooks or requests', () => {
  assert.ok(!fs.existsSync(path.join(root, 'js', 'isolated.js')));
  assert.ok(!fs.existsSync(path.join(root, 'css', 'isolated.css')));
  assert.ok(!/isolated\.(js|css)/.test(html));
  assert.ok(!/vibriumIsolated|ctxIsolated/.test(page + html));
  assert.ok(!/vibrium:\/\/isolated\//.test(native), 'no page-to-browser isolation requests');
  assert.ok(!/PushIsolatedContainersToTab|HandleIsolatedAction|kIsolatedActionMessage/.test(native));
  // Shortcuts simply open in the tab they were clicked in.
  assert.match(page, /function openShortcut\(url\)\{\s*if\(!url\)return;\s*window\.location\.href=url;\s*\}/);
});

test('the toolbar has a container chip left of the three dots', () => {
  assert.match(searchHeader, /void SetIsolationChip\(/);
  assert.match(searchHeader, /void SetChipMenu\(/);
  assert.match(search, /client\.right - kGearAreaWidth/, 'chip sits against the three-dots area');
  assert.match(search, /int SearchEngine::RightReserve\(\) const \{\s*return \(dlVisible_ \? kIndicatorWidth : 0\) \+ ChipSpace\(\);/,
    'the address pill gives up room for the chip');
  assert.match(search, /self->PointInChip\(x, y\)/, 'clicking the chip opens the dropdown');
  assert.match(search, /entry->checked/, 'the container in use is ticked in the list');
});

test('the chip dropdown lists Normal, New Isolation, then the containers', () => {
  const build = native.slice(native.indexOf('BuildChipMenu()'));
  const normal = build.indexOf('L"Normal"');
  const created = build.indexOf('L"New Isolation"');
  const listed = build.indexOf('IsolatedContainers::Get().All()');
  assert.ok(normal > 0 && normal < created && created < listed,
    'order: Normal, New Isolation, containers');
  assert.match(native, /SetChipMenu\(/);
});

test('picking a container never disturbs the tabs that are already open', () => {
  const body = native.slice(native.indexOf('void SwitchContainer('),
                            native.indexOf('// ---- The "Isolation" submenu'));
  // A blank new tab page is replaced; anything else gets a NEW tab beside it.
  assert.match(body, /IsNewTabPageUrl\(active->url\)/);
  assert.match(body, /CreateTab\(GetNewTabUrl\(\), L"New Tab", kPageNone, true, id\)/);
  assert.match(body, /kCloseTabMessage/);
  assert.ok(!/->browser->|SetContainer|containerId = /.test(body),
    'no existing tab has its container changed');
});

test('new tabs open in the container in use, and the chip follows the tab on screen', () => {
  assert.match(native, /void CreateNewTab\(\) \{\s*CreateTab\(GetNewTabUrl\(\), L"New Tab", kPageNone, true,\s*ValidCurrentContainer\(\)\);/);
  assert.match(native, /UpdateAddressBar\(\);\s*SyncContainerFromActiveTab\(\);/, 'selecting a tab updates the chip');
  // Links, window.open and target=_blank from an isolated tab stay in its container.
  assert.match(native, /QueueOpenInNewTab\(target_url\.ToWString\(\), !background,\s*containerId_\)/);
});

test('websites visited in a container are listed in it automatically', () => {
  assert.match(native, /AddSite\(tab->containerId, url\)/);
});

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