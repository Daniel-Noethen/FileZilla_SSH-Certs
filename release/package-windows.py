"""Collect FileZilla and the transitive MinGW DLL imports into a Windows ZIP."""
from pathlib import Path
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zipfile

app, mingw, output = (Path(arg).resolve() for arg in sys.argv[1:])
source = Path(__file__).resolve().parent.parent
bundle = output / 'FileZilla-3.72.1-ssh-certs-win64'
bundle.mkdir(parents=True, exist_ok=True)
shutil.copy2(app / 'bin/filezilla.exe', bundle)
shutil.copytree(app / 'share/filezilla/resources', bundle / 'resources', dirs_exist_ok=True)
shutil.copy2(source / 'COPYING', bundle)
shutil.copy2(source / 'README.md', bundle)
search = {p.name.lower(): p for directory in (mingw / 'bin', app / 'bin') for p in directory.glob('*.dll')}
windows = Path(os.environ['WINDIR']) / 'System32'
queue = [bundle / 'filezilla.exe']
seen = set()
packages = set()
while queue:
    binary = queue.pop()
    imports = subprocess.check_output(['objdump', '-p', str(binary)], text=True)
    for name in re.findall(r'DLL Name:\s*(\S+)', imports):
        if name.lower() in seen:
            continue
        seen.add(name.lower())
        dependency = search.get(name.lower())
        if dependency:
            target = bundle / dependency.name
            shutil.copy2(dependency, target)
            queue.append(target)
            if dependency.parent == mingw / 'bin':
                package = subprocess.check_output(['pacman', '-Qoq', str(dependency)], text=True).strip()
                packages.add(package)
        elif not name.lower().startswith(('api-ms-', 'ext-ms-')) and not (windows / name).exists():
            raise RuntimeError(f'Missing dependency {name} required by {binary.name}')

licenses = bundle / 'licenses'
licenses.mkdir(exist_ok=True)
for package in sorted(packages):
    paths = subprocess.check_output(['pacman', '-Qlq', package], text=True).splitlines()
    for filename in paths:
        if '/share/licenses/' in filename:
            native = Path(subprocess.check_output(['cygpath', '-w', filename], text=True).strip())
            if native.is_file():
                target = licenses / package / native.name
                target.parent.mkdir(exist_ok=True)
                shutil.copy2(native, target)
manifest = subprocess.check_output(['pacman', '-Q', *sorted(packages)], text=True)
(bundle / 'DEPENDENCIES.txt').write_text(manifest, encoding='utf-8')
(bundle / 'BUILD-COMMIT.txt').write_text(subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True), encoding='utf-8')
(bundle / 'fzssh-NOTICE.txt').write_text('This software incorporates components from fzssh, copyright (c) 2025-2026 Tim Kosse and Business Follows Srl.\n', encoding='utf-8')
for binary in [bundle / 'filezilla.exe', *bundle.glob('*.dll')]:
    subprocess.run(['strip', '--strip-unneeded', str(binary)], check=True)
archive = output / (bundle.name + '.zip')
with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as zipped:
    for path in sorted(bundle.rglob('*')):
        if path.is_file():
            zipped.write(path, path.relative_to(output))
(output / 'Windows-SHA256SUMS').write_text(hashlib.sha256(archive.read_bytes()).hexdigest() + '  ' + archive.name + '\n', encoding='utf-8')
print(f'Packaged {archive} with {len(list(bundle.glob("*.dll")))} DLLs')
