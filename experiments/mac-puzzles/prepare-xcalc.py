"""Stage the XQuartz 2.8.5 Mac executable and its Bionic X toolkit adapters."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
repo = here.parents[1]
stage = repo / 'lorie-app/build/puzzles'
work = repo / 'build/puzzles/xcalc'
assets = stage / 'assets/mac-xcalc'
native = stage / 'jniLibs/arm64-v8a'
licenses = stage / 'assets/licenses/mac-xcalc'
for path in (work, assets / 'defaults', native, licenses):
    path.mkdir(parents=True, exist_ok=True)
xquartz = Path(os.environ.get('XQUARTZ_PREFIX', '/opt/X11'))
ar = next((Path(os.environ['ANDROID_NDK_HOME']) / 'toolchains/llvm/prebuilt').glob('*/bin/llvm-ar'))


def verify(path, digest):
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f'Unexpected SHA-256 for {path}')


for source, dest, digest in (
    ('bin/xcalc', 'xcalc', '7280a30568a7dffd2f2ad5b7122eebda4b5a4aa28bf151cc17b67d5a9c25dc13'),
    ('share/X11/app-defaults/XCalc', 'defaults/XCalc', 'bf9e7383a0629a73f26b38140b055919801ef4aef0ccfb29845e2b2476927afa'),
):
    verify(xquartz / source, digest)
    shutil.copyfile(xquartz / source, assets / dest)
shutil.copyfile(here / 'xcalc-COPYING', licenses / 'xcalc.txt')
packages = json.loads((here / 'xcalc-packages.json').read_text())
for name, (url, digest) in packages.items():
    archive = work / url.rsplit('/', 1)[1]
    if not archive.is_file():
        temp = archive.with_suffix('.part')
        subprocess.run(['curl', '-fLsS', '--retry', '3', url, '-o', temp], check=True)
        verify(temp, digest)
        temp.replace(archive)
    verify(archive, digest)
    members = subprocess.check_output([ar, 't', archive], text=True).splitlines()
    data = next(member for member in members if member.startswith('data.tar'))
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        tmp = Path(tmp)
        payload = tmp / data
        with payload.open('wb') as stream:
            subprocess.run([ar, 'p', archive, data], stdout=stream, check=True)
        subprocess.run(['tar', '-xf', payload, '-C', tmp], check=True)
        prefix = tmp / 'data/data/com.termux/files/usr'
        stem = {'libxaw':'libXaw','libxt':'libXt','libxmu':'libXmu','libxpm':'libXpm'}[name]
        library = stem + '.so'
        old = b'/data/data/com.termux/files/usr'
        (native / library).write_bytes((prefix / 'lib' / library).read_bytes().replace(
            old, b'/proc/self/cwd'.ljust(len(old), b'/')))
        copyright_file = next((prefix / 'share/doc').glob('*/copyright'))
        shutil.copyfile(copyright_file, licenses / (stem + '.txt'))
