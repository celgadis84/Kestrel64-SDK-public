# kestrel64-sdk — instrument bank for the music sequencer: JSON + WAVs -> .k64k (docs/MUSIC.md,
# k64_bank_load in include/k64/music.h).
#
#   {
#     "programs": { "0":  { "wav": "lead.wav", "root": 69, "attack": 8, "release": 200 },
#                   "33": { "wav": "bass.wav", "root": 45, "loop": 1024, "format": "pcm" } },
#     "drums":    { "36": { "wav": "kick.wav" }, "38": { "wav": "snare.wav", "pan": 8 } }
#   }
#
# Instrument keys: wav (path relative to the JSON), format "adpcm" (default, VADPCM) or "pcm"
# (s16), loop (start sample, default one-shot), npred (adpcm codebook, 1..8, default 4), root
# (MIDI key at the WAV's rate, default 60), fine (cents), volume (0..127, default 127), pan
# (-64..63), attack / decay / release (ms), sustain (0..127, default 127). The same wav + format +
# loop + npred is stored once even if several instruments use it.
#
# Layout (big-endian, offsets from the blob start, sample data 16-byte aligned):
#   0    'K6K1'
#   4    u16 instruments, u16 samples
#   8    u8 program[128]      instrument index + 1, 0 = none
#   136  u8 drum[128]         same, by key for the drum channel
#   264  instruments, 16 bytes each:
#          u16 sample, u8 root, s8 fine, u8 volume, s8 pan, u8 sustain, u8 0,
#          u16 attack, u16 decay, u16 release, u16 0
#   ...  samples, 20 bytes each:
#          u8 kind (0 = VADPCM: a whole .k64a blob; 1 = s16 PCM), u8 0, u16 0, u32 offset,
#          PCM only (0 for VADPCM): u32 samples (guard sample not counted), u32 loop start
#          (0xFFFFFFFF = one-shot), u32 rate
#   ...  sample data (PCM: the samples then one guard sample = the loop start's, or 0)
import json
import os
import struct
import sys
import tempfile

import k64adpcm

NO_LOOP = 0xFFFFFFFF


def align(b, n=16):
    return b + bytes((-len(b)) % n)


def bake_sample(path, fmt, loop, npred):
    """Bytes of one sample: a .k64a blob, or s16 big-endian PCM with its guard sample."""
    if fmt == 'adpcm':
        fd, tmp = tempfile.mkstemp(suffix='.k64a')
        os.close(fd)
        try:
            k64adpcm.bake(path, tmp, loop, npred)
            with open(tmp, 'rb') as f:
                return f.read(), 0, 0, 0
        finally:
            os.remove(tmp)
    if fmt != 'pcm':
        sys.exit('k64bake bank: %s: format must be adpcm or pcm' % path)
    x, rate = k64adpcm.read_wav(path)
    if not x:
        sys.exit('k64bake bank: %s: empty' % path)
    if loop is not None and not 0 <= loop < len(x):
        sys.exit('k64bake bank: %s: loop start %d outside 0..%d' % (path, loop, len(x) - 1))
    guard = x[loop] if loop is not None else 0           # the mixer interpolates one past the end
    data = struct.pack('>%dh' % (len(x) + 1), *(x + [guard]))
    return data, len(x), NO_LOOP if loop is None else loop, rate


def bake(src, dst):
    with open(src, 'r', encoding='utf-8') as f:
        spec = json.load(f)
    base = os.path.dirname(os.path.abspath(src))
    insts, samples, sample_ix = [], [], {}
    program, drum = [0] * 128, [0] * 128

    def add(table, key, d):
        k = int(key)
        if not 0 <= k < 128:
            sys.exit('k64bake bank: key %s outside 0..127' % key)
        if 'wav' not in d:
            sys.exit('k64bake bank: instrument %s has no wav' % key)
        fmt = d.get('format', 'adpcm')
        loop = d.get('loop')
        npred = int(d.get('npred', 4))
        path = os.path.normpath(os.path.join(base, d['wav']))
        skey = (path, fmt, loop, npred)
        if skey not in sample_ix:
            sample_ix[skey] = len(samples)
            samples.append(bake_sample(path, fmt, loop, npred) + (fmt,))
        inst = (sample_ix[skey], int(d.get('root', 60)), int(d.get('fine', 0)), int(d.get('volume', 127)),
                int(d.get('pan', 0)), int(d.get('sustain', 127)),
                int(d.get('attack', 0)), int(d.get('decay', 0)), int(d.get('release', 0)))
        if inst in insts:
            table[k] = insts.index(inst) + 1
        else:
            insts.append(inst)
            table[k] = len(insts)

    for k, d in spec.get('programs', {}).items():
        add(program, k, d)
    for k, d in spec.get('drums', {}).items():
        add(drum, k, d)
    if not insts:
        sys.exit('k64bake bank: %s: no instruments' % src)
    if len(insts) > 255:
        sys.exit('k64bake bank: more than 255 instruments')

    out = bytearray(struct.pack('>4sHH', b'K6K1', len(insts), len(samples)))
    out += bytes(program) + bytes(drum)
    for s, root, fine, vol, pan, sus, a, dcy, r in insts:
        out += struct.pack('>HBbBbBBHHHH', s, root, fine, vol, pan, sus, 0, a, dcy, r, 0)
    table_at = len(out)
    out += bytes(20 * len(samples))                      # sample table, filled below
    for i, (data, n, loop, rate, fmt) in enumerate(samples):
        out = bytearray(align(bytes(out)))
        off = len(out)
        out += data
        struct.pack_into('>BBHIIII', out, table_at + 20 * i, 0 if fmt == 'adpcm' else 1, 0, 0, off, n, loop, rate)
    out = align(bytes(out))
    with open(dst, 'wb') as f:
        f.write(out)
    return len(insts), len(samples), len(out)


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('usage: k64bank.py bank.json out.k64k')
    print('k64bank: %d instruments, %d samples, %d bytes' % bake(sys.argv[1], sys.argv[2]))
