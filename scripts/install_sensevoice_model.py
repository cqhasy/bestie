#!/usr/bin/env python3
"""Install/remove official SenseVoiceSmall INT8 data (Python 3 standard library only)."""
import argparse
import hashlib
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import urllib.request

RELEASE = 'sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17'
URL = f'https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/{RELEASE}.tar.bz2'
LICENSE = 'https://github.com/modelscope/FunASR/blob/58830eca4012644aac0c3218c3ccc7d98f003fda/MODEL_LICENSE'
ARCHIVE = (163002883, '7d1efa2138a65b0b488df37f8b89e3d91a60676e416f515b952358d83dfd347e')
FILES = {
    'model.int8.onnx': (239233841, 'c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51'),
    'tokens.txt': (315894, 'f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc'),
}


def default_path():
    if sys.platform == 'darwin':
        parent = Path.home() / 'Library/Application Support'
    elif sys.platform == 'win32':
        parent = Path(os.environ.get('LOCALAPPDATA', Path.home() / 'AppData/Local'))
    else:
        parent = Path(os.environ.get('XDG_DATA_HOME', Path.home() / '.local/share'))
    return parent / 'Bestie/Bestie/models/sensevoice-small-int8'


def checked_copy(source, path, spec):
    remaining, expected = spec
    checksum = hashlib.sha256()
    with path.open('xb') as out:
        while remaining:
            block = source.read(min(remaining, 1024 * 1024))
            if not block:
                raise ValueError('incomplete file')
            out.write(block)
            checksum.update(block)
            remaining -= len(block)
    if source.read(1) or checksum.hexdigest() != expected:
        raise ValueError('size or checksum mismatch')


def valid(path, size, expected):
    if not path.is_file() or path.stat().st_size != size:
        return False
    with path.open('rb') as data:
        checksum = hashlib.sha256()
        for block in iter(lambda: data.read(1024 * 1024), b''):
            checksum.update(block)
        return checksum.hexdigest() == expected


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=f'SenseVoiceSmall by FunAudioLLM/Alibaba. License: {LICENSE}')
    parser.add_argument('--model-dir', type=Path, default=default_path())
    parser.add_argument('--archive', type=Path, help='use an already downloaded official release instead of fetching it')
    parser.add_argument('--accept-model-license', action='store_true')
    parser.add_argument('--remove', action='store_true', help='remove only the two managed model files (stop Bestie first)')
    args = parser.parse_args()
    dest = args.model_dir.expanduser().absolute()
    if args.remove:
        for name in FILES:
            (dest / name).unlink(missing_ok=True)
        print(f'Removed SenseVoice model files from {dest}')
        return
    if not args.accept_model_license:
        parser.error(f'read {LICENSE} and pass --accept-model-license to install')
    if all(valid(dest / name, *spec) for name, spec in FILES.items()):
        print(f'SenseVoiceSmall already installed: {dest}')
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    # Stage and verify both files before publishing; never extract arbitrary paths.
    with tempfile.TemporaryDirectory(prefix='.sensevoice-install-', dir=dest.parent) as tmp:
        stage = Path(tmp)
        archive = args.archive
        if archive is None:
            archive = stage / 'release.tar.bz2'
            with urllib.request.urlopen(URL, timeout=60) as response:
                checked_copy(response, archive, ARCHIVE)
        elif not valid(archive, *ARCHIVE):
            raise ValueError('archive checksum mismatch')
        with tarfile.open(archive, 'r:bz2') as tar:
            for name, spec in FILES.items():
                member = tar.getmember(f'{RELEASE}/{name}')
                if not member.isfile() or member.size != spec[0]:
                    raise ValueError(f'invalid archive member: {name}')
                with tar.extractfile(member) as source:
                    checked_copy(source, stage / name, spec)
        dest.mkdir(exist_ok=True)
        for name in FILES:
            os.replace(stage / name, dest / name)
    print(f'Installed SenseVoiceSmall INT8 (FunAudioLLM/Alibaba, sherpa-onnx export): {dest}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, tarfile.TarError) as exc:
        sys.exit(f'SenseVoice installation failed: {exc}')
