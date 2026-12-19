'use strict';
// Guard the new-tab isolation selector, per-tab container routing, the
// three-dots menu and the Isolation settings page.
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

test('the new-tab page owns the isolation selector and its browser bridge', () => {
  assert.ok(fs.existsSync(path.join(root, 'js', 'isolated.js')));
  assert.ok(fs.existsSync(path.join(root, 'css', 'isolated.css')));
  assert.match(html, /class="se-select iso-picker" id="isolationSelect"/);
  assert.match(html, /<option value="normal">Normal<\/option>/);
  assert.match(html, /<option value="__new__">\+ New Isolation<\/option>/);
  assert.match(html, /\.\.\/js\/isolated\.js/);
  const picker = read('js', 'isolated.js');
  const pickerCss = read('css', 'isolated.css');
  assert.match(picker, /function renderIsolationPicker\(/);
  assert.match(picker, /send\('select'/);
  assert.match(picker, /send\('create'/);
  assert.match(pickerCss, /\.iso-picker-wrap/);
  assert.doesNotMatch(picker, /renderFlow|layoutFlow|iso-flow|iso-edges/,
    'session cards use a plain list, not a graph');
  assert.doesNotMatch(pickerCss, /\.iso-flow|\.iso-edges|\.iso-edge/);
  assert.match(native, /PushIsolatedContainersToTab/);
  assert.match(native, /HandleIsolationPickerAction/);
  assert.match(native, /kIsolatedActionMessage/);
  assert.match(native, /Only the built-in new-tab page may change the window's default container/);
});

test('new-tab shortcuts do not show isolation count badges or hover cards', () => {
  const picker = read('js', 'isolated.js');
  const pickerCss = read('css', 'isolated.css');
  assert.doesNotMatch(picker, /iso-chip|iso-card|SHOW_DELAY|mouseover|renderView|openFor:/);
  assert.doesNotMatch(pickerCss, /\.iso-chip|\.iso-card/);
  assert.match(picker, /function renderIsolationPicker\(/,
    'the compact Isolation dropdown remains available');
  assert.match(picker, /send\('select'/);
  assert.match(html, /id="isolationSelect"/);
});

test('the isolation picker is not drawn in the native toolbar', () => {
  assert.doesNotMatch(native, /searchBar_->SetChipMenu\(/);
  assert.doesNotMatch(native, /searchBar_->SetIsolationChip\(/);
  assert.match(html, /class="se-select iso-picker"/,
    'the new-tab picker reuses the search-engine selector styling');
});

test('the new-tab dropdown lists Normal, New Isolation, then existing containers', () => {
  const picker = read('js', 'isolated.js');
  const normal = picker.indexOf("option('normal', 'Normal')");
  const created = picker.indexOf("option('__new__', '+ New Isolation')");
  const listed = picker.indexOf('containers.forEach(function (container)');
  assert.ok(normal > 0 && normal < created && created < listed,
    'order: Normal, New Isolation, containers');
  assert.match(native, /if \(action == L"create"\)/);
  assert.match(native, /if \(action != L"select"\) return/);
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

test('new tabs open in the selected container and the picker follows the active tab', () => {
  assert.match(native, /void CreateNewTab\(\) \{\s*CreateTab\(GetNewTabUrl\(\), L"New Tab", kPageNone, true,\s*ValidCurrentContainer\(\)\);/);
  assert.match(native, /UpdateAddressBar\(\);\s*SyncContainerFromActiveTab\(\);/, 'selecting a tab updates the default container');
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
  // Actions are icon buttons now; their names are the hover tooltips.
  for (const label of ['New container', 'Rename container', 'Clear cookies',
                       'Delete data\\u2026', 'Remove container', 'Remove website',
                       'Move\\u2026', 'Add website', 'View cookies', 'Delete cookie',
                       'Edit name and picture', 'Change picture']) {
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

test('web pictures are cached for 24 hours, and the new-tab tab uses the app icon', () => {
  const cache = read('js', 'webcache.js');
  assert.match(cache, /24 \* 60 \* 60 \* 1000/);
  assert.match(html, /\.\.\/js\/webcache\.js/);
  assert.ok(html.indexOf('webcache.js') < html.indexOf('newtab-sync.js'));
  // Nothing on the page is fetched straight from Google any more.
  assert.doesNotMatch(page, /\.src\s*=\s*'https:\/\/www\.google\.com\/s2/);
  assert.doesNotMatch(html, /<img[^>]+src="https:\/\/www\.google\.com\/s2/);
  assert.match(page, /WebCache\.bind\(/);
  const pictures = read('c++', 'picture_cache.cc');
  assert.match(pictures, /kDayTicks/);
  assert.match(pictures, /favicon\.ico/);
  assert.match(cmake, /picture_cache\.cc/);
  assert.match(native, /LoadIconBitmap\(L"appicon\.png"/);
  assert.match(native, /FaviconCache::Get\(\)\.Store\(/);
  assert.match(isolation, /FaviconCache::Get\(\)\.Draw\(/);
  assert.match(isolation, /SaveSquareAvatar\(/);
});

test('Appearance can tint the whole interface with the accent colour', () => {
  const theme = read('c++', 'theme.h');
  const appearance = read('c++', 'settings', 'settings_appearance.cc');
  const common = read('c++', 'settings', 'settings_common.h');
  assert.match(theme, /SetTintUi/);
  assert.match(theme, /TintUi/);
  assert.match(theme, /inline COLORREF Tinted\(/);
  assert.match(appearance, /Tint the interface with the accent colour/);
  assert.match(appearance, /Theme::SetTintUi\(/);
  // The picker is on the page itself and follows the mouse while dragging.
  assert.match(appearance, /void AppearanceSection::MouseMove/);
  assert.match(appearance, /FadeAccentTo\(/);
  assert.doesNotMatch(appearance, /Custom colour/);
  // The palette is recomputed from the accent, not fixed constants.
  assert.match(common, /inline COLORREF kBg\b/);
  assert.match(common, /RefreshPalette/);
});

test('Appearance previews the new tab and can show shortcuts without icons', () => {
  const appearance = read('c++', 'settings', 'settings_appearance.cc');
  const preview = read('c++', 'newtab_preview.cc');
  const newtab = read('js', 'newtab.js');
  const css = read('css', 'newtab.css');
  assert.match(appearance, /DrawNewTabPreview\(/);
  assert.match(appearance, /New Tab Page with Icons/);
  assert.match(appearance, /New Tab Page without Icons/);
  assert.match(appearance, /WriteShortcutIcons\(/);
  assert.match(preview, /shortcutIcons/);
  assert.match(cmake, /newtab_preview\.cc/);
  assert.match(newtab, /vibriumSetShortcutIcons/);
  assert.match(newtab, /shortcutIcons/);
  assert.match(css, /body\.no-shortcut-icons \.app-icon/);
  // The toolbar follows the tint, and the pill fills its bar.
  const search = read('c++', 'searchengine.cc');
  assert.match(search, /Theme::Tinted\(RGB\(18, 18, 20\), 18\)/);
  assert.match(search, /void SearchEngine::RefreshColours/);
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

 
test('normal and isolated profiles persist session cookies and flush only after cookie storage is ready', () => {
  assert.match(native, /settings\.persist_session_cookies\s*=\s*true/);
  const contexts = read('c++', 'isolated_contexts.h');
  assert.match(contexts, /settings\.persist_session_cookies\s*=\s*true/);
  assert.match(contexts, /context->GetCookieManager\(new isolation_internal::FnCompletion/,
    'wait for the request-context cookie store to initialize before flushing');
  assert.match(contexts, /manager->FlushStore\(/);
  assert.match(contexts, /FlushAllCookieStores\(int timeoutMs\)/);
});

test('isolated tabs use persistent, per-container cache paths and browser context identity is checked', () => {
  const contexts = read('c++', 'isolated_contexts.h');
  assert.match(contexts, /RequestContextForContainer/);
  assert.match(contexts, /DataDir\(id\)/);
  assert.match(contexts, /settings\.cache_path/);
  assert.match(contexts, /settings\.persist_session_cookies = true/);
  assert.match(native, /settings\.root_cache_path/);
  assert.match(native, /expectedContext->IsSame\(actualContext\)/);
  assert.match(native, /Isolation safety check/);
  assert.doesNotMatch(contexts, /IsUniqueIsolatedContext/);
});

test('container sign-ins are committed to disk, and what is on disk is logged', () => {
  const fs = require('node:fs');
  const path = require('node:path');
  const root = path.join(__dirname, '..', '..');
  const main = fs.readFileSync(path.join(root, 'c++', 'main.cc'), 'utf8');
  const contexts = fs.readFileSync(path.join(root, 'c++', 'isolated_contexts.h'), 'utf8');
  // Cookies are written lazily by Chromium; closing soon after a sign-in must not lose it.
  assert.match(contexts, /FlushStore\(/);
  assert.match(contexts, /inline void FlushAllCookieStores\(int timeoutMs\)/);
  assert.match(contexts, /CefDoMessageLoopWork\(\)/, 'exit waits for the writes to finish');
  const flushCall = main.match(/FlushAllCookieStores\(\d+\)/);
  const exit = flushCall ? main.indexOf(flushCall[0]) : -1;
  assert.ok(exit > 0, 'exit flushes every store');
  assert.ok(exit < main.indexOf('vibrium::ReleaseIsolatedContexts();', exit),
    'the flush happens before the contexts are released');
  assert.ok(exit < main.indexOf('CefShutdown();', exit), 'and before CefShutdown');
  // A container's cookies are also committed when a page in it finishes loading.
  assert.match(main, /FlushContainerStore\(loadedTab->containerId\)/);
  // Start-up and exit both record what is on disk (app/isolation.log).
  assert.match(main, /WriteDiagnostics\("startup"\)/);
  assert.match(main, /WriteDiagnostics\("exit"\)/);
});
test('sign-in popup follow-up tabs retain the originating isolated container', () => {
  assert.match(native, /explicit AuthPopup\(HWND mainWindow, std::string containerId\)/);
  assert.match(native, /new AuthPopup\(owner_->hwnd_, containerId_\)/);
  assert.match(native, /new OpenTabRequest\{target_url\.ToWString\(\), true, containerId_\}/);
});


test('CEF owns localStorage in every request context; Vibrium does not replace it with profile-global storage', () => {
  assert.doesNotMatch(native, /InjectProfileStorage|EscapeJavaScriptString|vibrium-storage:/,
    'the renderer must not replace the browser storage API');
  assert.doesNotMatch(native, /ProfileSettingsQueryHandler|kProfileSettingsSwitch|SetProfileSettingsPath/,
    'new-tab localStorage must not be routed to one profile-wide JSON file');
  assert.doesNotMatch(native, /Object\.defineProperty\(window,\s*['"]localStorage['"]/,
    'CEF native localStorage remains the active Storage implementation');
  assert.match(native, /CefBrowserHost::CreateBrowser\([\s\S]*?requestContext\)/,
    'every normal tab is created with its resolved native request context');
});

test('only the CEF browser process attaches to the launching terminal', () => {
  const execute = native.indexOf('const int subprocessExit =');
  const subprocessReturn = native.indexOf('if (subprocessExit >= 0)');
  const attach = native.indexOf('if (AttachConsole(ATTACH_PARENT_PROCESS))');
  assert.ok(execute >= 0 && subprocessReturn > execute && attach > subprocessReturn,
    'CEF subprocesses return before the browser process attaches to the console');
});

const contextsSource = read('c++', 'isolated_contexts.h');

test('a Windows sign-out, shutdown or restart flushes cookies before the process is killed', () => {
  assert.match(native, /case WM_QUERYENDSESSION:[\s\S]*?return TRUE;/,
    'the session-end query must be answered so Windows waits for the flush');
  const handler = native.match(/case WM_ENDSESSION:[\s\S]*?return 0;/);
  assert.ok(handler, 'WM_ENDSESSION is handled (WM_CLOSE is never sent on shutdown)');
  assert.match(handler[0], /FlushAllCookieStoresForSessionEnd\(/,
    'every cookie store is committed while the message loop is still running');
  assert.match(contextsSource, /inline void FlushAllCookieStoresForSessionEnd[\s\S]*?PeekMessageW[\s\S]*?DispatchMessageW/,
    'the wait keeps dispatching messages so CEF can finish the writes');
});

test('the Normal profile cookies are committed after page loads like containers are', () => {
  assert.match(native, /Empty id = the Normal profile[\s\S]*?FlushContainerStore\(loadedTab->containerId\)/);
  assert.match(contextsSource, /inline void FlushContainerStore\(const std::string& id\) \{\s*if \(id\.empty\(\)\) \{\s*FlushContextCookies\(NormalRequestContext\(\)/,
    'an empty container id flushes the explicit Normal context');
});

test('Normal is bound explicitly to <profile>/Default, never to the global context', () => {
  assert.match(contextsSource, /inline CefRefPtr<CefRequestContext> NormalRequestContext\(\)[\s\S]*?NormalDataDir\(\)[\s\S]*?CefRequestContext::CreateContext/,
    'the Normal context is created with cache_path = <profile>/Default');
  const withoutComments = contextsSource.replace(/\/\/.*$/gm, '');
  assert.doesNotMatch(withoutComments, /GetGlobalContext/,
    'GetGlobalContext() follows the last-used profile and can be a container after a restart');
});