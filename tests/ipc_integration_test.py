#!/usr/bin/env python3
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parent.parent
BUILD = Path(os.environ.get("PLANAR_BUILD_DIR", ROOT / "build"))
PLANAR = BUILD / "planar"
PLANARCTL = BUILD / "planarctl"
COMMAND_MAX = 4095
OUTPUT_MAX = 256 * 1024


class Connection:
    def __init__(self, sock):
        self.sock = sock
        self.buffer = bytearray()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def __getattr__(self, name):
        return getattr(self.sock, name)

    def close(self):
        self.sock.close()


def connect(path, timeout=2):
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(timeout)
    sock.connect(str(path))
    return Connection(sock)


def receive_line(sock):
    data = sock.buffer
    while True:
        newline = data.find(b"\n")
        if newline >= 0:
            line = bytes(data[:newline + 1])
            del data[:newline + 1]
            return line
        chunk = sock.recv(4096)
        if not chunk:
            raise AssertionError(f"EOF before newline: {data!r}")
        data.extend(chunk)
        if len(data) > OUTPUT_MAX:
            raise AssertionError("unbounded test response")


def expect_disconnected(sock):
    try:
        while sock.recv(65536):
            pass
    except (ConnectionResetError, BrokenPipeError):
        return
    except socket.timeout as error:
        raise AssertionError("client was not disconnected") from error


def command(sock, value):
    sock.sendall(value + b"\n")
    response = receive_line(sock)
    return json.loads(response)


def run_framing(runtime, display):
    path = runtime / f"planar.{display}.sock"
    with connect(path) as sock:
        sock.sendall(b"get works")
        sock.settimeout(0.1)
        try:
            premature = sock.recv(1)
        except socket.timeout:
            premature = None
        assert premature is None, f"fragment executed early: {premature!r}"
        sock.settimeout(2)
        sock.sendall(b"paces\n")
        response = json.loads(receive_line(sock))
        assert response["ok"] is True
        assert len(response["data"]) == 9

    with connect(path) as sock:
        for byte in b"get border_width\n":
            sock.sendall(bytes([byte]))
        assert json.loads(receive_line(sock)) == {"ok": True, "data": 4}
        assert command(sock, b"get cursor_size") == {"ok": True, "data": 24}

    with connect(path) as sock:
        sock.sendall(b"get border_width\nget cursor_size\nget snap_enabled\n")
        assert json.loads(receive_line(sock)) == {"ok": True, "data": 4}
        assert json.loads(receive_line(sock)) == {"ok": True, "data": 24}
        assert json.loads(receive_line(sock)) == {"ok": True, "data": True}

    valid = b"rule nodecoration add " + b"x" * (COMMAND_MAX - len(b"rule nodecoration add "))
    assert len(valid) == COMMAND_MAX
    with connect(path) as sock:
        assert command(sock, valid)["ok"] is True
        response = command(sock, b"get nodecoration")
        assert response["ok"] is True
        assert len(response["data"][0]) == COMMAND_MAX - len(b"rule nodecoration add ")

    with connect(path) as sock:
        sock.sendall(b"x" * (COMMAND_MAX + 1) + b"\nget border_width\n")
        expect_disconnected(sock)
    with connect(path) as sock:
        assert command(sock, b"get border_width") == {"ok": True, "data": 4}
    print("PASS framing, one-byte writes, coalescing, and 4095/4096 boundaries")


def run_legacy_eof_client(runtime, display):
    path = runtime / f"planar.{display}.sock"
    with connect(path) as sock:
        sock.sendall(b"get border_width")
        sock.settimeout(0.1)
        try:
            premature = sock.recv(1)
        except socket.timeout:
            premature = None
        assert premature is None, f"unterminated command executed early: {premature!r}"
        sock.settimeout(2)
        sock.shutdown(socket.SHUT_WR)
        assert json.loads(receive_line(sock)) == {"ok": True, "data": 4}
        assert sock.recv(1) == b""

    with connect(path) as sock:
        sock.sendall(b"get border_width")
        sock.shutdown(socket.SHUT_WR)
        assert json.loads(receive_line(sock)) == {"ok": True, "data": 4}

    with connect(path) as sock:
        sock.shutdown(socket.SHUT_WR)
        assert sock.recv(1) == b""

    prefix = b"rule nodecoration add "
    with connect(path) as sock:
        for index in range(100):
            value = f"eof-large-{index:03d}-".encode() + b"e" * 70
            assert command(sock, prefix + value)["ok"] is True
        sock.sendall(b"get nodecoration")
        sock.shutdown(socket.SHUT_WR)
        response = receive_line(sock)
        assert len(response) > COMMAND_MAX
        assert json.loads(response)["ok"] is True
        assert sock.recv(1) == b""
    print("PASS legacy EOF commands, including backpressured large responses; persistent connections still require newlines")


def run_large_response_and_cli(runtime, display):
    path = runtime / f"planar.{display}.sock"
    prefix = b"rule nodecoration add "
    with connect(path) as sock:
        baseline = len(command(sock, b"get nodecoration")["data"])
        for index in range(100):
            value = f"large-response-{index:03d}-".encode() + bytes([97 + index % 26]) * 70
            assert command(sock, prefix + value)["ok"] is True
        sock.sendall(b"get nodecoration\n")
        response = receive_line(sock)
        assert len(response) > COMMAND_MAX, len(response)
        parsed = json.loads(response)
        assert parsed["ok"] is True
        assert len(parsed["data"]) == baseline + 100

    env = os.environ.copy()
    env["PLANAR_SOCKET"] = str(path)
    result = subprocess.run(
        [PLANARCTL, "get", "nodecoration"], env=env,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=3, check=False,
    )
    assert result.returncode == 0, result.stderr
    assert len(result.stdout) > COMMAND_MAX
    assert len(json.loads(result.stdout)["data"]) == baseline + 100
    print(f"PASS fragmented {len(response)}-byte response through socket and planarctl")


def fill_slow_subscriber(runtime, display):
    event_path = runtime / f"planar.{display}.event.sock"
    command_path = runtime / f"planar.{display}.sock"
    subscriber = connect(event_path, timeout=5)
    subscriber.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    time.sleep(0.05)
    probe = connect(command_path)
    start = time.monotonic()
    try:
        generated = 0
        for index in range(12000):
            group = f"slow-subscriber-{index:05d}-".encode() + b"g" * 3000
            probe.sendall(b"group create " + group + b"\n")
            response = receive_line(probe)
            assert json.loads(response)["ok"] is True
            probe.sendall(b"group delete " + group + b"\n")
            assert json.loads(receive_line(probe))["ok"] is True
            event = b" \"" + group + b"\"\n"
            generated += 2 * (len(b"group_create") + len(event))
            if generated > OUTPUT_MAX + 512 * 1024:
                break
            if time.monotonic() - start > 15:
                raise AssertionError("slow subscriber stalled command processing")
        else:
            raise AssertionError("event volume did not exceed the output bound")
        for index in range(100):
            probe.sendall(f"workspace {index % 9 + 1}\n".encode())
            assert json.loads(receive_line(probe))["ok"] is True
        probe.sendall(b"get border_width\n")
        assert json.loads(receive_line(probe)) == {"ok": True, "data": 4}
        expect_disconnected(subscriber)
    finally:
        probe.close()
        subscriber.close()
    elapsed = time.monotonic() - start
    assert elapsed < 15, elapsed
    print(f"PASS non-reading subscriber disconnected after {generated} event bytes; commands and probe remained responsive in {elapsed:.2f}s")


def run_oversize_response_disconnect(runtime, display):
    path = runtime / f"planar.{display}.sock"
    prefix = b"rule nodecoration add "
    with connect(path) as sock:
        for index in range(4000):
            value = f"oversize-response-{index:04d}-".encode() + b"z" * 70
            assert command(sock, prefix + value)["ok"] is True
        sock.sendall(b"get nodecoration\n")
        expect_disconnected(sock)
    with connect(path) as probe:
        assert command(probe, b"get border_width") == {"ok": True, "data": 4}
    print("PASS response above 256 KiB disconnects only its client; probe remains responsive")


def run_cli_fragmented_response():
    response = json.dumps({"ok": True, "data": "x" * 12000}, separators=(",", ":")).encode() + b"\n"
    with tempfile.TemporaryDirectory(prefix="planar-cli-test.") as directory:
        path = Path(directory) / "server.sock"
        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        server.bind(str(path))
        server.listen(1)
        errors = []

        def serve():
            try:
                conn, _ = server.accept()
                with conn:
                    request = bytearray()
                    while not request.endswith(b"\n"):
                        request.extend(conn.recv(3))
                    assert request == b"get workspaces\n"
                    for offset in range(0, len(response), 7):
                        conn.sendall(response[offset:offset + 7])
                        time.sleep(0.0005)
            except Exception as error:
                errors.append(error)
            finally:
                server.close()

        thread = threading.Thread(target=serve)
        thread.start()
        env = os.environ.copy()
        env["PLANAR_SOCKET"] = str(path)
        result = subprocess.run(
            [PLANARCTL, "get", "workspaces"], env=env,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=5, check=False,
        )
        thread.join(timeout=2)
        assert not thread.is_alive()
        assert not errors, errors
        assert result.returncode == 0, result.stderr
        assert result.stdout == response
        assert len(result.stdout) > COMMAND_MAX
    print("PASS planarctl reassembles a fragmented response larger than 4095 bytes")


def main():
    if not PLANAR.is_file() or not PLANARCTL.is_file():
        raise SystemExit(f"build planar and planarctl first; expected them in {BUILD}")
    run_cli_fragmented_response()
    with tempfile.TemporaryDirectory(prefix="planar-ipc-test.") as directory:
        runtime = Path(directory)
        home = runtime / "home"
        home.mkdir()
        log_path = runtime / "planar.log"
        env = os.environ.copy()
        for name in ("LD_LIBRARY_PATH", "LD_PRELOAD", "WAYLAND_DISPLAY", "DISPLAY",
                     "PLANAR_SOCKET", "PLANAR_EVENT_SOCKET"):
            env.pop(name, None)
        env.update({
            "HOME": str(home),
            "XDG_RUNTIME_DIR": str(runtime),
            "WLR_BACKENDS": "headless",
            "WLR_HEADLESS_OUTPUTS": "1",
            "WLR_RENDERER_FORCE_SOFTWARE": "1",
            "LD_LIBRARY_PATH": str(BUILD / "subprojects" / "scenefx"),
        })
        if "NIX_MESA" in os.environ:
            mesa = Path(os.environ["NIX_MESA"])
            env.update({
                "__EGL_VENDOR_LIBRARY_FILENAMES": str(mesa / "share/glvnd/egl_vendor.d/50_mesa.json"),
                "GBM_BACKENDS_PATH": str(mesa / "lib/gbm"),
                "LIBGL_DRIVERS_PATH": str(mesa / "lib/dri"),
            })
        try:
            with log_path.open("wb") as log:
                process = subprocess.Popen([PLANAR], env=env, stdout=log, stderr=log)
                try:
                    command_path = None
                    for _ in range(100):
                        if process.poll() is not None:
                            raise AssertionError(f"planar exited early: {log_path.read_text()}")
                        candidates = [p for p in runtime.glob("planar.*.sock")
                                      if not p.name.endswith(".event.sock")]
                        if candidates:
                            command_path = candidates[0]
                            break
                        time.sleep(0.05)
                    assert command_path is not None, "IPC socket was not created"
                    display = command_path.name[len("planar."):-len(".sock")]
                    run_framing(runtime, display)
                    run_legacy_eof_client(runtime, display)
                    run_large_response_and_cli(runtime, display)
                    run_oversize_response_disconnect(runtime, display)
                    fill_slow_subscriber(runtime, display)
                    assert process.poll() is None, "compositor exited during tests"
                finally:
                    if process.poll() is None:
                        process.terminate()
                    try:
                        status = process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        status = process.wait(timeout=5)
                    if status != 0:
                        print(log_path.read_text(), file=sys.stderr)
                    assert status == 0, f"planar exit status {status}"
        except Exception:
            failure_log = Path(tempfile.gettempdir()) / "planar-ipc-test-failure.log"
            failure_log.write_bytes(log_path.read_bytes())
            print(f"compositor log retained at {failure_log}", file=sys.stderr)
            raise
    print("All IPC integration tests passed")


if __name__ == "__main__":
    main()
