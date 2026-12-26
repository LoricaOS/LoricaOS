#!/usr/bin/env python3
"""Offline tests for the ip diagnose and route reports."""
from pathlib import Path
import subprocess
import tempfile


def run():
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "diagnose"
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        Path(__file__).with_suffix(".c"), "-o", binary], check=True)

        def report(state="configured", *, cmd="diagnose", dns="", gateway="10.0.2.2",
                   mask="255.255.255.0", status=0):
            result = subprocess.run([binary, cmd, state, mask, gateway],
                                    input=dns, capture_output=True, text=True)
            assert result.returncode == status, result
            out = result.stdout
            assert not result.stderr, result.stderr
            for text in ("52:54:00:12:34:56", "private", "SSID", "DHCP", "connected"):
                assert text not in out, out
            if cmd == "diagnose":
                assert "Connectivity and DNS resolution not tested" in out, out
            return out

        for cmd in ("diagnose", "route"):
            for state in ("denied", "unsupported"):
                out = report(state, cmd=cmd, status=1)
                assert "unavailable" in out and "No adapter" not in out, out
            for state in ("none", "zero"):
                out = report(state, cmd=cmd)
                assert "No adapter" in out and "10.0.2." not in out, out
            out = report("unassigned", cmd=cmd)
            assert "no IPv4 address" in out and "10.0.2.2" not in out, out
            for mask in ("255.0.255.0", "0.0.0.0"):
                out = report(cmd=cmd, mask=mask)
                assert "invalid netmask" in out and "scope link" not in out, out

        assert "Network Manager" in report("none")
        assert "Link: unknown" in report()
        assert "Link: up" in report("up")
        assert "Link: down" in report("down")
        assert "no active route" in report("down", cmd="route")
        assert "address settings" in report("unassigned")
        assert "resolv.conf unavailable" in report("missing")
        assert "no valid IPv4 nameservers" in report()
        invalid = ("# nameserver 10.0.2.5\nnameserverX 10.0.2.7\n"
                   "nameserver private\nnameserver 10.0.2.101private\n"
                   "nameserver ::1\nnameserver 0.0.0.0\nnameserver 255.255.255.255\n"
                   + "#" * 255 + "nameserver 10.0.2.3\n")
        out = report(dns=invalid)
        assert "no valid IPv4 nameservers" in out, out

        local = "0.0.0.0"
        dns = " \tnameserver\t10.0.2.3 # private\r\nnameserver 192.0.2.1"
        out = report(dns=dns, gateway=local)
        assert "10.0.2.15" in out and "255.255.255.0" in out, out
        assert "On-link subnet: 10.0.2.0/24" in out, out
        assert "local-only" in out and "10.0.2.3 (on-link)" in out, out
        assert "192.0.2.1 (no configured route)" in out, out
        assert "DNS inconsistent: 1 of 2" in out and "gateway settings" in out, out
        out = report(dns="nameserver 127.0.0.1\nnameserver 10.0.2.3", gateway=local)
        assert "127.0.0.1 (local host)" in out and "inconsistent" not in out, out
        out = report(dns=dns + "\nnameserver 10.0.2.4\nnameserver 10.0.2.5\n")
        assert "Gateway: 10.0.2.2" in out and "10.0.2.3 (on-link)" in out, out
        assert "192.0.2.1 (via default gateway)" in out and "inconsistent" not in out, out
        assert "10.0.2.4" in out and "10.0.2.5" not in out, out
        assert "Verify gateway and netmask" in report(gateway="10.0.3.1")

        subnet = "10.0.2.0/24 dev eth0 scope link src 10.0.2.15\n"
        assert report(cmd="route", gateway=local) == subnet
        assert report(cmd="route") == "default via 10.0.2.2 dev eth0\n" + subnet
        assert "10.0.0.0/22 " in report(cmd="route", mask="255.255.252.0")
    print("Network: PASS (passive IPv4 diagnosis, resolver parsing and routes)")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O: assertions are required")
    run()
