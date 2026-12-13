#!/usr/bin/env python3
"""kestrel64-sdk API reference from the public headers (include/k64), as Markdown pages.

The headers are the documentation: each one opens with a // block describing the module, and
every declaration carries its comment above it (or at the end of the line). This tool renders
a header literally, in order: comment runs become prose, code runs become C blocks,
`// ---- title ----` rulers become section headings. Nothing is reworded, so the reference
cannot drift from the code.

    k64apidoc.py <include/k64> <out dir> [--check]

Writes <out>/index.md (all modules, one-line summaries) and <out>/<path>.md per header. Only
headers tracked by git are listed (work in progress stays out). --check prints the public
functions with no comment (above, or trailing) and exits 1 when there are any.
"""
import os
import re
import subprocess
import sys

RULER = re.compile(r'^//\s*-{2,}\s*(.*?)\s*-*\s*$')
FUNC = re.compile(r'^(?:K64_INLINE\s+|static\s+inline\s+|extern\s+)?[\w\s\*]+?\b(k64_\w+)\s*\(')


def tracked_headers(inc):
    try:
        out = subprocess.run(['git', 'ls-files', '--', '.'], cwd=inc, capture_output=True,
                             text=True, check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        out = [os.path.relpath(os.path.join(d, f), inc).replace('\\', '/')
               for d, _, fs in os.walk(inc) for f in fs]
    return sorted(h for h in out if h.endswith('.h'))


def esc(s):
    return s.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('*', '\\*')


def prose(lines):
    """Comment lines (without //) -> Markdown; indented or bullet lines keep their own line."""
    out = []
    for raw in lines:
        t = raw[1:] if raw.startswith(' ') else raw
        s = t.strip()
        if not s:
            out.append('')
            continue
        if out and out[-1] and (t[:1] == ' ' or s[:2] in ('* ', '- ')):
            out[-1] += '<br>'
            s = '&nbsp;' * (len(t) - len(t.lstrip())) + s
        out.append(esc(s))
    return '\n'.join(out).strip()


def split_header(text):
    """(intro comment lines, body lines after the intro and the #pragma / #include lines)."""
    lines = text.splitlines()
    i, intro = 0, []
    while i < len(lines) and lines[i].startswith('//'):
        intro.append(lines[i][2:])
        i += 1
    body = [l for l in lines[i:] if not re.match(r'\s*#\s*(pragma once|include)\b', l)]
    return intro, body


def render(rel, text):
    intro, body = split_header(text)
    title = intro[0].strip() if intro else rel
    title = re.sub(r'^kestrel64-sdk\s*[—-]+\s*', '', title)
    md = ['# %s' % rel, '', '`#include <k64/%s>`' % rel, '', prose([title] + intro[1:]), '']
    code, comm = [], []

    def flush_code():
        while code and not code[-1].strip():
            code.pop()
        if code:
            md.extend(['```c'] + code + ['```', ''])
        code.clear()

    def flush_comm():
        if comm:
            md.extend([prose(comm), ''])
        comm.clear()

    for line in body:
        m = RULER.match(line.strip())
        if m:
            flush_code(); flush_comm()
            if m.group(1):
                md.extend(['## %s' % esc(m.group(1)), ''])
            continue
        if line.strip().startswith('//') and not code_continues(code):
            flush_code()
            comm.append(line.strip()[2:])
        elif not line.strip():
            flush_code(); flush_comm()
        else:
            flush_comm()
            code.append(line.rstrip())
    flush_code(); flush_comm()
    return title, '\n'.join(md).rstrip() + '\n'


def code_continues(code):
    """A // line inside an open brace block (struct fields, enum values) stays code."""
    t = '\n'.join(code)
    return t.count('{') > t.count('}')


def undocumented(text):
    _, body = split_header(text)
    miss, prev_comment, depth = [], False, 0
    for line in body:
        s = line.strip()
        start = depth
        if start == 0:
            m = FUNC.match(s)
            if m and not s.startswith('#') and not prev_comment and '//' not in s:
                miss.append(m.group(1))
        depth += s.count('{') - s.count('}')
        if s.startswith('//'):
            prev_comment = True
        elif not s:
            prev_comment = False
        elif start == 0 and depth == 0:
            # a run of one-line declarations shares the comment above the first one
            prev_comment = prev_comment and bool(FUNC.match(s) or s.endswith(';') or s.endswith('}'))
        elif start == 0:
            prev_comment = False      # a multi-line block (struct, function body) ends the run
    return miss


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 2:
        sys.exit(__doc__)
    inc, out = args
    check = '--check' in sys.argv
    rows, missing = [], []
    for rel in tracked_headers(inc):
        with open(os.path.join(inc, rel), encoding='utf-8') as f:
            text = f.read()
        title, md = render(rel, text)
        dst = os.path.join(out, rel[:-2] + '.md')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, 'w', encoding='utf-8', newline='\n') as f:
            f.write(md)
        rows.append((rel, title))
        missing += ['%s: %s' % (rel, n) for n in undocumented(text)]
    idx = ['# API reference', '',
           'Generated from the public headers by `tools/k64apidoc.py`: the headers are the source.',
           '', '| Header | Module |', '|---|---|']
    idx += ['| [%s](%s) | %s |' % (r, r[:-2] + '.md', esc(t)) for r, t in rows]
    with open(os.path.join(out, 'index.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(idx) + '\n')
    print('%d headers, %d public functions without a comment' % (len(rows), len(missing)))
    if check:
        for m in missing:
            print('  ' + m)
        sys.exit(1 if missing else 0)


if __name__ == '__main__':
    main()
