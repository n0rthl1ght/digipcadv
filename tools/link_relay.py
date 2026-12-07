#!/usr/bin/env python3
"""Relay for DigiADV link battles over the internet.

The devices speak one protocol (`reconstructed/include/digiadv_link.h`); this
script only forwards the bytes. Two clients connect, the relay pairs them, and
from then on every byte is copied to the other side. Nothing here parses or
trusts the frames, so a device can be updated without touching the relay.

Why a relay and not a direct connection: two Cardputers at a distance are both
behind NAT, so neither can accept an incoming connection. Both therefore dial
out to this one address, which is the only host either side has to know.

Usage:
    python3 link_relay.py --bind 0.0.0.0 --port 50051 --token "shared secret"

The two players must pick different roles in the game: one hosts, one joins.

With --token the relay is no longer an open pairing service: a client must prove
it knows the token before it is paired, otherwise anyone who finds the port could
be introduced to a player. The proof is the first frame of the link protocol with
kind 5 (auth), carrying FNV-1a of the token -- the same value the device computes
in link_token_hash(). A wrong token gets a rejection frame (kind 6) and a closed
connection.

This is a password check, not authentication: the hash is constant, so a recorded
auth frame can be replayed. It keeps strangers out; it does not stop someone who
is already watching the wire.
"""

from __future__ import annotations

import argparse
import asyncio
import itertools
import sys

SESSION_IDS = itertools.count(1)

# Frame layout (see reconstructed/include/digiadv_link.h):
#   'D' 'L' | version | kind | seq(2) | len | payload(len) | crc16(2)
LINK_OVERHEAD = 9
KIND_AUTH = 5
KIND_REJECTED = 6
AUTH_PAYLOAD = 4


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


def build_frame(kind: int, seq: int, payload: bytes) -> bytes:
    header = b"DL" + bytes([1, kind]) + seq.to_bytes(2, "little") + bytes([len(payload)])
    body = header + payload
    return body + crc16(body).to_bytes(2, "little")


async def first_frame(reader: asyncio.StreamReader, timeout: float = 5.0) -> bytes:
    """Reads exactly one frame, without swallowing anything after it."""
    size = LINK_OVERHEAD
    header = b""
    while len(header) < size:
        chunk = await asyncio.wait_for(reader.readexactly(size - len(header)), timeout)
        header += chunk
    payload_len = header[6]
    payload = b""
    if payload_len:
        payload = await asyncio.wait_for(reader.readexactly(payload_len), timeout)
    return header + payload


def frame_field(frame: bytes, index: int) -> int:
    return frame[index]


def frame_payload(frame: bytes) -> bytes:
    return frame[7:LINK_OVERHEAD - 2 + frame[6]]


async def pump(reader: asyncio.StreamReader, writer: asyncio.StreamWriter, tag: str) -> None:
    """Copy one direction until that side goes away."""
    total = 0
    try:
        while True:
            chunk = await reader.read(4096)
            if not chunk:
                break
            total += len(chunk)
            if not writer.is_closing():
                writer.write(chunk)
                await writer.drain()
    except (ConnectionResetError, BrokenPipeError, asyncio.CancelledError):
        pass
    finally:
        print(f"[{tag}] closed after {total} bytes", flush=True)


async def run_session(first: dict, second: dict) -> None:
    session = next(SESSION_IDS)
    print(f"[session {session}] {first['peer']} <-> {second['peer']}", flush=True)
    tasks = [
        asyncio.create_task(pump(first["reader"], second["writer"], f"session {session} a->b")),
        asyncio.create_task(pump(second["reader"], first["writer"], f"session {session} b->a")),
    ]
    # Wait for the FIRST direction to end, not for both: a plain gather leaves the
    # surviving direction blocked forever on a socket that will never speak again,
    # and the other device is never told the battle is over.
    _, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
    for task in pending:
        task.cancel()
    await asyncio.gather(*pending, return_exceptions=True)
    # One side leaving ends the match for both: a battle cannot continue alone.
    for entry in (first, second):
        if not entry["writer"].is_closing():
            entry["writer"].close()
    print(f"[session {session}] ended", flush=True)


async def serve(host: str, port: int, token: str | None) -> None:
    # Clients that have connected and are waiting for an opponent. Order matters:
    # the two oldest pair up, so a third device waits for the next match instead
    # of interrupting a battle in progress.
    waiting: list[dict] = []

    async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        # The token gate runs before pairing, so an unauthorised client never
        # reaches another player.
        if token:
            try:
                frame = await first_frame(reader)
            except (asyncio.TimeoutError, asyncio.IncompleteReadError):
                print(f"[reject] {writer.get_extra_info('peername')}: no auth frame", flush=True)
                writer.close()
                return
            payload = frame_payload(frame)
            accepted = (
                len(frame) == LINK_OVERHEAD + AUTH_PAYLOAD
                and frame_field(frame, 3) == KIND_AUTH
                and int.from_bytes(payload, "little") == fnv1a32(token)
            )
            if not accepted:
                print(f"[reject] {writer.get_extra_info('peername')}: bad token", flush=True)
                try:
                    writer.write(build_frame(KIND_REJECTED, 0, b""))
                    await writer.drain()
                except (ConnectionResetError, BrokenPipeError):
                    pass
                writer.close()
                return
            print(f"[auth] {writer.get_extra_info('peername')} accepted", flush=True)

        entry = {
            "reader": reader,
            "writer": writer,
            "peer": writer.get_extra_info("peername"),
            "paired": asyncio.Event(),
        }
        print(f"[waiting] {entry['peer']} connected", flush=True)
        waiting.append(entry)

        if len(waiting) >= 2:
            first = waiting.pop(0)
            second = waiting.pop(0)
            # Release the older client's handler: the session owns both sockets
            # from here and will close them when it ends.
            first["paired"].set()
            await run_session(first, second)
            return

        # Wait for an opponent, but notice a client that goes away in the meantime
        # so it is not paired as a dead socket later.
        while not entry["paired"].is_set():
            if reader.at_eof():
                if entry in waiting:
                    waiting.remove(entry)
                print(f"[left] {entry['peer']} disconnected while waiting", flush=True)
                writer.close()
                return
            await asyncio.sleep(0.2)

    server = await asyncio.start_server(handle, host, port)
    addresses = ", ".join(str(sock.getsockname()) for sock in server.sockets or [])
    print(f"relay listening on {addresses}", flush=True)
    if token:
        print(f"token required (fingerprint {fnv1a32(token):08X})", flush=True)
    else:
        print("WARNING: no token, anyone who reaches this port can pair", flush=True)
    async with server:
        await server.serve_forever()


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="DigiADV link battle relay")
    parser.add_argument("--bind", default="0.0.0.0", help="address to listen on")
    parser.add_argument("--port", type=int, default=50051, help="TCP port")
    parser.add_argument("--token", default=None,
                        help="shared secret a client must know before it is paired")
    args = parser.parse_args(argv)
    try:
        asyncio.run(serve(args.bind, args.port, args.token))
    except KeyboardInterrupt:
        print("stopped", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
