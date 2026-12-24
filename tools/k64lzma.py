#!/usr/bin/env python3
"""kestrel64-sdk LZMA packer: raw LZMA1 block for k64_lzma_decode (src/rt/lzma.c).

    import k64lzma; k64lzma.pack(bytes) -> bytes      (no header: the caller keeps raw and packed sizes)

lc=0 lp=0 pb=2 (the decoder's fixed model), match finder bt4 with the longest nice length; liblzma's raw
LZMA1 filter (python lzma module). The stream starts with a 0 byte and ends with the end-of-payload marker the
decoder never reads (it stops at raw_size)."""
import lzma

FILTERS_DICT = 1 << 20


def pack(data, dict_size=FILTERS_DICT):
    f = [{'id': lzma.FILTER_LZMA1, 'preset': 9 | lzma.PRESET_EXTREME, 'lc': 0, 'lp': 0, 'pb': 2,
          'dict_size': max(4096, dict_size), 'nice_len': 273, 'mf': lzma.MF_BT4}]
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=f)


def unpack(z, raw_size, dict_size=FILTERS_DICT):
    f = [{'id': lzma.FILTER_LZMA1, 'lc': 0, 'lp': 0, 'pb': 2, 'dict_size': max(4096, dict_size)}]
    return lzma.decompress(z, format=lzma.FORMAT_RAW, filters=f)[:raw_size]
