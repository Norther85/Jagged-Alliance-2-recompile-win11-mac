#!/usr/bin/env python3
"""Put every module Jagged Alliance 2 runs at its fixed VA, in work/rebased/.

ja2.exe (Sir-Tech Canada / Strategy First, v1.12 "Build 04.12.02", GOG build
4, linked 2002-12-13, MSVC with a static CRT, DirectDraw) is the only lifted
module, and it stays at its linked base, 0x00400000, so nothing is relocated.
The step is kept (and named) as in the Commandos and Desperados projects: it is
where byte patches go, and catalog.py and run_lift.py read MODULES from here.
Its other DLLs are the game's own (mss32.dll, Smackw32.dll) and Windows' own
(ddraw.dll through native32's wrapper): the 32-bit host loads them natively.
The image written here is also what the installed host maps at run time
(build.ps1 copies it beside the game as ja2.recomp.img).

    py -3 tools/rebase.py            # game/ -> work/rebased/
"""
import hashlib
import os
import sys
import pefile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# module -> base. Keep in step with src/runtime/host.c.
MODULES = {
    'ja2.exe': 0x00400000,   # linked base: unchanged
}
# The exe this project was made with: the GOG release of Jagged Alliance 2
# (game id 1207658696), ja2.exe linked 2002-12-13, SHA-256 below. Other
# versions need host.c checked.
KNOWN = {'ja2.exe': '414de4a372ab36e3aa716136a1f40be93a4c126ab9f326cf3d4df33ca0a312fe'}
# Byte patches applied to the images, before lifting: (module, VA, the
# original bytes, the new ones). Each is checked against the original.
PATCHES = []


def rebase(raw, base):
    """The file's bytes with every HIGHLOW fixup applied for `base`."""
    pe = pefile.PE(data=raw)
    data = bytearray(pe.__data__)
    delta = (base - pe.OPTIONAL_HEADER.ImageBase) & 0xFFFFFFFF
    if delta:
        if not hasattr(pe, 'DIRECTORY_ENTRY_BASERELOC'):
            sys.exit('no relocations, cannot move to 0x%08X' % base)
        for blk in pe.DIRECTORY_ENTRY_BASERELOC:
            for e in blk.entries:
                if e.type == 3:                         # IMAGE_REL_BASED_HIGHLOW
                    off = pe.get_offset_from_rva(e.rva)
                    v = int.from_bytes(data[off:off + 4], 'little')
                    data[off:off + 4] = ((v + delta) & 0xFFFFFFFF).to_bytes(4, 'little')
                elif e.type != 0:
                    sys.exit('relocation type %d not handled' % e.type)
        off = pe.OPTIONAL_HEADER.get_file_offset() + 28  # ImageBase
        data[off:off + 4] = base.to_bytes(4, 'little')
    return bytes(data)


def find(game, name):
    for f in os.listdir(game):
        if f.lower() == name.lower():
            return os.path.join(game, f)
    sys.exit('%s not found in %s' % (name, game))


def main():
    game = os.environ.get('JA2_GAME') or os.path.join(ROOT, 'game')
    out = os.path.join(ROOT, 'work', 'rebased')
    os.makedirs(out, exist_ok=True)
    for name, base in MODULES.items():
        src = find(game, name)
        # An installed recomp: the original exe is kept beside it (build.ps1).
        orig = os.path.join(game, os.path.splitext(name)[0] + '.original.exe')
        if os.path.exists(orig):
            src = orig
        raw = open(src, 'rb').read()
        digest = hashlib.sha256(raw).hexdigest()
        if KNOWN.get(name) and digest != KNOWN[name]:
            print('warning: %s is not the known retail exe (sha256 %s); addresses may differ' % (name, digest))
        img = bytearray(rebase(raw, base))
        pe = pefile.PE(data=bytes(img))
        for mod, va, old, new in PATCHES:
            if mod != name:
                continue
            off = pe.get_offset_from_rva(va - base)
            if img[off:off + len(old)] != old:
                sys.exit('%s 0x%08X: expected %s, found %s' % (mod, va, old.hex(), img[off:off + len(old)].hex()))
            img[off:off + len(new)] = new
        open(os.path.join(out, name), 'wb').write(img)
        size = pefile.PE(data=bytes(img)).OPTIONAL_HEADER.SizeOfImage
        print('%-14s 0x%08X-0x%08X' % (name, base, base + size))


if __name__ == '__main__':
    main()
