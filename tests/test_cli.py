"""Client smoke tests using a mock local daemon; no model required.
Run with the real daemon stopped: python3 tests/test_cli.py /path/to/gogo
"""
import contextlib
import errno
import json
import os
import pty
import select
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

BIN = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else os.path.expanduser("~/.local/bin/gogo")
ENV = dict(os.environ, TERM="dumb", INPUTRC="/dev/null", NO_COLOR="1")


@contextlib.contextmanager
def mock_daemon(command, expected, explanation=""):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind("\0gogo.dale." + str(os.geteuid()))
        listener.listen(1)
        listener.settimeout(5)
        errors = []

        def serve():
            try:
                conn, _ = listener.accept()
                with conn:
                    conn.settimeout(5)
                    with conn.makefile("rb") as reader:
                        request = reader.readline()
                    if request != expected:
                        raise AssertionError((request, expected))
                    reply = json.dumps(dict(type="command", command=command, explanation=explanation), ensure_ascii=False)
                    conn.sendall(b"OK\n" + reply.encode("utf-8"))
            except Exception as exc:
                errors.append(exc)

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        try:
            yield
        finally:
            thread.join(6)
            if thread.is_alive():
                raise AssertionError("Mock daemon did not finish")
            if errors:
                raise errors[0]


def read_pty(fd, needle=None, timeout=5):
    out = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if needle is not None and needle in out:
            return bytes(out)
        if not select.select([fd], [], [], max(0, deadline - time.monotonic()))[0]:
            break
        try:
            chunk = os.read(fd, 4096)
        except OSError as exc:
            if exc.errno == errno.EIO:
                break
            raise
        if not chunk:
            break
        out.extend(chunk)
    if needle is not None and needle not in out:
        raise AssertionError(f"Prompt not found: {out!r}")
    return bytes(out)


@contextlib.contextmanager
def interactive(command):
    with mock_daemon(command, b"GEN test\n"):
        master, slave = pty.openpty()
        try:
            proc = subprocess.Popen([BIN, "-c", "test"], stdin=slave, stdout=slave,
                                    stderr=slave, env=ENV)
        finally:
            os.close(slave)
        try:
            read_pty(master, ("> " + command).encode())
            yield proc, master
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=5)
            os.close(master)


class ClientTests(unittest.TestCase):
    def test_help(self):
        result = subprocess.run([BIN, "--help"], capture_output=True, check=True)
        self.assertIn(b"-c <request>", result.stdout)

    def test_noninteractive(self):
        result = subprocess.run([BIN, "-c", "test"], capture_output=True, input=b"")
        self.assertEqual(result.returncode, 2)
        self.assertIn(b"requires an interactive terminal", result.stderr)

    def test_direct_execution(self):
        with mock_daemon("printf EXECUTED", b"ASK test\n"):
            result = subprocess.run([BIN, "test"], capture_output=True,
                                    check=True, env=ENV)
        self.assertEqual(result.stdout, b"Shell command: printf EXECUTED\nEXECUTED")

    def test_literal_utf8(self):
        command = "printf 'Привет 😀'"
        with mock_daemon(command, b"ASK test\n", "Muestra свободное место на дисках"):
            result = subprocess.run([BIN, "test"], capture_output=True,
                                    check=True, env=ENV)
        self.assertEqual(result.stdout, ("Shell command: " + command + "\nПривет 😀").encode("utf-8"))

    def test_unknown_option(self):
        result = subprocess.run([BIN, "--unknown", "test"], capture_output=True, env=ENV)
        self.assertEqual(result.returncode, 2)
        self.assertIn(b"Unknown option", result.stderr)

    def test_enter_and_no_early_execution(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "created")
            with interactive("touch " + path) as (proc, master):
                self.assertFalse(os.path.exists(path))
                self.assertIsNone(proc.poll())
                os.write(master, b"\r")
                read_pty(master)
                self.assertEqual(proc.wait(timeout=5), 0)
                self.assertTrue(os.path.exists(path))

    def test_edit_before_execution(self):
        with interactive("printf ORIGINAL") as (proc, master):
            os.write(master, b"\x15printf 'EDITED\\n'\r")
            out = read_pty(master)
            self.assertEqual(proc.wait(timeout=5), 0)
            self.assertIn(b"\r\nEDITED\r\n", out)

    def test_parent_builtin_after_edit(self):
        with interactive("printf ORIGINAL") as (proc, master):
            os.write(master, b"\x15cd /\r")
            out = read_pty(master)
            self.assertEqual(proc.wait(timeout=5), 0)
            self.assertIn(b"Copy this command into your shell:\r\ncd /", out)

    def test_cancel(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "not-created")
            with interactive("touch " + path) as (proc, master):
                proc.send_signal(signal.SIGINT)
                read_pty(master)
                proc.wait(timeout=5)
                self.assertFalse(os.path.exists(path))


if __name__ == "__main__":
    unittest.main()
