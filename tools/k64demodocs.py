#!/usr/bin/env python3
"""Demo pages for the documentation site (tools/build_docs.sh): every demos/*/README.md is
copied as is to <out>/<demo>.md, and <out>/index.md lists them with their titles.
   k64demodocs.py demos docs/demos
"""
import os
import sys


def title(raw, name):
    for line in raw.decode('utf-8', errors='replace').splitlines():
        if line.startswith('# '):
            return line[2:].strip()
    return name


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    rows = []
    for name in sorted(os.listdir(src)):
        readme = os.path.join(src, name, 'README.md')
        if not os.path.isfile(readme):
            continue
        with open(readme, 'rb') as f:
            raw = f.read()
        with open(os.path.join(out, name + '.md'), 'wb') as f:
            f.write(raw)
        rows.append((name, title(raw, name)))
    with open(os.path.join(out, 'index.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('# Demos\n\nEach demo under `demos/` builds a ROM; most self-test on boot. '
                'Pages are the demos\' README files.\n\n| Demo | What |\n|---|---|\n')
        for name, t in rows:
            f.write('| [%s](%s.md) | %s |\n' % (name, name, t.replace('|', '\\|')))
    print('demo pages: %d' % len(rows))


if __name__ == '__main__':
    main()
