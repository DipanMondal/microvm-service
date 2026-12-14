#!/usr/bin/env python3
"""Real HTTP + KVM integration test. Only standard-library Python is used.
The service and guest execution remain C++.
"""
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time


def unused_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def run(server, busybox):
    port = unused_port()  # Small bind race; a failed server startup fails the test.
    with tempfile.TemporaryDirectory(prefix="microvm-http-") as temp:
        base = Path(temp) / "instances"
        base.mkdir(mode=0o700)
        log = Path(temp) / "server.log"
        with log.open("w+") as output:
            proc = subprocess.Popen([server, str(base), busybox, str(port)],
                                    cwd=temp, stdout=output, stderr=subprocess.STDOUT,
                                    start_new_session=True)
            def request(method, path, payload=None, expected=200, headers=None, raw=None):
                conn = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
                h = {"X-MicroVM-Client": "local"}
                data = raw
                if payload is not None:
                    data = json.dumps(payload)
                    h["Content-Type"] = "application/json"
                if headers:
                    h.update(headers)
                try:
                    conn.request(method, path, body=data, headers=h)
                    res = conn.getresponse()
                    content = res.read()
                    if res.status != expected:
                        raise AssertionError(f"{method} {path}: {res.status} != {expected}: {content!r}")
                    return json.loads(content) if content else None
                finally:
                    conn.close()

            def wait_for(id_, predicate, seconds=15):
                deadline = time.monotonic() + seconds
                while time.monotonic() < deadline:
                    vm = request("GET", f"/api/v1/vms/{id_}")
                    if predicate(vm):
                        return vm
                    time.sleep(0.025)
                raise AssertionError(f"VM {id_} timed out")

            def create(script, **kw):
                obj = request("POST", "/api/v1/vms", {"workload_script": script, **kw}, 202)
                assert obj["accepted"] is True and isinstance(obj["id"], str)
                return obj["id"]

            try:
                deadline = time.monotonic() + 10
                while True:
                    if proc.poll() is not None or time.monotonic() > deadline:
                        raise AssertionError("Server failed to start")
                    try:
                        assert request("GET", "/health")["status"] == "ok"
                        break
                    except (ConnectionError, OSError):
                        time.sleep(0.05)
                request("GET", "/not-an-api.txt", expected=404)
                request("GET", "/health", expected=403, headers={"Host": "example.test"})
                request("GET", "/health", expected=403, headers={"Origin": "https://example.test"})
                request("POST", "/api/v1/vms", {"workload_script": "exit 0"}, 403,
                        headers={"X-MicroVM-Client": ""})
                request("POST", "/api/v1/vms", expected=415, raw="{}")
                request("POST", "/api/v1/vms", expected=400, raw="{", headers={"Content-Type": "application/json"})
                request("POST", "/api/v1/vms", expected=400,
                        raw='{"workload_script":"exit 0","vcpus":1,"vcpus":2}',
                        headers={"Content-Type": "application/json"})
                for invalid in ({"vcpus": 256}, {"vcpus": 1.0}, {"vcpus": True},
                                {"memory_mib": 127}, {"rootfs": "/"}, {"workload_script": ""}):
                    request("POST", "/api/v1/vms", {"workload_script": "exit 0", **invalid}, 400)
                request("GET", "/api/v1/vms/18446744073709551616", expected=400)
                request("GET", "/api/v1/vms/999999", expected=404)
                request("DELETE", "/health", expected=405)

                one = create("#!/bin/sh\nexit 17\n", vcpus=1, memory_mib=128)
                vm = wait_for(one, lambda v: v["terminal"])
                assert vm["state"] == "exited" and vm["exit"]["status"] == 17, vm
                assert vm["resources"] == {"vcpus": 1, "memory_mib": 128}
                assert request("GET", "/api/v1/resources")["vms"] == 0
                assert any(v["id"] == one for v in request("GET", "/api/v1/vms")["vms"])
                request("DELETE", f"/api/v1/vms/{one}", expected=204)
                request("GET", f"/api/v1/vms/{one}", expected=404)

                ids = [create("#!/bin/sh\n/bin/busybox sleep 30\n") for _ in range(4)]
                assert request("GET", "/api/v1/resources") == {"vms": 4, "vcpus": 4, "memory_mib": 512}
                request("POST", "/api/v1/vms", {"workload_script": "exit 0"}, 503)
                request("DELETE", f"/api/v1/vms/{ids[0]}", expected=409)
                for id_ in ids:
                    request("POST", f"/api/v1/vms/{id_}/stop", expected=202)
                for id_ in ids:
                    vm = wait_for(id_, lambda v: v["terminal"])
                    assert vm["state"] in ("exited", "canceled"), vm
                    request("DELETE", f"/api/v1/vms/{id_}", expected=204)
                assert request("GET", "/api/v1/resources")["vms"] == 0
                assert not list(base.iterdir()), "Leaked instance directories"

                last = create("#!/bin/sh\n/bin/busybox sleep 30\n")
                wait_for(last, lambda v: v["state"] == "starting" or v["terminal"])
                proc.send_signal(signal.SIGTERM)
                assert proc.wait(timeout=20) == 0
                assert not list(base.iterdir()), "Shutdown leaked instance directories"
                print("HTTP API INTEGRATION TEST: PASSED")
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        os.killpg(proc.pid, signal.SIGKILL)
                        proc.wait(timeout=5)
                if proc.returncode != 0:
                    output.flush()
                    print(log.read_text(errors="replace"), file=sys.stderr)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("Usage: test_http_api.py <microvm_server> <busybox>")
    run(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()))
