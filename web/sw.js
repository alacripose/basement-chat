'use strict';

// v3: the install surface is never cached. v2 cached /install and /install.js, so a page that had been
// fixed on disk kept being answered by the old script out of the cache while the network and curl both
// read the new one; the page then reported "identity unreadable" and the digests never rendered.
// The cache name is the version, and activate deletes only names that differ, so the string changes here.
// v6: app.js no longer states "no model key" from a boot-time health flag, and a chat reply now names the
// model the token asks for. The version string changes so a phone holding v5 drops the old shell instead of
// keeping a label that was already wrong.
// v8: the page follows a turn row instead of holding one request open, so a dropped connection or a harness
// restart no longer costs the answer. The shell string changes so a phone holding v7 loads the follower.
// v9: each tool call paints its own event row, and the page plays one chime for it (AP-FB-BC-003 Art. 5-7).
// The shell string changes so a phone holding v8 loads the event follower instead of the old tail loop.
const SHELL = 'basement-chat-v10';
const FILES = ['/', '/styles.css', '/app.js', '/icon.svg', '/manifest.webmanifest'];
const UNCACHED = ['/install', '/install.js', '/install.css', '/contour-boot.js', '/identity.json', '/health', '/basement-chat.cer', '/ca.cer', '/sign-in', '/sign-up', '/reset', '/auth.css'];

self.addEventListener('install', function (event) {
  event.waitUntil(caches.open(SHELL).then(function (cache) { return cache.addAll(FILES); }));
  self.skipWaiting();
});

self.addEventListener('activate', function (event) {
  event.waitUntil(
    caches.keys().then(function (keys) {
      return Promise.all(keys.filter(function (key) { return key !== SHELL; })
        .map(function (key) { return caches.delete(key); }));
    })
  );
  self.clients.claim();
});

self.addEventListener('fetch', function (event) {
  if (event.request.method !== 'GET') return;
  const url = new URL(event.request.url);
  if (url.origin !== location.origin) return;
  if (url.pathname.startsWith('/api/') || UNCACHED.indexOf(url.pathname) !== -1) return;
  event.respondWith(
    fetch(event.request).then(function (response) {
      if (!response.ok) return response;
      const copy = response.clone();
      caches.open(SHELL).then(function (cache) { cache.put(event.request, copy); });
      return response;
    }).catch(function () { return caches.match(event.request); })
  );
});
