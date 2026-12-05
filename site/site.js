// Install page: distro tabs and copy buttons.
document.querySelectorAll('.tabs').forEach(function (tabs) {
  var buttons = tabs.querySelectorAll('button');
  function select(id) {
    buttons.forEach(function (b) { b.setAttribute('aria-selected', String(b.dataset.tab === id)); });
    document.querySelectorAll('.panel').forEach(function (p) { p.classList.toggle('show', p.id === id); });
  }
  buttons.forEach(function (b) { b.addEventListener('click', function () { select(b.dataset.tab); }); });
  var wanted = location.hash.slice(1);
  select(document.getElementById(wanted) ? wanted : buttons[0].dataset.tab);
});

document.querySelectorAll('.code button.copy').forEach(function (btn) {
  btn.addEventListener('click', function () {
    var text = btn.parentElement.querySelector('pre').innerText;
    navigator.clipboard.writeText(text).then(function () {
      btn.textContent = 'Copied';
      setTimeout(function () { btn.textContent = 'Copy'; }, 1500);
    });
  });
});

if (document.querySelector('.mermaid')) {
  import('https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs').then(function (m) {
    var dark = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches;
    m.default.initialize({ startOnLoad: false, theme: dark ? 'dark' : 'default' });
    m.default.run();
  });
}
