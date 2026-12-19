"""Host regressions using the production C modules and synthetic inputs (no game required)."""
import argparse
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def write_arc(path, parts):
    path.parent.mkdir(parents=True, exist_ok=True)
    header = b'ARC\0' + struct.pack('<HHI', 1, len(parts), 0)
    table, data = [], bytearray()
    offset = len(header) + 80 * len(parts)
    for name, value in parts.items():
        table.append(struct.pack('<64sIIII', name.encode(), 1, len(value), len(value), offset + len(data)))
        data.extend(value)
    path.write_bytes(header + b''.join(table) + data)


def read_arc(path):
    buf = path.read_bytes()
    assert buf.startswith(b'ARC\0')
    parts = {}
    for i in range(struct.unpack_from('<H', buf, 6)[0]):
        name, _, size, _, off = struct.unpack_from('<64sIIII', buf, 12 + i * 80)
        parts[name.split(b'\0', 1)[0].decode()] = buf[off:off + size]
    return parts


def archive_fixture(work, run, normal, no_partial, no_cache):
    cwd = work / 'romfs'
    legacy = cwd / 'old/nativeNX/mesh/legacy.arc'
    write_arc(cwd / 'base/nativeNX/mesh/legacy.arc', {'a': b'a', 'b': b'b'})
    write_arc(legacy, {'a': b'X'})
    write_arc(cwd / 'base/nativeNX/mesh/mixed.arc', {'a': b'a', 'b': b'b', 'c': b'c', 'd': b'd'})
    write_arc(cwd / 'new/nativeNX/mesh/mixed.arc', {'a': b'1', 'b': b'b', 'c': b'c', 'd': b'd'})
    write_arc(cwd / 'new/nativeNX/added.arc', {'x': b'Y'})
    # Create z first and A second: the loader, not directory iteration, decides priority.
    write_arc(cwd / 'new/nativeNX/partial/z/mesh/mixed.arc', {'b': b'3', 'c': b'4'})
    write_arc(cwd / 'new/nativeNX/partial/A/mesh/mixed.arc', {'b': b'2'})
    write_arc(cwd / 'new/nativeNX/partial/A/missing.arc', {'a': b'?'})
    damaged = cwd / 'new/nativeNX/partial/ZZ/mesh/mixed.arc'
    damaged.parent.mkdir(parents=True)
    damaged.write_bytes(b'not an archive')
    write_arc(cwd / 'last/nativeNX/partial/Only/mesh/mixed.arc', {'d': b'5'})

    def launch(exe=normal, delegated=False):
        proc = run(exe, cwd, env={'MHGU_FORGE_PARTIAL': '1' if delegated else ''}, echo=False)
        return dict(row.split('\t', 1) for row in proc.stdout.splitlines()), proc.stderr

    def check(rows, legacy_a=b'X', partial=True):
        assert read_arc(cwd / rows['mesh/legacy.arc']) == {'a': legacy_a, 'b': b'b'}, rows
        assert read_arc(cwd / rows['mesh/mixed.arc']) == dict(a=b'1', b=b'3' if partial else b'b',
                                                           c=b'4' if partial else b'c', d=b'5' if partial else b'd'), rows
        assert read_arc(cwd / rows['added.arc']) == {'x': b'Y'} and rows['missing.arc'] == '-'
        assert (rows['partial/A/mesh/mixed.arc'] == '-') == partial and rows['skip'] == str(int(partial)), rows

    rows, log = launch()
    check(rows)
    output = cwd / rows['mesh/legacy.arc']
    persistent = cwd / 'cache/arccheck-relink-v1.bin'
    assert '0 cached hit(s)' in log and persistent.is_file() and 'partial/ZZ: 0 archive(s) merged, 1 ignored' in log
    rows, log = launch()
    check(rows)
    assert '2 cached hit(s)' in log
    # Break both cache files; the real sources must still load with the same contents.
    persistent.write_bytes(b'RLARC01\0' + b'broken-record-and-tail' * 2)
    output.write_bytes(b'broken-cache')
    rows, log = launch()
    check(rows)
    assert '0 cached hit(s)' in log
    atime, mtime = legacy.stat().st_atime_ns, legacy.stat().st_mtime_ns
    size = legacy.stat().st_size
    replacement = legacy.with_name('same-size.arc')
    write_arc(replacement, {'a': b'Z'})
    os.utime(replacement, ns=(atime, mtime))
    replacement.replace(legacy)
    assert legacy.stat().st_mtime_ns == mtime and legacy.stat().st_size == size
    rows, log = launch()
    check(rows, b'Z')
    assert '1 cached hit(s)' in log and cwd / rows['mesh/legacy.arc'] != output
    check(launch(no_partial)[0], b'Z', partial=False)
    check(launch(delegated=True)[0], b'Z', partial=False)
    persistent.unlink()
    rows, log = launch(no_cache)
    check(rows, b'Z')
    assert 'cached hit(s)' not in log and not persistent.exists()
    write_arc(legacy, {'x': b'Z'})  # same size and file name, now a full replacement (no shared members)
    rows, log = launch()
    assert read_arc(cwd / rows['mesh/legacy.arc']) == {'x': b'Z'} and '0 cached hit(s)' in log
    print('PASS: RomFS old and grouped Partial ARC, layer order, invalid packages, cold/warm cache, invalidation and independent opt-outs')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = ap.parse_args()
    windows = os.name == 'nt'
    with tempfile.TemporaryDirectory(prefix='mhgu-mod-compat-') as temp:
        work = Path(temp)

        def build(name, sources, off=()):
            exe = work / (name + ('.exe' if windows else ''))
            cc = shlex.split(args.cc)
            flags = ['-std=gnu17', '-O2', '-ffunction-sections', '-fdata-sections', '-fno-strict-aliasing',
                     '-D_FILE_OFFSET_BITS=64', '-I' + str(ROOT / 'runtime')]
            if windows:
                flags += ['-fuse-ld=lld', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX']
            cmd = cc + flags + ['-DMHGU_NO_' + s for s in off] + [str(ROOT / s) for s in sources + ['runtime/log.c']]
            p = subprocess.run(cmd + ['-Wl,--gc-sections', '-lpthread', '-lm', '-o', str(exe)], cwd=work,
                               capture_output=True, text=True, errors='replace', timeout=120)
            if p.returncode:
                print(p.stdout + p.stderr)
                p.check_returncode()
            return exe

        def run(exe, cwd=work, env=None, code=0, echo=True):
            p = subprocess.run([str(exe)], cwd=cwd, env={**os.environ, **(env or {})},
                               capture_output=True, text=True, errors='replace', timeout=15)
            if echo or p.returncode != code:
                print(p.stdout, end='')
            assert p.returncode == code, (exe.name, p.returncode, p.stderr)
            return p

        arcs = ['tests/mods/test_romfs_arcs.c', 'runtime/romfs.c', 'runtime/arcmerge.c']
        cache, partial = ['runtime/arc_check_cache.c'], ['runtime/romfs_partial.c']
        archive_fixture(work, run, build('arcs', arcs + cache + partial),
                        build('no-partial', arcs + cache, ('PARTIAL_ARC',)),
                        build('no-cache', arcs + partial, ('ARC_CHECK_CACHE',)))
        for off in ((), ('SAVE_RENAME',)):
            slot = work / ('save-on' if not off else 'save-off')
            slot.mkdir()
            run(build(slot.name, ['tests/mods/test_save_rename.c'], off), slot)
        for off in ((), ('LEGACY_NRO_BASE',)):
            slot = work / ('legacy-nro-off' if off else 'legacy-nro')
            slot.mkdir()
            run(build(slot.name, ['tests/mods/test_forge_legacy_nro.c'], off), slot)
        hooks = ['tests/mods/test_interp_hooks.c', 'runtime/dispatch.c', 'runtime/interp.c',
                 'runtime/jit_mem.c', 'runtime/neon.c', 'runtime/simd_int.c']
        for off in ((), ('INTERP_HOOK_ROUTING',)):
            exe = build('hooks' if not off else 'no-hook-routing', hooks, off)
            for value in ('0', '1'):
                r = run(exe, env={'MHGU_JIT': value})
                assert 'JIT ' + ('on' if value == '1' else 'off') in r.stderr, r.stderr
        nv = ['tests/mods/test_cmd_overflow.c', 'runtime/nvn/nvn_args.c']
        run(build('cmd-memory', nv + ['runtime/nvn/cmd_overflow.c']))
        run(build('no-cmd-overflow', nv, ('NVNCMD_OVERFLOW',)), code=77)
        print('PASS: NVN opt-out preserves the no-extra-memory fallback')
        cheats = ['tests/test_cheats.c', 'tests/host_stubs.c', 'runtime/cheats.c']
        for off in ((), ('CHEAT_OVERLAP',)):
            r = run(build('cheats' if not off else 'no-overlap-log', cheats, off))
            warnings = [s for s in r.stderr.splitlines() if 'code overlap:' in s]
            assert len(warnings) == (0 if off else 1), r.stderr
            if warnings:
                assert 'main+0x100' in warnings[0], warnings
        print('PASS: one warning per cheat pair, identical and disjoint writes not reported, opt-out leaves cheats intact')


if __name__ == '__main__':
    main()
