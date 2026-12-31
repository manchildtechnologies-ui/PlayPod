#!/usr/bin/env python3
"""Integration test for musicd built with PLAYPOD_AIRPLAY=1:
SetAirPlay on/off, Seek rejection, local-track takeover, and clean SIGTERM."""
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

MAGIC = 0x31544D56
HEADER = struct.Struct("<IHHHHII")
REQUEST = struct.Struct("<IIIQ40s256s")
STATUS = 1
PLAY = 2
NEXT = 5
SEEK = 10
SET_AIRPLAY = 22

AIR_OFF, AIR_STARTING, AIR_READY, AIR_FAILED = 1, 2, 3, 4
SOURCE_STREAM = 4


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def exchange(port, op, req_id, value=0):
    payload = REQUEST.pack(0, 0, value, 0, bytes(40), bytes(256))
    header = HEADER.pack(MAGIC, 4, 1, op, 0, req_id, len(payload))
    with socket.create_connection(("127.0.0.1", port), timeout=2) as sock:
        sock.sendall(header + payload)
        resp = bytearray()
        while len(resp) < HEADER.size:
            chunk = sock.recv(HEADER.size - len(resp))
            if not chunk:
                raise RuntimeError("closed before header")
            resp.extend(chunk)
        magic, ver, kind, echo_op, _, echo_id, size = HEADER.unpack(resp)
        assert (magic, ver, kind, echo_op, echo_id) == (MAGIC, 4, 2, op, req_id)
        body = bytearray()
        while len(body) < size:
            chunk = sock.recv(size - len(body))
            if not chunk:
                raise RuntimeError("closed before body")
            body.extend(chunk)
        return bytes(body)


def parse_status(body):
    playback, source, repeat, shuffle, vol, lyrics, airplay = struct.unpack_from("<BBBBBBH", body, 0)
    title = body[92:188].split(b"\0", 1)[0].decode("utf-8", "replace")
    return playback, source, airplay, title


def wait_status(port, pred, timeout=5.0):
    deadline = time.monotonic() + timeout
    req = 100
    last = None
    while time.monotonic() < deadline:
        req += 1
        last = parse_status(exchange(port, STATUS, req))
        if pred(last):
            return last
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for status; last={last}")


def main():
    if len(sys.argv) != 4:
        raise SystemExit("usage: airplay_daemon_test.py <musicd-airplay> <relay-client> <track.wav>")
    daemon, client, track = map(os.path.abspath, sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="playpod-airplay-") as tmp:
        root = os.path.join(tmp, "runtime")
        os.mkdir(root, 0o700)
        relay_port, ipc_port = free_port(), free_port()
        while relay_port == ipc_port:
            ipc_port = free_port()
        proc = subprocess.Popen(
            [daemon, track, "--test-root", root, "--relay-port", str(relay_port), "--ipc-port", str(ipc_port)],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )
        client_proc = None
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                try:
                    st = parse_status(exchange(ipc_port, STATUS, 1))
                    break
                except OSError:
                    if proc.poll() is not None:
                        raise RuntimeError(proc.stderr.read().decode(errors="replace"))
                    time.sleep(0.05)
            else:
                raise RuntimeError("musicd did not answer VMT1")

            key_path = os.path.join(root, "music-relay", "control.key")
            client_proc = subprocess.Popen(
                [client, str(relay_port), key_path, "300"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            assert st[2] == AIR_OFF, f"expected initial air_off(1), got {st}"

            # Turn AirPlay on.
            res = exchange(ipc_port, SET_AIRPLAY, 2, 1)
            assert struct.unpack_from("<i", res, 0)[0] == 0
            st = wait_status(ipc_port, lambda s: s[2] == AIR_READY and s[1] == SOURCE_STREAM and s[3] == "AirPlay")

            # Seek is rejected while AirPlay is active.
            seek_res = exchange(ipc_port, SEEK, 3, 0)
            assert struct.unpack_from("<i", seek_res, 0)[0] == -2

            # Turn AirPlay off cleanly.
            res = exchange(ipc_port, SET_AIRPLAY, 4, 0)
            assert struct.unpack_from("<i", res, 0)[0] == 0
            wait_status(ipc_port, lambda s: s[2] == AIR_OFF and s[0] == 1)

            # Turn AirPlay on again, then switch straight back to local track via Next.
            res = exchange(ipc_port, SET_AIRPLAY, 5, 1)
            assert struct.unpack_from("<i", res, 0)[0] == 0
            wait_status(ipc_port, lambda s: s[2] == AIR_READY)

            res = exchange(ipc_port, NEXT, 6, 0)
            assert struct.unpack_from("<i", res, 0)[0] == 0
            wait_status(ipc_port, lambda s: s[2] == AIR_OFF and s[0] == 3 and s[1] != SOURCE_STREAM)

            # Switch from a live playing local track straight to AirPlay, then SIGTERM.
            res = exchange(ipc_port, SET_AIRPLAY, 7, 1)
            assert struct.unpack_from("<i", res, 0)[0] == 0
            wait_status(ipc_port, lambda s: s[2] == AIR_READY and s[1] == SOURCE_STREAM)

            proc.send_signal(signal.SIGTERM)
            rc = proc.wait(timeout=5)
            assert rc == 0, f"expected clean exit 0 on SIGTERM during AirPlay, got {rc}"
            print("PASS: AirPlay daemon SetAirPlay on/off, Seek rejection, live local<->AirPlay switch, and SIGTERM cleanup")
        finally:
            if client_proc and client_proc.poll() is None:
                client_proc.kill()
                client_proc.wait(timeout=3)
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=3)


if __name__ == "__main__":
    main()
