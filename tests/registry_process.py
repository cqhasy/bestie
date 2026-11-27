"""Exercise the package database lease and crash recovery across processes."""

import subprocess
import sys
import tempfile
import time
from pathlib import Path


def main():
    cli, fixture = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix="bestie-crash-") as sandbox:
        root = Path(sandbox)
        db = root / "host.db"
        marker = root / "ready.txt"
        lock = root / "host.db.bestie-lock"
        alternate = root / "alternate"
        alternate.mkdir()
        source = root / "data.txt"
        source.write_bytes(b"synthetic user data")

        def call(path, *args, expected=0):
            result = subprocess.run([cli, path, *args], capture_output=True, text=True, timeout=5)
            assert result.returncode == expected, (args, result.returncode, result.stdout, result.stderr)
            return result

        worker = subprocess.Popen([fixture, db, marker], stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 10
            while not marker.exists() or marker.read_bytes() != b"ready\n":
                if worker.poll() is not None or time.monotonic() >= deadline:
                    raise AssertionError("crash fixture did not reach the uncommitted write")
                time.sleep(0.015)
            assert lock.is_file() and (root / "host.db-journal").stat().st_size > 0
            for verb in [("list",), ("uninstall", "test.crash", "1.0.0"), ("compact",), ("configure", "1")]:
                assert "in use" in call(alternate / ".." / db.name, *verb, expected=3).stderr
        finally:
            if worker.poll() is None:
                worker.kill()
            _, stderr = worker.communicate(timeout=5)
            if stderr:
                print(stderr.decode(errors="replace"), file=sys.stderr)

        # A zero-byte sidecar is kept but no stale PID or manual deletion is needed.
        assert lock.is_file()
        deadline = time.monotonic() + 5
        while True:
            recovered = subprocess.run([cli, db, "list"], capture_output=True, text=True, timeout=5)
            if recovered.returncode != 3 or time.monotonic() >= deadline:
                break
            time.sleep(0.015)
        assert recovered.returncode == 0, recovered.stderr
        assert recovered.stdout.splitlines() == [
            "revision 1",
            "installed test.crash 1.0.0 descriptor-only",
            "bound sample test.crash 1.0.0 sample",
        ], recovered.stdout
        call(db, "uninstall", "test.crash", "1.0.0", expected=1)
        call(db, "configure", "1")
        call(db, "uninstall", "test.crash", "1.0.0")
        assert call(db, "list").stdout.splitlines() == ["revision 2"]
        assert source.read_bytes() == b"synthetic user data"

        # A lock sidecar is not a DB name, and hard links must not make a
        # second sidecar for the same DB. Some test filesystems forbid links.
        call(lock, "list", expected=1)
        alias = root / "db-hardlink"
        try:
            alias.hardlink_to(db)
        except (AttributeError, OSError):
            pass
        else:
            assert "hard-linked" in call(alias, "list", expected=1).stderr
            alias.unlink()


if __name__ == "__main__":
    main()
