#!/usr/bin/env python3
"""Refresh the data block of the offline web store (store-web/index.html) from store.tsv. Run after tools/sync_store_catalog.py."""
import re, pathlib
b = pathlib.Path(__file__).resolve().parent.parent / 'rootfs-overlay/usr/local/share/saaros'
rows = [l.rstrip('\n') for l in (b / 'store.tsv').read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')]
data = '\n'.join(rows).replace('</', '<\\/')
p = b / 'store-web/index.html'; h = p.read_text(encoding='utf-8')
h2, n = re.subn(r'(<script id="d" type="text/plain">).*?(</script>)', lambda m: m.group(1) + data + m.group(2), h, count=1, flags=re.S)
assert n == 1; p.write_text(h2, encoding='utf-8'); print('web store data refreshed:', len(rows), 'apps')
