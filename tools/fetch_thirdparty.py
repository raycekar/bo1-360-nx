"""Fetches the third-party sources of the SDK into sdk/thirdparty.

sdk/thirdparty only carries the files this project changed (see THIRD_PARTY_NOTICES.md). Everything else comes from
the ReXGlue SDK release the SDK is based on and its submodules. This script clones that release with its submodules
into a temporary folder and copies every file that sdk/thirdparty does not have yet; files already there are kept.

Usage: python tools/fetch_thirdparty.py
Needs git. Downloads only the pinned versions, without history.

Derived from GPL-3.0 code; modified for bo2-zm-nx in 2026.
"""
import os
import shutil
import stat
import subprocess
import sys
import tempfile

UPSTREAM = 'https://github.com/rexglue/rexglue-sdk.git'
COMMIT = 'c94f5ebdcb3c9d1a460ca48e04f9758448f8d518'  # v0.10.0


def run(*args, cwd=None):
    print('>', ' '.join(args))
    subprocess.run(args, cwd=cwd, check=True)


def remove_readonly(func, path, _):
    os.chmod(path, stat.S_IWRITE)
    func(path)


def replace_link_stubs(root):
    """Without symlink rights git writes a link as a small text file with the target's path: copy the target there."""
    fixed = 0
    for _ in range(3):  # links to links
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d != '.git']
            for name in filenames:
                path = os.path.join(dirpath, name)
                try:
                    if os.path.getsize(path) > 300:
                        continue
                    with open(path, encoding='ascii') as f:
                        text = f.read()
                except (OSError, UnicodeDecodeError):
                    continue
                if not text or '\n' in text or '\0' in text or text.startswith('#'):
                    continue
                link = os.path.normpath(os.path.join(dirpath, text))
                if os.path.isfile(link) and os.path.getsize(link) > 300:
                    shutil.copyfile(link, path)
                    fixed += 1
                elif os.path.isdir(link) and not path.startswith(link + os.sep):
                    os.remove(path)
                    shutil.copytree(link, path)
                    fixed += 1
    return fixed


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    target = os.path.join(root, 'sdk', 'thirdparty')
    work = tempfile.mkdtemp(prefix='rexglue-sdk-')
    try:
        run('git', 'init', '-q', work)
        run('git', 'remote', 'add', 'origin', UPSTREAM, cwd=work)
        run('git', 'fetch', '-q', '--depth', '1', 'origin', COMMIT, cwd=work)
        run('git', 'config', 'core.autocrlf', 'false', cwd=work)
        run('git', 'checkout', '-q', 'FETCH_HEAD', cwd=work)
        run('git', '-c', 'core.autocrlf=false', '-c', 'core.symlinks=' + ('false' if os.name == 'nt' else 'true'), 'submodule', 'update', '--init',
            '--recursive', '--depth', '1', '--jobs', '8', cwd=work)
        source = os.path.join(work, 'thirdparty')
        if os.name == 'nt':
            print(f'{replace_link_stubs(source)} links replaced by copies')
        copied = kept = 0
        for dirpath, dirnames, filenames in os.walk(source):
            dirnames[:] = [d for d in dirnames if d != '.git']
            for name in filenames:
                if name == '.git':
                    continue
                src = os.path.join(dirpath, name)
                dst = os.path.join(target, os.path.relpath(src, source))
                if os.path.exists(dst):
                    kept += 1
                    continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                if os.path.islink(src):  # keep links as links (some point at files that are not there)
                    os.symlink(os.readlink(src), dst)
                else:
                    shutil.copy2(src, dst)
                copied += 1
        print(f'{copied} files copied into sdk/thirdparty, {kept} files of this project kept')
    finally:
        if sys.version_info >= (3, 12):
            shutil.rmtree(work, onexc=remove_readonly)
        else:
            shutil.rmtree(work, onerror=remove_readonly)


if __name__ == '__main__':
    main()
