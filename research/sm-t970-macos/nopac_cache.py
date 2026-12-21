#!/usr/bin/env python3
"""Finds, and optionally removes, the instructions in macOS code that an SM8250 cannot run (nopac_isa.h).

  nopac_cache.py scan PATH...            Mach-O files, folders, decompressed kernel collections, or a dyld_shared_cache_arm64e
                                         with its subcaches next to it
  nopac_cache.py rewrite CACHE FOLDER    copy the cache to FOLDER with every one-for-one replacement made

Only instruction sections are touched, without the ranges LC_DATA_IN_CODE marks as data. In a rewritten cache the page
hashes in each file's CodeDirectory are recomputed, so its code signature is consistent again but its CDHash is new: a
system that boots it needs those CDHashes in its trust cache. The new CDHashes are printed.

Apple's files are inputs only. Nothing here may be committed or passed on with them. Python 3.9+ and a C compiler (CC).
"""
import argparse
import bisect
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
CACHE = 'dyld_shared_cache_arm64e'
SEGMENT_64, DATA_IN_CODE, FILESET_ENTRY = 0x19, 0x29, 0x80000035
INSTRUCTIONS = 0x80000400                       # S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS
ZEROFILL = (0x1, 0xc, 0x12)
ARM64, ARM64E = 0x0100000c, 2


def subtract(ranges, holes):
    """[start, end) ranges without the holes, which are widened to whole instructions."""
    holes = sorted((a & ~3, (b + 3) & ~3) for a, b in holes)
    for start, end in ranges:
        for a, b in holes:
            if b <= start or a >= end:
                continue
            if a > start:
                yield start, a
            start = max(start, b)
        if start < end:
            yield start, end


def sections(header, count):
    """Code sections, __TEXT address, __LINKEDIT (address, file offset) and LC_DATA_IN_CODE of a mach_header_64."""
    code, text, linkedit, data, at = [], None, None, None, 32
    for _ in range(count):
        command, size = struct.unpack_from('<II', header, at)
        if command == SEGMENT_64:
            name = header[at + 8:at + 24].rstrip(b'\0')
            address, _, offset = struct.unpack_from('<3Q', header, at + 24)
            if name == b'__TEXT':
                text = address
            elif name == b'__LINKEDIT':
                linkedit = address, offset
            for k in range(struct.unpack_from('<I', header, at + 64)[0]):
                start, length, offset = struct.unpack_from('<QQI', header, at + 72 + 80 * k + 32)
                flags = struct.unpack_from('<I', header, at + 72 + 80 * k + 64)[0]
                if flags & INSTRUCTIONS and flags & 0xff not in ZEROFILL and length:
                    code.append((start, start + length, offset))
        elif command == DATA_IN_CODE:
            data = struct.unpack_from('<II', header, at + 8)
        at += size
    return code, text, linkedit, data


def data_ranges(table, text):
    for at in range(0, len(table) - 7, 8):
        offset, length, _ = struct.unpack_from('<IHH', table, at)
        yield text + offset, text + offset + length


def kernel_ranges(file, count):
    """The same for a kernel collection, tagged with each kernel extension's bundle identifier."""
    file.seek(0)
    header, at, out = file.read(1 << 20), 32, []
    for _ in range(count):
        command, size = struct.unpack_from('<II', header, at)
        if command == FILESET_ENTRY:
            offset, name = struct.unpack_from('<QI', header, at + 16)
            file.seek(offset)
            entry = file.read(32)
            entry += file.read(struct.unpack_from('<I', entry, 20)[0])
            tag = header[at + name:header.index(0, at + name)].decode()
            out += [(place, end - start, tag) for start, end, place in sections(entry, struct.unpack_from('<I', entry, 16)[0])[0]]
        at += size
    return out


def macho_ranges(path):
    """(offset, length, tag) of the code in the arm64e slice of a Mach-O file, or in its arm64 slice if it has no arm64e one."""
    with open(path, 'rb') as file:
        head = file.read(4096)
        if head[:4] == b'\xcf\xfa\xed\xfe' and struct.unpack_from('<I', head, 12)[0] == 12:      # MH_FILESET
            return kernel_ranges(file, struct.unpack_from('<I', head, 16)[0])
        if len(head) < 32:
            return []
        slices = []
        if head[:4] in (b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'):
            wide = head[3] == 0xbf
            for k in range(struct.unpack_from('>I', head, 4)[0] if head[4:7] == b'\0\0\0' and head[7] < 32 else 0):
                cpu, subtype, offset, size = struct.unpack_from('>IIQQ' if wide else '>IIII', head, 8 + k * (32 if wide else 20))
                if cpu == ARM64:
                    slices.append((subtype & 0xff == ARM64E, offset, size))
        elif head[:4] == b'\xcf\xfa\xed\xfe':
            slices.append((True, 0, os.path.getsize(path)))
        if not slices:
            return []
        _, base, _ = max(slices)
        file.seek(base)
        header = file.read(32)
        if header[:4] != b'\xcf\xfa\xed\xfe' or struct.unpack_from('<I', header, 4)[0] != ARM64:
            return []
        subtype, (count, size) = header[8], struct.unpack_from('<II', header, 16)
        code, text, _, data = sections(header + file.read(size), count)
        holes = []
        if data and text is not None:
            file.seek(base + data[0])
            holes = list(data_ranges(file.read(data[1]), text))
    tag = f'{path}|{"arm64e" if subtype == ARM64E else "arm64"}'.replace(' ', '_')
    return [(base + offset + a - start, b - a, tag) for start, end, offset in code for a, b in subtract([(start, end)], holes)]


class Cache:
    def __init__(self, path):
        folder, name = os.path.split(os.path.abspath(path))
        self.files = [os.path.join(folder, name)]
        self.files += sorted(os.path.join(folder, f) for f in os.listdir(folder) if f.startswith(name + '.')
                             and not f.endswith(('.map', '.atlas', '.symbols')))
        self.maps, self.handles = [], [open(f, 'rb') for f in self.files]
        for index, handle in enumerate(self.handles):
            head = handle.read(0x4000)
            if head[:7] != b'dyld_v1':
                raise SystemExit(f'{self.files[index]}: not a dyld shared cache')
            offset, count = struct.unpack_from('<II', head, 0x10)
            for k in range(count):
                address, size, at, protection, _ = struct.unpack_from('<3Q2I', head, offset + 32 * k)
                self.maps.append((address, size, index, at, protection))
        self.maps.sort()
        self.starts = [m[0] for m in self.maps]

    def locate(self, address):
        index = bisect.bisect_right(self.starts, address) - 1
        if index < 0 or address >= self.maps[index][0] + self.maps[index][1]:
            raise ValueError(f'{address:#x} is not in the cache')
        start, size, file, offset, _ = self.maps[index]
        return file, offset + address - start, start + size - address

    def read(self, address, size):
        out = b''
        while size:
            file, offset, room = self.locate(address)
            self.handles[file].seek(offset)
            part = self.handles[file].read(min(size, room))
            out, address, size = out + part, address + len(part), size - len(part)
        return out

    def images(self):
        head = self.read(self.starts[0], 0x200)
        offset, count = struct.unpack_from('<II', head, 0x1c0)
        table = self.read(self.starts[0] + offset, 32 * count)
        for k in range(count):
            address, _, _, name, _ = struct.unpack_from('<QQQII', table, 32 * k)
            yield address, self.read(self.starts[0] + name, 256).split(b'\0')[0].decode()

    def ranges(self):
        """Per file: (offset, length, install name) of every image's code, and of the subcaches that hold only stubs."""
        out = defaultdict(list)
        for address, name in self.images():
            count, size = struct.unpack_from('<II', self.read(address, 32), 16)
            code, text, linkedit, data = sections(self.read(address, 32 + size), count)
            holes = list(data_ranges(self.read(linkedit[0] + data[0] - linkedit[1], data[1]), text)) if data and data[1] and linkedit else []
            for a, b in subtract([(a, b) for a, b, _ in code], holes):
                file, offset, _ = self.locate(a)
                out[file].append((offset, b - a, name.replace(' ', '_')))
        for address, size, file, offset, protection in self.maps:
            # File 0 is executable too, but holds the tables of the whole cache. The header fills a stub file's first page.
            if protection & 4 and file not in out and file > 0 and size > 0x4000 and offset == 0:
                out[file].append((0x4000, size - 0x4000, '(stubs_between_subcaches)'))
        return out


def build_helper(folder):
    helper = os.path.join(folder, 'nopac_words')
    subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-o', helper, str(HERE / 'nopac_words.c')], check=True)
    return helper, subprocess.run([helper], capture_output=True, text=True, check=True).stdout.split('\n')[:-1]


def count(helper, path, ranges, *options):
    text = ''.join(f'{offset} {length} {tag}\n' for offset, length, tag in ranges)
    result = subprocess.run([helper, path, *options], input=text, capture_output=True, text=True, check=True).stdout
    out = {}
    for line in result.splitlines():
        tag, *numbers = line.split()
        out[tag] = [a + int(b) for a, b in zip(out.get(tag, [0] * len(numbers)), numbers)]
    return out


def merge(results):
    total = {}
    for result in results:
        for tag, numbers in result.items():
            total[tag] = [a + b for a, b in zip(total.get(tag, [0] * len(numbers)), numbers)]
    return total


def report(title, classes, per):
    if not per:
        return
    total = [sum(column) for column in zip(*per.values())]
    print(f'{title}: {len(per)} images, {total[0]:,} instructions, {total[0] - total[2]:,} an SM8250 lacks, {total[1]:,} of them without a '
          'one-for-one replacement')
    for index, name in enumerate(classes[1:], 3):
        if total[index]:
            top = sorted(((v[index], k) for k, v in per.items() if v[index]), reverse=True)
            print(f'  {name:16} {total[index]:>12,} in {len(top):>5} images   ' +
                  ', '.join(f'{os.path.basename(k)} {n:,}' for n, k in top[:4]))


def rehash(path):
    """Recomputes the page hashes of the CodeDirectories a dyld cache file carries. Returns its CDHash."""
    with open(path, 'r+b') as file:
        file.seek(0x28)
        start, size = struct.unpack('<QQ', file.read(16))
        file.seek(start)
        blob = bytearray(file.read(size))
        cdhash = None
        for k in range(struct.unpack_from('>I', blob, 8)[0]):
            kind, at = struct.unpack_from('>II', blob, 12 + 8 * k)
            if struct.unpack_from('>I', blob, at)[0] != 0xfade0c02:
                continue
            length, _, _, hashes, _, _, pages, limit = struct.unpack_from('>8I', blob, at + 4)
            hash_size, hash_type, _, shift = struct.unpack_from('4B', blob, at + 36)
            if hash_type != 2 or hash_size != 32:
                raise SystemExit(f'{path}: CodeDirectory hash type {hash_type} is not SHA-256')
            for page in range(pages):
                file.seek(page << shift)
                data = file.read(min(1 << shift, limit - (page << shift)))
                blob[at + hashes + 32 * page:at + hashes + 32 * page + 32] = hashlib.sha256(data).digest()
            cdhash = cdhash or hashlib.sha256(blob[at:at + length]).hexdigest()[:40]
        file.seek(start)
        file.write(blob)
    return cdhash


def scan(paths, helper, classes, as_json):
    caches, files = [], []
    for path in paths:
        if os.path.isdir(path):
            for folder, _, names in os.walk(path):
                for name in names:
                    full = os.path.join(folder, name)
                    if name == CACHE:
                        caches.append(full)
                    elif not name.startswith(CACHE) and not os.path.islink(full):
                        files.append(full)
        else:
            (caches if os.path.basename(path) == CACHE else files).append(path)
    results = {}
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for path in caches:
            cache = Cache(path)
            results[path] = merge(pool.map(lambda job: count(helper, cache.files[job[0]], job[1]), cache.ranges().items()))
        jobs = [(path, ranges) for path, ranges in zip(files, pool.map(macho_ranges, files)) if ranges]
        results[files[0] if len(files) == 1 else 'Mach-O files'] = merge(pool.map(lambda job: count(helper, *job), jobs))
    for title, per in results.items():
        report(title, classes, per)
    if as_json:
        Path(as_json).write_text(json.dumps({'columns': ['instructions', 'no replacement', *classes], 'images': results}))


def rewrite(path, folder, helper, classes):
    cache = Cache(path)
    os.makedirs(folder, exist_ok=True)
    ranges = cache.ranges()

    def one(index):
        target = os.path.join(folder, os.path.basename(cache.files[index]))
        shutil.copyfile(cache.files[index], target)
        changed = count(helper, target, ranges[index], '--rewrite') if index in ranges else {}
        return changed, rehash(target) if changed else None

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        done = list(pool.map(one, range(len(cache.files))))
    report('before', classes, merge(result for result, _ in done))
    left = merge(count(helper, os.path.join(folder, os.path.basename(cache.files[index])), ranges[index]) for index in ranges)
    report('after', classes, left)
    for file, (_, cdhash) in zip(cache.files, done):
        if cdhash:
            print(f'cdhash {cdhash} {os.path.basename(file)}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    command = commands.add_parser('scan')
    command.add_argument('paths', nargs='+')
    command.add_argument('--json', help='also write the counts per image to this file')
    command = commands.add_parser('rewrite')
    command.add_argument('cache')
    command.add_argument('folder')
    arguments = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        helper, classes = build_helper(folder)
        if arguments.command == 'scan':
            scan(arguments.paths, helper, classes, arguments.json)
        elif os.path.abspath(arguments.folder) == os.path.dirname(os.path.abspath(arguments.cache)):
            sys.exit('the output folder must not be the folder of the cache')
        else:
            rewrite(arguments.cache, arguments.folder, helper, classes)


if __name__ == '__main__':
    main()
