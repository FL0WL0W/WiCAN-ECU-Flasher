#!/usr/bin/env python3
"""Pack assets into the MMROFS on-flash format from ESP32C6-CAN-Expander.

An image is deterministic and fully padded to the partition size. Filenames
are UTF-8 relative paths without leading slash or NUL, matching the VFS.
"""
import argparse
from pathlib import Path
import struct

HEADER_SIZE = 0x10000
BLOCK_SIZE = 4096
ENTRY = struct.Struct('<BBH7I')


def fnv1a(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def pack(directory, size, prefix="", mounts=()):
    if size < HEADER_SIZE + BLOCK_SIZE or size % BLOCK_SIZE:
        raise ValueError('partition size must be a multiple of 4096 and at least 0x11000')
    if not directory.is_dir():
        raise ValueError('asset directory does not exist')
    image = bytearray(b'\xff' * size)
    offset = HEADER_SIZE
    files = []
    for root, folder in [(directory, prefix), *mounts]:
        if not root.is_dir():
            raise ValueError('asset directory does not exist')
        if folder and (folder.startswith('/') or any(p in ('', '.', '..') for p in folder.split('/'))):
            raise ValueError('invalid asset folder')
        for path in root.rglob('*'):
            if not path.is_file():
                continue
            if path.is_symlink() or root.resolve() not in path.resolve().parents:
                raise ValueError(f'symlink outside asset tree: {path}')
            name = '/'.join(filter(None, (folder, path.relative_to(root).as_posix())))
            files.append((name, path))
    files.sort()
    if len({name for name, _ in files}) != len(files):
        raise ValueError('duplicate MMROFS filename')
    if len(files) > HEADER_SIZE // ENTRY.size:
        raise ValueError('too many files for MMROFS header')
    for index, (relative, path) in enumerate(files):
        name = relative.encode('utf-8')
        if not 0 < len(name) <= 255:
            raise ValueError(f'MMROFS filename exceeds 255 bytes: {path}')
        contents = name + path.read_bytes()
        allocated = (len(contents) + BLOCK_SIZE - 1) & ~(BLOCK_SIZE - 1)
        if offset + allocated > size:
            raise ValueError(f'assets exceed partition capacity at {path}')
        # VALID, reserved, filename length, FNV hash, offset, exact stored size,
        # unset times, no old/destination entries. Bytes after size stay erased.
        ENTRY.pack_into(image, index * ENTRY.size, 0x07, 0xFF, len(name),
                        fnv1a(name), offset, len(contents),
                        0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF)
        image[offset:offset + len(contents)] = contents
        offset += allocated
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--size', type=lambda text: int(text, 0), default=0x190000)
    parser.add_argument('--prefix', default='')
    parser.add_argument('--mount', action='append', default=[], metavar='FOLDER=DIRECTORY')
    args = parser.parse_args()
    try:
        mounts = []
        for mount in args.mount:
            folder, separator, directory = mount.partition('=')
            if not separator or not folder:
                raise ValueError('mount must be FOLDER=DIRECTORY')
            mounts.append((Path(directory), folder))
        image = pack(args.directory, args.size, args.prefix, mounts)
    except ValueError as error:
        parser.error(str(error))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(image)
    print(f'MMROFS: {args.output} ({len(image)} bytes)')


if __name__ == '__main__':
    main()
