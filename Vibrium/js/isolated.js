// Isolated containers on the new tab page.
//
// An isolated container is a separate storage box (its own cookies and site
// data) that holds any number of websites, so a second account can be signed in
// next to the first. The browser owns the containers; this file only draws them
// and sends requests back:
//
//   browser -> page   window.vibriumIsolated.update({ containers: [
//                       { id, name, color, sites: ['instagram.com', ...] } ] })
//   page -> browser   window.open('vibrium://isolated/<action>?...')   (the
//                     browser intercepts it; no window is ever created)
//
// What the user sees: a tile whose website is in a container gets a small chip.
// Hovering the tile (or clicking the chip) opens a card below it with the
// containers that hold that site (drawn as a flowchart: the website on top, its
// containers below). Every container has a "..." menu (Open, Rename, Remove
// website, Manage). "Add to another container" lists the existing containers to
// pick from, or creates a new one after asking for a name. Deleting containers
// and clearing their data lives in Settings > Isolation.
(function () {
  'use strict';

  var MAX_NAME = 40;
  var SHOW_DELAY = 280;
  var HIDE_DELAY = 240;
  var NS = 'http://www.w3.org/2000/svg';

  var containers = []; // [{id, name, color, sites}] pushed by the browser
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

  // The containers that hold this website.
  function containersFor(url) {
    var host = hostOf(url);
    if (!host) return [];
    return containers.filter(function (c) { return c.sites.indexOf(host) !== -1; });
  }

  // Every container except the ones that already hold this website.
  function otherContainers(url) {
    var host = hostOf(url);
    return containers.filter(function (c) { return c.sites.indexOf(host) === -1; });
  }

  function nameTaken(name, exceptId) {
    var wanted = name.toLowerCase();
    return containers.some(function (c) {
      return c.id !== exceptId && c.name.toLowerCase() === wanted;
    });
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

  // Where everything goes for `count` branches: the website on top, the
  // branches in rows below it (up to three across; four make a 2 x 2 block; a
  // short last row is centred), and one curve from the website to each branch.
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
    var list = state && Array.isArray(state.containers) ? state.containers : [];
    containers = list.filter(function (c) {
      return c && typeof c.id === 'string' && typeof c.name === 'string';
    }).map(function (c) {
      return {
        id: c.id,
        name: c.name,
        sites: Array.isArray(c.sites)
          ? c.sites.filter(function (s) { return typeof s === 'string'; })
          : [],
        color: /^#[0-9a-f]{6}$/i.test(c.color || '') ? c.color : '#2dd4bf'
      };
    });
    renderIsolationPicker(state && typeof state.selected === 'string' ? state.selected : '');
    decorate();
    if (card && view) {
      var holding = containersFor(view.url);
      if (view.mode === 'rename' &&
          !containers.some(function (c) { return c.id === view.renameId; })) {
        view.mode = 'view';
      }
      if (view.mode === 'view' && holding.length === 0) close();
      else render();
    }
  }

  // Puts a chip on every tile whose website is in at least one container.
  function decorate() {
    var tiles = document.querySelectorAll('.app-item');
    for (var i = 0; i < tiles.length; i++) {
      var tile = tiles[i];
      var url = tile.dataset ? tile.dataset.url : '';
      var chip = tile.querySelector('.iso-chip');
      var list = url ? containersFor(url) : [];
      tile.classList.toggle('has-iso', list.length > 0);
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
      chip.title = list.length === 1 ? 'In 1 isolated container' : 'In ' + list.length + ' isolated containers';
      chip.setAttribute('aria-label', chip.title);
    }
  }

  // The new-tab isolation selector controls the default for future tabs.
  function renderIsolationPicker(selected) {
    var picker = document.getElementById('isolationSelect');
    if (!picker) return;
    var wanted = selected || picker.value || 'normal';
    picker.textContent = '';
    function option(value, label) {
      var item = document.createElement('option');
      item.value = value;
      item.textContent = label;
      picker.appendChild(item);
    }
    option('normal', 'Normal');
    option('__new__', '+ New Isolation');
    containers.forEach(function (container) {
      option(container.id, container.name);
    });
    picker.value = wanted === '' ? 'normal' : wanted;
    if (picker.value !== wanted && wanted !== 'normal') picker.value = 'normal';
    if (!picker.dataset.bound) {
      picker.dataset.bound = '1';
      picker.addEventListener('change', function () {
        if (picker.value === '__new__') {
          send('create', {});
          picker.value = 'normal';
          return;
        }
        send('select', { id: picker.value === 'normal' ? '' : picker.value });
      });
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
  // mode: 'view' (flowchart of the containers holding the site), 'choose'
  // (pick an existing container or make one) or 'create' (name a new one)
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
      mode: startMode(app.url, mode),
      renameId: null,
      menuId: null
    };
    if (view.tile) view.tile.classList.add('iso-active');
    if (!card) {
      card = el('div', 'iso-card');
      card.setAttribute('role', 'dialog');
      card.setAttribute('aria-label', 'Isolated containers');
      card.addEventListener('mouseenter', function () { clearTimeout(hideTimer); });
      card.addEventListener('mouseleave', scheduleHide);
      document.body.appendChild(card);
    }
    render();
  }

  // A site that is in no container yet goes straight to choosing one; with no
  // containers at all there is nothing to choose from, so it asks for a name.
  function startMode(url, requested) {
    if (requested === 'create' || requested === 'choose') {
      return requested === 'choose' && !containers.length ? 'create' : requested;
    }
    if (containersFor(url).length) return 'view';
    return containers.length ? 'choose' : 'create';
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
    titles.appendChild(el('div', 'iso-title', 'Isolated containers'));
    titles.appendChild(el('div', 'iso-sub', hostOf(view.url) || view.app.name));
    head.appendChild(titles);
    var x = el('button', 'iso-x', '\u00d7');
    x.type = 'button';
    x.setAttribute('aria-label', 'Close');
    x.addEventListener('click', close);
    head.appendChild(x);
    card.appendChild(head);

    if (view.mode === 'view') renderView();
    else if (view.mode === 'choose') renderChoose();
    else renderForm();

    position();
  }

  function renderView() {
    var list = containersFor(view.url);
    card.appendChild(renderFlow(list));
    var add = el('button', 'iso-new');
    add.type = 'button';
    add.appendChild(el('span', 'iso-plus', '+'));
    add.appendChild(el('span', null, 'Add to another container'));
    add.addEventListener('click', function () {
      view.mode = containers.length ? 'choose' : 'create';
      view.menuId = null;
      render();
    });
    card.appendChild(add);
  }

  // Pick where this website should live: an existing container (the site is
  // added to it and opened there) or a brand new one.
  function renderChoose() {
    var list = el('div', 'iso-list');
    list.setAttribute('role', 'listbox');
    var options = otherContainers(view.url);
    if (!options.length) {
      list.appendChild(el('div', 'iso-hint',
        'This website is already in every container you have.'));
    }
    options.forEach(function (container) {
      var row = el('button', 'iso-pick');
      row.type = 'button';
      row.setAttribute('role', 'option');
      row.dataset.id = container.id;
      row.title = 'Add ' + (hostOf(view.url) || 'this website') + ' to ' + container.name + ' and open it';
      var dot = el('span', 'iso-dot');
      dot.style.background = container.color;
      row.appendChild(dot);
      row.appendChild(el('span', 'iso-name', container.name));
      row.appendChild(el('span', 'iso-count',
        container.sites.length === 1 ? '1 website' : container.sites.length + ' websites'));
      row.addEventListener('click', function () {
        send('adopt', { id: container.id, u: normalize(view.url) });
        close();
      });
      list.appendChild(row);
    });
    card.appendChild(list);

    var add = el('button', 'iso-new');
    add.type = 'button';
    add.appendChild(el('span', 'iso-plus', '+'));
    add.appendChild(el('span', null, 'New isolated container'));
    add.addEventListener('click', function () {
      view.mode = 'create';
      render();
    });
    card.appendChild(add);

    var actions = el('div', 'iso-actions');
    var cancel = el('button', 'iso-btn', 'Cancel');
    cancel.type = 'button';
    cancel.addEventListener('click', function () {
      if (containersFor(view.url).length) { view.mode = 'view'; render(); }
      else close();
    });
    actions.appendChild(cancel);
    card.appendChild(actions);
  }

  // A container as a clickable row/node: colour dot, name, "..." menu.
  function containerRow(container, className) {
    var row = el('div', className);
    row.tabIndex = 0;
    row.setAttribute('role', 'button');
    row.dataset.id = container.id;
    row.title = 'Open in ' + container.name;
    var dot = el('span', 'iso-dot');
    dot.style.background = container.color;
    row.appendChild(dot);
    row.appendChild(el('span', 'iso-name', container.name));
    var more = el('button', 'iso-more', '\u22ee');
    more.type = 'button';
    more.title = 'Container options';
    more.setAttribute('aria-label', 'Options for ' + container.name);
    more.addEventListener('click', function (e) {
      e.stopPropagation();
      showMenu(container, more);
    });
    row.appendChild(more);
    row.addEventListener('click', function () { openContainer(container); });
    row.addEventListener('keydown', function (e) {
      if (e.key === 'Enter' && e.target === row) openContainer(container);
    });
    return row;
  }

  function renderFlow(list) {
    // The original profile is always the first child branch. The containers
    // that hold the website follow it in creation order. Three fit per row.
    var branches = [{ original: true }].concat(list.map(function (c) {
      return { container: c };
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
      var color = branch.original ? '#22c55e' : branch.container.color;
      svg.appendChild(svgEl('path', { class: 'iso-edge', d: edge.d, stroke: color }));
    });
    flow.appendChild(svg);

    // The website itself (the profile's own storage) sits on top.
    var main = el('div', 'iso-node iso-main');
    main.setAttribute('aria-label', view.app.name || hostOf(view.url));
    main.title = view.app.name || hostOf(view.url);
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
    flow.appendChild(main);

    branches.forEach(function (branch, i) {
      var node = branch.original
        ? originalNode()
        : containerRow(branch.container, 'iso-node iso-session');
      place(node, lay.nodes[i]);
      flow.appendChild(node);
    });
    return flow;
  }

  function originalNode() {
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
      ? containers.filter(function (c) { return c.id === view.renameId; })[0]
      : null;
    var form = el('div', 'iso-form');
    form.appendChild(el('label', 'iso-label', renaming ? 'Rename this container' : 'Name this container'));
    var input = el('input', 'iso-input');
    input.type = 'text';
    input.maxLength = MAX_NAME;
    input.placeholder = 'For example: Work, Personal, Shop';
    input.value = current ? current.name : '';
    input.setAttribute('aria-label', 'Container name');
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
      // Container names are unique across all websites.
      return nameTaken(name, view.renameId) ? 'taken' : '';
    }
    function refresh() {
      var p = problem();
      ok.disabled = p !== '';
      hint.className = 'iso-hint' + (p === 'taken' ? ' iso-bad' : '');
      hint.textContent = p === 'taken'
        ? 'You already have a container with this name.'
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
      view.renameId = null;
      if (renaming && containersFor(view.url).length) {
        view.mode = 'view';
        render();
      } else if (!renaming && containers.length) {
        view.mode = containersFor(view.url).length ? 'view' : 'choose';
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

  // ---------- the "..." menu: Open / Rename / Remove website / Manage ----------

  function showMenu(container, button) {
    hideMenu();
    view.menuId = container.id;
    var menu = el('div', 'iso-menu');
    menu.setAttribute('role', 'menu');
    [
      ['Open', function () { openContainer(container); }],
      ['Rename', function () {
        view.mode = 'rename';
        view.renameId = container.id;
        view.menuId = null;
        render();
      }],
      ['Manage containers', function () {
        send('manage', {}); // opens Settings > Isolation
        close();
      }],
      ['Remove website', function () {
        // The browser asks before it removes the website and its data.
        send('removesite', { id: container.id, u: normalize(view.url) });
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

  function openContainer(container) {
    send('open', { id: container.id, u: normalize(view.url) });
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
    // Keep the card at its natural height. If it extends below the viewport,
    // absolute positioning makes that overflow scroll with the whole page.
    var spaceBelow = vh - a.bottom - 20;
    var spaceAbove = a.top - 20;
    var below = h <= spaceBelow || spaceBelow >= spaceAbove;
    var top = below ? a.bottom + 12 : a.top - 12 - h;
    top = Math.max(8, top);
    card.style.left = (left + window.scrollX) + 'px';
    card.style.top = (top + window.scrollY) + 'px';
    card.classList.toggle('above', !below);
    var arrow = card.querySelector('.iso-arrow');
    if (arrow) arrow.style.left = Math.round(Math.min(Math.max(cx - left - 6, 22), Math.max(22, w - 34))) + 'px';
  }

  // ---------- page-wide behaviour ----------

  // Hovering a tile whose website is in a container shows its card; leaving
  // hides it again.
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
    hasContainers: function (url) { return containersFor(url).length > 0; },
    close: close,
    // Opens the card for a website. anchor: an element or { x, y }.
    openFor: function (app, anchor, mode) { open(app || {}, anchor, mode); },
    // The page's tiles navigate with this; tests replace it.
    navigate: function (url) { window.location.href = url; },
    _layout: layoutFlow,
    _state: function () { return { containers: containers, view: view, card: card }; }
  };
  window.vibriumIsolated = api;
})();
