#!/usr/bin/env python3
"""Checks the link relay: token gate, pairing, byte fidelity, cleanup.

The relay never parses battle frames, so what has to hold is simple and testable
without hardware:

  * with a token, a client that does not prove it is refused before pairing, and
    a client that does prove it is paired and has every byte forwarded;
  * without a token, pairing still works but the relay says so out loud;
  * one side leaving ends the session for both.
"""

from __future__ import annotations

import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).parent
HOST = "127.0.0.1"

LINK_OVERHEAD = 9
KIND_AUTH = 5
KIND_REJECTED = 6
KIND_HELLO = 1


def fnv1a32(text: str) -> int:
    value = 2166136261
    for byte in text.encode("utf-8"):
        value ^= byte
        value = (value * 16777619) & 0xFFFFFFFF
    return value


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def frame(kind: int, payload: bytes, seq: int = 0) -> bytes:
    header = b"DL" + bytes([1, kind]) + seq.to_bytes(2, "little") + bytes([len(payload)])
    body = header + payload
    return body + crc16(body).to_bytes(2, "little")


def auth_frame(token: str) -> bytes:
    return frame(KIND_AUTH, fnv1a32(token).to_bytes(4, "little"))


class Relay:
    def __init__(self, port: int, token: str | None) -> None:
        args = [sys.executable, str(HERE / "link_relay.py"), "--bind", HOST, "--port", str(port)]
        if token is not None:
            args += ["--token", token]
        self.proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.port = port
        self._wait_listening()

    def _wait_listening(self, deadline_s: float = 10.0) -> None:
        end = time.time() + deadline_s
        while time.time() < end:
            line = self.proc.stdout.readline() if self.proc.stdout else ""
            if "relay listening" in line:
                return
            if self.proc.poll() is not None:
                raise RuntimeError(f"relay exited early: {line}")
            time.sleep(0.05)
        raise RuntimeError("relay did not report listening")

    def connect(self) -> socket.socket:
        sock = socket.create_connection((HOST, self.port), timeout=5)
        sock.settimeout(5)
        return sock

    def close(self) -> str | None:
        self.proc.terminate()
        try:
            return self.proc.communicate(timeout=5)[0]
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return None


def recv_exact(sock: socket.socket, size: int) -> bytes:
    chunks = []
    got = 0
    while got < size:
        chunk = sock.recv(size - got)
        if not chunk:
            raise RuntimeError(f"connection closed after {got} of {size} bytes")
        chunks.append(chunk)
        got += len(chunk)
    return b"".join(chunks)


class Results:
    def __init__(self) -> None:
        self.failures = 0

    def check(self, cond: bool, label: str) -> None:
        if cond:
            print(f"ok   {label}")
        else:
            self.failures += 1
            print(f"FAIL {label}")


def scenario_open_relay(results: Results) -> None:
    relay = Relay(50151, None)
    try:
        a = relay.connect()
        b = relay.connect()
        frame_a = frame(KIND_HELLO, b"\x07\x00\x00\x00" + b"\x02\x00")
        a.sendall(frame_a)
        results.check(recv_exact(b, len(frame_a)) == frame_a, "open relay: a -> b bytes unchanged")

        frame_b = frame(3, b"\x01\x02\x03\x04", seq=1)
        b.sendall(frame_b)
        results.check(recv_exact(a, len(frame_b)) == frame_b, "open relay: b -> a bytes unchanged")

        burst = bytes(range(256)) * 8
        a.sendall(burst)
        results.check(recv_exact(b, len(burst)) == burst, "open relay: 2 KiB burst intact")

        a.close()
        try:
            tail = b.recv(16)
            results.check(tail == b"", "open relay: peer closes when the other leaves")
        except socket.timeout:
            results.check(False, "open relay: peer closes when the other leaves")
        b.close()
    finally:
        relay.close()


def scenario_token_gate(results: Results) -> None:
    token = "sasha-secret"
    relay = Relay(50152, token)
    try:
        # A wrong token must be refused before any pairing, with an explicit frame
        # so the device can say why instead of just going quiet.
        bad = relay.connect()
        bad.sendall(auth_frame("wrong-token"))
        head = recv_exact(bad, LINK_OVERHEAD)
        results.check(head[3] == KIND_REJECTED, "token: wrong token gets a rejection frame")
        try:
            results.check(bad.recv(16) == b"", "token: wrong token is disconnected")
        except socket.timeout:
            results.check(False, "token: wrong token is disconnected")
        bad.close()

        # Skipping the auth frame entirely is refused too, so a client cannot get
        # in by simply starting a battle.
        silent = relay.connect()
        silent.sendall(frame(KIND_HELLO, b"\x00" * 10))
        head = recv_exact(silent, LINK_OVERHEAD)
        results.check(head[3] == KIND_REJECTED, "token: no auth frame is rejected")
        silent.close()

        # The real pair: auth first, then bytes in both directions.
        a = relay.connect()
        b = relay.connect()
        a.sendall(auth_frame(token))
        b.sendall(auth_frame(token))
        time.sleep(0.2)

        frame_a = frame(KIND_HELLO, b"\x11\x22\x33\x44" + b"\x00\x00")
        a.sendall(frame_a)
        results.check(recv_exact(b, len(frame_a)) == frame_a,
                      "token: authorised pair exchanges bytes")

        frame_b = frame(3, b"\xaa\xbb\xcc\xdd", seq=9)
        b.sendall(frame_b)
        results.check(recv_exact(a, len(frame_b)) == frame_b,
                      "token: both directions after auth")
        a.close()
        b.close()
    finally:
        relay.close()


def main() -> int:
    results = Results()
    scenario_open_relay(results)
    scenario_token_gate(results)
    print("relay test", "FAILED" if results.failures else "passed")
    return 1 if results.failures else 0


if __name__ == "__main__":
    sys.exit(main())
