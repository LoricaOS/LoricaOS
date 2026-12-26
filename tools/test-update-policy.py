#!/usr/bin/env python3
"""14.4C/D/F/I: executable design examples, not a disk or firmware implementation."""
from dataclasses import dataclass, replace
from itertools import product
import unittest


# A complete generation has its own boot path AND root. The old one is
# immutable during this trial. Publication is modeled as old-or-new, not
# as an atomic property of the current FAT or Herald implementation.
ASSETS = ("loader", "config", "kernel", "recovery", "root", "packages")
PROFILES = ("server", "desktop")
REQUIRED = {
    "server": {"authenticated", "shell-ready", "command"},
    "desktop": {"authenticated", "first-frame", "shell-panel", "dock", "input"},
}
TRIALS = 2


@dataclass(frozen=True)
class Trial:
    profile: str
    generation: int
    attempt: int = 0
    confirmed: bool = False
    reverted: bool = False

    def boot(self):
        if self.confirmed or self.reverted:
            return self
        if self.attempt == TRIALS:
            return replace(self, reverted=True)
        return replace(self, attempt=self.attempt + 1)

    def confirm(self, witness, observed):
        # Attempt number is committed before handing control to this boot.
        if (not self.attempt or self.confirmed or self.reverted or witness != self or
                not REQUIRED[self.profile].issubset(observed)):
            raise ValueError("missing, duplicate or stale confirmation")
        return replace(self, confirmed=True)


def recovery_refusal(*, selected, unlocked, authorized, journal_ready, verified):
    for ready, reason in ((selected, "no unique disk"), (unlocked, "locked"),
                          (authorized, "not authorized"), (journal_ready, "journal not ready"),
                          (verified, "no verified generation")):
        if not ready:
            return reason
    return None


def migration(source, target):
    """Model eligibility only. Changing a root format requires a fresh install."""
    if source not in LAYOUTS or target not in LAYOUTS:
        return "blocked"
    if source[1:] != target[1:]:
        return "backup and reinstall"
    if source[0] != target[0]:
        return "separate desktop install" if target[0] == "desktop" else "backup and reinstall"
    return "same-kernel candidate" if source[1:] == (False, False) else "unqualified"


LAYOUTS = tuple(product(PROFILES, (False, True), (False, True)))


class Policy(unittest.TestCase):
    def test_shared_configuration_is_not_a_second_boot_path(self):
        # Even with a separate kernel slot, swapping either the config or
        # its enrolled loader first leaves a window with no matching pair.
        for first in ("loader", "config"):
            shared = {"loader": "old", "config": "old"}
            shared[first] = "new"
            self.assertNotEqual(shared["loader"], shared["config"])

    def test_separate_generation_interrupted_after_each_step(self):
        # Stage, flush, verify, then publish a reference. A failed write
        # or an interrupted flush leaves only the old reference usable.
        for damaged in (*ASSETS, None):
            store = {"old": dict.fromkeys(ASSETS, "old"), "new": {}}
            selected = "old"
            for step in (*ASSETS, "flush", "publish"):
                for replay in range(2):
                    if step in ASSETS:
                        store["new"][step] = "bad" if step == damaged else "new"
                    elif step == "flush":
                        durable = store["new"].copy()
                    elif durable == dict.fromkeys(ASSETS, "new"):
                        selected = "new"
                    with self.subTest(step=step, replay=replay, damaged=damaged):
                        self.assertEqual(store[selected], dict.fromkeys(ASSETS, selected))
                        self.assertEqual(store["old"], dict.fromkeys(ASSETS, "old"))
                        if step != "publish" or damaged:
                            self.assertEqual(selected, "old")
            self.assertEqual(selected, "old" if damaged else "new")

    def test_no_login_reset_and_confirmation(self):
        for profile in PROFILES:
            first = Trial(profile, 7).boot()
            second = first.boot()  # reset before confirmation became durable
            fallback = second.boot()
            self.assertFalse(second.reverted)
            self.assertTrue(fallback.reverted)
            self.assertEqual(fallback.boot(), fallback)
            required = REQUIRED[profile]
            with self.assertRaises(ValueError):
                fallback.confirm(second, required)
            with self.assertRaises(ValueError):
                fallback.confirm(fallback, required)
            for missing in required:
                with self.assertRaises(ValueError):
                    first.confirm(first, required - {missing})
            for stale in (first, replace(second, generation=6),
                          replace(second, profile=next(p for p in PROFILES if p != profile))):
                with self.assertRaises(ValueError):
                    second.confirm(stale, required)
            committed = second.confirm(second, required)
            with self.assertRaises(ValueError):
                committed.confirm(second, required)
            self.assertEqual(committed.boot(), committed)  # reset after durable confirmation

    def test_offline_gates_are_independent(self):
        for flags in product((False, True), repeat=5):
            reason = recovery_refusal(**dict(zip(
                ("selected", "unlocked", "authorized", "journal_ready", "verified"), flags)))
            self.assertEqual(reason is None, all(flags))
        self.assertEqual(recovery_refusal(selected=True, unlocked=True, authorized=False,
                                          journal_ready=True, verified=True), "not authorized")

    def test_migration_matrix(self):
        for source, target in product(LAYOUTS, repeat=2):
            result = migration(source, target)
            if target[1:] != source[1:] or (source[0], target[0]) == ("desktop", "server"):
                self.assertEqual(result, "backup and reinstall")
            elif source[0] != target[0]:
                self.assertEqual(result, "separate desktop install")
            elif any(target[1:]):
                self.assertEqual(result, "unqualified")
            else:
                self.assertEqual(result, "same-kernel candidate")
        self.assertEqual(migration(("unknown", False, False), LAYOUTS[0]), "blocked")


if __name__ == "__main__":
    unittest.main()
