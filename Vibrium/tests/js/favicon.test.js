'use strict';
// Tab icons: whatever icon the page declares in its HTML must reach the tab.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..', '..');
const main = fs.readFileSync(path.join(root, 'c++', 'main.cc'), 'utf8');
const tabbar = fs.readFileSync(path.join(root, 'c++', 'tabbar.cc'), 'utf8');

test('icons are fetched with Chromium (ICO/PNG/JPEG/WebP/data:), not a PNG-only decoder', () => {
  assert.match(main, /DownloadImage\(\s*url, \/\*is_favicon=\*\/true/);
  assert.match(main, /class FaviconDownloadCallback final : public CefDownloadImageCallback/);
  assert.doesNotMatch(main, /FaviconRequestClient/);
  assert.doesNotMatch(main, /AddPNG\(/, 'icons are no longer limited to PNG');
});

test('inline data: icons and local files are accepted', () => {
  assert.match(main, /startsWith\("data:image\/"\)/);
  assert.match(main, /startsWith\("file:\/\/\/"\)/);
  assert.match(main, /startsWith\("https:\/\/"\) \|\| startsWith\("http:\/\/"\)/);
});

test('every icon the page lists is tried until one works', () => {
  assert.match(main, /for \(const CefString& url : iconUrls\)/);
  assert.match(main, /self->LoadFavicon\(browser, std::move\(urls\), index \+ 1, serial\)/);
  assert.doesNotMatch(main, /iconUrls\.front\(\)/, 'not just the first icon');
});

test('an answer for an older page never replaces the current icon', () => {
  assert.match(main, /if \(serial != faviconSerial_\) return;/);
  assert.match(main, /if \(serial != self->faviconSerial_\) return;/);
  assert.match(main, /\+\+faviconSerial_;\s*faviconUrlsSeen_ = false;/);
});

test('a page without any icon falls back to /favicon.ico', () => {
  assert.match(main, /\/favicon\.ico/);
  assert.match(main, /!faviconUrlsSeen_ && httpStatusCode > 0 && httpStatusCode < 400/);
});

test('the icon survives moves inside one site (single-page apps)', () => {
  assert.match(main, /!SameSiteForIcon\(previousUrl, url\)/);
  assert.match(main, /bool SameSiteForIcon\(/);
});

test('the tab strip keeps the icon transparency', () => {
  assert.match(tabbar, /PixelFormat32bppPARGB/);
  assert.match(tabbar, /dib\.dsBmih\.biHeight < 0/);
});