"""Acoustic regression: only deterministic generated noise; no devices or services."""
from array import array
import math
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile
import wave

RATE = 16000
rng = random.Random(878)


def cup(t):
    value = 0.0
    for strike in (0.20, 0.65, 0.76):
        x = t - strike
        if x >= 0:
            value += 0.55 * math.exp(-x * 12) * (
                math.sin(2 * math.pi * 770 * x) + 0.42 * math.sin(2 * math.pi * 2130 * x)
            )
    return value


def keys(t):
    x = (t + 0.019) % 0.13
    return (rng.uniform(-1, 1) * 0.9 * math.exp(-x * 180)
            + 0.16 * math.sin(2 * math.pi * 640 * x) * math.exp(-x * 60))


def fan(t):
    return (0.09 * math.sin(2 * math.pi * 57 * t) + 0.08 * math.sin(2 * math.pi * 173 * t)
            + rng.uniform(-0.04, 0.04))


def pcm(seconds, generator):
    data = array('h', (round(max(-1, min(1, generator(i / RATE))) * 32767) for i in range(int(seconds * RATE))))
    if sys.byteorder != 'little':
        data.byteswap()
    return data.tobytes()


with tempfile.TemporaryDirectory(prefix='bestie-vad-') as tmp:
    root = Path(tmp)
    inputs = {'cup': pcm(1.4, cup), 'keys': pcm(1.2, keys), 'fan': pcm(1.8, fan), 'silence': bytes(RATE)}
    for name, data in inputs.items():
        path = root / f'{name}.pcm'
        path.write_bytes(data)
        subprocess.run([sys.argv[1], '--check-vad', 'noise', str(path)], check=True, timeout=10)
    # Optional macOS positive control: generate locally when Tingting is available.
    # The deterministic noise controls above always run, including on Windows.
    if sys.platform == 'darwin' and shutil.which('say') and shutil.which('afconvert'):
        voices = subprocess.check_output(['say', '-v', '?'], text=True)
        if any(line.startswith('Tingting ') for line in voices.splitlines()):
            wav = root / 'hello.wav'
            aiff = root / 'hello.aiff'
            subprocess.run(['say', '-v', 'Tingting', '-o', str(aiff), '你好！'], check=True, timeout=10)
            subprocess.run(['afconvert', '-f', 'WAVE', '-d', 'LEI16@16000', '-c', '1', str(aiff), str(wav)], check=True, timeout=10)
            with wave.open(str(wav)) as sound:
                hello = sound.readframes(sound.getnframes())
            # A short question preceded by table noise must still get through.
            path = root / 'hello.pcm'
            path.write_bytes(inputs['cup'] + hello)
            for mode in ('speech', 'cancel'):
                subprocess.run([sys.argv[1], '--check-vad', mode, str(path)], check=True, timeout=10)
