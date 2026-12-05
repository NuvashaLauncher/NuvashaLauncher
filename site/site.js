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
  }
  sync();
  btn.addEventListener('click', function () {
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    if (dark) {
      document.documentElement.removeAttribute('data-theme');
      localStorage.setItem('theme', 'light');
    } else {
      document.documentElement.setAttribute('data-theme', 'dark');
      localStorage.setItem('theme', 'dark');
    }
    sync();
  });
})();

// Quick-install widget on home page
(function () {
  var box = document.getElementById('quick-install');
  if (!box) return;
  var cmds = {
    flatpak: "flatpak install 'https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.flatpakref'",
    fedora: "sudo dnf config-manager addrepo --from-repofile=https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.repo && sudo dnf install nuvashalauncher",
    debian: "curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.gpg | sudo tee /usr/share/keyrings/nuvashalauncher.gpg >/dev/null && echo \"deb [signed-by=/usr/share/keyrings/nuvashalauncher.gpg] https://nuvashalauncher.github.io/NuvashaLauncher/apt stable main\" | sudo tee /etc/apt/sources.list.d/nuvashalauncher.list >/dev/null && sudo apt update && sudo apt install nuvashalauncher",
    arch: "curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.asc | sudo pacman-key --add - && sudo pacman-key --lsign-key 5AB7274D8F929725BED8D68DE2BE7F035584147A && printf '\\n[nuvashalauncher]\\nServer = https://nuvashalauncher.github.io/NuvashaLauncher/arch/$arch\\n' | sudo tee -a /etc/pacman.conf && sudo pacman -Sy nuvashalauncher"
  };
  var code = document.getElementById('qi-code');
  var tabs = box.querySelectorAll('.qi-tabs button');
  tabs.forEach(function (b) {
    b.addEventListener('click', function () {
      tabs.forEach(function (x) { x.setAttribute('aria-selected', String(x === b)); });
      code.textContent = cmds[b.dataset.qi];
    });
  });
  box.querySelector('.qi-copy').addEventListener('click', function () {
    var btn = this;
    navigator.clipboard.writeText(code.textContent).then(function () {
      btn.textContent = 'Copied';
      setTimeout(function () { btn.textContent = 'Copy'; }, 1500);
    });
  });
})();

// Interactive feature explorer tabs
(function () {
  var tabs = document.querySelectorAll('.exp-tabs button');
  if (!tabs.length) return;
  tabs.forEach(function (b) {
    b.addEventListener('click', function () {
      tabs.forEach(function (x) { x.setAttribute('aria-selected', String(x === b)); });
      document.querySelectorAll('.exp-panel').forEach(function (p) {
        p.classList.toggle('show', p.id === b.dataset.exp);
      });
    });
  });
})();

// Install page tabs
document.querySelectorAll('.tabs').forEach(function (tabs) {
  var buttons = tabs.querySelectorAll('button');
  function select(id) {
    buttons.forEach(function (b) { b.setAttribute('aria-selected', String(b.dataset.tab === id)); });
    document.querySelectorAll('.panel').forEach(function (p) { p.classList.toggle('show', p.id === id); });
  }
  buttons.forEach(function (b) {
    b.addEventListener('click', function () {
      select(b.dataset.tab);
      localStorage.setItem('install-tab', b.dataset.tab);
      history.replaceState(null, '', '#' + b.dataset.tab);
    });
  });
  var wanted = location.hash.slice(1) || localStorage.getItem('install-tab') || '';
  select(document.getElementById(wanted) ? wanted : buttons[0].dataset.tab);
});

// Copy buttons
document.querySelectorAll('.code button.copy').forEach(function (btn) {
  btn.addEventListener('click', function () {
    var text = btn.parentElement.querySelector('pre').innerText;
    navigator.clipboard.writeText(text).then(function () {
      btn.textContent = 'Copied';
      setTimeout(function () { btn.textContent = 'Copy'; }, 1500);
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
  var idx = 0;
  function show(i) {
    idx = (i + frames.length) % frames.length;
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    var img = frames[idx].querySelector(dark ? 'img.dark' : 'img.light');
    if (!img) return;
    lbImg.src = img.src;
    lbImg.alt = img.alt;
    lbCap.textContent = img.alt + ' (' + (idx + 1) + ' / ' + frames.length + ')';
    lb.classList.add('open');
  }
  frames.forEach(function (frame, i) {
    frame.addEventListener('click', function () { show(i); });
  });
  lb.querySelector('.lb-prev').addEventListener('click', function (e) { e.stopPropagation(); show(idx - 1); });
  lb.querySelector('.lb-next').addEventListener('click', function (e) { e.stopPropagation(); show(idx + 1); });
  lb.addEventListener('click', function (e) { if (e.target === lb) lb.classList.remove('open'); });
  document.addEventListener('keydown', function (e) {
    if (!lb.classList.contains('open')) return;
    if (e.key === 'Escape') lb.classList.remove('open');
    if (e.key === 'ArrowLeft') show(idx - 1);
    if (e.key === 'ArrowRight') show(idx + 1);
  });
})();

// On-this-page jump links for prose pages
(function () {
  var prose = document.querySelector('.prose');
  if (!prose) return;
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
  import('https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs').then(function (m) {
    var dark = document.documentElement.getAttribute('data-theme') === 'dark';
    m.default.initialize({ startOnLoad: false, theme: dark ? 'dark' : 'default' });
    m.default.run();
  });
}
