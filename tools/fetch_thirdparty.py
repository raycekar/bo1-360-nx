"""Fetches the third-party sources of the SDK into sdk/thirdparty.

sdk/thirdparty only carries the files this project changed (see THIRD_PARTY_NOTICES.md). Everything else comes from
the ReXGlue SDK release the SDK is based on and its submodules, downloaded from GitHub as ZIP files of exactly the
pinned commits (no git needed). Files that sdk/thirdparty already has are kept.

Usage: python tools/fetch_thirdparty.py [download folder]     (downloads are kept there, so a broken-off run goes on)

Derived from GPL-3.0 code; modified for bo2-zm-nx in 2026.
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
import zipfile

SDK = ('rexglue/rexglue-sdk', 'c94f5ebdcb3c9d1a460ca48e04f9758448f8d518')  # v0.10.0
SUBMODULES = {  # folder in sdk/thirdparty: (GitHub repository, commit), as pinned by that release
    'FFmpeg': ('wmarti/FFmpeg', '0604b464c7cb4ebc94940cf1f324a3b26b87717c'),
    'catch2': ('catchorg/Catch2', '88abf9bf325c798c33f54f6b9220ef885b267f4f'),
    'cli11': ('CLIUtils/CLI11', 'bfffd37e1f804ca4fae1caae106935791696b6a9'),
    'fmt': ('fmtlib/fmt', '407c905e45ad75fc29bf0f9bb7c5c2fd3475976f'),
    'glslang': ('KhronosGroup/glslang', 'f4f1d8a352ca1908943aea2ad8c54b39b4879080'),
    'imgui': ('ocornut/imgui', '6d910d5487d11ca567b61c7824b0c78c569d62f0'),
    'inja': ('pantor/inja', '7d1b4600b68595085a949743331c2e5673f511ea'),
    'libmspack': ('kyz/libmspack', '305907723a4e7ab2018e58040059ffb5e77db837'),
    'moltenvk': ('KhronosGroup/MoltenVK', 'db445ff2042d9ce348c439ad8451112f354b8d2a'),
    'o1heap': ('pavel-kirienko/o1heap', '388a73fd9007300e5130c5fe352d9ce3288b6dde'),
    'sdl3': ('libsdl-org/SDL', '8bf3b7215ad9fc3deb583c6a3a37c6c67f2e24e4'),
    'simde': ('simd-everywhere/simde', '71fd833d9666141edcd1d3c109a80e228303d8d7'),
    'spdlog': ('gabime/spdlog', '79524ddd08a4ec981b7fea76afd08ee05f83755d'),
    'spirv-headers': ('KhronosGroup/SPIRV-Headers', '29981f65241605e08b0ede4cfeb999fe3b723c6a'),
    'spirv-tools': ('KhronosGroup/SPIRV-Tools', '9a49b0883b9b635689a85b5647dbfcb223268151'),
    'tomlplusplus': ('marzer/tomlplusplus', '30172438cee64926dc41fdd9c11fb3ba5b2ba9de'),
    'tracy': ('wolfpld/tracy', '05cceee0df3b8d7c6fa87e9638af311dbabc63cb'),
    'utfcpp': ('nemtrif/utfcpp', '63d64de49fd6b829f7c8694df5ab2ee625cb7134'),
    'vulkan-headers': ('KhronosGroup/Vulkan-Headers', 'e3b1eec08173d6b825cd3ac88c885a63b621504a'),
    'vulkan-loader': ('KhronosGroup/Vulkan-Loader', '5f157b62e333c63260d05d81bf66faa216ab0fb8'),
    'vulkan-memory-allocator': ('GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator',
                                '1d8f600fd424278486eade7ed3e877c99f0846b1'),
    'xxHash': ('Cyan4973/xxHash', 'e626a72bc2321cd320e953a0ccf1584cad60f363'),
}
# On a new Windows, Python may not know the site's certificate yet; Windows' own curl gets it.
CURL = os.path.join(os.environ.get('SystemRoot', ''), 'System32', 'curl.exe')
# Not needed by any build, with file names too long for Windows in an ordinary download folder.
SKIP = ('vulkan-loader/tests/framework/data/',)


def download(repo, commit, folder):
    path = os.path.join(folder, f'{repo.split("/")[1]}-{commit[:10]}.zip')
    if os.path.isfile(path):
        return path
    for attempt in range(4):
        try:
            url = f'https://codeload.github.com/{repo}/zip/{commit}'
            if os.path.isfile(CURL):
                subprocess.run([CURL, '-fsSL', '-o', path + '.part', url], check=True)
            else:
                with urllib.request.urlopen(url, timeout=60) as r, open(path + '.part', 'wb') as f:
                    shutil.copyfileobj(r, f, 1 << 20)
            with zipfile.ZipFile(path + '.part') as z:
                z.namelist()
            os.replace(path + '.part', path)
            return path
        except (OSError, subprocess.CalledProcessError, zipfile.BadZipFile) as e:
            if attempt == 3:
                raise SystemExit(f'Download failed: {repo}: {e}')
            time.sleep(3 * (attempt + 1))


def unpack(path, inside, target, prefix):
    """Unpacks the ZIP's folder `inside` into target, where files that exist are kept; returns the link files."""
    links = []
    with zipfile.ZipFile(path) as z:
        top = z.namelist()[0].split('/')[0] + '/' + inside
        for i in z.infolist():
            if i.is_dir() or not i.filename.startswith(top):
                continue
            rel = i.filename[len(top):]
            if any((prefix + rel).startswith(s) for s in SKIP):
                continue
            dst = os.path.join(target, *rel.split('/'))
            if os.path.exists(dst):
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            if (i.external_attr >> 16) & 0o170000 == 0o120000:
                links.append((dst, z.read(i).decode()))
                continue
            with z.open(i) as s, open(dst + '~', 'wb') as d:
                shutil.copyfileobj(s, d, 1 << 20)
            os.replace(dst + '~', dst)
            if os.name != 'nt' and (i.external_attr >> 16) & 0o111:
                os.chmod(dst, 0o755)
    return links


def make_links(links):
    """Links as copies of what they point at (making links needs special rights on Windows)."""
    for _ in range(3):  # links to links
        rest = []
        for dst, to in links:
            src = os.path.normpath(os.path.join(os.path.dirname(dst), to))
            if os.path.isfile(src):
                shutil.copyfile(src, dst)
            elif os.path.isdir(src) and not dst.startswith(src + os.sep):
                shutil.copytree(src, dst, dirs_exist_ok=True)
            else:
                rest.append((dst, to))
        links = rest


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    target = os.path.join(root, 'sdk', 'thirdparty')
    folder = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='rexglue-sdk-')
    os.makedirs(folder, exist_ok=True)
    jobs = {'': SDK, **SUBMODULES}
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        files = dict(zip(jobs, pool.map(lambda j: download(*j, folder), jobs.values())))
    links = []
    for name, path in files.items():
        if name:
            links += unpack(path, '', os.path.join(target, name), name + '/')
        else:
            links += unpack(path, 'thirdparty/', target, '')
        print(f'  {name or "rexglue-sdk"}', flush=True)
    make_links(links)
    for name in SUBMODULES:  # the SDK's check for "git submodule update"
        os.makedirs(os.path.join(target, name, '.git'), exist_ok=True)
    open(os.path.join(target, '.fetched'), 'w').close()
    if len(sys.argv) < 2:
        shutil.rmtree(folder, ignore_errors=True)


if __name__ == '__main__':
    main()
