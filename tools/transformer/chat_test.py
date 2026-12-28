#!/usr/bin/env python3
"""Exercise one local Qwen worker with the wire protocol and real CLI."""

import argparse
import errno
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time


REMEMBER = "Remember the word mango. Reply only OK."
RECALL = "Which word did I ask you to remember? Reply with just the word."
TIMEOUT = 120


def expect(actual, expected):
    if actual != expected:
        raise AssertionError(f"expected {expected!r}, got {actual!r}")


def connect(path, worker):
    deadline = time.monotonic() + 30
    while True:
        if worker.poll() is not None:
            raise RuntimeError(f"storyd exited with status {worker.returncode}")
        conn = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        conn.settimeout(TIMEOUT)
        try:
            conn.connect(str(path))
            return conn
        except (FileNotFoundError, ConnectionRefusedError):
            conn.close()
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)


def receive(conn, n):
    data = bytearray()
    while len(data) < n:
        packet = conn.recv(n - len(data))
        if not packet:
            raise EOFError("short storyd frame")
        data.extend(packet)
    return bytes(data)


def request(conn, steps, text, pieces=(), error=0):
    # Build the wire format independently of wire.c. Separate writes exercise
    # the stream reader with an unaligned header and a split body.
    frame = struct.pack("<II", steps, len(text)) + text
    for chunk in (frame[:3], frame[3:9], frame[9:]):
        if chunk:
            conn.sendall(chunk)
    for piece in pieces:
        expect(struct.unpack("<i", receive(conn, 4))[0], len(piece))
        expect(receive(conn, len(piece)), piece)
    expect(struct.unpack("<i", receive(conn, 4))[0], -error)


def run_client(story, path, steps, prompt=None, lines=()):
    args = [story, "--connect", "--socket", path, "--steps", str(steps)]
    if prompt is not None:
        args.append(prompt)
    data = "".join(line + "\n" for line in lines).encode()
    proc = subprocess.run(args, input=data, capture_output=True, timeout=TIMEOUT)
    expect((proc.returncode, proc.stderr), (0, b""))
    return proc.stdout


def exercise(worker, story, path, model_link, fresh):
    with connect(path, worker) as conn:
        # Remove only our temporary link. The same loaded model must serve
        # every subsequent turn and connection.
        model_link.unlink()
        request(conn, 1, REMEMBER.encode(), [b"OK"])
        # 8154 steps fit a fresh short prompt but exceed this cached context.
        request(conn, 8154, b"Hi", error=errno.E2BIG)
        request(conn, 4, b"bad\0text", error=errno.EINVAL)
        request(conn, 4, b"\xf0\x9f", error=errno.EILSEQ)
        request(conn, 0, b"bad reset", error=errno.EINVAL)
        request(conn, 4, b"", error=errno.EINVAL)
        # The first reply used its entire budget. Its last token and IM_END
        # must both precede this turn, despite the intervening rejections.
        request(conn, 4, RECALL.encode(), [b"m", b"ango"])

    # A new client cannot see the previous client's conversation.
    expect(run_client(story, path, 1, RECALL), fresh + b"\n")
    for invalid in (b"hi\0there\n", b"a" * 16385 + b"\n"):
        bad = subprocess.run([story, "--connect", "--socket", path], input=invalid,
                             capture_output=True, timeout=TIMEOUT)
        expect((bad.returncode, bad.stdout), (1, b""))
    lines = [REMEMBER, RECALL, "/reset\r", RECALL, "/quit\r", REMEMBER]
    expect(run_client(story, path, 4, lines=lines), b"OK\nmango\n" + fresh + b"\n")

    with connect(path, worker) as conn:
        conn.sendall(struct.pack("<II", 1, 16385))
        expect(struct.unpack("<i", receive(conn, 4))[0], -errno.E2BIG)
        expect(conn.recv(1), b"")
    for broken in (b"\x02\0", struct.pack("<II", 1, 7) + b"Hi"):
        with connect(path, worker) as conn:
            conn.sendall(broken)
            conn.shutdown(socket.SHUT_WR)
            expect(conn.recv(1), b"")

    # Confirm the worker recovered and can stop even with a client waiting.
    with connect(path, worker) as conn:
        request(conn, 0, b"")
        worker.terminate()
        expect(worker.wait(timeout=10), 0)
        expect(conn.recv(1), b"")
    expect(path.exists(), False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("storyd", type=Path)
    parser.add_argument("story", type=Path)
    parser.add_argument("model", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-", dir="/tmp") as name:
        root = Path(name)
        path, model, log = root / "chat.sock", root / "model.gguf", root / "stderr"
        model.symlink_to(args.model.resolve(strict=True))
        cmd = [args.storyd.resolve(), "--cpu", "--model", model, "--socket", path]
        with log.open("wb") as stderr:
            worker = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stderr=stderr)
        try:
            large = model.stat().st_size == 1066227232
            exercise(worker, args.story.resolve(), path, model, b"word" if large else b"memory")
            output = log.read_text()
            expect(output.count(f"[STORYD] ready backend=cpu context=8192 layers={28 if large else 24}"), 1)
            expect(output.splitlines()[-1], "[STORYD] stopped")
            # Cached positions, newly ingested rows and scored tokens. A
            # budget-limited reply carries an extra row into its follow-up.
            turns = re.findall(r"\[STORYD\] cached=(\d+) prefix=(\d+) scored=(\d+)", output)
            expect([tuple(map(int, row)) for row in turns], [
                (0, 37, 1), (38, 25, 3), (0, 43, 1),
                (0, 37, 2), (39, 24, 3), (0, 43, 2),
            ])
        except BaseException:
            if worker.poll() is None:
                worker.kill()
            worker.wait()
            print(log.read_text(errors="replace"), file=sys.stderr)
            raise
    print("PASS one Qwen worker, cached turns, rejections, reconnect, reset, framing and stop")


if __name__ == "__main__":
    main()
