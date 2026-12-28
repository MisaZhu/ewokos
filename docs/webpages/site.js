/* The cover uses hash routes. Standalone articles keep their own section anchors. */
function initSite(data, parentSection) {
  "use strict";
  var nav = document.getElementById("nav");
  var src = document.getElementById("srcbar");

  function article(id) {
    return data.updates.items.find(function (item) { return item.id === id; });
  }

  function href(view) {
    var item = article(view);
    return item ? item.href : (parentSection ? "index.html" : "") + "#/" + view;
  }

  function markNav(view) {
    nav.querySelectorAll(".tab").forEach(function (link) {
      var active = link.dataset.view === view;
      link.classList.toggle("on", active);
      if (active) link.setAttribute("aria-current", parentSection ? "location" : "page");
      else link.removeAttribute("aria-current");
    });
  }

  var brand = document.createElement("a");
  brand.className = "brand";
  brand.href = href("home");
  brand.innerHTML = '<img class="brand-icon" src="images/ewokos-icon-64.png" alt="EwokOS mascot">EWOK<em>OS</em>';
  nav.appendChild(brand);
  data.nav.forEach(function (item) {
    var link = document.createElement("a");
    link.className = "tab";
    link.dataset.view = item.id;
    link.href = href(item.id);
    link.textContent = item.label;
    nav.appendChild(link);
  });
  if (parentSection) markNav(parentSection);

  var repo = document.createElement("a");
  repo.href = "https://github.com/" + data.repo;
  repo.textContent = "github.com/" + data.repo;
  src.append("source: ", repo);
  return { href: href, markNav: markNav, article: article };
}

/* GitHub Pages serves assets with Cache-Control: max-age=600; a
   network-first worker keeps refreshes fresh in browsers where it is
   allowed. Best-effort: failures (private mode, blocked storage) leave
   plain HTTP loading intact. */
if ("serviceWorker" in navigator) {
  window.addEventListener("load", function () {
    navigator.serviceWorker.register("sw.js").catch(function () {});
  });
}
