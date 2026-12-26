"""Services inside the disposable Linux guests of test-network-routed.py."""
from functools import partial
import os
import selectors
import socket
import struct
import subprocess
import time


def interface(index, address):
    subprocess.run(["/bin/busybox", "ip", "addr", "add", address, "dev", f"eth{index}"],
                   check=True)
    subprocess.run(["/bin/busybox", "ip", "link", "set", f"eth{index}", "up"], check=True)


def listen(port, handler, *, address="", device=None, tcp=False):
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM if tcp else socket.SOCK_DGRAM)
    if device:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, device.encode()+b"\0")
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind((address, port))
    if tcp:
        sock.listen()
    events.register(sock, selectors.EVENT_READ, handler)


def dhcp(lan, sock):
    data, client = sock.recvfrom(1500)
    if len(data) < 244 or data[:3] != b"\1\1\6" or client[1] != 68:
        return
    # The LoricaOS client puts message type first (DISCOVER, REQUEST).
    if data[240:242] != b"\x35\1" or data[242] not in (1, 3):
        return
    gateway = socket.inet_aton(f"10.8.{lan}.1")
    dns = socket.inet_aton(f"198.51.100.{52+lan}")
    reply = bytearray(data[:240])
    reply[0] = 2
    reply[16:20] = socket.inet_aton(f"10.8.{lan}.15")
    reply[20:24] = gateway
    reply.extend(bytes([53, 1, 2 if data[242] == 1 else 5, 54, 4]) + gateway)
    reply.extend(b"\1\4\xff\xff\xff\0\3\4" + gateway + b"\6\4" + dns)
    reply.extend(bytes([51, 4]) + struct.pack("!I", 600) + b"\xff")
    sock.sendto(reply, ("255.255.255.255", 68))


def dns(sock):
    query, peer = sock.recvfrom(512)
    if len(query) < 17 or query[4:6] != b"\0\1":
        return
    end = query.find(b"\0", 12)
    if end < 0 or len(query) < end + 5:
        return
    name = query[12:end+1]
    if name != b"\x04bulk\x04test\0":
        return
    answer = b""
    if query[end+1:end+5] == b"\0\1\0\1":
        answer = b"\xc0\x0c\0\1\0\1\0\0\0\0\0\4" + socket.inet_aton("198.51.100.80")
        print("DNS", sock.getsockname()[0], peer[0])
    header = struct.pack("!HHHHH", 0x8580, 1, int(bool(answer)), 0, 0)
    sock.sendto(query[:2]+header+query[12:end+5]+answer, peer)


def ntp(sock):
    request, peer = sock.recvfrom(512)
    if len(request) == 48 and request[0] == 0x23:
        # Deliberately distinct from the emulator's RTC: 2031-01-01 UTC.
        reply = bytearray(48)
        reply[:2] = b"\x24\2"
        reply[24:32] = request[40:48]
        reply[40:44] = reply[32:36] = struct.pack("!I", 1924992000+2208988800)
        sock.sendto(reply, peer)
        print("SNTP", peer[0])


def http(sock):
    conn, peer = sock.accept()
    with conn, conn.makefile("rb") as reader:
        conn.settimeout(30)
        method, path, _ = reader.readline(512).split()
        assert method in (b"GET", b"PUT") and path in (b"/1", b"/2", b"/3", b"/4", b"/5", b"/6")
        size = 0
        for _ in range(32):
            line = reader.readline(512).lower()
            if line == b"\r\n":
                break
            if line.startswith(b"expect:"):
                conn.sendall(b"HTTP/1.1 100 Continue\r\n\r\n")
            if line.startswith(b"content-length:"):
                size = int(line.partition(b":")[2])
        # Different contents for each leg; a stale guest file must not pass.
        body = bytes((i+path[1]) % 256 for i in range(256)) * 8192
        if method == b"PUT":
            assert size == len(body) and reader.read(size) == body
            body = b"verified " + path + b"\n"
        conn.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
        print(method.decode(), path.decode(), peer[0])


def run(role):
    if role == "router":
        for i in (0, 1):
            interface(i, f"10.8.{i+1}.1/24")
            listen(67, partial(dhcp, i+1), device=f"eth{i}")
        interface(2, "198.51.100.1/24")
        subprocess.run(["/bin/busybox", "ip", "route", "add", "216.239.35.0/32",
                        "via", "198.51.100.2"], check=True)
        with open("/proc/sys/net/ipv4/ip_forward", "w") as f:
            f.write("1\n")
    else:
        interface(0, "198.51.100.2/24")
        for address in ("198.51.100.53", "198.51.100.54", "198.51.100.80", "216.239.35.0"):
            interface(0, address+"/32")
        subprocess.run(["/bin/busybox", "ip", "route", "add", "10.8.0.0/16",
                        "via", "198.51.100.1"], check=True)
        for ns in ("198.51.100.53", "198.51.100.54"):
            listen(53, dns, address=ns)
        listen(123, ntp, address="216.239.35.0")
        listen(80, http, address="198.51.100.80", tcp=True)
    time.sleep(1)
    print(role, "ready")
    while True:
        for event, _ in events.select():
            event.data(event.fileobj)


if __name__ == "__main__":
    if os.getpid() != 1 or os.environ.get("FIXTURE") not in ("router", "server"):
        raise SystemExit("Only run as init inside the isolated test guests")
    events = selectors.DefaultSelector()
    run(os.environ["FIXTURE"])
