'use strict';
// Keeps pictures and text that come from the web on this computer, so the new
// tab page does not download them again on every visit. An entry is reused for
// 24 hours; after that it is fetched again (an old copy is still shown if the
// network is down). Entries nobody asked for during a week are deleted.
//
//   WebCache.bind(img, url)    show `url` in <img>, from the cache when fresh
//   WebCache.image(url)        promise of a src to use (blob: URL, or `url`)
//   WebCache.json(url)         promise of parsed JSON, cached the same way
//
// If a site refuses cross-origin reads, or storage is unavailable, everything
// falls back to using the address directly, so nothing breaks - it is just
// not cached.
(function () {
  var TTL = 24 * 60 * 60 * 1000;
  var KEEP = 7 * 24 * 60 * 60 * 1000;
  var DB_NAME = 'vibrium-webcache';
  var STORE = 'entries';
  var dbPromise = null;
  var blobUrls = {};

  function openDb() {
    if (dbPromise) return dbPromise;
    dbPromise = new Promise(function (resolve, reject) {
      try {
        var request = indexedDB.open(DB_NAME, 1);
        request.onupgradeneeded = function () {
          request.result.createObjectStore(STORE, { keyPath: 'url' });
        };
        request.onsuccess = function () { resolve(request.result); };
        request.onerror = function () { reject(request.error); };
      } catch (e) { reject(e); }
    });
    return dbPromise;
  }

  function run(mode, work) {
    return openDb().then(function (db) {
      return new Promise(function (resolve, reject) {
        var tx = db.transaction(STORE, mode);
        var result = work(tx.objectStore(STORE));
        tx.oncomplete = function () { resolve(result && result.result); };
        tx.onerror = tx.onabort = function () { reject(tx.error); };
      });
    });
  }

  function load(url) {
    return run('readonly', function (store) { return store.get(url); })
      .catch(function () { return null; });
  }

  function save(record) {
    return run('readwrite', function (store) { return store.put(record); })
      .catch(function () {});
  }

  function prune() {
    run('readwrite', function (store) {
      var cursor = store.openCursor();
      cursor.onsuccess = function () {
        var item = cursor.result;
        if (!item) return;
        if (Date.now() - item.value.ts > KEEP) item.delete();
        item.continue();
      };
      return cursor;
    }).catch(function () {});
  }

  function isWeb(url) { return /^https?:\/\//i.test(url || ''); }

  function blobSrc(url, blob) {
    if (!blobUrls[url]) blobUrls[url] = URL.createObjectURL(blob);
    return blobUrls[url];
  }

  function image(url) {
    if (!isWeb(url)) return Promise.resolve(url);
    if (blobUrls[url]) return Promise.resolve(blobUrls[url]);
    return load(url).then(function (record) {
      if (record && record.blob && Date.now() - record.ts < TTL) {
        return blobSrc(url, record.blob);
      }
      return fetch(url, { credentials: 'omit' })
        .then(function (response) {
          if (!response.ok) throw new Error('HTTP ' + response.status);
          return response.blob();
        })
        .then(function (blob) {
          save({ url: url, blob: blob, ts: Date.now() });
          return blobSrc(url, blob);
        })
        .catch(function () {
          if (record && record.blob) return blobSrc(url, record.blob);  // stale
          return url;  // let the page load it directly
        });
    });
  }

  function bind(img, url) {
    if (!url) { img.removeAttribute('src'); return; }
    img.dataset.webSrc = url;
    image(url).then(function (src) {
      if (img.dataset.webSrc === url) img.src = src;
    });
  }

  function json(url) {
    return load(url).then(function (record) {
      if (record && record.text != null && Date.now() - record.ts < TTL) {
        return JSON.parse(record.text);
      }
      return fetch(url, { credentials: 'omit' })
        .then(function (response) {
          if (!response.ok) throw new Error('HTTP ' + response.status);
          return response.text();
        })
        .then(function (text) {
          var parsed = JSON.parse(text);
          save({ url: url, text: text, ts: Date.now() });
          return parsed;
        })
        .catch(function (error) {
          if (record && record.text != null) return JSON.parse(record.text);
          throw error;
        });
    });
  }

  window.WebCache = window.WebCache || { bind: bind, image: image, json: json, ttl: TTL };
  setTimeout(prune, 5000);
})();