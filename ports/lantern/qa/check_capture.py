"""Exercise the screenshot checks against a completed browser, snapshot or relay run."""
from pathlib import Path
import sys
import tempfile

from run import SITE, verify


def reject(work, mode, diagnostic):
    try:
        verify(work, mode)
    except RuntimeError as err:
        if diagnostic in str(err):
            return
        raise
    raise AssertionError(f"{mode} accepted a bad result ({diagnostic})")


def check_native_capture(work):
    log = (work/"vm.log").read_text(errors="replace")
    mode = "native-live" if "HTTPS 200" in log else "native"
    verify(work, mode)
    for marker, diagnostic in (
        ("[lantern-view] WPE snapshot", "No native WebKit snapshot"),
        ("Aegis masked spawn", "Unverified Aegis process confinement"),
        ("WPENetworkProcess", "No native WPENetworkProcess"),
        ("WPEWebProcess", "No native WPEWebProcess"),
        (SITE["s.js"], "Missing or changed native response"),
        ("[LANTERN] received frame", "No frame displayed by Lantern"),
    ):
        (work/"vm.log").write_text(log.replace(marker, "omitted"))
        reject(work, mode, diagnostic)
    (work/"vm.log").write_text(log.replace("HTTPS 200", "HTTPS 500"))
    reject(work, "native-live", "Incomplete live fetch")
    (work/"vm.log").write_text(log)
    (work/"relay.log").touch()
    reject(work, mode, "Unexpected relay artifact")
    shot = bytearray((work/"shot.ppm").read_bytes())
    shot[-3 * (1280 * (800 - 310) - 400)] ^= 1
    (work/"shot.ppm").write_bytes(shot)
    reject(work, mode, "differs from the WPE reference")
    print("Rejected missing proof, failed HTTPS, relay artifacts and changed native pixels.")


def check_browser_capture(capture, work):
    from browser import verify_history, verify_input, verify_network
    import unittest
    checks = unittest.TestCase()
    log = (work/"vm.log").read_text(errors="replace")
    verify_network(log)
    for marker in ("WPENetworkProcess", "WPEWebProcess", "GTlsBackendGnutls",
                   "TCP connection successful", "Aegis masked spawn"):
        with checks.assertRaises(RuntimeError):
            verify_network(log.replace(marker, "omitted"))
    with checks.assertRaises(RuntimeError):
        verify_network(log + "\n[PROC] exec pid=123 ppid=1 /bin/curl\n")
    for name in ("form.ppm", "typed.ppm", "scrolled.ppm", "back.ppm", "forward.ppm"):
        (work/name).write_bytes((capture/name).read_bytes())
    verify_history(work)
    (work/"forward.ppm").write_bytes((work/"back.ppm").read_bytes())
    with checks.assertRaisesRegex(RuntimeError, "Forward"):
        verify_history(work)
    verify_input(work)
    (work/"scrolled.ppm").write_bytes((work/"typed.ppm").read_bytes())
    with checks.assertRaisesRegex(RuntimeError, "movement"):
        verify_input(work)
    (work/"typed.ppm").write_bytes((work/"form.ppm").read_bytes())
    with checks.assertRaisesRegex(RuntimeError, "typing"):
        verify_input(work)
    print("Rejected missing helpers, TLS or TCP evidence, curl, unchanged text and stationary content.")


def test_capture(capture):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name in ("vm.log", "shot.ppm"):
            (work/name).write_bytes((capture/name).read_bytes())
        if (capture/"typed.ppm").exists():
            return check_browser_capture(capture, work)
        if not (capture/"received.frame").exists():
            return check_native_capture(work)
        (work/"received.frame").write_bytes((capture/"received.frame").read_bytes())
        verify(work, "relay")
        reject(work, "native", "No native WebKit snapshot")
        (work/"vm.log").write_bytes(b"")
        reject(work, "live", "Incomplete live fetch")
        # Exercise the native pixel gate with a simulated success message.
        (work/"vm.log").write_bytes(b"[lantern-view] WPE snapshot 640x400 ready\n")
        shot = bytearray((work/"shot.ppm").read_bytes())
        shot[-3 * (1280 * (800 - 310) - 400)] ^= 1
        (work/"shot.ppm").write_bytes(shot)
        reject(work, "native", "differs from the WPE reference")
        reject(work, "relay", "differ at row 100")
        (work/"received.frame").write_bytes(b"")
        reject(work, "relay", "WPE frame changed")
        print("Rejected missing provenance, changed pixels and an empty frame.")


if __name__ == "__main__":
    test_capture(Path(sys.argv[1]))
