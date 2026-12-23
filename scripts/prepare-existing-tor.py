#!/usr/bin/env python3
"""Prepare an additive Tor configuration and a merged Torman bridge list."""
import json
import os
import re
import sys

if len(sys.argv) != 5:
    raise SystemExit("usage: prepare-existing-tor.py TORRC CONFIG INCLUDE_OUT CONFIG_OUT")
torrc, config_path, include_path, output_path = sys.argv[1:]
settings = {}
bridges = []
for raw in open(torrc, encoding="utf-8"):
    line = raw.strip()
    if not line or line.startswith("#"):
        continue
    fields = line.split(None, 1)
    key = fields[0].lower()
    value = fields[1].strip() if len(fields) == 2 else ""
    if key == "%include" and value == "/etc/tor/torman.conf":
        continue
    if key in ("%include", "controlport", "hashedcontrolpassword", "cookieauthentication"):
        raise SystemExit("Existing Tor includes or control settings need manual review.")
    if key == "bridge":
        bridge = " ".join(value.split())
        if (not bridge or len(bridge) > 1024 or any(ord(c) < 32 or ord(c) == 127 for c in bridge)
                or '"' in bridge or "\\" in bridge or "#" in bridge):
            raise SystemExit("A system bridge has an unsupported format; configuration was not changed.")
        bridges.append(bridge)
    else:
        settings.setdefault(key, []).append(value)

for key, wanted in (("user", "tor"), ("datadirectory", "/var/lib/tor"),
                    ("transport", "127.0.0.1:9040"), ("dnsport", "127.0.0.1:5353")):
    values = settings.get(key, [])
    if values and values != [wanted]:
        raise SystemExit("Existing Tor setting %s needs manual review." % key)
for key in ("virtualaddrnetworkipv4", "automaphostsonresolve", "usebridges"):
    if len(settings.get(key, [])) > 1:
        raise SystemExit("Multiple %s settings need manual review." % key)
if settings.get("usebridges") and settings["usebridges"][0] not in ("0", "1"):
    raise SystemExit("Existing UseBridges setting needs manual review.")

include = []
for key, directive in (
    ("user", "User tor"),
    ("datadirectory", "DataDirectory /var/lib/tor"),
    ("virtualaddrnetworkipv4", "VirtualAddrNetworkIPv4 198.18.0.0/15"),
    ("automaphostsonresolve", "AutomapHostsOnResolve 1"),
    ("transport", "TransPort 127.0.0.1:9040"),
    ("dnsport", "DNSPort 127.0.0.1:5353"),
):
    if key not in settings:
        include.append(directive)
if "clienttransportplugin" not in settings and os.access("/usr/bin/obfs4proxy", os.X_OK):
    include.append("ClientTransportPlugin obfs4,meek_lite exec /usr/bin/obfs4proxy")

if os.path.exists(config_path):
    with open(config_path, encoding="utf-8") as file:
        config = json.load(file)
    if not isinstance(config, dict) or not isinstance(config.get("bridges", []), list):
        raise SystemExit("Existing Torman config needs manual review.")
else:
    config = {"version": 1, "useBridges": settings.get("usebridges") == ["1"],
              "bridges": [], "language": "auto"}
existing = config.setdefault("bridges", [])
if not all(isinstance(item, str) for item in existing):
    raise SystemExit("Existing Torman bridge list needs manual review.")
normalized = {" ".join(re.sub(r"^bridge\s+", "", item, flags=re.I).split()) for item in existing}
added = 0
for bridge in bridges:
    if bridge not in normalized:
        existing.append(bridge)
        normalized.add(bridge)
        added += 1
with open(include_path, "w", encoding="utf-8") as file:
    file.write("\n".join(include) + "\n")
with open(output_path, "w", encoding="utf-8") as file:
    json.dump(config, file, ensure_ascii=False, indent=2)
    file.write("\n")
print("Bridges added to Torman: %d" % added)
