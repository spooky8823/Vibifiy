'use strict';
// Tests for js/isolated.js: the Isolated Session chip, card, flowchart, name
// prompt and the requests it sends to the browser.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { JSDOM } = require('jsdom');

const SOURCE = fs.readFileSync(path.join(__dirname, '..', '..', 'js', 'isolated.js'), 'utf8');

const open = [];
test.after(() => open.forEach((d) => d.window.close()));

const TILES = `
  <div id="grid">
    <div class="app-item" data-url="https://www.instagram.com/" data-name="Instagram"><div class="app-icon"><img src="ig.png"></div></div>
    <div class="app-item" data-url="https://github.com/" data-name="GitHub"><div class="app-icon"><img src="gh.png"></div></div>
    <div class="app-item" data-url="https://mail.google.com/" data-name="Gmail"><div class="app-icon"><img src="gm.png"></div></div>
    <div class="app-item"><span class="app-nm">A folder (no url)</span></div>
  </div>`;

function session(id, name, host, color) {
  return { id, name, host, site: 'https://' + host, color: color || '#2dd4bf' };
}

// A fresh page with the script loaded; `requests` collects window.open calls.
function page() {
  const dom = new JSDOM('<!doctype html><body>' + TILES + '</body>',
    { url: 'file:///C:/Vibrium/html/newtab.html', runScripts: 'outside-only', pretendToBeVisual: true });
  open.push(dom);
  const requests = [];
  dom.window.open = (u) => { requests.push(u); return null; };
  dom.window.eval(SOURCE);
  const api = dom.window.vibriumIsolated;
  const navigated = [];
  api.navigate = (u) => navigated.push(u);
  const doc = dom.window.document;
  const tile = (n) => doc.querySelectorAll('.app-item')[n];
  const card = () => doc.querySelector('.iso-card');
  return { dom, api, requests, navigated, doc, tile, card, win: dom.window };
}

const THREE = [
  session('p000000001', 'Work', 'instagram.com', '#2dd4bf'),
  session('p000000002', 'Personal', 'instagram.com', '#fbbf24'),
  session('p000000003', 'Shop', 'instagram.com', '#38bdf8'),
];
const ONE = [session('p000000009', 'Side project', 'github.com', '#a78bfa')];

test('chips appear only on tiles whose site has sessions, with the right count', () => {
  const p = page();
  p.api.update({ sessions: [...THREE, ...ONE] });
  assert.equal(p.tile(0).querySelector('.iso-chip span').textContent, '3');
  assert.equal(p.tile(1).querySelector('.iso-chip span').textContent, '1');
  assert.equal(p.tile(2).querySelector('.iso-chip'), null, 'Gmail has none');
  assert.equal(p.tile(3).querySelector('.iso-chip'), null, 'a folder has no address');
  assert.ok(p.tile(0).classList.contains('has-iso'));
  // updating again must not duplicate chips
  p.api.update({ sessions: [...THREE, ...ONE] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 2);
});

test('www. and case do not matter when matching a tile to its sessions', () => {
  const p = page();
  p.api.update({ sessions: [session('p000000004', 'X', 'instagram.com')] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 1);
});

test('chips are removed when the last session is deleted', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 1);
  p.api.update({ sessions: [] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 0);
  assert.ok(!p.tile(0).classList.contains('has-iso'));
});

test('bad data from the browser is ignored, not trusted', () => {
  const p = page();
  p.api.update({ sessions: [null, 5, { id: 1 }, { id: 'a', name: 'n' }, session('p000000001', 'ok', 'instagram.com', 'javascript:evil')] });
  const s = p.api._state().sessions;
  assert.equal(s.length, 1);
  assert.match(s[0].color, /^#[0-9a-f]{6}$/i, 'an invalid colour falls back to a safe one');
  p.api.update(undefined);
  assert.equal(p.api._state().sessions.length, 0);
});

test('one isolated session: Original plus the isolated account appear in the flowchart', () => {
  const p = page();
  p.api.update({ sessions: ONE });
  p.tile(1).querySelector('.iso-chip').click();
  assert.ok(p.card());
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 2);
  assert.ok(p.doc.querySelector('.iso-flow'));
  assert.deepEqual([...p.doc.querySelectorAll('.iso-session .iso-name')].map(n => n.textContent), ['Original', 'Side project']);
  assert.equal(p.doc.querySelector('.iso-edge').getAttribute('stroke'), '#22c55e');
  assert.equal(p.doc.querySelector('.iso-new').textContent.includes('New Isolated Session'), true);
  // the card shows only this site's sessions
  assert.equal(p.doc.querySelector('.iso-sub').textContent, 'github.com');
});

test('multiple isolated sessions: flowchart includes Original and every isolated account', () => {
  const p = page();
  p.api.update({ sessions: [...THREE, ...ONE] });
  p.tile(0).querySelector('.iso-chip').click();
  assert.ok(p.doc.querySelector('.iso-flow'));
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 4, 'Original plus three Instagram sessions');
  assert.equal(p.doc.querySelectorAll('.iso-edge').length, 4);
  assert.equal(p.doc.querySelector('.iso-main .iso-name').textContent, 'Instagram');
  assert.equal(p.doc.querySelector('.iso-edge').getAttribute('stroke'), '#22c55e');
  assert.deepEqual(
    [...p.doc.querySelectorAll('.iso-session .iso-name')].map((n) => n.textContent),
    ['Original', 'Work', 'Personal', 'Shop']);
});

test('clicking the website parent does nothing once the flowchart is open', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-main').click();
  assert.deepEqual(p.navigated, []);
  assert.deepEqual(p.requests, []);
});

test('clicking a session asks the browser to open it at the tile\'s page', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session')[2].click();
  assert.deepEqual(p.requests, [
    'vibrium://isolated/open?id=p000000002&u=' + encodeURIComponent('https://www.instagram.com/')]);
  assert.equal(p.card(), null, 'the card closes');
});

test('the ... menu offers Open, Rename and Delete session', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[0].click();
  assert.deepEqual([...p.doc.querySelectorAll('.iso-menu-item')].map((b) => b.textContent),
    ['Open', 'Rename', 'Delete session']);
  // opening the menu must not have opened the session
  assert.deepEqual(p.requests, []);
});

test('Delete session sends a delete request (the browser asks before deleting)', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[2].click();
  p.doc.querySelector('.iso-danger').click();
  assert.deepEqual(p.requests, ['vibrium://isolated/delete?id=p000000003']);
});

test('Rename: pre-filled, and sends the new name', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[0].click();
  p.doc.querySelectorAll('.iso-menu-item')[1].click();
  const input = p.doc.querySelector('.iso-input');
  assert.equal(input.value, 'Work');
  input.value = '  Work   account ';
  input.dispatchEvent(new p.win.Event('input'));
  p.doc.querySelector('.iso-primary').click();
  assert.deepEqual(p.requests, ['vibrium://isolated/rename?id=p000000001&name=Work%20account']);
});

test('New Isolated Session asks for a name first, then creates it', () => {
  const p = page();
  p.api.update({ sessions: ONE });
  p.tile(1).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-new').click();
  assert.ok(p.doc.querySelector('.iso-input'), 'a name box appears');
  assert.deepEqual(p.requests, [], 'nothing is created before a name is given');
  const ok = p.doc.querySelector('.iso-primary');
  assert.equal(ok.disabled, true, 'a blank name cannot be saved');
  const input = p.doc.querySelector('.iso-input');
  input.value = 'Client A';
  input.dispatchEvent(new p.win.Event('input'));
  assert.equal(ok.disabled, false);
  input.dispatchEvent(new p.win.KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
  assert.deepEqual(p.requests, ['vibrium://isolated/new?u=' + encodeURIComponent('https://github.com/') + '&name=Client%20A']);
  assert.equal(p.card(), null);
});

test('a name already used for the same site is refused (any capitalisation)', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-new').click();
  const input = p.doc.querySelector('.iso-input');
  input.value = 'PERSONAL';
  input.dispatchEvent(new p.win.Event('input'));
  assert.equal(p.doc.querySelector('.iso-primary').disabled, true);
  assert.match(p.doc.querySelector('.iso-hint').textContent, /already have a session/);
  // the same name on another site is fine
  p.api.close();
  p.api.update({ sessions: [...THREE, session('p0000000aa', 'Personal', 'github.com')] });
  p.api.openFor({ url: 'https://github.com/', name: 'GitHub' }, p.tile(1), 'create');
  const input2 = p.doc.querySelector('.iso-input');
  input2.value = 'Work';
  input2.dispatchEvent(new p.win.Event('input'));
  assert.equal(p.doc.querySelector('.iso-primary').disabled, false);
});

test('a site with no sessions goes straight to naming one', () => {
  const p = page();
  p.api.update({ sessions: [] });
  p.api.openFor({ url: 'https://mail.google.com/', name: 'Gmail' }, p.tile(2), 'view');
  assert.ok(p.doc.querySelector('.iso-input'));
  assert.equal(p.doc.querySelector('.iso-flow'), null);
});

test('session names are shown as text, never as HTML', () => {
  const p = page();
  p.api.update({ sessions: [session('p000000001', '<img src=x onerror=alert(1)>', 'instagram.com')] });
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.doc.querySelector('.iso-card img[src="x"]'), null);
  assert.equal(p.doc.querySelector('.iso-session .iso-name:not(:first-child)')?.textContent || p.doc.querySelector('.iso-original .iso-name').textContent, 'Original');
  assert.equal(p.doc.querySelectorAll('.iso-session .iso-name')[1].textContent, '<img src=x onerror=alert(1)>');
});

test('Escape and clicking elsewhere close the card; clicking inside does not', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-title').dispatchEvent(new p.win.MouseEvent('mousedown', { bubbles: true }));
  assert.ok(p.card(), 'inside click keeps it open');
  p.doc.body.dispatchEvent(new p.win.MouseEvent('mousedown', { bubbles: true }));
  assert.equal(p.card(), null);
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.dispatchEvent(new p.win.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
  assert.equal(p.card(), null);
});

test('clicking the chip again closes the card, and never opens the website', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  let tileClicks = 0;
  p.tile(0).addEventListener('click', () => { tileClicks++; });
  p.tile(0).querySelector('.iso-chip').click();
  assert.ok(p.card());
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.card(), null);
  assert.equal(tileClicks, 0, 'the tile\'s own click handler must not run');
});

test('hovering a tile with sessions shows its card after a short delay', async () => {
  const p = page();
  p.api.update({ sessions: ONE });
  p.tile(1).dispatchEvent(new p.win.MouseEvent('mouseover', { bubbles: true }));
  assert.equal(p.card(), null, 'not instantly');
  await new Promise((r) => setTimeout(r, 400));
  assert.ok(p.card());
  // hovering a tile without sessions never shows a card
  p.api.close();
  p.tile(2).dispatchEvent(new p.win.MouseEvent('mouseover', { bubbles: true }));
  await new Promise((r) => setTimeout(r, 400));
  assert.equal(p.card(), null);
});

test('the open card follows updates from the browser', () => {
  const p = page();
  p.api.update({ sessions: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 4);
  p.api.update({ sessions: THREE.slice(0, 2) });
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 3);
  p.api.update({ sessions: THREE.slice(0, 1) });
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 2, 'Original remains with one isolated account');
  p.api.update({ sessions: [] });
  assert.equal(p.card(), null, 'none left: the card goes away');
});

test('flowchart layout: nothing overlaps, everything fits, every session has a curve', () => {
  const p = page();
  for (let n = 1; n <= 12; n++) {
    const lay = p.api._layout(n);
    assert.equal(lay.nodes.length, n);
    assert.equal(lay.edges.length, n);
    const boxes = [lay.top, ...lay.nodes];
    for (const b of boxes) {
      assert.ok(b.x >= 0 && b.y >= 0 && b.x + b.w <= lay.width && b.y + b.h <= lay.height,
        `n=${n}: a box is outside the chart`);
    }
    for (let i = 0; i < boxes.length; i++) {
      for (let j = i + 1; j < boxes.length; j++) {
        const a = boxes[i], b = boxes[j];
        const overlap = a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
        assert.ok(!overlap, `n=${n}: boxes ${i} and ${j} overlap`);
      }
    }
    for (const node of lay.nodes) assert.ok(node.y > lay.top.y + lay.top.h, 'sessions are below the website');
  }
  assert.equal(new Set(p.api._layout(4).nodes.map((n) => n.y)).size, 2, 'four sessions make a 2 x 2 block');
  assert.equal(new Set(p.api._layout(3).nodes.map((n) => n.y)).size, 1, 'three sit in one row');
  assert.ok(p.api._layout(5, 2).width < p.api._layout(5, 3).width, 'narrow windows use fewer columns');
});
