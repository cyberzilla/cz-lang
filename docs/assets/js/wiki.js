(function () {
  "use strict";

  var root = document.documentElement;
  var themeBtn = document.getElementById("theme-toggle");
  var menuBtn = document.getElementById("menu-toggle");
  var sidebar = document.getElementById("sidebar");
  var backdrop = document.getElementById("sidebar-backdrop");
  var filterInput = document.getElementById("nav-filter");
  var article = document.querySelector(".wiki-content");

  /* Theme toggle with persistence */
  if (themeBtn) {
    themeBtn.addEventListener("click", function () {
      var next = root.getAttribute("data-theme") === "light" ? "dark" : "light";
      root.setAttribute("data-theme", next);
      try {
        localStorage.setItem("cz-wiki-theme", next);
      } catch (e) {}
    });
  }

  /* Mobile sidebar drawer */
  function setSidebarOpen(open) {
    if (!sidebar || !menuBtn || !backdrop) return;
    sidebar.classList.toggle("open", open);
    menuBtn.setAttribute("aria-expanded", open ? "true" : "false");
    backdrop.hidden = !open;
  }

  if (menuBtn) {
    menuBtn.addEventListener("click", function () {
      setSidebarOpen(!sidebar.classList.contains("open"));
    });
  }
  if (backdrop) {
    backdrop.addEventListener("click", function () {
      setSidebarOpen(false);
    });
  }

  /* Instant sidebar filter */
  if (filterInput && sidebar) {
    var groups = Array.prototype.slice.call(sidebar.querySelectorAll(".nav-group"));
    filterInput.addEventListener("input", function () {
      var q = filterInput.value.trim().toLowerCase();
      groups.forEach(function (group) {
        var items = Array.prototype.slice.call(group.querySelectorAll("li"));
        var visible = 0;
        items.forEach(function (li) {
          var match = !q || li.textContent.toLowerCase().indexOf(q) !== -1;
          li.hidden = !match;
          if (match) visible += 1;
        });
        group.hidden = visible === 0;
      });
    });
  }

  /* Keyboard shortcuts: '/' focuses filter, Escape closes drawer/clears filter */
  document.addEventListener("keydown", function (e) {
    if (e.key === "Escape") {
      if (sidebar && sidebar.classList.contains("open")) {
        setSidebarOpen(false);
      } else if (filterInput && document.activeElement === filterInput && filterInput.value) {
        filterInput.value = "";
        filterInput.dispatchEvent(new Event("input"));
      }
      return;
    }
    var tag = (e.target && e.target.tagName) ? e.target.tagName.toLowerCase() : "";
    if (e.key === "/" && !e.ctrlKey && !e.metaKey && !e.altKey && tag !== "input" && tag !== "textarea") {
      if (filterInput && sidebar) {
        e.preventDefault();
        if (window.innerWidth <= 900) setSidebarOpen(true);
        filterInput.focus();
      }
    }
  });

  if (!article) return;

  /* Wrap tables for safe horizontal scrolling */
  Array.prototype.slice.call(article.querySelectorAll("table")).forEach(function (table) {
    if (table.parentElement && table.parentElement.classList.contains("table-wrap")) return;
    var wrap = document.createElement("div");
    wrap.className = "table-wrap";
    table.parentNode.insertBefore(wrap, table);
    wrap.appendChild(table);
  });

  /* Add copy buttons to fenced code blocks */
  Array.prototype.slice.call(article.querySelectorAll("pre")).forEach(function (pre) {
    var code = pre.querySelector("code");
    if (!code) return;
    var wrap = document.createElement("div");
    wrap.className = "code-block";
    pre.parentNode.insertBefore(wrap, pre);
    wrap.appendChild(pre);

    var btn = document.createElement("button");
    btn.type = "button";
    btn.className = "copy-btn";
    btn.textContent = "Copy";
    btn.setAttribute("aria-label", "Copy code block");
    btn.addEventListener("click", function () {
      var text = code.textContent || "";
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(function () {
          btn.textContent = "Copied";
          window.setTimeout(function () { btn.textContent = "Copy"; }, 1400);
        }).catch(function () {
          btn.textContent = "Failed";
          window.setTimeout(function () { btn.textContent = "Copy"; }, 1400);
        });
      }
    });
    wrap.appendChild(btn);
  });

  /* Auto-generate "On this page" TOC */
  var tocRail = document.getElementById("toc-rail");
  var tocNav = document.getElementById("toc-nav");
  var headings = Array.prototype.slice.call(article.querySelectorAll("h2[id], h3[id]"));
  if (tocRail && tocNav && headings.length >= 2) {
    var ul = document.createElement("ul");
    var links = [];
    headings.forEach(function (h) {
      var li = document.createElement("li");
      li.className = h.tagName.toLowerCase() === "h3" ? "toc-h3" : "toc-h2";
      var a = document.createElement("a");
      a.href = "#" + h.id;
      a.textContent = h.textContent;
      li.appendChild(a);
      ul.appendChild(li);
      links.push(a);
    });
    tocNav.appendChild(ul);
    tocRail.hidden = false;

    if ("IntersectionObserver" in window) {
      var activeId = headings[0].id;
      function markActive(id) {
        links.forEach(function (a) {
          a.classList.toggle("active", a.getAttribute("href") === "#" + id);
        });
      }
      markActive(activeId);
      var io = new IntersectionObserver(function (entries) {
        entries.forEach(function (entry) {
          if (entry.isIntersecting) {
            activeId = entry.target.id;
            markActive(activeId);
          }
        });
      }, { rootMargin: "-70px 0px -70% 0px", threshold: 0 });
      headings.forEach(function (h) { io.observe(h); });
    }
  }
})();
