"""Grow the shipped shader catalog from players' GPU caches.

Players send their cache (the folder user\\cache\\CUSA03173 with CUSA03173.vkcache beside it, or a zip of
user\\cache). Each one is exported to a catalog by bb-shader-lab --export-catalog (states without their code,
specializations, pipeline keys; keys whose shaders are missing are dropped there), then merged into the shipped
catalog of the same GPU vendor (gpu.txt): new files are added, files already shipped are kept as they are. A file
with the same name but other bytes is the same shader or key from another engine build (a specialization is
recompiled at seeding anyway): the shipped one is kept. The merged catalog is checked with
bb-shader-lab --check-catalog; files.txt is rewritten. Nothing is changed with --dry-run.

  python -I tools/catalog_intake.py --lab <engine\\out\\bb-shader-lab.exe> --catalog <engine\\shader-catalog>
      [--dry-run] <player cache folder or zip> [...]

The shipped layout: shader-catalog\\CUSA03173 (NVIDIA), shader-catalog\\amd\\CUSA03173; a vendor without a catalog
gets shader-catalog\\<vendor>\\CUSA03173 (gpu_cache.py seeds every folder with a profile.bin by its gpu.txt).
"""
import argparse
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

GAME = 'CUSA03173'
VENDORS = {0x10DE: 'nvidia', 0x1002: 'amd', 0x8086: 'intel'}


def vendor_of(catalog):
    try:
        words = (catalog / 'gpu.txt').read_text().split()
        return int(words[1], 16) if words[0] == 'vendor' else 0
    except (OSError, IndexError, ValueError):
        return 0


def shipped_catalogs(root):
    """vendor id -> catalog folder (one with a profile.bin and a gpu.txt)."""
    found = {}
    for profile in sorted(root.rglob('profile.bin')):
        vendor = vendor_of(profile.parent)
        if vendor and vendor not in found:
            found[vendor] = profile.parent
    return found


def player_caches(source, scratch):
    """Cache folders (with a profile.bin) in a folder or a zip; a zip is unpacked under scratch."""
    if source.is_file() and zipfile.is_zipfile(source):
        target = scratch / ('zip-' + source.stem)
        with zipfile.ZipFile(source) as z:
            for member in z.infolist():
                name = Path(member.filename)
                if name.is_absolute() or '..' in name.parts:
                    raise SystemExit(f'{source}: unsafe path in the zip: {member.filename}')
            z.extractall(target)
        source = target
    if (source / 'profile.bin').is_file():
        return [source]
    return sorted(p.parent for p in source.rglob('profile.bin') if p.parent.name == GAME)


def export(lab, cache, out):
    done = subprocess.run([str(lab), '--export-catalog', str(cache), str(out)], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors='replace')
    line = next((l for l in done.stdout.splitlines() if l.startswith('Shader catalog:')), done.stdout.strip()[-200:])
    return done.returncode == 0 and (out / 'files.txt').is_file(), line


def merge(source, target, dry_run):
    """Counts of added, already shipped, conflicting files (gpu.txt, files.txt and profile.bin not merged)."""
    added = same = conflicts = 0
    for path in sorted(source.iterdir()):
        if not path.is_file() or path.name in ('gpu.txt', 'files.txt', 'profile.bin'):
            continue
        dest = target / path.name
        if not dest.exists():
            added += 1
            if not dry_run:
                shutil.copyfile(path, dest)
        elif dest.read_bytes() == path.read_bytes():
            same += 1
        else:
            conflicts += 1
    return added, same, conflicts


def write_files_list(catalog):
    names = sorted(p.name for p in catalog.iterdir() if p.is_file() and p.name not in ('files.txt', 'gpu.txt'))
    (catalog / 'files.txt').write_text(''.join(n + '\n' for n in names), newline='\n')


def check(lab, catalog):
    done = subprocess.run([str(lab), '--check-catalog', str(catalog)], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors='replace')
    line = next((l for l in done.stdout.splitlines() if l.startswith('Catalog check:')), done.stdout.strip()[-200:])
    return done.returncode == 0, line


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--lab', type=Path, required=True)
    p.add_argument('--catalog', type=Path, required=True, help='engine\\shader-catalog')
    p.add_argument('--dry-run', action='store_true')
    p.add_argument('sources', type=Path, nargs='+')
    a = p.parse_args()
    shipped = shipped_catalogs(a.catalog)
    touched = set()
    with tempfile.TemporaryDirectory() as tmp:
        scratch = Path(tmp)
        for n, source in enumerate(a.sources):
            caches = player_caches(source, scratch)
            if not caches:
                print(f'{source}: no {GAME} cache with a profile.bin')
                continue
            for m, cache in enumerate(caches):
                out = scratch / f'export-{n}-{m}'
                ok, line = export(a.lab, cache, out)
                if not ok:
                    print(f'{cache}: not exported ({line})')
                    continue
                vendor = vendor_of(out)
                if not vendor:
                    print(f'{cache}: no driver cache beside it (.vkcache), GPU vendor unknown: skipped')
                    continue
                target = shipped.get(vendor)
                if target is None:
                    target = a.catalog / VENDORS.get(vendor, f'{vendor:04x}') / GAME
                    print(f'{cache}: first catalog for vendor {vendor:04X}: {target}')
                    if not a.dry_run:
                        target.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(out / 'profile.bin', target / 'profile.bin')
                        shutil.copyfile(out / 'gpu.txt', target / 'gpu.txt')
                    shipped[vendor] = target
                added, same, conflicts = merge(out, target, a.dry_run)
                touched.add(target)
                print(f'{cache}: {line}; into {target}: {added} new, {same} already shipped, {conflicts} shipped in another build (kept)')
        status = 0
        for target in sorted(touched):
            if a.dry_run or not target.is_dir():
                continue
            write_files_list(target)
            ok, line = check(a.lab, target)
            print(f'{target}: {line}')
            status |= 0 if ok else 1
    return status


if __name__ == '__main__':
    sys.exit(main())
