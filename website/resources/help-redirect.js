// Preserve links to sections of the former Markdown guides.
const section = location.hash.slice(1);
const destinations = new Map([
  ["installation", "docs-install.html"],
  ...["flatpak", "fedora", "debian", "arch"].map(id => [id, "docs-install.html#" + id]),
  ["start-your-first-game", "help/first-game.html"],
  ["manage-content", "help/content.html"],
  ["import-or-export-a-modpack", "help/modpacks.html"],
  ["accounts-worlds-and-servers", "help/accounts.html"],
  ["command-line", "docs-cli.html"],
  ["find-the-log", "help/logs.html"],
  ["reporting-a-bug", "help/logs.html"],
  ["launching-and-crashes", "help/launch-crashes.html"],
  ["java-runtime", "help/java.html"],
  ["mod-loaders-and-modpacks", "help/download-errors.html"],
  ["sign-in-and-accounts", "help/sign-in-fails.html"],
  ["downloads-updates-and-network", "help/download-errors.html"],
  ["instances-and-files", "help/missing-instances.html"],
  ["game-metadata", "help/launch-crashes.html"]
]);
location.replace(destinations.get(section) || document.body.dataset.target);
