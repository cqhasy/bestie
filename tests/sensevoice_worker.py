"""The real decoder must reject missing/wrong weights before announcing ready."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix='bestie-asr-') as tmp:
    # Same-sized invalid bytes must not pass merely because the file exists.
    dest = Path(tmp)
    with (dest / 'model.int8.onnx').open('wb') as bad:
        bad.truncate(239233841)
    (dest / 'tokens.txt').write_bytes(b'\x00' * 315894)
    result = subprocess.run([sys.argv[1], tmp], input=b'', capture_output=True, timeout=10)
    assert result.returncode == 2 and json.loads(result.stdout) == {'type': 'bad_model'}, result
