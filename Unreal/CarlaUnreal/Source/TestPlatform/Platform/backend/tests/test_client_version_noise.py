"""The native client's version-mismatch warning must stay out of the terminal.

The CARLA Python client library compares its own version string with the
simulator's *exactly* and prints a three-line WARNING when they differ. This
build's simulator reports "1.0-1fd066f84-dirty" (a git-describe string) while
the installed wheel reports "1.0", so every world query printed the block:

    WARNING: Version mismatch detected: You are trying to connect to a
             simulator that might be incompatible with this API
    WARNING: Client API version     = 1.0
    WARNING: Simulator API version  = 1.0-1fd066f84-dirty

The two sides are the same code -- the backend checks the versions itself, by
major version (carla_bridge.version_check) and reports the result in
/health -- so the warning is noise, and the backend queries the world
repeatedly, so it repeats.

The library prints it from get_world(), not from the connect, so filtering
one connect window would only hide the first occurrence: the filter is
installed once for the whole process and drops exactly that block. Nothing
else is discarded -- a failed handshake, an OpenDRIVE parse error, uvicorn's
own log lines all still reach the terminal.

Run with ``python -m unittest discover -s tests``.
"""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from app import carla_bridge

BACKEND_ROOT = Path(__file__).resolve().parent.parent

NOISE = (
    "WARNING: Version mismatch detected: You are trying to connect to a "
    "simulator that might be incompatible with this API\n"
    "WARNING: Client API version     = 1.0\n"
    "WARNING: Simulator API version  = 1.0-1fd066f84-dirty\n"
)


class VersionNoiseTest(unittest.TestCase):
    def test_the_three_warning_lines_are_recognised(self):
        for line in NOISE.splitlines(keepends=True):
            self.assertTrue(carla_bridge._is_version_noise(line.encode("utf-8")),
                            line)

    def test_ordinary_output_is_not_recognised_as_noise(self):
        for line in ("INFO: Waiting for the simulator...\n",
                     "ERROR: unable to parse the OpenDRIVE XML string\n",
                     "INFO:     127.0.0.1:1 - \"GET /health HTTP/1.1\" 200 OK\n"):
            self.assertFalse(
                carla_bridge._is_version_noise(line.encode("utf-8")), line)

    def test_the_pump_forwards_everything_except_that_block(self):
        read_fd, write_fd = os.pipe()
        out = tempfile.TemporaryFile(mode="w+b")
        try:
            os.write(write_fd, (NOISE + "INFO: Waiting for the simulator...\n"
                                + "ERROR: unable to parse the OpenDRIVE XML "
                                  "string\n").encode("utf-8"))
            os.close(write_fd)
            carla_bridge._pump_stderr(read_fd, out.fileno())
            out.seek(0)
            text = out.read().decode("utf-8")
        finally:
            out.close()

        self.assertNotIn("Version mismatch detected", text)
        self.assertNotIn("Client API version", text)
        self.assertNotIn("Simulator API version", text)
        # Everything else still arrives: a swallowed error would be worse
        # than a noisy one.
        self.assertIn("Waiting for the simulator", text)
        self.assertIn("unable to parse the OpenDRIVE XML string", text)

    def test_a_failed_write_puts_the_real_stderr_back(self):
        # If the operator's terminal is gone, the pump must not die silently:
        # fd 2 would still point into a pipe nobody reads, the pipe's buffer
        # would fill up, and from then on every write the process made to
        # stderr would block for ever.
        read_fd, write_fd = os.pipe()
        out = tempfile.TemporaryFile(mode="w+b")
        saved_stderr = os.dup(2)
        try:
            os.write(write_fd, b"INFO: keep me\n")
            os.close(write_fd)
            with mock.patch.object(carla_bridge.os, "write",
                                   side_effect=OSError("terminal closed")):
                carla_bridge._pump_stderr(read_fd, out.fileno())
            # fd 2 is the real stderr again: a write to it lands there.
            os.write(2, b"after the failure\n")
            out.seek(0)
            self.assertIn("after the failure", out.read().decode("utf-8"))
        finally:
            os.dup2(saved_stderr, 2)
            os.close(saved_stderr)
            out.close()

    def test_installing_the_filter_silences_the_warning_for_the_process(self):
        # Run in a child process: the filter takes over the process's stderr,
        # which the test runner needs for its own report.
        code = (
            "import sys\n"
            "sys.path.insert(0, %r)\n"
            "from app import carla_bridge\n"
            "assert carla_bridge.install_stderr_filter()\n"
            "assert carla_bridge.install_stderr_filter()\n"
            "sys.stderr.write(%r)\n"
            "sys.stderr.write('INFO: Waiting for the simulator...\\n')\n"
            "sys.stderr.flush()\n"
            # The filter forwards on its own thread; give it a moment to
            # drain the pipe before the process exits.
            "import time; time.sleep(1.0)\n" % (str(BACKEND_ROOT), NOISE)
        )
        proc = subprocess.run([sys.executable, "-c", code],
                              capture_output=True, text=True, timeout=60)

        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("Version mismatch detected", proc.stderr)
        self.assertNotIn("Client API version", proc.stderr)
        self.assertNotIn("Simulator API version", proc.stderr)
        self.assertIn("Waiting for the simulator", proc.stderr)


if __name__ == "__main__":
    unittest.main()
