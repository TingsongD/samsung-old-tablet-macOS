#!/usr/bin/env python3
"""Runs functions of a real macOS 27.3 shared cache on an emulated Cortex-A76, which has no pointer authentication.

  apple_code_test.py ORIGINAL_CACHE [REWRITTEN_CACHE]

Three runs: the original cache as it is (has to die), the original cache with the trap handler, and the cache
nopac_cache.py rewrote, also with the handler for what has no one-for-one replacement. Needs qemu-user and
aarch64-linux-gnu-gcc. pyliblzfse is optional (LZFSE test). Expected values come from Python and the C library of this
host, and from arithmetic; none come from Apple's code.
"""
import hashlib
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import nopac_cache

WANTED = {
    '/usr/lib/system/libsystem_platform.dylib': ['__platform_strlen', '__platform_memcmp', '__platform_memmove'],
    '/usr/lib/system/libsystem_c.dylib': ['_qsort'],
    '/usr/lib/system/libcommonCrypto.dylib': ['_CC_SHA256', '_CC_SHA512'],
    '/usr/lib/system/libsystem_kernel.dylib': ['_mach_vm_map', '_vm_page_size', '_vm_page_mask', '_vm_page_shift'],
    '/usr/lib/libz.1.dylib': ['_crc32', '_adler32'],
    '/usr/lib/system/libsystem_m.dylib': ['_sin', '_cos', '_exp', '_log', '_tgamma', '_cbrt'],
    'libvMisc.dylib': ['_vvsin', '_vvexp', '_vvsinf'],
    'libBLAS.dylib': ['_cblas_zdotu_sub'],
    '/usr/lib/libicucore.A.dylib': ['_u_toupper'],
    '/usr/lib/libcompression.dylib': ['_compression_decode_buffer', '_compression_decode_scratch_buffer_size'],
}


def uleb(data, at):
    value = shift = 0
    while True:
        byte = data[at]
        at += 1
        value |= (byte & 0x7f) << shift
        shift += 7
        if byte < 0x80:
            return value, at


def exports(cache, address):
    """Name -> address of the plain exports of one image (LC_DYLD_EXPORTS_TRIE or LC_DYLD_INFO)."""
    count, size = struct.unpack_from('<II', cache.read(address, 32), 16)
    header, at, trie, linkedit = cache.read(address, 32 + size), 32, None, None
    for _ in range(count):
        command, length = struct.unpack_from('<II', header, at)
        if command == 0x80000033:
            trie = struct.unpack_from('<II', header, at + 8)
        elif command in (0x22, 0x80000022):
            trie = struct.unpack_from('<II', header, at + 40)
        elif command == 0x19 and header[at + 8:at + 24].rstrip(b'\0') == b'__LINKEDIT':
            linkedit = struct.unpack_from('<QQQ', header, at + 24)
        at += length
    data, out, stack = cache.read(linkedit[0] + trie[0] - linkedit[2], trie[1]), {}, [(0, b'')]
    while stack:
        at, name = stack.pop()
        size, at = uleb(data, at)
        if size:
            flags, value = uleb(data, at)
            if not flags & 0x18:                        # neither a re-export nor a resolver
                out[name.decode()] = address + uleb(data, value)[0]
        at += size
        children, at = data[at], at + 1
        for _ in range(children):
            end = data.index(0, at)
            child, following = uleb(data, end + 1)
            stack.append((child, name + data[at:end]))
            at = following
    return out


def close(a, b, digits):
    return a == b or abs(a - b) <= digits * math.ulp(b)


def single(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def check(output, text):
    """Test name -> True, or what is wrong."""
    good, lines = {}, {}
    for line in output.splitlines():
        if not line.startswith('#'):
            lines.setdefault(line.split()[0], []).append(line.split()[1:])
    x, numbers = 1, []
    for _ in range(5000):
        x = (x * 1103515245 + 12345) & 0xffffffff
        numbers.append(x - (x >> 31 << 32))
    a = [complex((k * 7 % 23) - 11, ((k + 1) * 7 % 23) - 11) for k in range(0, 66, 2)]
    b = [complex((k * 5 % 19) - 9, ((k + 1) * 5 % 19) - 9) for k in range(0, 66, 2)]
    dot = sum(p * q for p, q in zip(a, b))
    simple = {
        'string': [['65534', '0', '1']],
        'qsort': [[struct.pack('<5000i', *sorted(numbers)).hex()]],
        'sha256': [[hashlib.sha256(text).hexdigest()]],
        'sha512': [[hashlib.sha512(text).hexdigest()]],
        'zlib': [['%x' % zlib.crc32(text), '%x' % zlib.adler32(text)]],
        'zdotu': [['%g' % dot.real, '%g' % dot.imag]],
        'icu': [['41', '391', '1040f']],
        'unpack': [['zlib', '100000', 'same'], ['lzfse', '100000', 'same']],
    }
    for name, expected in simple.items():
        good[name] = lines.get(name) == expected or f'got {str(lines.get(name))[:90]}'
    functions = {'sin': math.sin, 'cos': math.cos, 'exp': math.exp, 'log': math.log, 'tgamma': math.gamma, 'cbrt': math.cbrt}
    rows = lines.get('math', [])
    try:
        good['math'] = len(rows) == 30 and all(close(float.fromhex(r), functions[f](float.fromhex(v)), 8 if f == 'tgamma' else 1) for f, v, r in rows)
        rows = [[float.fromhex(v) for v in row] for row in lines.get('vforce', [])]
        good['vforce'] = len(rows) == 37 and all(close(s, math.sin(v), 4) and close(e, math.exp(v), 4) and
                                                 abs(sf - math.sin(vf)) <= 4 * 2 ** -24 for v, s, e, vf, sf in rows)
    except ValueError:
        good.setdefault('math', False)
        good['vforce'] = False
    return good


def main():
    original = sys.argv[1]
    rewritten = sys.argv[2] if len(sys.argv) > 2 else None
    cache = nopac_cache.Cache(original)
    images = {name: address for address, name in cache.images()}
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        with open(folder / 'symbols', 'w') as file:
            for image, names in WANTED.items():
                path = image if image in images else next(name for name in images if name.endswith('/' + image))
                table = exports(cache, images[path])
                for name in names:
                    file.write(f'{name} {table[name]:x}\n')
        with open(folder / 'system', 'w') as file:
            for name, address in images.items():
                if name.startswith('/usr/lib/system/'):
                    count, size = struct.unpack_from('<II', cache.read(address, 32), 16)
                    for start, end, _ in nopac_cache.sections(cache.read(address, 32 + size), count)[0]:
                        file.write(f'{start:x} {end:x}\n')
        text = random.Random(27).choices(b'macOS on a Galaxy Tab S7+ ', k=100000)
        text = bytes(text)
        (folder / 'text').write_bytes(text)
        packer = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = packer.compress(text) + packer.flush()
        try:
            import liblzfse
            lzfse = liblzfse.compress(text)
        except ImportError:
            lzfse = b''
        (folder / 'packed').write_bytes(packed + lzfse)
        program = folder / 'apple_code_test'
        subprocess.run(['aarch64-linux-gnu-gcc', '-O2', '-static', '-Wall', '-Wextra', '-march=armv8.2-a+fp16', '-o', program,
                        nopac_cache.HERE / 'apple_code_test.c'], check=True)
        runs = [('original cache, no handler', original, 'none'), ('original cache, trap handler', original, 'handler')]
        if rewritten:
            runs.append(('rewritten cache, trap handler', rewritten, 'handler'))

        def execute(run):
            title, path, mode = run
            names = folder / f'{mode}-{abs(hash(path))}'
            names.write_text(''.join(f + '\n' for f in nopac_cache.Cache(path).files if not f.endswith('linkedit')))
            return subprocess.run(['qemu-aarch64', '-cpu', 'cortex-a76', program, names, folder / 'symbols', folder / 'system', mode, folder / 'text', folder / 'packed',
                                   str(len(packed))], capture_output=True, text=True, timeout=300)

        failed = 0
        with ThreadPoolExecutor(3) as pool:
            for (title, _, mode), result in zip(runs, pool.map(execute, runs)):
                print(f'== {title}')
                if result.returncode:
                    print(f'   exit {result.returncode}: {result.stderr[-300:]}')
                good = check(result.stdout, text)
                notes = {line.split()[0][1:]: line.split(' ', 1)[1] for line in result.stdout.splitlines() if line.startswith('#')}
                for name, verdict in good.items():
                    killed = f'{name} KILLED by signal 4' in result.stdout
                    print(f'   {name:8} {"right" if verdict is True else "illegal instruction" if killed else f"WRONG {verdict}"}   {notes.get(name, "")}')
                    failed += (not killed and verdict is not True) if mode == 'none' else verdict is not True
        sys.exit(failed != 0)


if __name__ == '__main__':
    main()
