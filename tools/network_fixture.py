"""One HTTP request on QEMU guestfwd's stdio. No sockets or host files served."""
import hashlib
from pathlib import Path
import sys
import time


SIZE = 64 * 1024


def reply():
    # The driver selects exactly one numbered object before typing each job.
    # Neither the path on disk nor the response size comes from the request.
    number = Path("attempt").read_text()
    payload = hashlib.shake_256(number.encode()).digest(SIZE)
    reader, writer = sys.stdin.buffer, sys.stdout.buffer

    def event(stage):
        with Path("fixture.log").open("a") as log:
            print(f"{time.monotonic():.6f} {number} {stage}", file=log)

    event("started")
    request = reader.readline().split()
    if not request:
        event("closed before request")
        return
    if (len(request) < 2 or request[1] != f"/{number}".encode()
            or request[0] not in (b"GET", b"PUT")):
        event("unexpected method or path")
        return
    event(request[0].decode())

    length = None
    for line in iter(reader.readline, b""):
        if line == b"\r\n":
            break
        if line.lower().startswith(b"content-length:"):
            length = line.partition(b":")[2].strip()
        if line.lower().startswith(b"expect:"):
            writer.write(b"HTTP/1.1 100 Continue\r\n\r\n")
            writer.flush()
    upload = request[0] == b"PUT"
    if upload:
        if length != str(SIZE).encode():
            event("wrong upload length")
            return
        received = reader.read(SIZE)
        if received != payload:
            event(f"mismatch ({len(received)} bytes received)")
            return

    body = b"ok\n" if upload else payload
    writer.write(b"HTTP/1.0 200 OK\r\nConnection: close\r\nContent-Length: %d\r\n\r\n"
                 % len(body) + body)
    writer.flush()
    event("verified" if upload else "sent")


if __name__ == "__main__":
    reply()
