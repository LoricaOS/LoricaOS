#!/usr/bin/env python3
"""Compile the real console commands against a fixture, not host networking."""
from pathlib import Path
import subprocess
import sys
import tempfile


def wifi(binary):
    def check(case, *args, code=0):
        result = subprocess.run([binary, case, "ip", "wifi", *args],
                                capture_output=True, text=True, check=False)
        assert result.returncode == code, (case, result)
        if args != ("list",):
            assert "Studio" not in result.stdout and "Guest" not in result.stdout
        assert "Studio" not in result.stderr and "Guest" not in result.stderr
        return result.stdout, result.stderr

    for case, reason in (("none", "no supported adapter"), ("unsupported", "not supported"),
                         ("denied", "permission denied"), ("overflow", "Cannot read Wi-Fi"),
                         ("bad_flag", "Cannot read Wi-Fi")):
        for args in ((), ("list",)):
            out, err = check(case, *args, code=1)
            assert not out and reason in err
    for case, state in (("waiting", "no address"), ("local", "no gateway"),
                        ("configured", "address and gateway"), ("no_iface", "no interface")):
        out, err = check(case, "status")
        assert not err and "Wi-Fi: associated" in out and state in out
        assert "10.0.2." not in out and "52:" not in out
    out, err = check("iface_denied", code=1)
    assert "Wi-Fi: associated" in out and "Cannot read interface" in err
    out, _ = check("unjoined")
    assert "no association reported" in out and "address and gateway" in out
    assert "no networks listed" in check("empty", "list")[0]
    out, err = check("configured", "list")
    assert not err and "cached" in out and "eth0" not in out
    assert "secured" in out and '"Studio 01"' in out and "<hidden>" in out
    assert "open" in out and r'"Guest\x0a\x1b\x22\x5c\xff"' in out and "\033" not in out
    assert '"' + "x"*32 + '" (associated)' in out
    for args in (("join", "unexpected"), ("list", "unexpected"), ("disconnect",)):
        out, err = check("configured", *args, code=2)
        assert not out and "usage:" in err and "unexpected" not in err


def run():
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "config"
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        Path(__file__).with_name("config.c"), "-o", binary], check=True)
        for cmd in ("ip", "ifconfig"):
            for case in ("none", "denied", "waiting", "configured", "up", "down"):
                result = subprocess.run([binary, case, cmd], capture_output=True, text=True)
                if case == "denied":
                    assert result.returncode == 1 and "Cannot read interface" in result.stderr
                    continue
                assert result.returncode == 0, result.stderr
                assert "127.0.0.1" in result.stdout
                lines = [line for line in result.stdout.splitlines() if "eth0:" in line]
                assert len(lines) == int(case != "none"), result.stdout
                if lines:
                    state = case if case in ("up", "down") else "unknown"
                    assert f"state {state}" in lines[0].lower(), lines
                    assert "RUNNING" not in lines[0]
                has_ip = case in ("configured", "up", "down")
                assert ("10.0.2.15" in result.stdout) == has_ip
                assert ("gateway 10.0.2.2" in result.stdout) == has_ip
        wifi(binary)
        for cmd in (["ifconfig"], ["ip", "link"], ["ip", "addr"], ["ip", "route"]):
            out = subprocess.check_output([binary, "dual", *cmd], text=True)
            assert "eth0" in out and "eth1" in out and "eth2" not in out, out
            if cmd[-1] == "route":
                assert "default via 10.8.2.1 dev eth1 metric 25 preferred" in out, out
                assert "default via 10.0.2.2 dev eth0 metric 100\n" in out, out
        out = subprocess.check_output([binary, "dual", "ip", "route", "get", "198.51.100.80"],
                                      text=True)
        assert out == "198.51.100.80 via 10.8.2.1 dev eth1 src 10.8.2.15 metric 25\n", out
        for case in ("diagnose", "route"):
            # No adapter for diagnose: never read the build host's resolver.
            state = "configured" if case == "route" else "none"
            out = subprocess.check_output([binary, state, "ip", case], text=True)
            assert ("default via" if case == "route" else "Connectivity and DNS") in out
        for tool in ("dhcp", "chronos"):
            daemon = Path(tmp) / tool
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=undefined", "-fno-sanitize-recover=all",
                            Path(__file__).with_name(tool+".c"), "-o", daemon], check=True)
            subprocess.run([daemon], check=True)
    for test in ("profile.py","diagnose.py"):
        subprocess.run([sys.executable, Path(__file__).with_name(test)], check=True)
    print("Network: PASS (route selection, ip, ifconfig, cached Wi-Fi, missing and denied)")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O: assertions are required")
    run()
