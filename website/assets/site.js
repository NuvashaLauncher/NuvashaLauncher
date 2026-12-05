// Theme toggle
(function () {
  var btn = document.getElementById('theme-toggle');
  if (!btn) return;
  var sun = '<svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M4.93 19.07l1.41-1.41M17.66 6.34l1.41-1.41"/></svg>';
  var moon = '<svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79z"/></svg>';
  function sync() {
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    btn.innerHTML = dark ? sun : moon;
    btn.title = dark ? 'Switch to light theme' : 'Switch to dark theme';
    btn.setAttribute('aria-label', btn.title);
  }
  var root = document.documentElement;
  new MutationObserver(sync).observe(root, {
    attributes: true,
    attributeFilter: ['data-theme']
  });
  sync();
  btn.addEventListener('click', function () {
    var theme = root.getAttribute('data-theme') === 'dark' ? 'light' : 'dark';
    root.setAttribute('data-theme-override', '');
    root.setAttribute('data-theme', theme);
    try { localStorage.setItem('theme', theme); } catch {}
  });
})();

// Feature and installation tabs
document.querySelectorAll('[role="tablist"]').forEach(function (tablist) {
  var tabs = Array.from(tablist.querySelectorAll('[role="tab"]'));
  var isInstall = tablist.classList.contains('tabs');

  function find(id) {
    return tabs.find(function (tab) { return tab.getAttribute('aria-controls') === id; });
  }

  function select(tab) {
    tabs.forEach(function (item) {
      var selected = item === tab;
      item.setAttribute('aria-selected', String(selected));
      item.tabIndex = selected ? 0 : -1;
      document.getElementById(item.getAttribute('aria-controls')).classList.toggle('show', selected);
    });
  }

  function activate(tab) {
    select(tab);
    if (isInstall) {
      var id = tab.getAttribute('aria-controls');
      try { localStorage.setItem('install-tab', id); } catch {}
      history.replaceState(null, '', '#' + id);
    }
  }

  tabs.forEach(function (tab, index) {
    tab.addEventListener('click', function () { activate(tab); });
    tab.addEventListener('keydown', function (event) {
      var next;
      switch (event.key) {
        case 'ArrowLeft': next = (index + tabs.length - 1) % tabs.length; break;
        case 'ArrowRight': next = (index + 1) % tabs.length; break;
        case 'Home': next = 0; break;
        case 'End': next = tabs.length - 1; break;
        default: return;
      }
      event.preventDefault();
      tabs[next].focus();
      activate(tabs[next]);
    });
  });

  if (isInstall) {
    function selectFromLocation() {
      var saved;
      try { saved = localStorage.getItem('install-tab'); } catch {}
      select(find(location.hash.slice(1)) || find(saved) || tabs[0]);
    }
    selectFromLocation();
    window.addEventListener('hashchange', selectFromLocation);
  }
});

// Copy buttons
document.querySelectorAll('.code button.copy').forEach(function (btn) {
  btn.addEventListener('click', function () {
    var text = btn.parentElement.querySelector('pre').innerText;
    function feedback(message) {
      btn.textContent = message;
      setTimeout(function () { btn.textContent = 'Copy'; }, 1500);
    }
    if (!navigator.clipboard) {
      feedback('Select text to copy');
      return;
    }
    navigator.clipboard.writeText(text).then(function () {
      feedback('Copied');
    }, function () {
      feedback('Select text to copy');
    });
  });
});

// Screenshot lightbox with prev/next
(function () {
  var lb = document.getElementById('lightbox');
  if (!lb) return;
  var lbImg = lb.querySelector('img');
  var lbCap = lb.querySelector('.lb-caption');
  var frames = Array.prototype.slice.call(document.querySelectorAll('.shot-frame'));
  if (!frames.length) return;
  var idx = 0;
  var opener;
  function show(i) {
    idx = (i + frames.length) % frames.length;
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    var img = frames[idx].querySelector(dark ? 'img.dark' : 'img.light');
    if (!img) return;
    lbImg.src = img.src;
    lbImg.alt = img.alt;
    lbCap.textContent = img.alt + ' (' + (idx + 1) + ' / ' + frames.length + ')';
    if (!lb.open) lb.showModal();
  }
  frames.forEach(function (frame, i) {
    frame.addEventListener('click', function () {
      opener = frame;
      show(i);
    });
  });
  lb.querySelector('.lb-close').addEventListener('click', function () { lb.close(); });
  lb.querySelector('.lb-prev').addEventListener('click', function () { show(idx - 1); });
  lb.querySelector('.lb-next').addEventListener('click', function () { show(idx + 1); });
  lb.addEventListener('click', function (event) {
    if (event.target === lb) lb.close();
  });
  lb.addEventListener('close', function () { opener.focus(); });
  lb.addEventListener('keydown', function (event) {
    if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
      event.preventDefault();
      show(idx + (event.key === 'ArrowLeft' ? -1 : 1));
    }
  });
})();

// On-this-page jump links for prose pages
(function () {
  var prose = document.querySelector('.prose');
  if (!prose) return;
  if (document.querySelector('.docs-nav')) return;
  var headings = Array.prototype.slice.call(prose.querySelectorAll('h2'));
  if (headings.length < 3) return;
  var bar = document.createElement('div');
  bar.className = 'toc-bar';
  var isChangelog = location.pathname.indexOf('changelog') !== -1;
  var limit = isChangelog ? 3 : headings.length;
  headings.forEach(function (h, i) {
    if (!h.id) h.id = 'sec-' + i;
    if (i < limit) {
      var a = document.createElement('a');
      a.href = '#' + h.id;
      a.textContent = h.textContent;
      bar.appendChild(a);
    }
  });
  if (isChangelog && headings.length > limit) {
    var sel = document.createElement('select');
    sel.className = 'toc-select';
    var def = document.createElement('option');
    def.value = '';
    def.textContent = 'Older versions…';
    sel.appendChild(def);
    headings.slice(limit).forEach(function (h) {
      var opt = document.createElement('option');
      opt.value = '#' + h.id;
      opt.textContent = h.textContent;
      sel.appendChild(opt);
    });
    sel.addEventListener('change', function () {
      if (sel.value) {
        location.hash = sel.value;
        sel.value = '';
      }
    });
    var wrap = document.createElement('span');
    wrap.className = 'select-wrap';
    wrap.appendChild(sel);
    bar.appendChild(wrap);
  }
  var firstH1 = prose.querySelector('h1');
  if (firstH1 && firstH1.nextSibling) prose.insertBefore(bar, firstH1.nextSibling);
})();

// Mermaid diagrams on Docs page
if (document.querySelector('.mermaid')) {
  import('https://cdn.jsdelivr.net/npm/mermaid@11.17.2/dist/mermaid.esm.min.mjs').then(function (m) {
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    m.default.initialize({ startOnLoad: false, theme: dark ? 'dark' : 'default' });
    m.default.run();
  });
}
