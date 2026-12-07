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
  var systemTheme = window.matchMedia('(prefers-color-scheme: dark)');
  var themeOverride;

  function syncTheme() {
    root.setAttribute('data-theme', themeOverride || (systemTheme.matches ? 'dark' : 'light'));
    document.querySelectorAll('picture source[media]').forEach(function (source) {
      source.media = themeOverride ? (themeOverride === 'dark' ? 'all' : 'not all')
                                   : '(prefers-color-scheme: dark)';
    });
    sync();
  }

  syncTheme();
  systemTheme.addEventListener('change', syncTheme);
  btn.addEventListener('click', function () {
    themeOverride = root.getAttribute('data-theme') === 'dark' ? 'light' : 'dark';
    syncTheme();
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
      select(find(location.hash.slice(1)) || tabs[0]);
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

// Mermaid diagrams on Docs page
if (document.querySelector('.mermaid')) {
  import('https://cdn.jsdelivr.net/npm/mermaid@11.17.2/dist/mermaid.esm.min.mjs').then(function (m) {
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    m.default.initialize({ startOnLoad: false, theme: dark ? 'dark' : 'default' });
    m.default.run();
  });
}
