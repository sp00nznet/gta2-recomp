#!/usr/bin/env python3
"""Unpack, catalog and lift GTA2 with pcrecomp -- no IDA, no commercial tools.

    py -3 tools/lift.py <GTA2 install dir>

1. gta2.exe is wrapped by TAC; pcrecomp's emu_unpack.py emulates the wrapper's
   loader under Unicorn (nothing is launched) and writes work/gta2_unpacked.exe.
2. Each module (the exe, Dmavideo.dll, d3ddll.dll) is catalogued with
   disasm32 into work/<name>.functions.json and lifted with drive32 into
   src/recomp/gen/<name>/, and one dispatch table is written over all of them.
tools/seeds_<module>.json names functions the scans miss (found by running).
PCRECOMP points at a pcrecomp checkout (default ../pcrecomp-gta2, ../pcrecomp-gta, ../pcrecomp).
"""
import json, os, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCR = os.environ.get('PCRECOMP') or next(p for p in (os.path.join(ROOT, '..', d) for d in ('pcrecomp-gta2', 'pcrecomp-gta', 'pcrecomp'))
                                         if os.path.isdir(os.path.join(p, 'tools', 'lift')))
TOOLS = os.path.join(PCR, 'tools')
sys.path[:0] = [os.path.join(TOOLS, 'lift'), os.path.join(TOOLS, 'pe')]
from drive32 import lift_image  # noqa: E402

WORK = os.path.join(ROOT, 'work')
OUT = os.path.join(ROOT, 'src', 'recomp', 'gen')


def run(cmd):
    if subprocess.run([sys.executable] + cmd).returncode:
        sys.exit('failed: ' + ' '.join(cmd))


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    game = sys.argv[1]
    os.makedirs(WORK, exist_ok=True)
    exe = os.path.join(WORK, 'gta2_unpacked.exe')
    if not os.path.exists(exe):
        # 0x5F8000: the top of the code section; the OEP is below it
        run([os.path.join(TOOLS, 'drm', 'emu_unpack.py'), os.path.join(game, 'gta2.exe'), exe, '--stub-low', '0x5f8000'])
    mods = [exe, os.path.join(game, 'Dmavideo.dll'), os.path.join(game, 'd3ddll.dll')]
    entries = []
    for m in mods:
        t0 = time.time()
        stem = os.path.splitext(os.path.basename(m))[0].lower()
        cat = os.path.join(WORK, stem + '.functions.json')
        if not os.path.exists(cat):
            seeds = os.path.join(ROOT, 'tools', 'seeds_%s.json' % stem.split('_')[0])
            run([os.path.join(TOOLS, 'disasm', 'disasm32.py'), m, '-o', cat] +
                (['--seed-functions', seeds] if os.path.exists(seeds) else []))
        st, ent = lift_image(m, cat, os.path.join(OUT, stem))
        entries += ent
        print('  %s: %d entries, %d errors, %.0fs' % (stem, len(ent), st['errors'], time.time() - t0))
    entries = sorted(set(entries))
    with open(os.path.join(OUT, 'recomp_funcs.h'), 'w', newline='\n') as f:
        f.write('#pragma once\n#include <stdint.h>\n' + ''.join('void sub_%08X(void);\n' % a for a in entries))
    with open(os.path.join(OUT, 'recomp_dispatch.c'), 'w', newline='\n') as f:
        f.write('#include "recomp_types.h"\n#include "recomp_funcs.h"\n\n'
                'const recomp_dispatch_entry_t recomp_dispatch_table[] = {\n'
                + ''.join('    { 0x%08Xu, sub_%08X },\n' % (a, a) for a in entries)
                + '};\nconst uint32_t recomp_dispatch_count = %d;\n' % len(entries))
    print('%d entries in the dispatch table' % len(entries))


if __name__ == '__main__':
    main()
