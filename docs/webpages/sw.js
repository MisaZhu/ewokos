/*
 * Network-first service worker for the cover site.
 *
 * GitHub Pages serves every asset with Cache-Control: max-age=600 and no
 * way to override headers, so within 10 minutes of a deploy a normal
 * browser refresh reuses index.html/data.js from the HTTP cache WITHOUT
 * revalidating - readers keep seeing the old page. This worker intercepts
 * same-origin GETs inside its scope, always fetches with cache: 'no-store'
 * (bypassing the HTTP cache entirely), refreshes the offline copy, and
 * falls back to the cache only when the network is unreachable.
 *
 * The browser always fetches sw.js itself with HTTP-cache bypass, so a
 * deploy of this file propagates on the next navigation; bump CACHE to
 * drop stale offline copies after incompatible changes.
 */
var CACHE = 'ewokos-webpages-v4';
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
  if (url.pathname === SCOPE_PATH + 'sw.js') return;

  e.respondWith((async function () {
    try {
      /* Rebuild the request with an explicit no-store mode: passing
       * {cache} as fetch() init alongside a Request object does not
       * reliably override the original request's cache mode, and a
       * 'default' fetch is served straight from the fresh HTTP cache
       * (max-age=600) without ever reaching the server. */
      var fresh = await fetch(new Request(req, { cache: 'no-store' }));
      if (fresh && fresh.ok) {
        var cache = await caches.open(CACHE);
        /* The pages stamp assets with a per-load ?v= query; drop older
         * copies of the same path so the offline cache does not grow. */
        var stale = await cache.keys();
        await Promise.all(stale.map(function (k) {
          var ku = new URL(k.url);
          if (ku.pathname === url.pathname && ku.search !== url.search) {
            return cache.delete(k);
          }
        }));
        await cache.put(req, fresh.clone());
      }
      return fresh;
    } catch (err) {
      /* A failed no-store fetch is usually a transient network error: one
       * plain retry first, and only then the offline cache. */
      try { return await fetch(req); } catch (err2) {}
      var cached = await caches.match(req, { ignoreSearch: true });
      if (cached) return cached;
      if (req.mode === 'navigate') {
        var shell = await caches.match(SCOPE_PATH + 'index.html', { ignoreSearch: true });
        if (shell) return shell;
      }
      throw err;
    }
  })());
});