#!/usr/bin/env python3
#
# Copyright 2026, Renga contributors.
# Distributed under the terms of the MIT License.
#
"""Tests renga_bridge on the build host or on Renga.

Usage: bridge_test.py <renga_bridge binary>

Runs against a temporary home folder. A reset is simulated by ending the
server and removing the shared memory object that lives as long as a boot;
on Linux that is a file in /dev/shm, on Renga in /var/shared_memory.
"""

import base64
import http.client
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

BINARY = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else None
BOOT_OBJECT = "renga_bridge_boot_%d" % os.getuid()
PNG = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlE"
    "QVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==")


def forget_boot():
    for folder in ("/dev/shm", "/var/shared_memory"):
        try:
            os.unlink(os.path.join(folder, BOOT_OBJECT))
        except OSError:
            pass


class BridgeTest(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.mkdtemp(prefix="bridge")
        self.dir = os.path.join(self.home, "config/settings/renga_bridge")
        self.logs = os.path.join(self.home, "log")
        os.makedirs(os.path.join(self.logs, "crash"))
        os.makedirs(os.path.join(self.home, "Desktop"))
        os.makedirs(os.path.join(self.home, "bin"))
        self.env = dict(os.environ, HOME=self.home,
            PATH=self.home + "/bin:" + os.environ["PATH"])
        self.server = None
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        forget_boot()

    def tearDown(self):
        self.stop()
        forget_boot()
        shutil.rmtree(self.home)

    # helpers

    def cli(self, *args, code=0):
        result = subprocess.run([BINARY, *args], env=self.env,
            capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, code, result.stderr)
        return result.stdout + result.stderr

    def configure(self, *abilities):
        self.cli("on")
        for ability in abilities:
            self.cli("allow", ability)
        path = os.path.join(self.dir, "settings")
        with open(path) as f:
            lines = [l for l in f if l.split(" ")[0] not in
                ("port", "log_directory", "crash_directory")]
        with open(path, "w") as f:
            f.writelines(lines)
            f.write("port %d\nlog_directory %s\ncrash_directory %s/crash\n"
                % (self.port, self.logs, self.logs))

    def start(self):
        self.server = subprocess.Popen([BINARY, "serve"], env=self.env,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertIn("ready", self.server.stdout.readline())
        with open(os.path.join(self.dir, "token")) as f:
            self.token = f.read().strip()

    def stop(self):
        if self.server is not None:
            alive = self.server.poll() is None
            self.server.kill()
            _, errors = self.server.communicate()
            self.server = None
            self.assertTrue(alive, "the server ended by itself: " + errors)
            self.assertNotIn("Sanitizer", errors)
            self.assertNotIn("runtime error", errors)

    def reset_machine(self):
        self.stop()
        forget_boot()
        self.start()

    def request(self, body, method="POST", path="/mcp", **headers):
        send = {"Authorization": "Bearer " + self.token,
            "Content-Type": "application/json"}
        send.update({k.replace("_", "-"): v for k, v in headers.items()})
        connection = http.client.HTTPConnection("127.0.0.1", self.port,
            timeout=30)
        connection.request(method, path, body,
            {k: v for k, v in send.items() if v is not None})
        answer = connection.getresponse()
        data = answer.read()
        connection.close()
        return answer.status, answer.headers, data

    def rpc(self, method, params=None):
        status, _, data = self.request(json.dumps({"jsonrpc": "2.0", "id": 7,
            "method": method, "params": params or {}}))
        self.assertEqual(status, 200)
        answer = json.loads(data)
        self.assertEqual(answer["id"], 7)
        return answer

    def call(self, tool, error=False, **arguments):
        result = self.rpc("tools/call",
            {"name": tool, "arguments": arguments})["result"]
        self.assertEqual(result["isError"], error, result)
        item = result["content"][0]
        return item["text"] if item["type"] == "text" else item

    # switches

    def test_off_by_default(self):
        self.cli("serve", code=1)
        status = self.cli("status")
        self.assertNotIn(" on", status)

    def test_abilities_are_separate_and_immediate(self):
        self.configure()
        self.start()
        with open(self.logs + "/syslog", "w") as f:
            f.write("line\n")
        self.assertIn("not allowed", self.call("read_log", True))
        self.assertIn("not allowed",
            self.call("run_command", True, command="true"))
        self.assertIn("not allowed", self.call("screenshot", True))
        self.cli("allow", "logs")
        self.assertEqual(self.call("read_log"), "line\n")
        self.assertIn("not allowed",
            self.call("run_command", True, command="true"))
        self.cli("deny", "logs")
        self.assertIn("not allowed", self.call("read_log", True))
        self.cli("off")
        self.assertIn("turned off", self.call("bridge_status", True))
        self.assertIn("REFUSED run_command", self.cli("log"))

    def test_files_are_private(self):
        self.configure()
        self.start()
        self.call("bridge_status")
        self.assertEqual(os.stat(self.dir).st_mode & 0o777, 0o700)
        for name in ("token", "audit.log"):
            mode = os.stat(os.path.join(self.dir, name)).st_mode
            self.assertEqual(mode & 0o777, 0o600, name)

    # who gets in

    def test_access(self):
        self.configure("commands")
        self.start()
        marker = self.home + "/ran"
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
            "params": {"name": "run_command",
                "arguments": {"command": "touch " + marker}}})
        for expected, headers in (
                (401, {"Authorization": None}),
                (401, {"Authorization": "Bearer "}),
                (401, {"Authorization": "Bearer " + "0" * 64}),
                (401, {"Authorization": "Bearer " + self.token[:-1]}),
                (401, {"Authorization": "Basic " + self.token}),
                (403, {"Origin": "https://example.com"}),
                (403, {"Origin": "http://127.0.0.1:%d" % self.port}),
                (403, {"Host": "example.com"}),
                (403, {"Host": "127.0.0.1.example.com:80"})):
            self.assertEqual(self.request(body, **headers)[0], expected,
                headers)
        self.assertFalse(os.path.exists(marker))
        self.assertEqual(self.request(body, path="/")[0], 404)
        self.assertEqual(self.request(None, method="GET")[0], 405)

        old = self.token
        self.cli("new-token")
        self.assertEqual(self.request(body)[0], 401)
        self.assertFalse(os.path.exists(marker))
        with open(os.path.join(self.dir, "token")) as f:
            self.token = f.read().strip()
        self.assertNotEqual(old, self.token)
        self.assertEqual(self.request(body)[0], 200)
        self.assertTrue(os.path.exists(marker))

    def test_only_this_computer(self):
        self.configure()
        self.start()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            try:
                probe.connect(("192.0.2.1", 9))
                address = probe.getsockname()[0]
            except OSError:
                self.skipTest("no network")
        if address.startswith("127."):
            self.skipTest("no network")
        with self.assertRaises(OSError):
            socket.create_connection((address, self.port), timeout=2).close()

    def raw(self, data, wait=3):
        with socket.create_connection(("127.0.0.1", self.port), 5) as s:
            s.settimeout(wait)
            try:
                s.sendall(data)
                s.shutdown(socket.SHUT_WR)
                answer = b""
                while True:
                    piece = s.recv(65536)
                    if not piece:
                        return answer
                    answer += piece
            except (ConnectionError, socket.timeout):
                return b""

    def test_broken_requests(self):
        self.configure()
        self.start()
        head = ("POST /mcp HTTP/1.1\r\nHost: localhost\r\n"
            "Authorization: Bearer %s\r\n" % self.token).encode()
        good = b'{"jsonrpc":"2.0","id":1,"method":"ping"}'
        for data, expected in (
                (b"\r\n\r\n", b"403"),
                (b"GARBAGE\r\n\r\n", b"403"),
                (b"X" * 70000, b""),
                (head + b"\r\n" + good, b"411"),
                (head + b"Content-Length: -1\r\n\r\n", b"411"),
                (head + b"Content-Length: 99999999999\r\n\r\n", b"411"),
                (head + b"Content-Length: 9999999\r\n\r\n", b"413"),
                (head + b"Content-Length: 5\r\nContent-Length: 40\r\n\r\n",
                    b"411"),
                (head + b"Transfer-Encoding: chunked\r\nContent-Length: 40"
                    b"\r\n\r\n", b"411"),
                (head + b"Content-Length: 500\r\n\r\n" + good, b""),
                (head + b"Content-Length: 40\r\n\r\n" + good, b"200")):
            answer = self.raw(data)
            if expected:
                self.assertTrue(answer.startswith(b"HTTP/1.1 " + expected),
                    (data[:80], answer[:80]))
        for body in (b"", b"[]", b"{", b"null", b"[" * 5000, b"\xff\xfe",
                b'{"jsonrpc":"2.0","id":{},"method":"ping"}',
                b'{"jsonrpc":"2.0","id":1,"method":5}',
                b'{"jsonrpc":"1.0","id":1,"method":"ping"}'):
            status, _, data = self.request(body)
            self.assertEqual(status, 200)
            self.assertIn("error", json.loads(data), body)
        self.assertEqual(self.rpc("ping")["result"], {})

    # protocol

    def test_protocol(self):
        self.configure()
        self.start()
        for wanted, given in (("2025-03-26", "2025-03-26"),
                ("2099-01-01", "2025-06-18")):
            result = self.rpc("initialize",
                {"protocolVersion": wanted})["result"]
            self.assertEqual(result["protocolVersion"], given)
        status, _, data = self.request(json.dumps({"jsonrpc": "2.0",
            "method": "notifications/initialized"}))
        self.assertEqual((status, data), (202, b""))
        tools = self.rpc("tools/list")["result"]["tools"]
        self.assertEqual(len(tools), 8)
        for tool in tools:
            self.assertEqual(tool["inputSchema"]["type"], "object")
        self.assertEqual(self.rpc("tools/call",
            {"name": "nothing"})["error"]["code"], -32602)
        self.assertEqual(self.rpc("nothing")["error"]["code"], -32601)

    def test_stream_starts_before_the_result(self):
        self.configure("commands")
        self.start()
        connection = http.client.HTTPConnection("127.0.0.1", self.port,
            timeout=30)
        begun = time.time()
        connection.request("POST", "/mcp", json.dumps({"jsonrpc": "2.0",
            "id": 1, "method": "tools/call", "params": {"name": "run_command",
                "arguments": {"command": "sleep 2; echo done"}}}),
            {"Authorization": "Bearer " + self.token,
                "Accept": "application/json, text/event-stream"})
        answer = connection.getresponse()
        self.assertLess(time.time() - begun, 1)
        self.assertEqual(answer.headers["Content-Type"], "text/event-stream")
        data = answer.read().decode()
        connection.close()
        line = [l for l in data.split("\n") if l.startswith("data: ")][0]
        self.assertIn("done",
            json.loads(line[6:])["result"]["content"][0]["text"])

    def test_stdio(self):
        self.configure()
        lines = "".join(json.dumps(m) + "\n" for m in (
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": "a", "method": "tools/call",
                "params": {"name": "bridge_status"}}))
        result = subprocess.run([BINARY, "stdio"], input=lines, env=self.env,
            capture_output=True, text=True, timeout=20)
        answers = [json.loads(l) for l in result.stdout.splitlines()]
        self.assertEqual([a["id"] for a in answers], [1, "a"])

    # commands

    def test_run_command(self):
        self.configure("commands")
        self.start()
        self.assertEqual(self.call("run_command",
            command="pwd; echo err >&2", directory=self.logs),
            "exit code 0\n%s\nerr\n" % os.path.realpath(self.logs))
        self.assertIn("exit code 3",
            self.call("run_command", True, command="exit 3"))
        self.assertIn("could not start", self.call("run_command", True,
            command="true", directory="/does/not/exist"))
        self.assertIn("a?b", self.call("run_command",
            command="printf 'a\\377b'"))
        self.assertIn("signal 9",
            self.call("run_command", True, command="kill -9 $$"))
        self.assertIn("exit code 0",
            self.call("run_command", command="cat"))  # stdin is empty

    def test_long_output_keeps_both_ends(self):
        self.configure("commands")
        self.start()
        text = self.call("run_command",
            command="echo FIRST; seq 1 400000; echo LAST")
        self.assertIn("FIRST", text)
        self.assertIn("LAST", text)
        self.assertIn("bytes left out", text)
        self.assertLess(len(text), 70000)
        left = int(text.split("[... ")[1].split(" ")[0])
        shown = text.replace("exit code 0\n", "", 1)
        shown = shown.replace("\n[... %d bytes left out ...]\n" % left, "")
        total = len("FIRST\nLAST\n") + sum(len(str(i)) + 1
            for i in range(1, 400001))
        self.assertEqual(len(shown) + left, total)

    def test_timeout_ends_the_whole_group(self):
        self.configure("commands")
        self.start()
        begun = time.time()
        text = self.call("run_command", True, timeout=1,
            command="trap '' TERM; (trap '' TERM; sleep 77; echo x) & "
                "echo $! ; yes")
        self.assertIn("timeout", text)
        self.assertLess(time.time() - begun, 8)
        child = int(text.split("\n")[1])
        time.sleep(0.3)
        state = subprocess.run(["ps", "-o", "stat=", "-p", str(child)],
            capture_output=True, text=True).stdout.strip()
        self.assertTrue(state == "" or state.startswith("Z"), state)

    def test_background_job_does_not_hold_the_call(self):
        self.configure("commands")
        self.start()
        begun = time.time()
        self.call("run_command", command="sleep 5 & echo started")
        self.assertLess(time.time() - begun, 3)

    def test_parallel_calls(self):
        self.configure("commands")
        self.start()
        answers = {}

        def work(i):
            answers[i] = self.call("run_command", command="echo n%d" % i,
                risky_step="step%d" % i)
        threads = [threading.Thread(target=work, args=(i,)) for i in range(12)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        for i in range(12):
            self.assertIn("n%d\n" % i, answers[i])
        self.assertNotIn("not finished", self.call("bridge_status"))

    # resets

    def interrupt(self, step, **more):
        """Starts a risky command and resets the machine while it runs."""
        def work():
            try:
                self.call("run_command", command="echo go > %s/go; sleep 30"
                    % self.home, risky_step=step, **more)
            except Exception:
                pass
        thread = threading.Thread(target=work)
        thread.start()
        while not os.path.exists(self.home + "/go"):
            time.sleep(0.02)
        os.unlink(self.home + "/go")
        self.reset_machine()
        thread.join()

    def test_reset_names_the_step(self):
        self.configure("commands")
        self.start()
        self.call("run_command", command="true", risky_step="harmless")
        self.assertIn("No step was interrupted", self.call("bridge_status"))
        self.interrupt("vk-external-share")
        text = self.call("bridge_status")
        self.assertIn("restarted while this was running", text)
        self.assertIn("vk-external-share", text)
        self.assertNotIn("harmless", text)

        # Twice in a row is enough: not again without the user.
        self.call("run_command", command="true", risky_step="other")
        self.interrupt("vk-external-share")
        self.assertIn("2 times in a row", self.call("bridge_status"))
        refused = self.call("run_command", True, command="echo hi",
            risky_step="vk-external-share")
        self.assertIn("Not run", refused)
        self.assertIn("exit code 0", self.call("run_command",
            command="true", risky_step="vk-external-share", force=True))
        # A success clears the count.
        self.assertIn("exit code 0", self.call("run_command",
            command="true", risky_step="vk-external-share"))

    def test_server_restart_is_not_a_reset(self):
        self.configure()
        self.start()
        self.assertIn("Saved", self.call("journal_begin", step="thinking"))
        self.stop()
        self.start()
        text = self.call("bridge_status")
        self.assertIn("No step was interrupted", text)
        self.assertIn("not finished", text)

    def test_journal(self):
        self.configure()
        self.start()
        saved = self.call("journal_begin", step="hang", note="look at BAR1")
        step = saved.split("ID ")[1].split("\n")[0]
        self.assertIn("no step", self.call("journal_finish", True, id="xx",
            result="?"))
        self.reset_machine()
        self.assertIn("look at BAR1", self.call("bridge_status"))
        self.assertIn("interrupted by a restart",
            self.call("journal_finish", True, id=step, result="fine"))

    def test_cut_off_journal(self):
        self.configure("commands")
        self.start()
        self.interrupt("first")
        with open(self.dir + "/journal.jsonl", "a") as f:
            f.write('{"event":"begin","id":"dead')
        self.assertIn("first", self.call("bridge_status"))
        self.interrupt("second")
        self.assertIn("second", self.call("bridge_status"))

    def test_unwritable_journal_stops_a_risky_step(self):
        self.configure("commands")
        self.start()
        os.mkdir(self.dir + "/journal.jsonl")
        self.assertIn("Not run", self.call("run_command", True,
            command="touch %s/ran" % self.home, risky_step="x"))
        self.assertFalse(os.path.exists(self.home + "/ran"))

    # reading

    def test_read_log(self):
        self.configure("logs")
        self.start()
        self.assertIn("no such log", self.call("read_log", True))
        with open(self.logs + "/syslog", "w") as f:
            for i in range(5000):
                f.write("KERN: line %d%s\n" % (i, " NVRM" if i % 1000 == 0
                    else ""))
        with open(self.logs + "/syslog.1", "w") as f:
            f.write("old\n")
        self.assertEqual(self.call("read_log", lines=2),
            "KERN: line 4998\nKERN: line 4999\n")
        self.assertEqual(self.call("read_log", contains="nvrm").count("\n"), 5)
        self.assertEqual(self.call("read_log", log="previous"), "old\n")
        self.assertIn("No matching", self.call("read_log", contains="zzz"))
        self.assertLessEqual(self.call("read_log", lines=10**12).count("\n"),
            2000)

    def test_crash_reports(self):
        self.configure("logs")
        self.start()
        self.assertIn("no crash reports", self.call("crash_reports"))
        with open(self.logs + "/crash/kernel-1.txt", "w") as f:
            f.write("PANIC: illegal usage\n")
        with open(self.home + "/Desktop/App-1-debug.report", "w") as f:
            f.write("report\n")
        with open(self.home + "/Desktop/private.txt", "w") as f:
            f.write("secret\n")
        os.symlink(self.home + "/Desktop/private.txt",
            self.home + "/Desktop/link.report")
        names = self.call("crash_reports")
        self.assertIn("kernel-1.txt", names)
        self.assertIn("App-1-debug.report", names)
        self.assertNotIn("link", names)
        self.assertIn("PANIC", self.call("crash_reports", name="kernel-1.txt"))
        for name in ("private.txt", "../Desktop/private.txt", "link.report",
                "/etc/passwd"):
            self.assertIn("no crash report",
                self.call("crash_reports", True, name=name))

    def test_screenshot(self):
        self.configure("screenshots")
        with open(self.home + "/shot.png", "wb") as f:
            f.write(PNG)
        tool = self.home + "/bin/screenshot"
        with open(tool, "w") as f:
            f.write("#!/bin/sh\necho \"$@\" > %s/args\nfor last; do :; done\n"
                "cp %s/shot.png \"$last\"\n" % (self.home, self.home))
        os.chmod(tool, 0o755)
        self.start()
        image = self.call("screenshot", active_window=True)
        self.assertEqual(base64.b64decode(image["data"]), PNG)
        with open(self.home + "/args") as f:
            self.assertTrue(f.read().startswith("-s -w -b /"))
        self.assertFalse([n for n in os.listdir(self.dir) if "shot" in n])
        with open(tool, "w") as f:
            f.write("#!/bin/sh\necho no display\n")
        self.assertIn("no display", self.call("screenshot", True))


if __name__ == "__main__":
    if BINARY is None:
        sys.exit(__doc__)
    unittest.main()
