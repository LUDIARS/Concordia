# Domain: configuration
"""Run the installed parent with synthetic secrets only. Never echo child output."""
import base64
import http.client
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import unittest

BINARY = Path(sys.argv.pop(1)).resolve()


class LocalKeys(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name).resolve()
        self.db = self.base / "data" / "cc.db"
        self.db.parent.mkdir()
        self.epoch = self.base / "epoch"
        self.private = self.base / "keys"
        self.bundle = self.private / "parent.keys"
        self.exported = self.private / "admin.token"
        self.sensitive = []
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            self.port = sock.getsockname()[1]
        self.env = {k: os.environ[k] for k in ("PATH", "SystemRoot", "LD_LIBRARY_PATH") if k in os.environ}
        self.env.update(HOME=str(self.base), CONCORDIA_MODE="org", CONCORDIA_HOST="127.0.0.1",
                        CONCORDIA_DB_CREATE="1", CONCORDIA_DB_PATH=str(self.db), CONCORDIA_PORT=str(self.port),
                        CONCORDIA_SESSION_RUNS="1", CONCORDIA_SESSION_RUN_EPOCH_PATH=str(self.epoch),
                        CONCORDIA_LOCAL_SECRETS_DIR=str(self.private))

    def start(self, op=None):
        args = [str(BINARY)] + (["--local-admin-" + op] if op else [])
        proc = subprocess.Popen(args, cwd=self.base, env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(self.finish, proc)
        return proc

    def finish(self, proc, code=None):
        if proc.stdout.closed:
            return
        if proc.poll() is None and code is None:
            proc.terminate()
        try:
            out, err = proc.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.communicate()
            self.fail("parent did not stop or refused operation unexpectedly started")
        self.assertFalse(any(s in out + err for s in self.sensitive))
        if code is not None:
            self.assertEqual(proc.returncode, code)
        elif os.name == "posix":
            self.assertEqual(proc.returncode, 0)

    def command(self, op=None, code=2):
        self.finish(self.start(op), code)

    def request(self, admin=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=2)
        try:
            if admin is None:
                conn.request("GET", "/v1/session-runs/ledger")
            else:
                conn.request("POST", "/v1/admin/session-runs/targets", b"{}",
                             {"Content-Type": "application/json", "x-concordia-admin-token": admin})
            response = conn.getresponse()
            return response.status, response.read()
        finally:
            conn.close()

    def ready(self, proc):
        for _ in range(200):
            self.assertIsNone(proc.poll())
            try:
                status, data = self.request()
                self.assertEqual(status, 200)
                info = json.loads(data)
                self.assertFalse(info["halted"])
                self.assertTrue(info["ledgerEpoch"])
                self.sensitive.extend(self.bundle.read_bytes().splitlines()[2:5])
                return info["ledgerEpoch"]
            except OSError:
                time.sleep(0.05)
        self.fail("no ledger response")

    def boot(self):
        proc = self.start()
        epoch = self.ready(proc)
        self.finish(proc)
        return epoch

    def export(self):
        self.command("export", 0)
        admin = self.exported.read_bytes()
        self.sensitive.append(admin)
        self.command("export")  # exclusive creation
        if os.name == "posix":
            self.assertEqual(self.exported.stat().st_mode & 0o7777, 0o600)
        self.exported.unlink()
        return admin

    def test_restart_and_auth(self):
        epoch = self.boot()
        first = self.bundle.read_bytes()
        slots = first.splitlines()[2:5]
        self.assertTrue(len(set(slots)) == 3 and all(len(bytes.fromhex(x.decode())) == 32 for x in slots))
        admin = self.export()
        self.assertTrue(admin == slots[0])
        self.env.pop("CONCORDIA_DB_CREATE")
        self.assertEqual(self.boot(), epoch)
        self.assertTrue(self.bundle.read_bytes() == first)
        self.command("revoke", 0)
        self.command("export")
        self.command()
        self.command("rotate", 0)
        new = self.export()
        self.assertTrue(new != admin and self.bundle.read_bytes().splitlines()[3:5] == slots[1:])
        proc = self.start()
        self.assertEqual(self.ready(proc), epoch)
        self.assertIn(self.request(admin)[0], (401, 403))
        self.assertEqual(self.request(new)[0], 400)  # authorized, invalid synthetic body
        self.finish(proc)

    def test_parallel(self):
        pair = [self.start(), self.start()]
        for _ in range(200):
            if any(p.poll() is not None for p in pair):
                break
            time.sleep(0.05)
        self.assertEqual(sum(p.poll() is None for p in pair), 1)
        winner = next(p for p in pair if p.poll() is None)
        self.finish(next(p for p in pair if p is not winner), 2)
        self.ready(winner)
        self.command("rotate")
        self.command("export")
        self.finish(winner)

    def test_no_regeneration(self):
        self.command("rotate")
        for path in [self.db, self.epoch, Path(str(self.db) + "-wal")]:
            path.touch()
            self.command()
            self.assertFalse(self.private.exists())
            path.unlink()
        epoch = self.boot()
        original = self.bundle.read_bytes()
        self.bundle.unlink()
        self.command()
        self.assertFalse(self.bundle.exists())
        self.private.rename(self.base / "lost")
        self.command()
        self.assertFalse(self.private.exists())
        (self.base / "lost").rename(self.private)
        if os.name == "posix":
            self.bundle.touch(mode=0o600)
            for broken in (b"", original[:81], original[:-4] + b"XYZ\n"):
                self.bundle.write_bytes(broken)
                self.command()
                self.assertTrue(self.bundle.read_bytes() == broken)
            self.bundle.write_bytes(original)
            (self.private / "pending").touch()
            self.command()
            (self.private / "pending").unlink()
            self.assertEqual(self.boot(), epoch)

    @unittest.skipUnless(os.name == "posix", "POSIX permissions")
    def test_permissions(self):
        self.boot()
        for path, mode in [(self.bundle, 0o600), (self.private, 0o700)]:
            self.assertEqual(path.stat().st_mode & 0o7777, mode)
            path.chmod(mode | 0o040)
            self.command()
            path.chmod(mode)
            saved = self.base / "saved"
            path.rename(saved)
            path.symlink_to(saved)
            self.command()
            path.unlink()
            saved.rename(path)
        os.link(self.bundle, self.base / "link")
        self.command()
        (self.base / "link").unlink()
        self.exported.symlink_to(self.db)
        self.command("export")
        self.bundle.unlink()
        os.mkfifo(self.bundle, 0o600)
        self.command()

    def test_existing_sources(self):
        admin = secrets.token_hex(32)
        legacy = base64.b64encode(secrets.token_bytes(32))
        self.env["CONCORDIA_ADMIN_TOKEN"] = admin
        (self.base / "concordia.secret.key").write_bytes(legacy)
        self.sensitive.extend([admin.encode(), legacy])
        epoch = self.boot()
        self.assertFalse(any(s in self.bundle.read_bytes() for s in [admin.encode(), legacy]))
        self.command("export")
        self.command("rotate")
        del self.env["CONCORDIA_ADMIN_TOKEN"]
        self.command()
        self.env["CONCORDIA_ADMIN_TOKEN"] = admin
        self.env["CONCORDIA_SECRET_KEY"] = secrets.token_hex(32)
        self.command()
        del self.env["CONCORDIA_SECRET_KEY"]
        self.assertEqual(self.boot(), epoch)
        (self.base / "concordia.secret.key").unlink()
        self.command()


if __name__ == "__main__":
    unittest.main(verbosity=2)
