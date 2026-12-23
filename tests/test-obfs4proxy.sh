#!/bin/bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
cat > "$tmp/obfs4proxy" <<'STUB'
#!/bin/bash
printf '%s\n' "$FAKE_VERSION"
STUB
chmod +x "$tmp/obfs4proxy"
check() {
    FAKE_VERSION="$1" bash "$root/scripts/check-obfs4proxy" "$tmp/obfs4proxy"
}
check obfs4proxy-0.0.14
check 'obfs4proxy 0.1.0'
if check obfs4proxy-0.0.13; then exit 1; fi
if check 'unexpected output'; then exit 1; fi
if bash "$root/scripts/check-obfs4proxy" "$tmp/missing"; then exit 1; fi
