# kestrel64-sdk — boot logo: track.json (scene.py output) -> the binary track the ROM reads.
#
#   python track2bin.py track.json track.bin
#
# Big-endian, floats (the VR4300 reads them as they are). Layout (src/logo/logo.c, logo_track_t):
#   header: 'K64L', u32 nframes, u32 fps, u32 nclips, char clip names[8][12],
#           float sun[3], wind[3], rest[3], relief[4][3], bird_scale, clip_fps
#   frame:  float p[3], q[4] (w x y z), e[3], a[3], fov, cf, clip, env[7]
# env order: flat inflate world title sweep fade dust.
import json
import struct
import sys

ENV = ['flat', 'inflate', 'world', 'title', 'sweep', 'fade', 'dust']


def main():
    src, dst = sys.argv[1], sys.argv[2]
    d = json.load(open(src))
    clips = d['clips']
    assert len(clips) <= 8
    out = bytearray(b'K64L')
    out += struct.pack('>III', len(d['frames']), d['fps'], len(clips))
    for k in range(8):
        name = clips[k].encode() if k < len(clips) else b''
        out += name[:11].ljust(12, b'\0')
    flt = list(d['sun']) + list(d['wind']) + list(d['rest'])
    for p in d['relief']:
        flt += p
    flt += [d['bird_scale'], d['clip_fps']]
    out += struct.pack('>%df' % len(flt), *flt)
    for f in d['frames']:
        v = f['p'] + f['q'] + f['e'] + f['a'] + [f['fov'], f['cf'], float(f['c'])] + [f['env'][k] for k in ENV]
        out += struct.pack('>23f', *v)
    while len(out) % 16:
        out += b'\0'
    open(dst, 'wb').write(out)
    print('track2bin: %d frames, %d bytes -> %s' % (len(d['frames']), len(out), dst))


if __name__ == '__main__':
    main()
