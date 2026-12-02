'use strict';
// Tests for js/isolated.js: the isolated-container chip, card, flowchart,
// container chooser, name prompt and the requests it sends to the browser.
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

// A container holding some websites.
function box(id, name, sites, color) {
  return { id, name, sites, color: color || '#2dd4bf' };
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

// Work / Personal / Shop all hold Instagram; Work also holds Gmail.
const WORK = box('p000000001', 'Work', ['instagram.com', 'mail.google.com'], '#2dd4bf');
const PERSONAL = box('p000000002', 'Personal', ['instagram.com'], '#fbbf24');
const SHOP = box('p000000003', 'Shop', ['instagram.com'], '#38bdf8');
const SIDE = box('p000000009', 'Side project', ['github.com'], '#a78bfa');
const EMPTY = box('p00000000a', 'Empty', [], '#f472b6');
const THREE = [WORK, PERSONAL, SHOP];

test('chips appear only on tiles whose website is in a container, with the right count', () => {
  const p = page();
  p.api.update({ containers: [...THREE, SIDE] });
  assert.equal(p.tile(0).querySelector('.iso-chip span').textContent, '3');
  assert.equal(p.tile(1).querySelector('.iso-chip span').textContent, '1');
  assert.equal(p.tile(2).querySelector('.iso-chip span').textContent, '1', 'Gmail is only in Work');
  assert.equal(p.tile(3).querySelector('.iso-chip'), null, 'a folder has no address');
  assert.ok(p.tile(0).classList.contains('has-iso'));
  p.api.update({ containers: [...THREE, SIDE] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 3, 'updating again must not duplicate chips');
  assert.match(p.tile(0).querySelector('.iso-chip').title, /3 isolated containers/);
});

test('an empty container adds no chips; www. and case do not matter when matching', () => {
  const p = page();
  p.api.update({ containers: [EMPTY] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 0);
  p.api.update({ containers: [box('p000000004', 'X', ['instagram.com'])] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 1);
});

test('chips are removed when the website leaves its last container', () => {
  const p = page();
  p.api.update({ containers: THREE });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 2);
  p.api.update({ containers: [] });
  assert.equal(p.doc.querySelectorAll('.iso-chip').length, 0);
  assert.ok(!p.tile(0).classList.contains('has-iso'));
  assert.equal(p.api.hasContainers('https://www.instagram.com/'), false);
});

test('bad data from the browser is ignored, not trusted', () => {
  const p = page();
  p.api.update({ containers: [null, 5, { id: 1 }, { id: 'a' },
    { id: 'p000000001', name: 'ok', sites: ['instagram.com', 7, null], color: 'javascript:evil' },
    { id: 'p000000002', name: 'no sites list' }] });
  const c = p.api._state().containers;
  assert.equal(c.length, 2);
  assert.match(c[0].color, /^#[0-9a-f]{6}$/i, 'an invalid colour falls back to a safe one');
  assert.equal(JSON.stringify(c[0].sites), '["instagram.com"]', 'non-text sites are dropped');
  assert.equal(JSON.stringify(c[1].sites), '[]');
  p.api.update(undefined);
  assert.equal(p.api._state().containers.length, 0);
});

test('one container: Original plus that container appear in the flowchart', () => {
  const p = page();
  p.api.update({ containers: [SIDE] });
  p.tile(1).querySelector('.iso-chip').click();
  assert.ok(p.card());
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 2);
  assert.ok(p.doc.querySelector('.iso-flow'));
  assert.deepEqual([...p.doc.querySelectorAll('.iso-session .iso-name')].map(n => n.textContent), ['Original', 'Side project']);
  assert.equal(p.doc.querySelector('.iso-edge').getAttribute('stroke'), '#22c55e');
  assert.match(p.doc.querySelector('.iso-new').textContent, /Add to another container/);
  assert.equal(p.doc.querySelector('.iso-sub').textContent, 'github.com');
  assert.equal(p.doc.querySelector('.iso-title').textContent, 'Isolated containers');
});

test('several containers: the flowchart has Original and only the containers holding the site', () => {
  const p = page();
  p.api.update({ containers: [...THREE, SIDE] });
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 4, 'Original plus three');
  assert.equal(p.doc.querySelectorAll('.iso-edge').length, 4);
  assert.equal(p.doc.querySelector('.iso-main .iso-name').textContent, 'Instagram');
  assert.deepEqual(
    [...p.doc.querySelectorAll('.iso-session .iso-name')].map((n) => n.textContent),
    ['Original', 'Work', 'Personal', 'Shop']);
  p.api.close();
  p.tile(2).querySelector('.iso-chip').click();
  assert.deepEqual(
    [...p.doc.querySelectorAll('.iso-session .iso-name')].map((n) => n.textContent),
    ['Original', 'Work'], 'Gmail lives in Work only');
});

test('clicking the website parent does nothing once the flowchart is open', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-main').click();
  assert.deepEqual(p.navigated, []);
  assert.deepEqual(p.requests, []);
});

test('clicking Original navigates to the site in the normal profile', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-original').click();
  assert.deepEqual(p.navigated, ['https://www.instagram.com/']);
  assert.deepEqual(p.requests, []);
});

test('clicking a container asks the browser to open it at the tile\'s page', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session')[2].click();
  assert.deepEqual(p.requests, [
    'vibrium://isolated/open?id=p000000002&u=' + encodeURIComponent('https://www.instagram.com/')]);
  assert.equal(p.card(), null, 'the card closes');
});

test('the ... menu offers Open, Rename, Manage containers and Remove website', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[0].click();
  assert.deepEqual([...p.doc.querySelectorAll('.iso-menu-item')].map((b) => b.textContent),
    ['Open', 'Rename', 'Manage containers', 'Remove website']);
  assert.deepEqual(p.requests, [], 'opening the menu must not open the container');
});

test('Remove website asks the browser to remove this site from that container', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[2].click();
  p.doc.querySelector('.iso-danger').click();
  assert.deepEqual(p.requests, [
    'vibrium://isolated/removesite?id=p000000003&u=' + encodeURIComponent('https://www.instagram.com/')]);
  assert.ok(!p.requests.some((r) => /\/delete/.test(r)), 'deleting containers lives in Settings');
});

test('Manage containers sends a manage request', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelectorAll('.iso-session .iso-more')[0].click();
  p.doc.querySelectorAll('.iso-menu-item')[2].click();
  assert.deepEqual(p.requests, ['vibrium://isolated/manage']);
});

test('Rename: pre-filled, and sends the new name', () => {
  const p = page();
  p.api.update({ containers: THREE });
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

test('Add to another container lists the containers that do not hold the site yet', () => {
  const p = page();
  p.api.update({ containers: [WORK, SIDE, EMPTY] });
  p.tile(0).querySelector('.iso-chip').click(); // Instagram: only Work holds it
  p.doc.querySelector('.iso-new').click();
  assert.deepEqual([...p.doc.querySelectorAll('.iso-pick .iso-name')].map((n) => n.textContent),
    ['Side project', 'Empty']);
  assert.deepEqual([...p.doc.querySelectorAll('.iso-pick .iso-count')].map((n) => n.textContent),
    ['1 website', '0 websites']);
  assert.match(p.doc.querySelector('.iso-new').textContent, /New isolated container/);
  assert.deepEqual(p.requests, [], 'nothing happens until one is picked');
});

test('picking an existing container adds the site to it and opens it there', () => {
  const p = page();
  p.api.update({ containers: [WORK, SIDE] });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-new').click();
  p.doc.querySelector('.iso-pick').click();
  assert.deepEqual(p.requests, [
    'vibrium://isolated/adopt?id=p000000009&u=' + encodeURIComponent('https://www.instagram.com/')]);
  assert.equal(p.card(), null);
});

test('Cancel in the chooser goes back to the flowchart', () => {
  const p = page();
  p.api.update({ containers: [WORK, SIDE] });
  p.tile(0).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-new').click();
  p.doc.querySelector('.iso-btn').click();
  assert.ok(p.doc.querySelector('.iso-flow'));
  assert.equal(p.doc.querySelector('.iso-pick'), null);
});

test('New isolated container asks for a name first, then creates it for this site', () => {
  const p = page();
  p.api.update({ containers: [SIDE] });
  p.tile(1).querySelector('.iso-chip').click();
  p.doc.querySelector('.iso-new').click();                 // chooser (no other containers)
  assert.equal(p.doc.querySelector('.iso-pick'), null);
  assert.match(p.doc.querySelector('.iso-hint').textContent, /already in every container/);
  p.doc.querySelector('.iso-new').click();                 // New isolated container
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

test('a container name already used is refused, on any website, in any capitalisation', () => {
  const p = page();
  p.api.update({ containers: [...THREE, SIDE] });
  p.api.openFor({ url: 'https://github.com/', name: 'GitHub' }, p.tile(1), 'create');
  const input = p.doc.querySelector('.iso-input');
  input.value = 'PERSONAL';                                 // used by a container of another site
  input.dispatchEvent(new p.win.Event('input'));
  assert.equal(p.doc.querySelector('.iso-primary').disabled, true);
  assert.match(p.doc.querySelector('.iso-hint').textContent, /already have a container/);
  input.value = 'Brand new';
  input.dispatchEvent(new p.win.Event('input'));
  assert.equal(p.doc.querySelector('.iso-primary').disabled, false);
});

test('a site in no container goes to the chooser, or straight to naming when there are none', () => {
  const p = page();
  p.api.update({ containers: [] });
  p.api.openFor({ url: 'https://mail.google.com/', name: 'Gmail' }, p.tile(2), 'view');
  assert.ok(p.doc.querySelector('.iso-input'), 'no containers at all: ask for a name');
  assert.equal(p.doc.querySelector('.iso-flow'), null);
  p.api.close();
  p.api.update({ containers: [SIDE] });
  p.api.openFor({ url: 'https://mail.google.com/', name: 'Gmail' }, p.tile(2), 'view');
  assert.equal(p.doc.querySelector('.iso-input'), null);
  assert.deepEqual([...p.doc.querySelectorAll('.iso-pick .iso-name')].map((n) => n.textContent), ['Side project']);
});

test('container names are shown as text, never as HTML', () => {
  const p = page();
  p.api.update({ containers: [box('p000000001', '<img src=x onerror=alert(1)>', ['instagram.com'])] });
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.doc.querySelector('.iso-card img[src="x"]'), null);
  assert.equal(p.doc.querySelectorAll('.iso-session .iso-name')[1].textContent, '<img src=x onerror=alert(1)>');
  p.api.close();
  p.api.update({ containers: [box('p000000001', '<b>x</b>', []), SIDE] });
  p.tile(0).querySelector('.iso-chip');
  p.api.openFor({ url: 'https://mail.google.com/', name: 'Gmail' }, p.tile(2), 'view');
  assert.equal(p.doc.querySelector('.iso-pick b'), null, 'the chooser escapes names too');
  assert.equal(p.doc.querySelector('.iso-pick .iso-name').textContent, '<b>x</b>');
});

test('Escape and clicking elsewhere close the card; clicking inside does not', () => {
  const p = page();
  p.api.update({ containers: THREE });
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
  p.api.update({ containers: THREE });
  let tileClicks = 0;
  p.tile(0).addEventListener('click', () => { tileClicks++; });
  p.tile(0).querySelector('.iso-chip').click();
  assert.ok(p.card());
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.card(), null);
  assert.equal(tileClicks, 0, 'the tile\'s own click handler must not run');
});

test('hovering a tile whose website is in a container shows its card after a short delay', async () => {
  const p = page();
  p.api.update({ containers: [SIDE] });
  p.tile(1).dispatchEvent(new p.win.MouseEvent('mouseover', { bubbles: true }));
  assert.equal(p.card(), null, 'not instantly');
  await new Promise((r) => setTimeout(r, 400));
  assert.ok(p.card());
  p.api.close();
  p.tile(2).dispatchEvent(new p.win.MouseEvent('mouseover', { bubbles: true }));
  await new Promise((r) => setTimeout(r, 400));
  assert.equal(p.card(), null, 'a tile in no container never shows a card');
});

test('the open card follows updates from the browser', () => {
  const p = page();
  p.api.update({ containers: THREE });
  p.tile(0).querySelector('.iso-chip').click();
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 4);
  p.api.update({ containers: THREE.slice(0, 2) });
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 3);
  p.api.update({ containers: THREE.slice(0, 1) });
  assert.equal(p.doc.querySelectorAll('.iso-session').length, 2, 'Original remains with one container');
  p.api.update({ containers: [] });
  assert.equal(p.card(), null, 'none left: the card goes away');
});

test('a website removed from every container closes the flowchart card', () => {
  const p = page();
  p.api.update({ containers: [WORK] });
  p.tile(0).querySelector('.iso-chip').click();
  p.api.update({ containers: [box('p000000001', 'Work', [])] });
  assert.equal(p.card(), null);
});

test('flowchart layout: nothing overlaps, everything fits, every branch has a curve', () => {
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
    for (const node of lay.nodes) assert.ok(node.y > lay.top.y + lay.top.h, 'branches are below the website');
  }
  assert.equal(new Set(p.api._layout(4).nodes.map((n) => n.y)).size, 2, 'four branches make a 2 x 2 block');
  assert.equal(new Set(p.api._layout(3).nodes.map((n) => n.y)).size, 1, 'three sit in one row');
  assert.ok(p.api._layout(5, 2).width < p.api._layout(5, 3).width, 'narrow windows use fewer columns');
});
