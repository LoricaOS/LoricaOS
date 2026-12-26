#!/usr/bin/env python3
"""Synthetic examples for docs/v2-app-lifecycle.md; no OS, IPC or process tests."""
from collections import Counter, deque, namedtuple
import re
import unittest

Instance = namedtuple("Instance", "scope producer attempt")


class Desktop:
    """One proposed scope. A Files producer is identified by its own launch."""

    def __init__(self, scope=1):
        self.scope = scope
        self.attempts = Counter()
        self.pending = {}
        self.errors = deque(maxlen=32)

    def start(self, owner, app, pid):
        self.attempts[owner] += 1
        key = Instance(self.scope, owner, self.attempts[owner])
        self.pending[key] = app, pid
        return key

    def observe(self, source, key, pid, reason, number, expected=False):
        # The spawner labels the observation at spawn/wait, not on later delivery.
        if source != key.producer or key not in self.pending:
            return
        app, child = self.pending[key]
        terminal = ("start",) if child is None else ("exit", "signal")
        if child != pid or reason not in terminal:
            return
        del self.pending[key]
        if number and not (expected and child is not None):
            self.errors.append((key, app, reason, number))
        # Parent died before collecting these results. Adoption isn't an event.
        for other in list(self.pending):
            if other.producer == key:
                del self.pending[other]

    def targets(self, peers, presented):
        # A peer value is synthetic independent proof, NOT in a v2 hello.
        result = {}
        for (connection, _local_id), (gid, _title) in presented.items():
            if connection in peers:
                key = peers[connection]
                live = key in self.pending and self.pending[key][1] is not None
                result[gid] = key if live else None
        return result


def copy_fields(category, subject, reason, number):
    limits = {"start": 4095, "exit": 255, "signal": 127}
    if (category in ("app", "service") and
            re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,62}", subject) and
            type(number) is int and 1 <= number <= limits.get(reason, 0)):
        return f"{category} {subject}: {reason} {number}"
    return None


def service_view(state, last_failure, freshness):
    if not state:
        return "unavailable"
    if freshness != "current":
        return "last known only"
    if state in ("Failed", "Exhausted", "Retrying"):
        return "issue"
    return "history" if last_failure else "no recorded failure"


class Contract(unittest.TestCase):
    def test_window_identity(self):
        d = Desktop()
        a = d.start("Lumen", "editor", 5)
        b = d.start("Lumen", "terminal", 6)
        rows = {("x", 1): (11, "Editor"), ("x", 2): (12, "Editor"),
                ("y", 1): (13, "Editor"), ("z", 1): (14, "Editor")}
        links = {"x": a, "y": a, "z": b}
        for case, peers, wanted in [
            ("v2", dict.fromkeys(links), dict.fromkeys(range(11, 15))),
            ("same titles", links, {11: a, 12: a, 13: a, 14: b}),
            ("one disconnect", {"y": a, "z": b}, {13: a, 14: b}),
            ("all disconnected", {}, {}),
        ]:
            with self.subTest(case):
                self.assertEqual(d.targets(peers, rows), wanted)
        rows["x", 1] = 11, "Terminal"
        del rows["x", 2]
        self.assertEqual(d.targets(links, rows), {11: a, 13: a, 14: b})
        self.assertEqual(set(d.pending), {a, b})
        self.assertFalse(d.errors)

    def test_reap_before_disconnect_and_pid_reuse(self):
        d = Desktop()
        old = d.start("Lumen", "editor", 7)
        d.observe("Lumen", old, 7, "signal", 11)
        new = d.start("Lumen", "editor", 7)
        d.observe("Lumen", old, 7, "signal", 11)  # delayed duplicate
        rows = {("old", 1): (10, "Editor"), ("new", 1): (20, "Editor")}
        self.assertEqual(d.targets({"old": old, "new": new}, rows), {10: None, 20: new})
        d.observe("Lumen", new, 7, "signal", 11)
        self.assertEqual([e[0] for e in d.errors], [old, new])

    def test_scope_change(self):
        previous, current = Desktop(1), Desktop(2)
        old = previous.start("Lumen", "editor", 7)
        new = current.start("Lumen", "editor", 7)
        current.observe("Lumen", old, 7, "exit", 1)
        self.assertEqual(set(current.pending), {new})
        self.assertFalse(current.errors)

    def test_terminal_decisions_without_a_window(self):
        for pid, reason, number, expected, count in [
            (None, "start", 2, False, 1), (5, "exit", 127, False, 1),
            (5, "exit", 0, False, 0), (5, "signal", 15, True, 0),
            (5, "signal", 15, False, 1),
        ]:
            with self.subTest(reason=reason, number=number, expected=expected):
                d = Desktop()
                key = d.start("Lumen", "editor", pid)
                d.observe("Lumen", key, pid, "pending", 0)
                self.assertIn(key, d.pending)
                d.observe("Lumen", key, pid, reason, number, expected)
                self.assertNotIn(key, d.pending)
                self.assertEqual(list(d.errors), [(key, "editor", reason, number)] * count)

    def test_files_exit_orders(self):
        d = Desktop()
        first = d.start("Lumen", "filemanager", 3)
        second = d.start("Lumen", "filemanager", 4)
        editor = d.start(first, "editor", 5)
        terminal = d.start(second, "terminal", 6)
        failed = d.start(second, "editor", None)
        d.observe(second, failed, None, "start", 2)
        d.observe("Lumen", editor, 5, "exit", 1)
        d.observe(first, editor, 5, "exit", 2)
        d.observe("Lumen", first, 3, "exit", 0)
        d.observe("Lumen", second, 4, "exit", 0)
        d.observe("Vigil", terminal, 6, "signal", 11)
        self.assertFalse(d.pending)
        self.assertEqual(list(d.errors), [(failed, "editor", "start", 2),
                                          (editor, "editor", "exit", 2)])

    def test_setup_reexec(self):
        d = Desktop()
        setup = d.start("Lumen", "gui-installer", 8)
        rows = {("before", 1): (10, "Setup"), ("after", 1): (11, "Setup")}
        for peers, wanted in [({"before": setup}, {10: setup}), ({}, {}),
                              ({"after": None}, {11: None}), ({"after": setup}, {11: setup})]:
            self.assertEqual(d.targets(peers, rows), wanted)
        d.observe("Lumen", setup, 8, "exit", 1)
        d.observe("Lumen", setup, 8, "exit", 1)
        self.assertEqual(list(d.errors), [(setup, "gui-installer", "exit", 1)])

    def test_clear_does_not_rearm_or_cancel(self):
        d = Desktop()
        live = d.start("Lumen", "editor", 4)
        for _ in range(33):
            failed = d.start("Lumen", "editor", None)
            d.observe("Lumen", failed, None, "start", 2)
        self.assertEqual([e[0].attempt for e in d.errors], list(range(3, 35)))
        d.errors.clear()
        d.observe("Lumen", failed, None, "start", 2)
        d.observe("Lumen", live, 4, "exit", 1)
        self.assertEqual([e[0] for e in d.errors], [live])

    def test_copy_allowlist(self):
        self.assertEqual(copy_fields("service", "monitor-check", "exit", 127),
                         "service monitor-check: exit 127")
        self.assertEqual(copy_fields("app", "editor", "signal", 11),
                         "app editor: signal 11")
        for subject, reason, number in [
            ("a" * 64, "start", 2), ("a/b", "exit", 1), ("a\nb", "exit", 1),
            ("editor", "signal", 128), ("editor", "exit", 0), ("editor", "text", 1),
        ]:
            with self.subTest(subject=subject, reason=reason):
                self.assertIsNone(copy_fields("app", subject, reason, number))

    def test_current_service_issue_or_history(self):
        for state, last, freshness, wanted in [
            ("Failed", 127, "current", "issue"), ("Retrying", 1, "current", "issue"),
            ("Exhausted", None, "current", "issue"), ("Running", 7, "current", "history"),
            ("Running", None, "current", "no recorded failure"),
            ("Failed", 127, "stale", "last known only"),
            ("Running", 7, "unknown", "last known only"),
            (None, None, "unknown", "unavailable"),
        ]:
            with self.subTest(state=state, freshness=freshness):
                self.assertEqual(service_view(state, last, freshness), wanted)


if __name__ == "__main__":
    unittest.main()
