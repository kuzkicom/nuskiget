# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise the real command line against a local range server."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading

DATA = bytes(range(255)) * 1200
DIGEST = hashlib.sha256(DATA).hexdigest()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        match = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        lo = int(match[1]) if match else 0
        hi = min(int(match[2]) + 1, len(DATA)) if match and match[2] else len(DATA)
        self.send_response(206 if match else 200)
        if match:
            self.send_header("Content-Range", f"bytes {lo}-{hi-1}/{len(DATA)}")
        self.send_header("Content-Length", str(hi-lo))
        self.send_header("ETag", '"fixture"')
        self.end_headers()
        self.wfile.write(DATA[lo:hi])


def main():
    exe = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        root = Path(tmp)
        url = f"http://127.0.0.1:{server.server_port}/file?key=private"
        cmd = [exe, "--download", url, "--save-dir", root, "--data-dir", root / "state",
               "--connections", "2", "--limit-kib", "2048", "--collection", "test"]

        def run(name, code, digest=DIGEST):
            proc = subprocess.run([*cmd, "--output-name", name, "--sha256", digest],
                                  capture_output=True, text=True, encoding="utf-8", timeout=30)
            assert proc.returncode == code, (proc.returncode, proc.stdout, proc.stderr)
            assert "key=private" not in proc.stdout + proc.stderr
            if code != 2:
                result = json.loads(proc.stdout)
                assert result["ok"] == (code == 0), result
                return result

        run("../escape", 2)
        run("invalid", 2, "abc")
        for cycle in range(2):
            result = run("release.bin", 0)
            assert result["bytes"] == len(DATA) and result["sha256"] == DIGEST, result
            assert (root / result["file"]).read_bytes() == DATA
            if not cycle:
                (root / "release.bin").write_bytes(b"local")
        assert (root / "release.bin").read_bytes() == b"local"
        assert (root / "state" / "automation").is_dir()
        assert run("bad.bin", 1, "0"*64)["error"]
        assert not (root / "bad.bin").exists()
        server.shutdown()


if __name__ == "__main__":
    main()
