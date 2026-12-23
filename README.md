# Torman

Manage Tor and bridges on Omarchy from a desktop window, CLI, or bar widget.

## Install

On Arch Linux or Omarchy, run as your desktop user:

```sh
git clone https://github.com/kosten00/torman.git
cd torman
./install.sh
```

The installer requests `sudo`, builds the app, and installs the user service
and widget. Missing system dependencies trigger a full `pacman -Syu`. Stop an
active system Tor service before installing. Compatible existing settings and
bridges are preserved; temporary rollback files are kept only if restoring
the system configuration fails.

Obfs4 bridges require `obfs4proxy` 0.0.14 or newer. If it is missing or too
old, the installer offers to install the community-maintained AUR package
with your separate confirmation, including when `--yes` is used.

## Use

- Left-click the bar icon to connect or disconnect.
- Right-click for status, the app window, and the quit action.
- Use the window to manage bridges, view logs, and change settings.
- CLI commands include `torman status`, `torman on`, `torman off`, and `torman open`.

UDP and IPv6 may use a direct connection by default and expose your normal IP.
You can change this in Settings. Firewall transitions have not been verified
against all traffic leaks.

## Remove

```sh
torman remove
```

This stops Torman's connection and service and removes its widget, settings,
cache, and installer-managed Tor configuration. It keeps Tor Browser, its
data, the system Tor package, obfs4proxy, and existing backup directories.
Torman's own saved bridges are deleted with its settings. The command refuses
to continue if Torman firewall rules remain or a system file is not recognised.

## Test

```sh
bin/test
bin/test-firewall  # requires unprivileged user namespaces
```
