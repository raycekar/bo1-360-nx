#!/usr/bin/env python3
"""Finds the user's Black Ops files in a folder, whatever their form, and lays out the PC game folder from them.

    python -I tools/import_game.py <folder with the user's files> <game folder> [--check] [--unpack <temp folder>]

Recognized anywhere below the first folder, by content and not by name:
  - the disc: an .iso, or a folder with the extracted disc (default.xex, *.ff, *.pak, ...)
  - Title Update 11: the package as downloaded by the console (tu00000003_00000000), or its extracted files
  - DLC packages (optional), or a content folder that already has them installed (0000000000000000/41560855/...)
  - .zip, .7z and .rar archives with any of these (needs --unpack and the system's tar)
Result:
  <game folder>/game     the disc's files + the update's default.xexp and default_mp.xexp
  <game folder>/update   the update's other files
  <game folder>/user     the DLC
Extracted files are hard-linked when both folders are on one drive (no extra space), else copied. The user's files are
never changed. Runs again without redoing what is there. --check only reports what was found; exit code 2: something
required is missing or is another version (the message says what).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, 'inspect')]
import install_dlc  # noqa: E402
import xiso_extract  # noqa: E402
from stfs_extract import Stfs  # noqa: E402

TITLE_ID = 0x41560855
TYPE_UPDATE, TYPE_DLC = 0x000B0000, 0x00000002
# The only versions this port works with: its code is generated from exactly these files.
SHA256 = {
    'default.xex': '6027bd4fa4edc750fc60f544ef51feca766290f8a2785e91ebdda6368f281851',
    'default_mp.xex': 'b76de77a5b29994579f01d8bfd1f14bc902505dff366ced150851a0c8a7b17f5',
    'default.xexp': 'df01e36b1e24d083847281914024bed3a8899d2cbdb2299d2849c66293fff061',
    'default_mp.xexp': 'a725d4899c21e11c6249452b7a51a927559dfbe76099af63dba3b3b7152fda08',
}
PATCHES = ('default.xexp', 'default_mp.xexp')
UPDATE_FILES = PATCHES + (
    'common_zombie_patch.ff', 'img_patch.pak', 'patch.ff', 'patch_mp.ff', 'patch_ui.ff', 'patch_ui_mp.ff',
    'zombie_coast_patch.ff', 'zombie_cod5_asylum_patch.ff', 'zombie_cod5_factory_patch.ff',
    'zombie_cod5_prototype_patch.ff', 'zombie_cod5_sumpf_patch.ff', 'zombie_cosmodrome_patch.ff',
    'zombie_moon_patch.ff', 'zombie_pentagon_patch.ff', 'zombie_temple_patch.ff', 'zombie_theater_patch.ff',
    'zombietron_patch.ff')
# A few of the disc's files, to notice a folder that was only partly copied.
DISC_FILES = ('default.xex', 'default_mp.xex', 'common.ff', 'common_mp.ff', 'common_zombie.ff', 'frontend.ff',
              'ui_mp.ff', 'images.pak', 'images_low.pak', 'snd.all.pak', 'snd.english.pak', 'zombie_theater.ff',
              'zombie_pentagon.ff', 'mp_array.ff', 'mp_nuked.ff')
SKIP_DIRS = {'$systemupdate', '.git'}
ARCHIVES = ('.zip', '.7z', '.rar')


class Problem(Exception):
    pass


def sha256(chunks):
    h = hashlib.sha256()
    for c in chunks:
        h.update(c)
    return h.hexdigest()


def file_chunks(path):
    with open(path, 'rb') as f:
        while c := f.read(1 << 20):
            yield c


class Disc:
    """A disc image: its files by lower-case path -> (path, offset, size)."""

    def __init__(self, path):
        self.path = path
        with open(path, 'rb') as f:
            base = xiso_extract.find_partition(f)
            f.seek(base + 32 * xiso_extract.SECTOR + len(xiso_extract.MAGIC))
            sector, size = (int.from_bytes(f.read(4), 'little') for _ in range(2))
            self.files = {p.lower(): (p, base + s * xiso_extract.SECTOR, n)
                          for p, s, n in xiso_extract.walk(f, base, sector, size) if s is not None}

    def chunks(self, name):
        _, offset, left = self.files[name]
        with open(self.path, 'rb') as f:
            f.seek(offset)
            while left:
                c = f.read(min(left, 8 << 20))
                if not c:
                    raise Problem(f'The disc image is incomplete: {self.path}')
                left -= len(c)
                yield c


class Found:
    def __init__(self):
        self.disc_images, self.disc_folders = [], []
        self.update_package, self.update_files = None, {}
        self.dlc_packages, self.dlc_folders = {}, []
        self.archives, self.notes = [], []

    def scan(self, root):
        for folder, dirs, files in os.walk(root):
            low = {n.lower(): os.path.join(folder, n) for n in files}
            dirs[:] = sorted(d for d in dirs if d.lower() not in SKIP_DIRS)
            if os.path.basename(folder) == '0000000000000000' and os.path.isdir(
                    os.path.join(folder, '41560855', '00000002')):
                self.dlc_folders.append(folder)
                dirs[:] = []
                continue
            if 'default.xex' in low:
                self.disc_folders.append(folder)
            for name in UPDATE_FILES:
                if name in low:
                    self.add_update_file(name, low[name])
            for name, path in sorted(low.items()):
                ext = os.path.splitext(name)[1]
                if ext == '.iso':
                    self.add_image(path)
                elif ext in ARCHIVES:
                    self.archives.append(path)
                else:
                    self.add_package(path)

    def add_image(self, path):
        try:
            disc = Disc(path)
        except (SystemExit, Exception):
            self.notes.append(f'Not an Xbox 360 disc image: {path}')
            return
        if 'default.xex' in disc.files and 'default_mp.xex' in disc.files:
            self.disc_images.append(disc)
        else:
            self.notes.append(f'Disc image of another game: {path}')

    def add_update_file(self, name, path):
        if name in PATCHES and sha256(file_chunks(path)) != SHA256[name]:
            self.notes.append(f'{path} is not from Title Update 11')
        else:
            self.update_files.setdefault(name, path)

    def add_package(self, path):
        with open(path, 'rb') as f:
            if f.read(4) not in (b'LIVE', b'PIRS', b'CON '):
                return
        try:
            p = Stfs(path)
            if p.title_id != TITLE_ID:
                self.notes.append(f'Package of another game: {path}')
            elif p.content_type == TYPE_DLC:
                self.dlc_packages.setdefault(os.path.basename(path).lower(), path)
            elif p.content_type == TYPE_UPDATE:
                e = next((e for e in p.entries() if e['path'].lower() == 'default.xexp'), None)
                if e and sha256([p.read(e)]) == SHA256['default.xexp']:
                    self.update_package = self.update_package or path
                else:
                    self.notes.append(f'Another title update, not number 11: {path}')
        except Exception as e:  # damaged package: say so and go on
            self.notes.append(f'Unreadable package ({e}): {path}')

    def disc(self):
        """The first usable disc: a folder (nothing to extract) before an image."""
        bad = []
        for folder in self.disc_folders:
            missing = [n for n in DISC_FILES if not os.path.isfile(os.path.join(folder, n))]
            if missing:
                bad.append(f'{folder} is incomplete, missing: {", ".join(missing[:6])}')
            elif any(sha256(file_chunks(os.path.join(folder, n))) != SHA256[n] for n in ('default.xex', 'default_mp.xex')):
                bad.append(f'{folder}: another version of the game (or changed files)')
            else:
                return folder
        for image in self.disc_images:
            if any(sha256(image.chunks(n)) != SHA256[n] for n in ('default.xex', 'default_mp.xex')):
                bad.append(f'{image.path}: another version of the game')
            else:
                return image
        raise Problem('\n'.join(['The game disc was not found: an .iso, or the folder extracted from it.'] + bad))

    def has_update(self):
        return bool(self.update_package) or all(n in self.update_files for n in UPDATE_FILES)


def place(src, dst):
    """Hard link, or a copy when the drive cannot (other drive, FAT)."""
    if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src):
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        os.remove(dst)
    try:
        os.link(src, dst)
    except OSError:
        shutil.copyfile(src, dst + '.part')
        os.replace(dst + '.part', dst)


def place_tree(src, dst):
    for folder, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d.lower() not in SKIP_DIRS]
        for n in files:
            path = os.path.join(folder, n)
            place(path, os.path.join(dst, os.path.relpath(path, src)))


def extract_image(disc, dst):
    names = [n for n in sorted(disc.files) if n.split('/')[0] not in SKIP_DIRS]
    total, done, shown = sum(disc.files[n][2] for n in names), 0, -1
    for n in names:
        path, _, size = disc.files[n]
        out = os.path.join(dst, *path.split('/'))
        if not (os.path.isfile(out) and os.path.getsize(out) == size):
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out + '.part', 'wb') as f:
                for c in disc.chunks(n):
                    f.write(c)
            os.replace(out + '.part', out)
        done += size
        if (percent := done * 100 // total) >= shown + 10:
            shown = percent
            print(f'  disc: {percent} %', flush=True)


def ready(game):
    """True when the game folder is complete already."""
    g, u = os.path.join(game, 'game'), os.path.join(game, 'update')
    return (all(os.path.isfile(os.path.join(g, n)) for n in DISC_FILES + PATCHES)
            and all(os.path.isfile(os.path.join(u, n)) for n in UPDATE_FILES if n not in PATCHES)
            and all(sha256(file_chunks(os.path.join(g, n))) == h for n, h in SHA256.items()))


def unpack(archives, temp):
    tar = shutil.which('tar', path=os.path.join(os.environ.get('SystemRoot', ''), 'System32')) or shutil.which('tar')
    for a in archives:
        out = os.path.join(temp, os.path.basename(a))
        if os.path.exists(out + '.done'):
            continue
        print(f'  unpacking {os.path.basename(a)}', flush=True)
        os.makedirs(out, exist_ok=True)
        if not tar or subprocess.run([tar, '-xf', a, '-C', out], capture_output=True).returncode:
            raise Problem(f'Windows cannot unpack {a}\nUnpack it yourself (for example with 7-Zip) into the same folder.')
        open(out + '.done', 'w').close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('source')
    ap.add_argument('game')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--unpack')
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    game, update, user = (os.path.join(a.game, n) for n in ('game', 'update', 'user'))

    if not os.path.isdir(a.source):
        raise Problem(f'The folder does not exist: {a.source}')
    done = ready(a.game)
    found = Found()
    found.scan(a.source)
    if a.unpack and found.archives and not done:
        unpack(found.archives, a.unpack)
        found.scan(a.unpack)
    problems, disc = [], None
    if not done:
        try:
            disc = found.disc()
        except Problem as e:
            problems.append(str(e))
        if not found.has_update():
            some = [n for n in UPDATE_FILES if n not in found.update_files]
            problems.append('Title Update 11 was not found (a file named like tu00000003_00000000, or its extracted '
                            'files).' + (f' Missing: {", ".join(some[:4])}' if found.update_files else ''))
    if problems:
        if found.archives and not a.unpack:
            problems.append('Unpack the archives in the folder first.')
        raise Problem('\n'.join(problems + found.notes))

    if done:
        print('Game:    already in place')
    else:
        print(f'Game:    {disc.path if isinstance(disc, Disc) else disc}')
        print(f'Update:  {found.update_package or os.path.dirname(found.update_files["patch.ff"])}')
    print(f'DLC:     {len(found.dlc_packages)} package(s), {len(found.dlc_folders)} installed folder(s)')
    for n in found.notes:
        print(f'Ignored: {n}')
    if a.check:
        return

    if not done:
        if isinstance(disc, Disc):
            extract_image(disc, game)
        else:
            place_tree(disc, game)
        package = Stfs(found.update_package) if found.update_package else None
        entries = {e['path'].lower(): e for e in package.entries()} if package else {}
        for n in UPDATE_FILES:
            dst = os.path.join(game if n in PATCHES else update, n)
            if package:
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                install_dlc.copy_file(package, entries[n], dst)
            else:
                place(found.update_files[n], dst)
        if not ready(a.game):
            raise Problem(f'The files in {a.game} are damaged or incomplete. Check the disc image or folder.')
    for folder in found.dlc_folders:
        place_tree(folder, os.path.join(user, '0000000000000000'))
    for path in found.dlc_packages.values():
        name = install_dlc.install_package(path, user, include_multiplayer=True)
        print(f'  DLC: {name}', flush=True)
    print('Game files are in place.')


if __name__ == '__main__':
    try:
        main()
    except Problem as e:
        print(e)
        sys.exit(2)
