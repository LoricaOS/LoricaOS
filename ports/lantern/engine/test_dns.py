#!/usr/bin/env python3
"""Host DNS test with a loopback-only responder. No external DNS required."""
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile


def rr(name, kind, ttl, data):
    return name + struct.pack("!HHIH", kind, 1, ttl, len(data)) + data


def main(tmp):
    binary = tmp / "test_dns"
    flags = []
    if sys.platform == "darwin":
        # Darwin has libresolv, but no glibc NSS ABI or SOCK_CLOEXEC.
        (tmp / "nss.h").write_text(
            "enum nss_status { NSS_STATUS_TRYAGAIN = -2, NSS_STATUS_UNAVAIL,"
            " NSS_STATUS_NOTFOUND, NSS_STATUS_SUCCESS };\n")
        flags = ["-I", tmp, "-DSOCK_CLOEXEC=0"]
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", *flags,
                    Path(__file__).with_suffix(".c"), "-o", binary, "-lresolv"], check=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
        server.bind(("127.0.0.1", 0))
        server.settimeout(4)
        with subprocess.Popen([binary, str(server.getsockname()[1])]) as client:
            labels = (b"a", b"a", b"ttl", b"missing", b"empty", b"failed", b"failed", b"short", b"short")
            for i, label in enumerate(labels):
                query, addr = server.recvfrom(512)
                expected = bytes([len(label)]) + label + b"\x04test\0\0\x01\0\x01"
                if query[12:] != expected:
                    raise AssertionError(f"unexpected question: {query[12:]!r}")
                answers = []
                status = {b"missing": 3, b"failed": 2, b"short": 0x0200}.get(label, 0)
                if label in (b"ttl", b"short"):
                    answers = [rr(b"\xc0\x0c", 1, 0xffffffff, bytes([192, 0, 2, 1]))]
                if label == b"a":
                    # Compressed names, an unrelated A, two target addresses,
                    # and a short CNAME lifetime that must limit both.
                    answers = [
                        rr(b"\x01c\xc0\x0e", 1, 1, bytes([192, 0, 2, 3])),
                        rr(b"\x01b\xc0\x0e", 1, 30, bytes([192, 0, 2, 1])),
                        rr(b"\xc0\x0c", 5, 13, b"\x01b\xc0\x0e"),
                        rr(b"\x01b\xc0\x0e", 1, 50, bytes([192, 0, 2, 2])),
                    ]
                header = struct.pack("!HHHHH", 0x8180 | status, 1, len(answers), 0, 0)
                reply = query[:2] + header + expected + b"".join(answers)
                if i == 0:
                    reply = bytes([reply[0] ^ 1]) + reply[1:]
                server.sendto(reply, addr)
            if client.wait(timeout=4):
                raise AssertionError("NSS lookup failed")
    print("Verified DNS retries, compressed aliases, TTL, IPv4 records, small buffers and errors")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        main(Path(temp))
