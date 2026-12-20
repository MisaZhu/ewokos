/*
 * Network-first service worker for the cover site.
 *
 * GitHub Pages serves every asset with Cache-Control: max-age=600 and no
 * way to override headers, so within 10 minutes of a deploy a normal
 * browser refresh reuses index.html/data.js from the HTTP cache WITHOUT
 * revalidating - readers keep seeing the old page. This worker intercepts
 * same-origin GETs inside its scope and revalidates them against the
 * server (cache: 'no-cache' sends If-None-Match, so unchanged files are
 * cheap 304s), refreshes the offline copy, and falls back to the cache
 * only when the network is unreachable.
 *
 * The browser always fetches sw.js itself with HTTP-cache bypass, so a
 * deploy of this file propagates on the next navigation; bump CACHE to
 * drop stale offline copies after incompatible changes.
 */
var CACHE = 'ewokos-webpages-v3';
var SCOPE_PATH = new URL(self.registration.scope).pathname;

self.addEventListener('install', function () {
  self.skipWaiting();
});

self.addEventListener('activate', function (e) {
  e.waitUntil((async function () {
    var keys = await caches.keys();
    await Promise.all(keys.map(function (k) {
      if (k !== CACHE) return caches.delete(k);
    }));
    await self.clients.claim();
  })());
});

self.addEventListener('fetch', function (e) {
  var req = e.request;
  if (req.method !== 'GET') return;
  var url = new URL(req.url);
  if (url.origin !== self.location.origin) return;
  if (!url.pathname.startsWith(SCOPE_PATH)) return;

  e.respondWith((async function () {
    try {
      /* Rebuild the request with an explicit no-cache mode: passing
       * {cache} as fetch() init alongside a Request object does not
       * reliably override the original request's cache mode, and a
       * 'default' fetch is served straight from the fresh HTTP cache
       * (max-age=600) without ever reaching the server. */
      var fresh = await fetch(new Request(req, { cache: 'no-cache' }));
      if (fresh && fresh.ok) {
        var cache = await caches.open(CACHE);
        cache.put(req, fresh.clone());
      }
      return fresh;
    } catch (err) {
      var cached = await caches.match(req);
      if (cached) return cached;
      if (req.mode === 'navigate') {
        var shell = await caches.match(SCOPE_PATH + 'index.html');
        if (shell) return shell;
      }
      throw err;
    }
  })());
});