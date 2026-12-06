"""Subprocess crash and CLI tests; no mock file writes or network."""
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

CLI, CHILD = sys.argv[1:3]
sys.argv[1:] = []

class ProcessRecovery(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.log = pathlib.Path(self.tmp.name) / "queue.wal"

    def invoke(self, *args, code=0):
        proc = subprocess.run([CLI, str(self.log), *map(str,args)],
                              capture_output=True, text=True, timeout=15)
        self.assertEqual(proc.returncode, code, proc.stderr)
        return json.loads(proc.stdout) if code == 0 else proc.stderr

    def crash(self, point):
        proc = subprocess.run([CHILD, str(self.log), point], timeout=15)
        self.assertEqual(proc.returncode, 77)

    def test_torn_record_after_header(self):
        self.invoke("enqueue", "base", "base-key", 0, 3)
        size = self.log.stat().st_size
        self.crash("header")
        recovery = self.invoke("recovery")
        self.assertEqual(recovery, {"records": 1, "discarded_tail_bytes": 24})
        self.assertEqual(self.log.stat().st_size, size)
        self.assertEqual(len(self.invoke("list")), 1)
        self.assertEqual(self.invoke("enqueue", "new", "new-key", 0, 3)["id"], 2)

    def test_complete_unsynced_process_crash(self):
        self.crash("payload")
        # Process exit is not a power cut. Full writes on the host normally survive;
        # the documented contract permits either outcome before sync.
        jobs = self.invoke("list")
        self.assertIn(len(jobs), (0, 1))
        if jobs:
            self.assertEqual(jobs[0]["key"], "crash-key")
        self.assertEqual(self.invoke("enqueue", "crash payload", "crash-key", 0, 3)["id"], 1)

    def test_synced_record_survives_before_ack(self):
        self.crash("sync")
        jobs = self.invoke("list")
        self.assertEqual(len(jobs), 1)
        self.assertEqual(jobs[0]["payload"], "crash payload")
        self.assertEqual(self.invoke("enqueue", "crash payload", "crash-key", 0, 3)["id"], jobs[0]["id"])
        self.assertEqual(len(self.invoke("list")), 1)

    def test_process_lock_and_release(self):
        proc = subprocess.Popen([CHILD, str(self.log), "hold"],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), "ready")
            self.assertIn("error", self.invoke("list", code=1))
        finally:
            proc.kill()
            proc.communicate(timeout=10)
        self.assertEqual(self.invoke("list"), [])

    def test_lease_after_process_exit(self):
        jid = self.invoke("enqueue", "task", "key", 0, 2)["id"]
        first = self.invoke("reserve", "worker1", 10, 5)
        self.assertIsNone(self.invoke("reserve", "worker2", 14, 5))
        second = self.invoke("reserve", "worker2", 15, 5)
        self.assertEqual(second["id"], jid)
        self.assertNotEqual(first["token"], second["token"])
        self.invoke("ack", jid, first["token"], 16, code=3)
        self.invoke("ack", jid, second["token"], 16)
        self.assertEqual(self.invoke("get", jid)["state"], "succeeded")

    def test_corrupt_header_preserved(self):
        self.invoke("enqueue", "task", "key", 0, 2)
        data = bytearray(self.log.read_bytes())
        data[4] ^= 1
        self.log.write_bytes(data)
        self.assertIn("invalid WAL header", self.invoke("list", code=1))
        self.assertEqual(self.log.read_bytes(), data)

if __name__ == "__main__":
    unittest.main(verbosity=2)
