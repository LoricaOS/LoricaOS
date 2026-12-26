#!/usr/bin/env python3
"""Exercise the native network checks using a real staged WPE runtime."""
from pathlib import Path
import shutil
import ssl
import sys
import tempfile
import unittest

import stage


def main(runtime, tmp):
    checks = unittest.TestCase()
    bundle = runtime / "bundle"
    os_root = stage.HERE.parents[2]
    stage.check_network(bundle, os_root)

    # Only copy the files consumed by check_network. Substitute another
    # real ELF so each failure is about the missing functionality.
    overlay = tmp / "bundle"
    module = stage.MULTIARCH / stage.TLS_MODULE
    gnutls = stage.PRIVATE / "libgnutls.so.30"
    for name in (module, stage.DNS_MODULE, gnutls, stage.NSS_CONFIG):
        (overlay / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(bundle / name, overlay / name)
    for name, reason in ((module, "g_io_gnutls_load"), (stage.DNS_MODULE, "_nss_lorica_"),
                         (gnutls, "system trust path")):
        shutil.copyfile(bundle / stage.PRIVATE / "libm.so.6", overlay / name)
        with checks.assertRaisesRegex(ValueError, reason):
            stage.check_network(overlay, os_root)
        shutil.copyfile(bundle / name, overlay / name)

    (overlay / stage.NSS_CONFIG).write_text("hosts: files dns\n")
    with checks.assertRaisesRegex(ValueError, "host resolver"):
        stage.check_network(overlay, os_root)
    shutil.copyfile(bundle / stage.NSS_CONFIG, overlay / stage.NSS_CONFIG)

    manifest = tmp / "rootfs.manifest"
    manifest.write_text(f"roots {stage.CA_FILE} diagnostics\n")
    with checks.assertRaisesRegex(ValueError, "base rootfs entry"):
        stage.check_network(overlay, tmp)
    manifest.write_text(f"roots {stage.CA_FILE}\n")
    (tmp / "roots").write_bytes(b"invalid CA file")
    with checks.assertRaises(ssl.SSLError):
        stage.check_network(overlay, tmp)
    print("Rejected substituted libraries, profile-only trust and malformed CA data")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        main(Path(sys.argv[1]), Path(temp))
