(function () {
  "use strict";

  // 1. Live compact deploy-age ticker (<time data-deployed="...">).
  function formatAge(ms) {
    var s = Math.max(0, Math.floor(ms / 1000));
    if (s < 60) return s + "s";
    var m = Math.floor(s / 60);
    if (m < 60) return m + "m " + (s % 60) + "s";
    var h = Math.floor(m / 60);
    if (h < 24) return h + "h " + (m % 60) + "m";
    var d = Math.floor(h / 24);
    if (d < 30) return d + "d " + (h % 24) + "h";
    var mo = Math.floor(d / 30);
    return mo + "mo " + (d % 30) + "d";
  }

  function updateDeployTimers() {
    var nodes = document.querySelectorAll("time[data-deployed]");
    var now = Date.now();
    for (var i = 0; i < nodes.length; i++) {
      var ts = Date.parse(nodes[i].getAttribute("data-deployed") || "");
      if (!isNaN(ts)) {
        nodes[i].textContent = formatAge(now - ts) + " ago";
      }
    }
  }
  updateDeployTimers();
  setInterval(updateDeployTimers, 1000);

  // 2. Horizontal tab switcher synced to URL hash (#readme, #agents, #files, #commits, #benchmarks).
  var tabBar = document.querySelector("[data-tabs]");
  if (tabBar) {
    var tabLinks = tabBar.querySelectorAll("a[data-tab]");
    var panels = document.querySelectorAll("section[data-tab-panel]");
    function activateTab(id) {
      var found = false;
      for (var i = 0; i < panels.length; i++) {
        if (panels[i].getAttribute("data-tab-panel") === id) found = true;
      }
      var target = found ? id : "readme";
      for (var j = 0; j < tabLinks.length; j++) {
        tabLinks[j].classList.toggle("active", tabLinks[j].getAttribute("data-tab") === target);
      }
      for (var k = 0; k < panels.length; k++) {
        panels[k].classList.toggle("hidden", panels[k].getAttribute("data-tab-panel") !== target);
      }
    }
    for (var t = 0; t < tabLinks.length; t++) {
      tabLinks[t].addEventListener("click", function (ev) {
        var id = this.getAttribute("data-tab");
        if (id) {
          ev.preventDefault();
          history.replaceState(null, "", "#" + id);
          activateTab(id);
        }
      });
    }
    var initial = (location.hash || "").replace(/^#/, "");
    activateTab(initial || "readme");
    window.addEventListener("hashchange", function () {
      activateTab((location.hash || "").replace(/^#/, "") || "readme");
    });
  }

  // 3. Screenshot & benchmark image carousel.
  var carousels = document.querySelectorAll("[data-carousel]");
  for (var c = 0; c < carousels.length; c++) {
    (function (root) {
      var imgs = root.querySelectorAll(".carousel-stage img");
      var caption = root.querySelector("[data-carousel-cap]");
      var prev = root.querySelector("[data-carousel-prev]");
      var next = root.querySelector("[data-carousel-next]");
      if (imgs.length === 0) return;
      var idx = 0;
      function show(i) {
        idx = (i + imgs.length) % imgs.length;
        for (var j = 0; j < imgs.length; j++) {
          imgs[j].classList.toggle("active", j === idx);
        }
        if (caption) {
          caption.textContent = (idx + 1) + "/" + imgs.length + " " + (imgs[idx].getAttribute("alt") || "");
        }
      }
      if (prev) prev.addEventListener("click", function () { show(idx - 1); });
      if (next) next.addEventListener("click", function () { show(idx + 1); });
      show(0);
    })(carousels[c]);
  }

  // 4. Dismissable desktop side-rail ads (localStorage persisted + RevIQ/STomp fallback).
  var rails = document.querySelectorAll("[data-ad-rail]");
  var dismissed = false;
  try {
    dismissed = localStorage.getItem("pm_ads_dismissed") === "1";
  } catch (e) {}
  for (var r = 0; r < rails.length; r++) {
    if (dismissed) rails[r].classList.add("dismissed");
    var btn = rails[r].querySelector("[data-ad-close]");
    if (btn) {
      btn.addEventListener("click", function () {
        try { localStorage.setItem("pm_ads_dismissed", "1"); } catch (e) {}
        for (var k = 0; k < rails.length; k++) rails[k].classList.add("dismissed");
      });
    }
  }
})();
