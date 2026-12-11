#!/usr/bin/env python3
# SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise SupLAN UDP startup and restart in sd4linux with SRPC unavailable.

Build with -DSUPLAN_BUILD_TEST_HARNESS=ON.
Requires a working local multicast interface.
"""

import argparse
import pathlib
import socket
import subprocess
import tempfile
import time


def command(path, line):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
                client.settimeout(2)
                client.connect(str(path))
                client.sendall((line + "\n").encode())
                data = b""
                while b"\n" not in data:
                    part = client.recv(4096)
                    if not part:
                        break
                    data += part
                result = data.decode()
                if '"error":"busy"' not in result:
                    return result
        except (FileNotFoundError, ConnectionRefusedError):
            pass
        time.sleep(0.1)
    raise RuntimeError("debug socket unavailable: " + str(path))


def wait_for(check, description, processes, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if any(process.poll() is not None for process in processes):
            raise RuntimeError("sd4linux exited: " + description)
        if check():
            print("PASS:", description, flush=True)
            return
        time.sleep(0.1)
    raise RuntimeError("timed out: " + description)


def transport_is_disabled(path):
    status = command(path, "show-status")
    return ("transport=closed" in status and "transport_enabled=0" in status
            and "srpc_registered=0" in status)


def transport_is_enabled(path):
    status = command(path, "show-status")
    return ("transport=open" in status and "transport_enabled=1" in status
            and "srpc_registered=0" in status)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument("--port", type=int, default=2017)
    args = parser.parse_args()
    if not 0 < args.port <= 65535:
        parser.error("port must be within 1..65535")
    binary = args.binary.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="suplan-smoke-") as path:
        run = pathlib.Path(path)
        debug_socket = run / "debug.sock"
        config = run / "device.yaml"
        config.write_text(
            f"name: SupLAN smoke\nstate_files_path: {run}\nsecurity_level: 2\n"
            "supla:\n  proto: 30\n  server: 127.0.0.2\n"
            "  mail: suplan-smoke@example.invalid\n"
            "channels:\n  - type: VirtualRelay\n"
            f"suplan:\n  enabled: true\n  unicast_port: {args.port}\n")
        log = run / "device.log"
        with log.open("w") as output:
            process = subprocess.Popen(
                [str(binary), "--config", str(config), "--debug-socket",
                 str(debug_socket), "--debug-log-port", "0"],
                stdout=output, stderr=subprocess.STDOUT)
            try:
                wait_for(lambda: transport_is_enabled(debug_socket),
                         "SupLAN opens in normal startup", [process])
                if "OK" not in command(debug_socket, "transport off"):
                    raise RuntimeError("transport off failed")
                wait_for(lambda: transport_is_disabled(debug_socket),
                         "SupLAN transport can be disabled", [process])
                if "OK" not in command(debug_socket, "transport on"):
                    raise RuntimeError("transport on failed")
                wait_for(lambda: transport_is_enabled(debug_socket),
                         "SupLAN transport reopens", [process])
            except Exception:
                print(log.read_text(), flush=True)
                raise
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()


if __name__ == "__main__":
    main()
