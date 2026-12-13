# Host test of the VADPCM lossless pass: bakes frames with tools/k64vhuf.py, decodes every block with
# the runtime decoder (src/audio/vhuf.c, compiled for the host) and compares. Also times the decode.
#   python tools/test/vhuf_host.py [file.k64s ...]     (default: a synthetic frame set + demo blob)
import os
import random
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(SDK, 'tools'))
import k64vhuf

CSRC = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#define K64_HW_H
#include "vhuf_host.h"
static u32 be32(const u8 *p) { return p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  u8 *b = malloc(n + 8); fread(b, 1, n, f); fclose(f);
  FILE *g = fopen(argv[2], "rb"); fseek(g, 0, SEEK_END); long rn = ftell(g); fseek(g, 0, SEEK_SET);
  u8 *raw = malloc(rn); fread(raw, 1, rn, g); fclose(g);
  u32 nblk = be32(b), tab = be32(b + 8), data = be32(b + 16);   // + 16: data_off (test header)
  static k64_vhuf_t t;
  k64_vhuf_build(&t, b + 16 + 4, b + 16 + 4 + 128);
  u32 nfr = rn / 9, bad = 0;
  static u8 out[1152 + 16];
  clock_t c0 = clock();
  int reps = argc > 3 ? atoi(argv[3]) : 1;
  for (int r = 0; r < reps; r++)
  for (u32 k = 0; k < nblk; k++) {
    u32 off = be32(b + tab + k * 4), nf = nfr - k * 128 < 128 ? nfr - k * 128 : 128;
    k64_vhuf_decode(&t, b + data + off, nf, out);
    if (!r && memcmp(out, raw + k * 1152, nf * 9)) bad++;
  }
  double sec = (double)(clock() - c0) / CLOCKS_PER_SEC;
  printf("blocks %u bad %u  host %.1f Mframes/s\n", nblk, bad, reps * (double)nfr / sec / 1e6);
  return bad != 0;
}
'''


def frames_of(path):
    d = open(path, 'rb').read()
    if d[:4] == b'K6S2':
        d = d[struct.unpack('>I', d[4:8])[0]:]
    fmt, rate, ln, ls, npred, doff, plen = struct.unpack('>7I', d[4:32])
    assert fmt == 1, 'only uncompressed VADPCM blobs (format 1)'
    return d[doff:doff + plen // 16 * 9]


def synth():
    rnd = random.Random(1)
    out = bytearray()
    for i in range(3000):
        out.append(rnd.randrange(16) << 4 | rnd.randrange(4))
        out += bytes(rnd.choice((0, 0, 0, 0x11, 0xFF, 0x7A, 0x88, rnd.randrange(256))) for _ in range(8))
    return bytes(out)


def main():
    tmp = tempfile.mkdtemp()
    inc = os.path.join(tmp, 'vhuf_host.h')
    src = open(os.path.join(SDK, 'include', 'k64', 'vhuf.h')).read().replace('#include "hw.h"', '')
    open(inc, 'w').write(src)
    csrc = open(os.path.join(SDK, 'src', 'audio', 'vhuf.c')).read().replace('#include <k64/k64.h>', '#include <stdint.h>\ntypedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;').replace('#include <k64/vhuf.h>', '#include "vhuf_host.h"')
    open(os.path.join(tmp, 'vhuf.c'), 'w').write(csrc)
    # k64_vhuf_t uses u8..u64 from the including file
    tc = open(os.path.join(tmp, 't.c'), 'w')
    tc.write(CSRC)
    tc.close()
    exe = os.path.join(tmp, 't.exe')
    subprocess.check_call([os.environ.get('CC', 'clang'), '-O2', '-I', tmp, '-o', exe, os.path.join(tmp, 't.c'), os.path.join(tmp, 'vhuf.c')])
    sets = [('synthetic', synth())] + [(p, frames_of(p)) for p in sys.argv[1:]]
    rc = 0
    for name, data in sets:
        res = k64vhuf.make_section(data, 0)
        if not res:
            print(name, 'not compressible (record too long)')
            continue
        sec, body, data_off = res
        blob = bytearray(sec + body)
        # test layout: section at 0 (comp_off = 0): nblk @0, tab_off @8, lengths @16, data @data_off
        struct.pack_into('>I', blob, 16 - 0, 0)       # placeholder, replaced below
        # the C test reads b+16 as [u32 data_off][hdr lens][pay lens]: rebuild that shape
        lens = sec[16:16 + 256]
        t = bytearray(sec[:16]) + struct.pack('>I', data_off) + lens
        t += bytes(max(0, data_off - len(t))) + body
        t = bytearray(t)
        struct.pack_into('>I', t, 8, 16 + 4 + 256 + 0)   # table copy placed right after the lengths
        tab = sec[16 + 256:16 + 256 + (struct.unpack('>I', sec[:4])[0] + 1) * 4]
        hdr = bytes(t[:16 + 4 + 256]) + tab
        doff = (len(hdr) + 15) // 16 * 16
        hdr += bytes(doff - len(hdr))
        t = bytearray(hdr + body)
        struct.pack_into('>I', t, 8, 16 + 4 + 256)
        struct.pack_into('>I', t, 16, doff)
        # lengths must follow the data_off word: [16]=data_off, [20..]=hdr lens, [148..]=pay lens
        t[20:20 + 256] = lens
        rawp = os.path.join(tmp, 'raw.bin')
        cp = os.path.join(tmp, 'c.bin')
        open(rawp, 'wb').write(data)
        open(cp, 'wb').write(t)
        ratio = (len(sec) + len(body)) / len(data)
        r = subprocess.run([exe, cp, rawp, '20'], capture_output=True, text=True)
        print('%-40s frames %7d ratio %.3f  %s' % (os.path.basename(name), len(data) // 9, ratio, r.stdout.strip()))
        rc |= r.returncode
    sys.exit(rc)


main()
