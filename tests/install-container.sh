#!/bin/bash
# Run inside a disposable Arch container as root, with the repository at /src.
# systemctl is stubbed because a regular container has no systemd user session.
set -euo pipefail
[[ -f /run/.containerenv ]] || { echo "Run only in a disposable Podman container." >&2; exit 1; }
pacman -Syu --noconfirm --needed sudo python
id -u tester >/dev/null 2>&1 || useradd -m tester
echo 'tester ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/tester
chmod 440 /etc/sudoers.d/tester
install -d /usr/local/bin /run/user/1000
cat > /usr/local/bin/systemctl <<'SH'
#!/bin/bash
if [[ " $* " == *" is-active "* || " $* " == *" is-enabled "* ]]; then exit 3; fi
exit 0
SH
chmod +x /usr/local/bin/systemctl
# Test the installer without downloading or executing an AUR build script.
cat > /usr/bin/obfs4proxy <<'SH'
#!/bin/bash
echo obfs4proxy-0.0.14
SH
chmod +x /usr/bin/obfs4proxy
install -d /home/tester/torman
cp -a /src/. /home/tester/torman/
chown -R tester:tester /home/tester/torman /run/user/1000
run_install() {
    runuser -u tester -- env HOME=/home/tester XDG_RUNTIME_DIR=/run/user/1000 \
        PATH=/usr/local/bin:/usr/bin:/bin bash /home/tester/torman/install.sh --yes
}
install -d /etc/tor/torman-backup-existing
run_install
test -d /etc/tor/torman-backup-existing
test "$(find /etc/tor -maxdepth 1 -type d -name 'torman-backup-*' | wc -l)" = 1
test -x /home/tester/.local/bin/torman
test -x /home/tester/.local/libexec/torman-uninstall
test -f /home/tester/.config/systemd/user/torman.service
test -f /home/tester/.config/omarchy/plugins/kv.tor-manager/manifest.json
test "$(stat -c %a /home/tester/.config/torman/control-password)" = 600
tor -f /etc/tor/torrc --verify-config
visudo -c
password="$(cat /home/tester/.config/torman/control-password)"
run_install
test "$(find /etc/tor -maxdepth 1 -type d -name 'torman-backup-*' | wc -l)" = 1
test "$password" = "$(cat /home/tester/.config/torman/control-password)"
test "$(grep -Fxc '%include /etc/tor/torman.conf' /etc/tor/torrc)" = 1
echo 'ControlPort 9999' >> /etc/tor/torrc
before="$(sha256sum /etc/tor/torrc)"
if run_install; then
    echo "Expected the installer to reject conflicting Tor configuration" >&2
    exit 1
fi
test "$before" = "$(sha256sum /etc/tor/torrc)"
# Remove the test-only blanket grant and exercise the generated sudoers policy.
rm /etc/sudoers.d/tester
runuser -u tester -- sudo -n -l /usr/bin/iptables -t nat -C OUTPUT -j TOR_TRANS >/dev/null
runuser -u tester -- sudo -n -l /usr/bin/iptables -A TOR_FILTER -d \
    10.0.0.0/8,172.16.0.0/12,192.168.0.0/16 -j ACCEPT >/dev/null
if runuser -u tester -- sudo -n -l /usr/bin/iptables -M /bin/sh -L >/dev/null 2>&1; then
    echo "Unexpected broad sudo permission" >&2
    exit 1
fi
# Remove only inside this disposable container. Firewall and systemd are
# mocked; verify unrelated Tor Browser data and existing backups survive.
echo 'tester ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/tester
chmod 440 /etc/sudoers.d/tester
sed -i '/^ControlPort 9999$/d' /etc/tor/torrc
rm -f /usr/bin/iptables /usr/bin/ip6tables
printf '#!/bin/bash\nexit 0\n' > /usr/bin/iptables
printf '#!/bin/bash\nexit 0\n' > /usr/bin/ip6tables
chmod +x /usr/bin/iptables /usr/bin/ip6tables
install -d -o tester -g tester /home/tester/.local/share/tor-browser
touch /home/tester/.local/share/tor-browser/keep
runuser -u tester -- env HOME=/home/tester XDG_RUNTIME_DIR=/run/user/1000 \
    PATH=/usr/local/bin:/usr/bin:/bin /home/tester/.local/bin/torman remove --yes
test -f /home/tester/.local/share/tor-browser/keep
test -d /etc/tor/torman-backup-existing
test ! -e /home/tester/.local/bin/torman
test ! -e /home/tester/.config/torman
test ! -e /etc/tor/torman.conf
test ! -e /etc/sudoers.d/torman
test -x /usr/bin/tor
test -x /usr/bin/obfs4proxy
tor -f /etc/tor/torrc --verify-config
echo "Installer and uninstaller container test passed (systemctl and firewall were mocked)."
