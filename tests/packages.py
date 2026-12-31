"""Check the actual CPack archives and replay the other hosts' saved designs."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import plistlib
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile

from backend import ROOT, backend, check, digest
from history import replay_designs
import transport
import version

# Preset -> platform, file architecture, archive suffix, relative program path
TARGETS = {
    'win-x64': ('windows', 'x86_64', 'win-x64.zip', 'FactoryCC.exe'),
    'linux-x64': ('linux', 'x86_64', 'linux-x64.sh', 'FactoryCC'),
    'macos-arm64': ('macos', 'arm64', 'macos-arm64.sh', 'FactoryCC.app/Contents/MacOS/FactoryCC'),
}
RELEASE = tuple(TARGETS)
TARGETS['cpu-dev'] = ('windows', 'x86_64', 'win-x64-cpu.zip', 'FactoryCC.exe')


def load(path):
    return json.loads(path.read_bytes())


def checksum(path):
    return sha256(path.read_bytes()).hexdigest()


def check_digest(path, listing):
    check(listing.read_text().strip() == f'{checksum(path)}  {path.name}', f'Checksum mismatch for {path}')


def unpack(archive, dest, expected, exe):
    # Accept regular files from a known, flat inventory (plus the macOS app's metadata).
    missing = set(expected)

    def copy(path, mode, data):
        check(path in missing, f'Unexpected archive entry {path}')
        missing.remove(path)
        output = dest / path
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(data)
        if path == exe and not path.endswith('.exe'):
            check(mode & stat.S_IXUSR, f'Executable bit lost for {path}')
            output.chmod(mode & 0o777)

    if archive.suffix == '.sh':
        header, marker, payload = archive.read_bytes().partition(b'\n# FCC_PAYLOAD\n')
        check(header.startswith(b'#!/bin/sh\n') and marker and
              sha256(payload).hexdigest().encode() in header, 'Invalid shell package')
        with tarfile.open(fileobj=io.BytesIO(payload), mode='r:gz') as package:
            for member in package:
                if member.isdir():
                    continue
                check(member.isfile(), f'Not a regular file: {member.name}')
                copy(member.name, member.mode, package.extractfile(member).read())
    else:
        with zipfile.ZipFile(archive) as package:
            for member in package.infolist():
                if member.is_dir():
                    continue
                mode = member.external_attr >> 16
                check(not stat.S_ISLNK(mode), f'Unexpected symlink: {member.filename}')
                copy(member.filename, mode, package.read(member))
    check(not missing, f'Incomplete package: {missing}')


def inspect(root, target, dest):
    os_name, arch, suffix, binary = TARGETS[target]
    folder = root / target
    info = load(root / 'mod/build.json')
    mod = root / 'mod' / f'factorycc_{info["release"]}.zip'
    check_digest(mod, root / 'mod/SHA256SUMS.txt')
    manifest = load(folder / 'manifest.json')
    check(all(info[k] == manifest[k] for k in ('version', 'build', 'commit', 'api')), 'Mixed build identities')
    check(manifest['mod'] == dict(name=mod.name, sha256=checksum(mod)), 'Different Mod bundle')
    check(manifest['platform'] == os_name and manifest['architecture'] == arch and
          manifest['cuda_compiled'] == (target == 'win-x64') and manifest['backend']['name'] == binary,
          f'Wrong backend or feature set for {target}')
    public = info['version'] == info['release']
    base = 'FactoryCC-Backend-' if public else 'FactoryCC-'
    archive = folder / f'{base}{info["version"]}-{suffix}'
    check_digest(archive, folder / (archive.name + '.sha256'))
    prefix = 'FactoryCC/' if public else f'FactoryCC-{info["version"]}/'
    if archive.suffix == '.sh':
        prefix = ''
    expected = {prefix + binary}
    if not public and os_name == 'windows':
        expected.add(prefix + mod.name)
    if os_name == 'macos':
        expected.update(prefix + 'FactoryCC.app/Contents/' + name for name in ('Info.plist', '_CodeSignature/CodeResources'))
    unpack(archive, dest, expected, prefix + binary)
    app = dest / prefix / binary
    check(checksum(app) == manifest['backend']['sha256'], 'Archived executable differs from verified binary')
    if not public and os_name == 'windows':
        check(checksum(dest / prefix / mod.name) == checksum(mod), 'Embedded Mod differs from common Mod')
    return info, archive, app, mod


def check_runtime(app, server, info, target):
    os_name, arch, *_ = TARGETS[target]
    if os_name == 'macos':
        bundle = app.parents[2]
        plist = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
        check(plist['CFBundleExecutable'] == app.name and plist['CFBundleShortVersionString'] == info['release'],
              'Info.plist does not match executable')
        check(subprocess.check_output(['/usr/bin/lipo', '-archs', app]).strip() == b'arm64',
              'The macOS backend must contain only arm64')
        subprocess.run(['/usr/bin/codesign', '--verify', '--strict', '--all-architectures', bundle], check=True)
    if os_name == 'linux':
        elf = subprocess.check_output(['readelf', '-d', '-V', app], encoding='utf-8', env=dict(server.env, LC_ALL='C'))
        libs = set(re.findall(r'\(NEEDED\).*?\[(.*?)\]', elf))
        glibc = max(tuple(map(int, v.split('.'))) for v in re.findall(r'\bGLIBC_([0-9.]+)', elf))
        check('libc.so.6' in libs and libs <= {'libc.so.6', 'libm.so.6', 'ld-linux-x86-64.so.2'} and
              glibc <= (2, 35), f'Linux runtime requirements exceed baseline: {libs} / {glibc}')
        print('Linux libraries', sorted(libs), 'GLIBC', '.'.join(map(str, glibc)))
    if os_name == 'windows':
        subprocess.run([app, '--install', '--quiet'], env=server.env, capture_output=True, timeout=8, check=True)
        check(checksum(Path(server.env['LOCALAPPDATA']) / 'FactoryCC' / app.name) == checksum(app),
              'Installed another executable')
    check(server.version == dict(FactoryCC=info['version'], Build=info['build'], Commit=info['commit'], API=str(info['api']),
                                 Platform=f'{os_name} {arch}', CUDA=str(target == 'win-x64').lower()),
          f'Unexpected runtime metadata {server.version}')


def stage(root, target):
    # CPack has already written the archive and its checksum to this folder.
    tree = ROOT / 'build' / target
    info = load(tree / 'generated/build.json')
    folder = root / target
    shutil.copyfile(tree / 'dist/Release' / f'FactoryCC-{info["version"]}/manifest.json', folder / 'manifest.json')
    for key in ('history', 'designs'):
        report = tree / f'tests/{key}-Release.json'
        data = load(report)
        check(all(info[k] == data[k] for k in ('build', 'commit')), f'Stale {key} in {tree}')
        shutil.copyfile(report, folder / report.name)


def collect(root, out, targets):
    files = []
    for target in targets:
        with tempfile.TemporaryDirectory() as tmp:
            _, archive, _, mod = inspect(root, target, Path(tmp))
            files.append(archive)
    files.append(mod)
    out.mkdir(parents=True, exist_ok=False)
    for path in files:
        shutil.copyfile(path, out / path.name)
        if path.suffix == '.sh':
            (out / path.name).chmod(0o755)
    sums = ''.join(f'{checksum(path)}  {path.name}\n' for path in files)
    (out / 'SHA256SUMS.txt').write_bytes(sums.encode())
    print(sums)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT / 'build/artifacts')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--stage', choices=TARGETS, help='prepare this platform for exchange after CTest and CPack')
    mode.add_argument('--test', choices=TARGETS, help='run a packaged backend on its native OS')
    mode.add_argument('--collect', type=Path, help='assemble checked backends with the shared Mod')
    parser.add_argument('--platforms', choices=RELEASE, nargs='+',
                        help='platforms required for --collect (default: all three)')
    parser.add_argument('--replay', choices=TARGETS, nargs='+')
    args = parser.parse_args()
    if args.platforms and (not args.collect or len(set(args.platforms)) != len(args.platforms)):
        parser.error('--platforms requires --collect and distinct platforms')
    if args.collect:
        collect(args.root, args.collect, args.platforms or RELEASE)
        return
    if args.stage:
        stage(args.root, args.stage)
    target = args.stage or args.test
    with tempfile.TemporaryDirectory(prefix='FCC 解包 ') as temp:
        info, archive, app, mod = inspect(args.root, target, Path(temp))
        if args.stage and not args.replay:
            print(f"Ready for native replay: {archive.name}")
            return
        runner = app
        if archive.suffix == '.sh':
            runner = Path(temp) / archive.name
            shutil.copyfile(archive, runner)
            runner.chmod(0o700)
            subprocess.run(['sh', runner, '--version'], timeout=10, check=True)
        with backend(runner) as server:
            check_runtime(app, server, info, target)
            transport.exercise(server, info['build'])
        with backend(app) as server:
            version.exercise(server, info)
            if args.replay:
                fixture = (ROOT / 'tests/history/plans.json').read_bytes()
                paths = [args.root / name / 'designs-Release.json' for name in args.replay]
                for path in paths:
                    data = load(path)
                    check(all(info[k] == data[k] for k in ('build', 'commit')), f'Wrong design build in {path}')
                replay_designs(server, paths, json.loads(fixture), digest(fixture))
        print(f'OK {archive.name}, Mod SHA-256 {checksum(mod)}')


if __name__ == '__main__':
    main()
