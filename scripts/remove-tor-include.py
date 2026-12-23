#!/usr/bin/env python3
"""Remove only Torman's exact include, preserving all other torrc bytes."""
import re
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: remove-tor-include.py INPUT OUTPUT")
with open(sys.argv[1], "rb") as file:
    lines = file.readlines()
needle = b"%include /etc/tor/torman.conf"
found = 0
result = []
for line in lines:
    content = line.rstrip(b"\r\n")
    if content == needle:
        found += 1
        continue
    if re.match(rb"^\s*%include\s+", content, re.I):
        value = content.split(None, 1)[1]
        if b"/etc/tor/torman.conf" in value or any(c in value for c in (b"*", b"?", b"[")):
            raise SystemExit("A Tor include needs manual review; no files were changed.")
    result.append(line)
if found > 1:
    raise SystemExit("Multiple Torman includes need manual review.")
with open(sys.argv[2], "wb") as file:
    file.writelines(result)
