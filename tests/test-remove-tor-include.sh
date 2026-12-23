#!/bin/bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
printf 'User tor\n# Keep bridge settings\nBridge obfs4 192.0.2.1:443 ABC\n%%include /etc/tor/torman.conf\n' > "$tmp/input"
printf 'User tor\n# Keep bridge settings\nBridge obfs4 192.0.2.1:443 ABC\n' > "$tmp/expected"
python3 "$root/scripts/remove-tor-include.py" "$tmp/input" "$tmp/output"
cmp "$tmp/expected" "$tmp/output"
printf '%%include /etc/tor/*.conf\n' > "$tmp/input"
if python3 "$root/scripts/remove-tor-include.py" "$tmp/input" "$tmp/output" 2>/dev/null; then
    echo "Expected wildcard include to be rejected" >&2
    exit 1
fi
printf '%%include /etc/tor/torman.conf\n%%include /etc/tor/torman.conf\n' > "$tmp/input"
if python3 "$root/scripts/remove-tor-include.py" "$tmp/input" "$tmp/output" 2>/dev/null; then
    echo "Expected duplicate include to be rejected" >&2
    exit 1
fi
