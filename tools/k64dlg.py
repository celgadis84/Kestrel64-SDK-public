# kestrel64-sdk — dialogue baker: JSON -> .k64d (docs/TEXTBOX.md, k64_dlg_load in include/k64/dlg.h).
#
#   {
#     "start": "intro",                                   (optional, default: the first node)
#     "nodes": [
#       { "id": "intro", "speaker": "Mara", "portrait": "mara",
#         "text": ["First page.\nSecond line.", "Next page."],     (a string, or a list of pages)
#         "choices": [ { "text": "Yes", "next": "yes_node", "flag": "said_yes" },
#                      { "text": "No",  "next": "no_node" } ] },
#       { "id": "yes_node", "speaker": "Tom", "text": "Great!", "next": "bye", "flag": "met" }
#     ]
#   }
#
# Node keys: id (required, unique), speaker, portrait, text (pages are joined with '\f'; '\n' is a
# new line; bytes 0x01..0x08 select a font palette colour), choices, next (node id when there are
# no choices; none = the dialogue ends), flag (a flag name set when the node is entered).
# Choice keys: text, next (node id; none = ends), flag (set when picked). Flag names are numbered
# in order of appearance (at most 64), after the optional top-level "flags": ["a", "b"] list, which fixes
# the first indices (the game can name them without reading the blob). Node ids are stored as FNV-1a
# 32-bit hashes (k64_dlg_hash);
# two ids with the same hash are an error.
#
# Layout (big-endian, offsets from the blob start, every table 4-byte aligned):
#   0    'K6D1'
#   4    u16 nodes, u16 choices, u16 flags, u16 0
#   12   u32 offsets: hash table, nodes, choices, flag names, string pool
#   32   ...the tables in that order:
#          hash table: per node { u32 hash, u32 node index }, ascending by hash
#          node (20 bytes): u32 speaker, u32 portrait, u32 text (pool offsets, 0 = none),
#                           u16 first choice, u16 choice count, s16 next, s16 flag (-1 = none)
#          choice (8 bytes): u32 text (pool offset), s16 next node, s16 flag (-1 = none)
#          flag names: u32 pool offset each
#          string pool: UTF-8, NUL terminated, byte 0 is the empty string, equal strings stored once.
#          Baked with a font (header flags bit 0, k64bake dlg --font f.k64f): speaker, text and choice text are
#          u16 BE glyph-index strings (END 0xFFFF, k64/font.h K64_TOK_*), 2-aligned; portrait / flag names stay UTF-8.
#          The pool then starts with 00 00 FF FF (offset 2 = the empty index string; speaker offset 0 = none).
import json
import struct
import sys


def fnv1a(s):
    h = 0x811C9DC5
    for b in s.encode('utf-8'):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


class Pool:
    def __init__(self, font=None):
        # With a font (indexed mode) the pool also holds u16 glyph-index strings: offset 0 is both the empty UTF-8
        # string and the 00 00 FF FF prefix, offset 2 the empty index string.
        self.font = font
        self.data = bytearray(b'\0\0\xff\xff' if font else b'\0')
        self.at = {'': 0}
        self.idx_at = {'': 2}
        self.missing = set()

    def add_idx(self, s):
        if self.font is None:
            return self.add(s)
        if s not in self.idx_at:
            import k64font
            toks, miss = k64font.encode_text(s, self.font[0], self.font[1])
            self.missing |= miss
            if len(self.data) % 2:
                self.data += b'\0'
            self.idx_at[s] = len(self.data)
            self.data += k64font.pack_tokens(toks)
        return self.idx_at[s]

    def add(self, s):
        if s not in self.at:
            self.at[s] = len(self.data)
            self.data += s.encode('utf-8') + b'\0'
        return self.at[s]


def k64font_read(path):
    import k64font
    return k64font.read_font(path)


def text_of(v, where):
    if isinstance(v, list):
        return '\f'.join(v)
    if isinstance(v, str):
        return v
    sys.exit('k64bake dlg: %s: text must be a string or a list of pages' % where)


def bake(src, dst, font=None):
    with open(src, 'r', encoding='utf-8') as f:
        spec = json.load(f)
    nodes = spec.get('nodes', [])
    if not nodes:
        sys.exit('k64bake dlg: %s: no nodes' % src)
    start = spec.get('start')
    if start is not None:
        ids0 = [n.get('id') for n in nodes]
        if start not in ids0:
            sys.exit('k64bake dlg: start node "%s" does not exist' % start)
        nodes = [nodes[ids0.index(start)]] + [n for n in nodes if n.get('id') != start]
    index = {}
    for i, n in enumerate(nodes):
        nid = n.get('id')
        if not isinstance(nid, str) or not nid:
            sys.exit('k64bake dlg: node %d has no id' % i)
        if nid in index:
            sys.exit('k64bake dlg: duplicate node id "%s"' % nid)
        index[nid] = i
    if len(nodes) > 32767:
        sys.exit('k64bake dlg: too many nodes')

    pool = Pool(k64font_read(font) if font else None)
    flags = list(spec.get("flags", []))          # optional: names numbered first (stable indices for the game)
    if len(set(flags)) != len(flags) or len(flags) > 64:
        sys.exit("k64bake dlg: \"flags\": duplicates or more than 64")

    def flag(name):
        if name is None:
            return -1
        if name not in flags:
            flags.append(name)
            if len(flags) > 64:
                sys.exit('k64bake dlg: more than 64 flags')
        return flags.index(name)

    def target(name, where):
        if name is None:
            return -1
        if name not in index:
            sys.exit('k64bake dlg: %s: unknown node "%s"' % (where, name))
        return index[name]

    node_rec, choice_rec, hashes = [], [], {}
    for i, n in enumerate(nodes):
        nid = n['id']
        h = fnv1a(nid)
        if h in hashes:
            sys.exit('k64bake dlg: ids "%s" and "%s" have the same hash' % (hashes[h], nid))
        hashes[h] = nid
        chs = n.get('choices', [])
        if chs and n.get('next') is not None:
            sys.exit('k64bake dlg: node "%s" has both choices and next' % nid)
        first = len(choice_rec)
        for j, c in enumerate(chs):
            where = 'node "%s" choice %d' % (nid, j)
            if 'text' not in c:
                sys.exit('k64bake dlg: %s has no text' % where)
            choice_rec.append((pool.add_idx(text_of(c['text'], where)), target(c.get('next'), where), flag(c.get('flag'))))
        speaker = n.get('speaker', '')
        portrait = n.get('portrait', '')
        node_rec.append((pool.add_idx(speaker) if speaker else 0, pool.add(portrait) if portrait else 0,
                         pool.add_idx(text_of(n.get('text', ''), 'node "%s"' % nid)), first, len(chs),
                         target(n.get('next'), 'node "%s" next' % nid), flag(n.get('flag'))))
    if len(choice_rec) > 65535:
        sys.exit('k64bake dlg: too many choices')
    flag_pool = [pool.add(f) for f in flags]
    if pool.missing:
        print('k64bake dlg: warning: font lacks %s' % ''.join(sorted(pool.missing)), file=sys.stderr)

    off_hash = 32
    off_nodes = off_hash + 8 * len(nodes)
    off_choices = off_nodes + 20 * len(nodes)
    off_flags = off_choices + 8 * len(choice_rec)
    off_pool = off_flags + 4 * len(flags)
    out = bytearray(struct.pack('>4sHHHH5I', b'K6D1', len(nodes), len(choice_rec), len(flags), 1 if font else 0,
                                off_hash, off_nodes, off_choices, off_flags, off_pool))
    for h in sorted(hashes):
        out += struct.pack('>II', h, index[hashes[h]])
    for r in node_rec:
        out += struct.pack('>IIIHHhh', *r)
    for r in choice_rec:
        out += struct.pack('>Ihh', *r)
    for o in flag_pool:
        out += struct.pack('>I', o)
    out += pool.data
    out += bytes((-len(out)) % 16)
    with open(dst, 'wb') as f:
        f.write(out)
    return len(nodes), len(choice_rec), len(flags), len(out)


if __name__ == '__main__':
    a = sys.argv[1:]
    font = None
    if len(a) == 4 and a[2] == '--font':
        font = a[3]
        a = a[:2]
    if len(a) != 2:
        sys.exit('usage: k64dlg.py dialogue.json out.k64d [--font f.k64f]')
    print('k64dlg: %d nodes, %d choices, %d flags, %d bytes' % bake(a[0], a[1], font))
