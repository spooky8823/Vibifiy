// Isolated Sessions on the new tab page.
//
// An Isolated Session is another, empty storage room for a website, so a second
// account can be signed in next to the first. The browser owns the sessions;
// this file only draws them and sends requests back:
//
//   browser -> page   window.vibriumIsolated.update({ sessions: [...] })
//   page -> browser   window.open('vibrium://isolated/<action>?...')   (the
//                     browser intercepts it; no window is ever created)
//
// What the user sees: a tile with sessions gets a small chip. Hovering the tile
// (or clicking the chip) opens a card below it that shows only that site's
// sessions: a single session is a plain row; two or more are drawn as a
// flowchart (the website on top, its sessions below). Every session has a
// "..." menu (Open, Rename, Delete session) and a "New Isolated Session"
// button asks for a name first.
(function () {
  'use strict';

  var MAX_NAME = 40;
  var SHOW_DELAY = 280;
  var HIDE_DELAY = 240;
  var NS = 'http://www.w3.org/2000/svg';

  var sessions = []; // [{id, name, host, site, color}] pushed by the browser
  var card = null;   // the one card element, or null
  var view = null;   // what the card shows, see open()
  var showTimer = 0;
  var hideTimer = 0;

  // ---------- addresses ----------

  function normalize(url) {
    url = String(url || '').trim();
    if (!url) return '';
    return /^[a-z][a-z0-9+.-]*:\/\//i.test(url) ? url : 'https://' + url;
  }

  function hostOf(url) {
    try {
      var u = new URL(normalize(url));
      if (u.protocol !== 'http:' && u.protocol !== 'https:') return '';
      return u.hostname.toLowerCase().replace(/^www\./, '');
    } catch (e) {
      return '';
    }
  }

  function sessionsFor(url) {
    var host = hostOf(url);
    if (!host) return [];
    return sessions.filter(function (s) { return s.host === host; });
  }

  // ---------- requests to the browser ----------

  function send(action, params) {
    var query = Object.keys(params || {}).map(function (key) {
      return key + '=' + encodeURIComponent(params[key]);
    }).join('&');
    try {
      window.open('vibrium://isolated/' + action + (query ? '?' + query : ''), '_blank');
    } catch (e) { /* not running inside Vibrium */ }
  }

  // ---------- flowchart layout (pure, tested) ----------

  var L = {
    nodeW: 136, nodeH: 44, gapX: 12, gapY: 16,
    topW: 168, topH: 50, vGap: 46, pad: 16, maxCols: 3
  };

  // Where everything goes for `count` sessions: the website on top, the
  // sessions in rows below it (up to three across; four make a 2 x 2 block; a
  // short last row is centred), and one curve from the website to each session.
  function layoutFlow(count, maxCols) {
    var limit = maxCols || L.maxCols;
    var cols = Math.max(1, Math.min(count, limit));
    var rows = Math.max(1, Math.ceil(count / cols));
    var width = Math.max(cols * L.nodeW + (cols - 1) * L.gapX, L.topW) + 2 * L.pad;
    var top = { x: Math.round((width - L.topW) / 2), y: L.pad, w: L.topW, h: L.topH };
    var rowsTop = L.pad + L.topH + L.vGap;
    var nodes = [];
    var edges = [];
    var x1 = width / 2;
    var y1 = top.y + top.h;
    for (var i = 0; i < count; i++) {
      var row = Math.floor(i / cols);
      var inRow = row < rows - 1 ? cols : count - cols * (rows - 1);
      var rowWidth = inRow * L.nodeW + (inRow - 1) * L.gapX;
      var x = Math.round((width - rowWidth) / 2 + (i % cols) * (L.nodeW + L.gapX));
      var y = rowsTop + row * (L.nodeH + L.gapY);
      var cx = x + L.nodeW / 2;
      var mid = Math.round(y1 + (y - y1) / 2);
      nodes.push({ x: x, y: y, w: L.nodeW, h: L.nodeH, cx: cx });
      edges.push({ d: 'M ' + x1 + ' ' + y1 + ' C ' + x1 + ' ' + mid + ', ' +
                      cx + ' ' + mid + ', ' + cx + ' ' + y });
    }
    var height = rowsTop + rows * L.nodeH + (rows - 1) * L.gapY + L.pad;
    return { width: width, height: height, top: top, nodes: nodes, edges: edges };
  }

  // ---------- small DOM helpers ----------

  function el(tag, className, text) {
    var node = document.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined) node.textContent = text; // never innerHTML: names are user text
    return node;
  }

  function svgEl(tag, attrs) {
    var node = document.createElementNS(NS, tag);
    Object.keys(attrs || {}).forEach(function (k) { node.setAttribute(k, attrs[k]); });
    return node;
  }

  function cleanName(text) {
    return String(text || '').replace(/\s+/g, ' ').trim().slice(0, MAX_NAME);
  }

  var CHIP_ICON =
    '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.7" ' +
    'stroke-linecap="round" stroke-linejoin="round"><rect x="5.5" y="5.5" width="8" height="8" rx="2"/>' +
    '<path d="M3.5 10.5v-6a2 2 0 0 1 2-2h6"/></svg>';

  // ---------- state from the browser ----------

  function update(state) {
    var list = state && Array.isArray(state.sessions) ? state.sessions : [];
    sessions = list.filter(function (s) {
      return s && typeof s.id === 'string' && typeof s.name === 'string' &&
             typeof s.host === 'string';
    }).map(function (s) {
      return {
        id: s.id,
        name: s.name,
        host: s.host,
        site: typeof s.site === 'string' ? s.site : '',
        color: /^#[0-9a-f]{6}$/i.test(s.color || '') ? s.color : '#2dd4bf'
      };
    });
    decorate();
    if (card && view) {
      var remaining = sessionsFor(view.url);
      if (view.mode === 'rename' &&
          !remaining.some(function (s) { return s.id === view.renameId; })) {
        view.mode = 'view';
      }
      if (view.mode === 'view' && remaining.length === 0) close();
      else render();
    }
  }

  // Puts a chip on every tile whose site has at least one session.
  function decorate() {
    var tiles = document.querySelectorAll('.app-item');
    for (var i = 0; i < tiles.length; i++) {
      var tile = tiles[i];
      var url = tile.dataset ? tile.dataset.url : '';
      var chip = tile.querySelector('.iso-chip');
      var list = url ? sessionsFor(url) : [];
      var canShowPicker = !!hostOf(url);
      tile.classList.toggle('has-iso', canShowPicker);
      if (!list.length) {
        if (chip) chip.remove();
        continue;
      }
      if (!chip) {
        chip = el('button', 'iso-chip');
        chip.type = 'button';
        chip.innerHTML = CHIP_ICON + '<span></span>'; // fixed markup, no user text
        chip.addEventListener('click', onChipClick);
        chip.addEventListener('mousedown', function (e) { e.stopPropagation(); });
        chip.draggable = false;
        tile.appendChild(chip);
      }
      chip.querySelector('span').textContent = String(list.length);
      chip.title = list.length === 1 ? '1 Isolated Session' : list.length + ' Isolated Sessions';
      chip.setAttribute('aria-label', chip.title);
    }
  }

  // ---------- opening and closing the card ----------

  function appFromTile(tile) {
    var img = tile.querySelector('.app-icon img');
    return {
      url: tile.dataset.url,
      name: tile.dataset.name || hostOf(tile.dataset.url),
      icon: img ? img.getAttribute('src') : ''
    };
  }

  function onChipClick(e) {
    e.stopPropagation(); // the tile itself would open the website
    e.preventDefault();
    var tile = e.currentTarget.closest('.app-item');
    if (!tile) return;
    if (card && view && view.tile === tile) close();
    else openForTile(tile);
  }

  function openForTile(tile) {
    open(appFromTile(tile), tile, 'view');
  }

  // app: { url, name, icon }   anchor: an element or { x, y }
  // mode: 'view' (list/flowchart) or 'create' (straight to naming a new session)
  function open(app, anchor, mode) {
    clearTimeout(showTimer);
    clearTimeout(hideTimer);
    if (!hostOf(app.url)) return;
    var tile = anchor && anchor.nodeType === 1 && anchor.classList.contains('app-item') ? anchor : null;
    if (view && view.tile) view.tile.classList.remove('iso-active');
    view = {
      app: app,
      url: app.url,
      tile: tile,
      anchor: anchor,
      mode: mode === 'create' ? 'create' : 'view',
      renameId: null,
      menuId: null
    };
    if (view.tile) view.tile.classList.add('iso-active');
    if (!card) {
      card = el('div', 'iso-card');
      card.setAttribute('role', 'dialog');
      card.setAttribute('aria-label', 'Isolated Sessions');
      card.addEventListener('mouseenter', function () { clearTimeout(hideTimer); });
      card.addEventListener('mouseleave', scheduleHide);
      document.body.appendChild(card);
    }
    render();
  }

  function close() {
    clearTimeout(showTimer);
    clearTimeout(hideTimer);
    if (view && view.tile) view.tile.classList.remove('iso-active');
    if (card && card.parentNode) card.parentNode.removeChild(card);
    card = null;
    view = null;
  }

  function scheduleHide() {
    clearTimeout(hideTimer);
    // Never hide while the user is typing a name or has a menu open.
    if (!card || !view || view.mode !== 'view' || view.menuId) return;
    hideTimer = setTimeout(close, HIDE_DELAY);
  }

  // ---------- drawing the card ----------

  function render() {
    if (!card || !view) return;
    card.textContent = '';
    card.style.width = '';
    card.appendChild(el('div', 'iso-arrow'));

    var head = el('div', 'iso-head');
    if (view.app.icon) {
      var fav = el('img', 'iso-fav');
      fav.src = view.app.icon;
      fav.alt = '';
      fav.onerror = function () { fav.remove(); };
      head.appendChild(fav);
    }
    var titles = el('div', 'iso-titles');
    titles.appendChild(el('div', 'iso-title', 'Isolated Sessions'));
    titles.appendChild(el('div', 'iso-sub', hostOf(view.url) || view.app.name));
    head.appendChild(titles);
    var x = el('button', 'iso-x', '\u00d7');
    x.type = 'button';
    x.setAttribute('aria-label', 'Close');
    x.addEventListener('click', close);
    head.appendChild(x);
    card.appendChild(head);

    if (view.mode === 'view') renderView();
    else renderForm();

    position();
  }

  function renderView() {
    var list = sessionsFor(view.url);
    card.appendChild(renderFlow(list));
    var add = el('button', 'iso-new');
    add.type = 'button';
    add.appendChild(el('span', 'iso-plus', '+'));
    add.appendChild(el('span', null, 'New Isolated Session'));
    add.addEventListener('click', function () {
      view.mode = 'create';
      view.menuId = null;
      render();
    });
    card.appendChild(add);
  }

  // A session as a clickable row/node: colour dot, name, "..." menu.
  function sessionRow(session, className) {
    var row = el('div', className);
    row.tabIndex = 0;
    row.setAttribute('role', 'button');
    row.dataset.id = session.id;
    row.title = 'Open ' + session.name;
    var dot = el('span', 'iso-dot');
    dot.style.background = session.color;
    row.appendChild(dot);
    row.appendChild(el('span', 'iso-name', session.name));
    var more = el('button', 'iso-more', '\u22ee');
    more.type = 'button';
    more.title = 'Session options';
    more.setAttribute('aria-label', 'Options for ' + session.name);
    more.addEventListener('click', function (e) {
      e.stopPropagation();
      showMenu(session, more);
    });
    row.appendChild(more);
    row.addEventListener('click', function () { openSession(session); });
    row.addEventListener('keydown', function (e) {
      if (e.key === 'Enter' && e.target === row) openSession(session);
    });
    return row;
  }

  function renderFlow(list) {
    // The original profile is always the first child branch. Isolated
    // sessions follow it in creation order. Three branches fit per row.
    var branches = [{ original: true }].concat(list.map(function (s) {
      return { session: s };
    }));
    var lay = layoutFlow(branches.length, 3);
    // The card hugs the chart: chart width + card padding (2 x 14) + border.
    card.style.width = (lay.width + 30) + 'px';
    var flow = el('div', 'iso-flow');
    flow.style.width = lay.width + 'px';
    flow.style.height = lay.height + 'px';

    var svg = svgEl('svg', { class: 'iso-edges', width: lay.width, height: lay.height,
                             viewBox: '0 0 ' + lay.width + ' ' + lay.height });
    lay.edges.forEach(function (edge, i) {
      var branch = branches[i];
      var color = branch.original ? 'var(--p)' : branch.session.color;
      svg.appendChild(svgEl('path', { class: 'iso-edge', d: edge.d, stroke: color }));
    });
    flow.appendChild(svg);

    // The website itself (the profile's own storage) sits on top.
    var main = el('div', 'iso-node iso-main');
    main.tabIndex = 0;
    main.setAttribute('role', 'button');
    main.title = 'Open ' + (view.app.name || hostOf(view.url));
    place(main, lay.top);
    if (view.app.icon) {
      var icon = el('img', 'iso-mini');
      icon.src = view.app.icon;
      icon.alt = '';
      icon.onerror = function () { icon.remove(); };
      main.appendChild(icon);
    }
    var label = el('div', 'iso-main-text');
    label.appendChild(el('div', 'iso-name', view.app.name || hostOf(view.url)));
    label.appendChild(el('div', 'iso-note', 'Your profile'));
    main.appendChild(label);
    main.addEventListener('click', function () { api.navigate(view.url); });
    main.addEventListener('keydown', function (e) {
      if (e.key === 'Enter') api.navigate(view.url);
    });
    flow.appendChild(main);

    branches.forEach(function (branch, i) {
      var node = branch.original
        ? originalSessionNode()
        : sessionRow(branch.session, 'iso-node iso-session');
      place(node, lay.nodes[i]);
      flow.appendChild(node);
    });
    return flow;
  }

  function originalSessionNode() {
    var node = el('div', 'iso-node iso-session iso-original');
    node.tabIndex = 0;
    node.setAttribute('role', 'button');
    node.title = 'Open the original website profile';
    var dot = el('span', 'iso-dot');
    dot.style.background = 'var(--p)';
    node.appendChild(dot);
    node.appendChild(el('span', 'iso-name', 'Original'));
    node.addEventListener('click', function () { api.navigate(view.url); });
    node.addEventListener('keydown', function (e) {
      if (e.key === 'Enter') api.navigate(view.url);
    });
    return node;
  }

  function place(node, box) {
    node.style.left = box.x + 'px';
    node.style.top = box.y + 'px';
    node.style.width = box.w + 'px';
    node.style.height = box.h + 'px';
  }

  // Name prompt, used both to create and to rename.
  function renderForm() {
    var renaming = view.mode === 'rename';
    var current = renaming
      ? sessions.filter(function (s) { return s.id === view.renameId; })[0]
      : null;
    var form = el('div', 'iso-form');
    form.appendChild(el('label', 'iso-label', renaming ? 'Rename this session' : 'Name this session'));
    var input = el('input', 'iso-input');
    input.type = 'text';
    input.maxLength = MAX_NAME;
    input.placeholder = 'For example: Work, Personal, Shop';
    input.value = current ? current.name : '';
    input.setAttribute('aria-label', 'Session name');
    form.appendChild(input);
    var hint = el('div', 'iso-hint', 'Pick a name that tells your accounts apart.');
    form.appendChild(hint);

    var actions = el('div', 'iso-actions');
    var cancel = el('button', 'iso-btn', 'Cancel');
    cancel.type = 'button';
    var ok = el('button', 'iso-btn iso-primary', renaming ? 'Save' : 'Create');
    ok.type = 'button';
    actions.appendChild(cancel);
    actions.appendChild(ok);
    form.appendChild(actions);
    card.appendChild(form);

    function problem() {
      var name = cleanName(input.value);
      if (!name) return 'empty';
      var taken = sessionsFor(view.url).some(function (s) {
        return s.id !== view.renameId && s.name.toLowerCase() === name.toLowerCase();
      });
      return taken ? 'taken' : '';
    }
    function refresh() {
      var p = problem();
      ok.disabled = p !== '';
      hint.className = 'iso-hint' + (p === 'taken' ? ' iso-bad' : '');
      hint.textContent = p === 'taken'
        ? 'You already have a session with this name.'
        : 'Pick a name that tells your accounts apart.';
    }
    function confirm() {
      if (problem()) return;
      var name = cleanName(input.value);
      if (renaming) send('rename', { id: view.renameId, name: name });
      else send('new', { u: normalize(view.url), name: name });
      close();
    }
    function back() {
      if (sessionsFor(view.url).length) {
        view.mode = 'view';
        view.renameId = null;
        render();
      } else {
        close();
      }
    }
    input.addEventListener('input', refresh);
    input.addEventListener('keydown', function (e) {
      if (e.key === 'Enter') { e.preventDefault(); confirm(); }
      else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); back(); }
    });
    ok.addEventListener('click', confirm);
    cancel.addEventListener('click', back);
    refresh();
    setTimeout(function () {
      if (document.body.contains(input)) { input.focus(); input.select(); }
    }, 0);
  }

  // ---------- the "..." menu: Open / Rename / Delete session ----------

  function showMenu(session, button) {
    hideMenu();
    view.menuId = session.id;
    var menu = el('div', 'iso-menu');
    menu.setAttribute('role', 'menu');
    [
      ['Open', function () { openSession(session); }],
      ['Rename', function () {
        view.mode = 'rename';
        view.renameId = session.id;
        view.menuId = null;
        render();
      }],
      ['Delete session', function () {
        send('delete', { id: session.id }); // the browser asks before deleting
        close();
      }, true]
    ].forEach(function (item) {
      var b = el('button', 'iso-menu-item' + (item[2] ? ' iso-danger' : ''), item[0]);
      b.type = 'button';
      b.setAttribute('role', 'menuitem');
      b.addEventListener('click', function (e) { e.stopPropagation(); item[1](); });
      menu.appendChild(b);
    });
    card.appendChild(menu);
    var c = card.getBoundingClientRect();
    var r = button.getBoundingClientRect();
    var left = Math.max(8, Math.min(r.right - c.left - menu.offsetWidth,
                                    c.width - menu.offsetWidth - 8));
    menu.style.left = left + 'px';
    // Open downwards, or upwards when there is no room below the button.
    var vh = document.documentElement.clientHeight;
    var roomBelow = vh - r.bottom - 12;
    var up = menu.offsetHeight > roomBelow && r.top - 12 > roomBelow;
    menu.style.top = (up ? r.top - c.top - menu.offsetHeight - 4 : r.bottom - c.top + 4) + 'px';
  }

  function hideMenu() {
    if (!card) return;
    var old = card.querySelector('.iso-menu');
    if (old) old.remove();
    if (view) view.menuId = null;
  }

  function openSession(session) {
    send('open', { id: session.id, u: normalize(view.url) });
    close();
  }

  // ---------- placing the card next to its tile ----------

  function anchorRect() {
    var a = view.anchor;
    if (a && a.nodeType === 1 && document.body.contains(a)) return a.getBoundingClientRect();
    var x = a && typeof a.x === 'number' ? a.x : 0;
    var y = a && typeof a.y === 'number' ? a.y : 0;
    return { left: x, right: x, top: y, bottom: y };
  }

  function position() {
    if (!card || !view) return;
    var vw = document.documentElement.clientWidth;
    var vh = document.documentElement.clientHeight;
    card.style.left = '0px';
    card.style.top = '0px';
    card.style.maxHeight = '';
    card.classList.remove('iso-scroll');
    var w = card.offsetWidth;
    var h = card.offsetHeight;
    var a = anchorRect();
    var cx = (a.left + a.right) / 2;
    var left = Math.round(Math.min(Math.max(12, cx - w / 2), Math.max(12, vw - w - 12)));
    // Below the tile if it fits (or if there is more room there), else above.
    // If neither side has enough room the card scrolls inside itself.
    var spaceBelow = vh - a.bottom - 20;
    var spaceAbove = a.top - 20;
    var below = h <= spaceBelow || spaceBelow >= spaceAbove;
    var avail = below ? spaceBelow : spaceAbove;
    if (h > avail && avail > 120) {
      h = Math.floor(avail);
      card.style.maxHeight = h + 'px';
      card.classList.add('iso-scroll');
    }
    var top = below ? a.bottom + 12 : a.top - 12 - h;
    top = Math.round(Math.max(8, Math.min(top, Math.max(8, vh - h - 8))));
    card.style.left = left + 'px';
    card.style.top = top + 'px';
    card.classList.toggle('above', !below);
    var arrow = card.querySelector('.iso-arrow');
    if (arrow) arrow.style.left = Math.round(Math.min(Math.max(cx - left - 6, 22), Math.max(22, w - 34))) + 'px';
  }

  // ---------- page-wide behaviour ----------

  // Hovering a tile that has sessions shows its card; leaving hides it again.
  document.addEventListener('mouseover', function (e) {
    var t = e.target;
    if (!t || !t.closest) return;
    if (t.closest('.iso-card')) { clearTimeout(hideTimer); return; }
    var tile = t.closest('.app-item.has-iso');
    if (tile) {
      clearTimeout(hideTimer);
      if (card && view && view.tile === tile) return;
      if (card && view && view.mode !== 'view') return; // do not interrupt typing
      clearTimeout(showTimer);
      showTimer = setTimeout(function () { openForTile(tile); }, SHOW_DELAY);
    } else {
      clearTimeout(showTimer);
      scheduleHide();
    }
  });

  document.addEventListener('mousedown', function (e) {
    if (!card) return;
    var t = e.target;
    if (t && t.closest && (t.closest('.iso-card') || t.closest('.iso-chip'))) {
      if (!t.closest('.iso-menu') && !t.closest('.iso-more')) hideMenu();
      return;
    }
    close();
  });

  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape' && card) close();
  });
  window.addEventListener('scroll', function (e) {
    // Scrolling inside the card itself must not close it.
    if (card && !(e.target && e.target.nodeType === 1 && card.contains(e.target))) close();
  }, true);
  window.addEventListener('resize', function () { if (card) position(); });
  document.addEventListener('dragstart', function () { if (card) close(); });

  var api = {
    update: update,
    decorate: decorate,
    close: close,
    // Opens the card for a website. anchor: an element or { x, y }.
    openFor: function (app, anchor, mode) { open(app || {}, anchor, mode); },
    // The page's tiles navigate with this; tests replace it.
    navigate: function (url) { window.location.href = url; },
    _layout: layoutFlow,
    _state: function () { return { sessions: sessions, view: view, card: card }; }
  };
  window.vibriumIsolated = api;
})();
