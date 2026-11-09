"""Verify and restore a TarON multipart backup using only Python's standard library."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import tempfile
import zipfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backup', type=Path, help='Directory containing backup-manifest.json')
    parser.add_argument('--output', type=Path, default=Path('recovered-smart-home'))
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    manifest = json.loads((args.backup / 'backup-manifest.json').read_text(encoding='utf-8'))
    attachments = manifest.get('attachments', [])
    for item in attachments:
        path = PurePosixPath(item['path'])
        if (Path(item['name']).name != item['name'] or path.is_absolute()
                or '..' in path.parts or '\\' in item['path'] or ':' in item['path']):
            raise SystemExit('Unsafe attachment path')
        source = args.backup / item['name']
        digest = hashlib.sha256()
        with source.open('rb') as stream:
            while block := stream.read(1024 * 1024):
                digest.update(block)
        if source.stat().st_size != item['bytes'] or digest.hexdigest() != item['sha256']:
            raise SystemExit('Attachment verification failed: ' + item['name'])
    if not args.verify_only and args.output.exists() and any(args.output.iterdir()):
        raise SystemExit('Output must be a new or empty directory; existing files will not be overwritten.')
    with tempfile.TemporaryDirectory(prefix='taron-restore-') as temporary:
        archive = Path(temporary) / 'backup.zip'
        combined = hashlib.sha256()
        total = 0
        with archive.open('wb') as destination:
            for part in manifest['parts']:
                if Path(part['name']).name != part['name']:
                    raise SystemExit('Unsafe part filename')
                digest = hashlib.sha256()
                size = 0
                with (args.backup / part['name']).open('rb') as source:
                    while block := source.read(1024 * 1024):
                        digest.update(block)
                        combined.update(block)
                        destination.write(block)
                        size += len(block)
                if digest.hexdigest() != part['sha256'] or size != part['bytes']:
                    raise SystemExit('Part verification failed: ' + part['name'])
                total += size
        if total != manifest['archive_bytes'] or combined.hexdigest() != manifest['archive_sha256']:
            raise SystemExit('Combined archive checksum mismatch')
        with zipfile.ZipFile(archive) as bundle:
            inventory = json.loads(bundle.read('RECOVERY-INVENTORY.json'))
            expected = {entry['path']: entry for entry in inventory['files']}
            if len(expected) != len(inventory['files']):
                raise SystemExit('Duplicate inventory paths')
            extra_paths = {item['path'] for item in attachments}
            if (len(extra_paths) != len(attachments)
                    or extra_paths & (set(expected) | {'RECOVERY-INVENTORY.json'})):
                raise SystemExit('Duplicate or colliding attachment paths')
            names = bundle.namelist()
            if len(set(names)) != len(names) or set(names) != set(expected) | {'RECOVERY-INVENTORY.json'}:
                raise SystemExit('Unexpected archive entries')
            for name in names:
                path = PurePosixPath(name)
                if path.is_absolute() or '..' in path.parts or '\\' in name or ':' in name:
                    raise SystemExit('Unsafe archive path')
                if name == 'RECOVERY-INVENTORY.json':
                    continue
                digest = hashlib.sha256()
                size = 0
                with bundle.open(name) as source:
                    while block := source.read(1024 * 1024):
                        digest.update(block)
                        size += len(block)
                if digest.hexdigest() != expected[name]['sha256'] or size != expected[name]['bytes']:
                    raise SystemExit('File verification failed: ' + name)
            if not args.verify_only:
                args.output.mkdir(parents=True, exist_ok=True)
                for name in names:
                    target = args.output.joinpath(*PurePosixPath(name).parts)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with bundle.open(name) as source, target.open('wb') as destination:
                        shutil.copyfileobj(source, destination)
                for item in attachments:
                    target = args.output.joinpath(*PurePosixPath(item['path']).parts)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(args.backup / item['name'], target)
        print(json.dumps({'verified': True, 'files': len(expected) + len(attachments), 'parts': len(manifest['parts']),
                          'attachments': len(attachments),
                          'extracted': not args.verify_only,
                          'output': str(args.output.resolve()) if not args.verify_only else None}))


if __name__ == '__main__':
    main()
