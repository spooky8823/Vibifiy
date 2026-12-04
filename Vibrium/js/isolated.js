// New-tab isolation picker.
// Per-shortcut isolation badges and hover cards are intentionally not shown.
// Container management remains available from the Isolation settings page.
(function () {
  'use strict';

  var containers = [];

  function send(action, params) {
    var query = Object.keys(params || {}).map(function (key) {
      return key + '=' + encodeURIComponent(params[key]);
    }).join('&');
    try {
      window.open('vibrium://isolated/' + action + (query ? '?' + query : ''), '_blank');
    } catch (e) { /* not running inside Vibrium */ }
  }

  function hostOf(url) {
    try {
      var value = String(url || '').trim();
      if (!/^[a-z][a-z0-9+.-]*:\/\//i.test(value)) value = 'https://' + value;
      var parsed = new URL(value);
      if (parsed.protocol !== 'http:' && parsed.protocol !== 'https:') return '';
      return parsed.hostname.toLowerCase().replace(/^www\./, '');
    } catch (e) {
      return '';
    }
  }

  function containersFor(url) {
    var host = hostOf(url);
    if (!host) return [];
    return containers.filter(function (container) {
      return container.sites.indexOf(host) !== -1;
    });
  }

  // The new-tab selector controls the default container for future tabs.
  function renderIsolationPicker(selected) {
    var picker = document.getElementById('isolationSelect');
    if (!picker) return;

    // The browser's answer wins, including '' (Normal). Only when it said
    // nothing do we keep whatever the dropdown already shows.
    var wanted = selected === null ? (picker.value || 'normal') : (selected || 'normal');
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

    picker.value = wanted;
    if (picker.value !== wanted) picker.value = 'normal';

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

  function update(state) {
    var list = state && Array.isArray(state.containers) ? state.containers : [];
    containers = list.filter(function (container) {
      return container && typeof container.id === 'string' &&
        typeof container.name === 'string';
    }).map(function (container) {
      return {
        id: container.id,
        name: container.name,
        sites: Array.isArray(container.sites)
          ? container.sites.filter(function (site) { return typeof site === 'string'; })
          : [],
        color: /^#[0-9a-f]{6}$/i.test(container.color || '')
          ? container.color
          : '#2dd4bf'
      };
    });

    renderIsolationPicker(
      state && typeof state.selected === 'string' ? state.selected : null
    );
  }

  var api = {
    update: update,
    // Kept as a no-op for compatibility with older new-tab refresh hooks.
    decorate: function () {},
    hasContainers: function (url) { return containersFor(url).length > 0; },
    _state: function () { return { containers: containers }; }
  };

  window.vibriumIsolated = api;
})();
