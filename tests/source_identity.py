"""Check the real fingerprint path without modifying the checkout."""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

script = Path(__file__).resolve().parents[1] / 'cmake' / 'BuildIdentity.cmake'


def identity(root):
    out = root / 'build'
    subprocess.run([sys.argv[1], f'-DROOT={root}', f'-DOUT={out}', '-DIDENTITY_ONLY=ON',
                    '-P', script], check=True)
    return json.loads((out / 'build.json').read_bytes())['build']


with TemporaryDirectory() as folder:
    root = Path(folder)
    mod = root / 'mods' / 'factorycc'
    mod.mkdir(parents=True)
    for name in ('CMakeLists.txt', 'CMakePresets.json', 'LICENSE'):
        (root / name).write_bytes(b'fixture\n')
    (mod / 'info.json').write_bytes(b'{"version":"0.0.1"}\n')
    text, image = mod / 'control.lua', mod / 'icon.png'
    text.write_bytes(b'-- module\nreturn 1\n')
    image.write_bytes(b'\0\r\n')
    original = identity(root)
    text.write_bytes(b'-- module\r\nreturn 1\r\n')
    cache = root / 'tests' / '__pycache__'
    cache.mkdir(parents=True)
    (cache / 'case.pyc').write_bytes(b'cache')
    if identity(root) != original:
        raise AssertionError('Checkout line endings or Python cache changed the build')
    for content in (b'-- module\nreturn 2\n', b'-- module\nreturn 1'):
        text.write_bytes(content)
        if identity(root) == original:
            raise AssertionError('Source edit was ignored')
    text.write_bytes(b'-- module\nreturn 1\n')
    image.write_bytes(b'\0\n')
    if identity(root) == original:
        raise AssertionError('Binary asset was normalized')
