#!/usr/bin/env python3
"""Tests tools/import_game.py with made-up files (no game data): python -I tools/tests/test_import.py"""
import contextlib
import hashlib
import io
import os
import struct
import sys
import tempfile
import zipfile

TOOLS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, 'inspect')]
import import_game as ig  # noqa: E402

TU, DLC = 'tu00000003_00000000', '0123456789ABCDEF0123456789ABCDEF01234567'


def body(name, size=5000):
    return (name.encode() + b'|') * (size // (len(name) + 1) + 1)


DISC = {n: body(n) for n in ig.DISC_FILES} | {'video/intro.bik': body('intro', 9000)}
UPDATE = {n: body('update ' + n, 700) for n in ig.UPDATE_FILES}
MAP = {'zombie_test.ff': body('map', 6000)}


def disc_image(files):
    """An XDVDFS image: descriptor in sector 32, then directories and files."""
    out, tree = bytearray(33 * 2048), {}
    for path, data in files.items():
        folder, _, name = path.rpartition('/')
        tree.setdefault(folder, []).append((name, data, 0))

    def add(data):
        sector = len(out) // 2048
        out.extend(data + bytes(-len(data) % 2048))
        return sector

    def table(items):
        rows, data = [], b''
        for name, content, attr in items:
            sector, size = content if attr else (add(content), len(content))
            rows.append((name.encode(), sector, size, attr))
        for i, (name, sector, size, attr) in enumerate(rows):
            length = (14 + len(name) + 3) & ~3
            right = (len(data) + length) // 4 if i + 1 < len(rows) else 0
            data += (struct.pack('<HHIIBB', 0, right, sector, size, attr, len(name)) + name).ljust(length, b'\xff')
        return add(data), len(data)

    root = tree.pop('')
    root += [(folder, table(items), 0x10) for folder, items in tree.items()]
    sector, size = table(root)
    out[32 * 2048:32 * 2048 + 28] = ig.xiso_extract.MAGIC + struct.pack('<II', sector, size)
    return bytes(out)


def package(files, content_type, title=ig.TITLE_ID):
    """A read-only STFS package: header, one hash table, file table, files."""
    chains, blocks, table = {}, [b''], b''
    for name, data in files.items():
        start, count = len(blocks), -(-len(data) // 4096)
        blocks += [data[i * 4096:(i + 1) * 4096].ljust(4096, b'\0') for i in range(count)]
        chains.update({b: b + 1 for b in range(start, start + count - 1)})
        n = count.to_bytes(3, 'little')
        table += (name.encode().ljust(0x28, b'\0') + bytes([len(name)]) + n + n + start.to_bytes(3, 'little')
                  + struct.pack('>HI', 0xFFFF, len(data))).ljust(0x40, b'\0')
    blocks[0] = table.ljust(4096, b'\0')
    assert len(blocks) < 170 and len(table) <= 4096
    head = bytearray(0xA000)
    head[:4] = b'LIVE'
    struct.pack_into('>II', head, 0x340, 0x971A, content_type)
    struct.pack_into('>I', head, 0x360, title)
    name = 'Test package'.encode('utf-16-be')
    head[0x411:0x411 + len(name)] = name
    head[0x37B] = 1
    struct.pack_into('<H', head, 0x37C, 1)
    struct.pack_into('>I', head, 0x379 + 0x1C, len(blocks))
    hashes = b''.join(bytes(20) + struct.pack('>I', chains.get(i, ig.install_dlc.END_OF_CHAIN)) for i in range(170))
    return bytes(head) + hashes.ljust(4096, b'\0') + b''.join(blocks)


def write(root, files):
    for path, data in files.items():
        full = os.path.join(root, *path.split('/'))
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, 'wb') as f:
            f.write(data)


def content(root):
    out = {}
    for folder, _, names in os.walk(root):
        for n in names:
            path = os.path.join(folder, n)
            with open(path, 'rb') as f:
                out[os.path.relpath(path, root).replace(os.sep, '/')] = f.read()
    return out


def run(source, game, *options):
    sys.argv = ['import_game.py', source, game, *options]
    with contextlib.redirect_stdout(io.TextIOWrapper(io.BytesIO(), 'utf-8')):
        ig.main()


def check(name, files, problem=None, dlc=False):
    with tempfile.TemporaryDirectory(prefix='import test ') as t:
        source, game = os.path.join(t, 'my files'), os.path.join(t, 'game folder')
        write(source, files)
        for attempt in range(2):  # the second time everything is there already
            try:
                run(source, game, '--unpack', os.path.join(t, 'unpacked'))
            except ig.Problem as e:
                assert problem and problem in str(e), f'{name}: {e}'
                assert not os.path.exists(os.path.join(game, 'game')), f'{name}: files laid out despite the problem'
                break
            assert not problem, f'{name}: not noticed'
            got = content(game)
            want = {'game/' + n: d for n, d in DISC.items()}
            want |= {('game/' if n in ig.PATCHES else 'update/') + n: d for n, d in UPDATE.items()}
            if dlc:
                want |= {f'user/0000000000000000/41560855/00000002/{DLC}/{n}': d for n, d in MAP.items()}
                assert any(n.endswith(DLC + '.header') for n in got), f'{name}: no DLC header'
            got = {n: d for n, d in got.items() if not n.endswith('.header')}
            assert got == want, f'{name}: {sorted(set(got) ^ set(want)) or "contents differ"}'
        assert content(source) == files, f'{name}: the source files were changed'
    print('ok  ', name)


def zipped(files):
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as z:
        for n, d in files.items():
            z.writestr(n, d)
    return b.getvalue()


def main():
    for n in ig.SHA256:
        ig.SHA256[n] = hashlib.sha256((DISC | UPDATE)[n]).hexdigest()
    iso, update, dlc = disc_image(DISC), package(UPDATE, ig.TYPE_UPDATE), package(MAP, ig.TYPE_DLC)
    under = lambda folder, files: {f'{folder}/{n}': d for n, d in files.items()}  # noqa: E731
    changed = DISC | {'default.xex': body('another version')}
    note = {'PUT YOUR GAME FILES HERE.txt': b'note'}

    check('disc image, update and DLC packages', note | {'a/Black Ops.iso': iso, 'b/' + TU: update, 'c/d/' + DLC: dlc}, dlc=True)
    check('extracted disc and update', note | under('disc', DISC) | under('update', UPDATE))
    check('zip archives', {'disc.zip': zipped({'Black Ops.iso': iso}), 'update.zip': zipped({TU: update})})
    check('another game beside it', {'x.iso': disc_image({'default.xex': b'x'}), 'y': package(MAP, ig.TYPE_DLC, 1), 'Black Ops.iso': iso, TU: update})
    check('empty folder', note, 'disc was not found')
    check('no update', {'Black Ops.iso': iso}, 'Title Update 11 was not found')
    check('another version of the disc image', {'Black Ops.iso': disc_image(changed), TU: update}, 'another version')
    check('another version of the extracted disc', under('disc', changed) | {TU: update}, 'another version')
    check('another title update', {'Black Ops.iso': iso, TU: package(UPDATE | {'default.xexp': b'x'}, ig.TYPE_UPDATE)}, 'not number 11')
    check('partly copied disc', under('disc', {n: d for n, d in DISC.items() if n != 'common.ff'}) | {TU: update}, 'incomplete')
    check('damaged files', {'Black Ops.iso': iso[:len(iso) // 3], 'z.iso': b'x' * 100, TU: update[:50000]}, 'not found')


if __name__ == '__main__':
    main()
