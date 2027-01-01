#!/usr/bin/env python3
"""Focused shell migration regressions; stdlib-only, no kernel/custom syscalls."""
import os
from pathlib import Path
import pty
import resource
import select
import shlex
import signal
import subprocess
import tempfile
import time
import unittest

SOURCE = Path(__file__).resolve().parents[1]


class ShellTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="stsh-host-")
        cls.root = Path(cls.build.name)
        cls.shell = cls.root / "stsh"
        cc = shlex.split(os.environ.get("CC", "cc"))
        flags = ["-std=c11", "-D_GNU_SOURCE", "-g", "-O1", "-Wall", "-Wextra",
                 "-Wno-missing-field-initializers", "-Wno-misleading-indentation"]
        objects = []
        for name in ["main", "run", "lexer", "exec", "env"]:
            obj = cls.root / (name + ".o")
            subprocess.run(cc + flags + [
                f'-DSTSH_PATH="{cls.shell}"', "-Dfork=test_fork", "-Dpipe=test_pipe",
                "-Dopen=test_open", "-Dwrite=test_write", "-Dread=test_read",
                "-Ddup2=test_dup2", "-Dsetpgid=test_setpgid", "-Dgetpgid=test_getpgid",
                "-Dfopen=test_fopen", "-c", str(SOURCE / (name + ".c")), "-o", str(obj)],
                check=True)
            objects.append(str(obj))
        subprocess.run(cc + flags + objects + [str(SOURCE / "tests/host_shim.c"),
                                               "-o", str(cls.shell)], check=True)
        cls.interactive = cls.root / "interactive"
        subprocess.run(cc + flags + objects + ["-DSTSH_REAL_EDITOR",
            str(SOURCE / "tests/host_shim.c"), str(SOURCE / "editor.c"),
            str(SOURCE / "history.c"), str(SOURCE / "complete.c"),
            "-o", str(cls.interactive)], check=True)
        cls.fallback = cls.root / "shell"
        fallback_obj = cls.root / "fallback.o"
        subprocess.run(cc + flags + ["-Dfork=test_fork", "-Dpipe=test_pipe",
                                     "-Dopen=test_open", "-Dwrite=test_write",
                                     "-Dread=test_read", "-Ddup2=test_dup2",
                                     "-Dsetpgid=test_setpgid",
                                     "-c", str(SOURCE.parent / "shell/main.c"),
                                     "-o", str(fallback_obj)], check=True)
        subprocess.run(cc + flags + [str(fallback_obj), str(SOURCE / "tests/host_shim.c"),
                                     "-o", str(cls.fallback)], check=True)
        # The real capability UX must at least compile, but is never invoked
        # using platform-dependent Aegis syscall numbers on the host.
        subprocess.run(cc + flags + ["-fsyntax-only", str(SOURCE / "caps.c")], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.work = tempfile.TemporaryDirectory(prefix="stsh-case-")
        self.cwd = Path(self.work.name)
        self.addCleanup(self.work.cleanup)

    def run_sh(self, text, status=0, env=None, fallback=False, nofile=None,
               closed=(), input_text=None):
        e = {"PATH": "/bin:/usr/bin"}
        if env:
            e.update(env)
        def setup():
            if nofile:
                resource.setrlimit(resource.RLIMIT_NOFILE, (nofile, nofile))
            for fd in closed:
                os.close(fd)
        with subprocess.Popen([str(self.fallback if fallback else self.shell), "-c", text],
                              cwd=self.cwd, env=e,
                              stdin=subprocess.PIPE if input_text is not None else subprocess.DEVNULL,
                              text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              preexec_fn=setup if nofile or closed else None,
                              start_new_session=True) as proc:
            try:
                out, err = proc.communicate(input=input_text, timeout=8)
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.communicate()
                raise
            r = subprocess.CompletedProcess(proc.args, proc.returncode, out, err)
        self.assertEqual(r.returncode, status, (text, r.stdout, r.stderr))
        self.assertNotIn("returned 124", r.stderr, "old fork image used authority")
        return r

    def read(self, path):
        return (self.cwd / path).read_text()

    def test_printf_builtin_and_format_reuse(self):
        # An empty command search path rules out the host's printf utility.
        result = self.run_sh(r"""
type printf
command -v printf
printf '%s=%d%%\n' alpha -12 beta 0x2a gamma
printf '<%s:%s:%d>\n' '' 'two words'
printf 'once:%%' ignored operands
printf '' unused
printf -- '--%s' end
""", env={"PATH": "/no-programs"})
        self.assertEqual(result.stdout, "printf is a shell builtin\nprintf\n"
                         "alpha=-12%\nbeta=42%\ngamma=0%\n<:two words:0>\nonce:%--end")
        self.assertEqual(result.stderr, "")

    def test_printf_terminal_bytes_and_escapes(self):
        self.run_sh(r"""
printf '\033[?1049h%s\n\033[?1049l' 'ready' >screen
printf '%s|%b' 'a\n%s' 'b\t%c\0\0101' >>screen
printf '\000after\\%b' 'x\ry\ez' >>screen
""", env={"PATH": "/no-programs"})
        self.assertEqual((self.cwd / "screen").read_bytes(),
                         b"\x1b[?1049hready\n\x1b[?1049la\\n%s|b\t%c\x00A\x00after\\x\ry\x1bz")
        result = self.run_sh(r"printf '%b.' 'one' 'two\cstop' 'three'; printf done")
        self.assertEqual(result.stdout, "one.twodone")
        replies = self.editor_session([br"printf '\033[?1049h%s\033[?1049l\n' visible"])
        self.assertIn(b"\x1b[?1049hvisible\x1b[?1049l", replies[1])

    def test_printf_pipeline_capture_and_redirection(self):
        result = self.run_sh(r"""
printf '%s\n' 'a b' '$HOME' '100%' | /bin/cat >lines
x=$(printf '%s\n' 'first' 'second')
printf '[%s]' "$x"
printf bad >missing/file || printf ':restored'
""", env={"PATH": "/no-programs"})
        self.assertEqual(self.read("lines"), "a b\n$HOME\n100%\n")
        self.assertEqual(result.stdout, "[first\nsecond]:restored")
        # Reusing the format can produce much more than the input line size.
        fmt = "x" * 400 + "%s"
        result = self.run_sh("printf " + fmt + " a" * 40 + " | /bin/cat")
        self.assertEqual(result.stdout, ("x" * 400 + "a") * 40)

    def test_printf_reports_bad_formats_numbers_and_output(self):
        for command in ("printf", "printf --", "printf '%'", "printf '%f' 1", "printf '%03d' 2"):
            with self.subTest(command=command):
                result = self.run_sh(command, status=2)
                self.assertIn("printf", result.stderr)
                self.assertEqual(result.stdout, "")
        for value in ["12x", "word", "99999999999999999999999999"]:
            result = self.run_sh("printf '%d' " + value, status=1)
            self.assertIn("invalid integer", result.stderr)
        result = self.run_sh("printf hello", status=1, closed=(1,))
        self.assertIn("write failed", result.stderr)
        result = self.run_sh("printf '%q' >bad 2>err || printf '%d' $?")
        self.assertEqual((self.read("bad"), result.stderr, result.stdout), ("", "", "2"))
        self.assertIn("printf", self.read("err"))

    def test_directory_changes_and_environment(self):
        root = self.cwd.resolve()
        home = root / "My Home"
        (home / "a/b").mkdir(parents=True)
        env = {"HOME": str(home), "PWD": "/stale"}
        result = self.run_sh(
            'echo "$PWD"; cd ~/a/b; cd ..; pwd; echo "$OLDPWD"; '
            'cd ./b/../.; pwd; cd; cd -; cd -; cd /; cd ..; pwd; '
            'echo "~" \'~\'', env=env)
        self.assertEqual(result.stdout.splitlines(), list(map(str, [
            root, home / "a", home / "a/b", home / "a", home / "a", home, "/", "~ ~"])))
        result = self.run_sh(
            'cd; cd missing || echo "$PWD" "$OLDPWD"; cd -; '
            'cd a b || echo "$PWD"; unset OLDPWD; cd -', status=1, env=env)
        self.assertEqual(result.stdout.splitlines(), [f"{home} {root}", str(root), str(root)])
        self.assertIn("OLDPWD", result.stderr)

    def editor_session(self, commands, home=None):
        """Use the actual raw editor, history and completion behind a PTY."""
        pid, master = pty.fork()
        if not pid:
            os.chdir(self.cwd)
            os.execve(str(self.interactive), [str(self.interactive)], {
                "HOME": str(home or self.cwd.resolve()), "USER": "river",
                "PATH": f"{self.cwd.resolve()}/bin:/bin:/usr/bin"})
        replies = []
        try:
            for command in [None] + commands:
                if command is not None:
                    os.write(master, command + b"\r")
                output = bytearray()
                deadline = time.monotonic() + 3
                while True:
                    if time.monotonic() > deadline:
                        self.fail(f"No prompt after {command!r}: {output[-300:]!r}")
                    if not select.select([master], [], [], .05)[0]:
                        continue
                    data = os.read(master, 4096)
                    self.assertTrue(data, output)
                    output.extend(data)
                    if output.split(b"\n")[-1].startswith(b"river@loricaos:") and output.endswith(b"$ "):
                        break
                replies.append(bytes(output))
            os.write(master, b"\x04")
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                child, status = os.waitpid(pid, os.WNOHANG)
                if child:
                    pid = 0
                    self.assertEqual(status, 0, replies[-1])
                    return replies
                time.sleep(.01)
            self.fail("Ctrl-D did not exit")
        finally:
            if pid:
                os.kill(pid, signal.SIGKILL)
                os.waitpid(pid, 0)
            os.close(master)

    def test_editor_history_and_drafts(self):
        (self.cwd / "alpha").mkdir()
        (self.cwd / "beta").mkdir()
        out = self.editor_session([
            b"cd alpha", b"cd ..", b"cd beta", b"cd ..",
            b"cd bta\x1b[D\x1b[D\x1b[A\x1b[Be",   # draft and cursor
            b"cd ..", b"\x12cd alpha", b"cd ..",  # reverse search
            b"cd beta\x12alpha\x07", b"cd ..",   # cancel restores draft
            b"\x1b[A\x1b[A", b"cd ..", b"\x1b[Bcd ~",
        ])
        for i, path in [(5, "beta"), (7, "alpha"), (9, "beta"), (11, "beta"), (13, "")]:
            prompt = "river@loricaos:~" + ("/" + path if path else "") + "$ "
            self.assertTrue(out[i].endswith(prompt.encode()), out[i])
        history = self.read(".stsh_history").splitlines()
        self.assertNotIn("", history)
        self.assertEqual(history[-2:], ["cd ..", "cd ~"])
        out = self.editor_session([b"\x12cd beta"])
        self.assertTrue(out[-1].endswith(b"river@loricaos:~/beta$ "))

    def test_editor_completion_and_word_motion(self):
        (self.cwd / "My Folder/sub").mkdir(parents=True)
        (self.cwd / "bin").mkdir()
        command = self.cwd / "bin/zxy-local"
        command.touch()
        command.chmod(0o755)
        out = self.editor_session([
            b"cd My\tsu\t", b"cd ~", b"cd ./My\tsu\t", b"cd ~",
            b"cd ~/My\tsu\t", b"cd ~", b"cd \"My\tsu\t\"",
            b"cd ~", b"cd xx\x1b[1;5D\x0bMy\t", b"cd ~",
            b"zxy-\t\x15cd ~", b"cd My; true\x01" + b"\x06"*5 + b"\t",
        ])
        for i in (1, 3, 5, 7):
            self.assertTrue(out[i].endswith(b"river@loricaos:~/My Folder/sub$ "), out[i])
        self.assertIn(b"zxy-local ", out[11])
        for i in (9,12):
            self.assertTrue(out[i].endswith(b"river@loricaos:~/My Folder$ "), out[i])

    def test_history_rollover_multiline_and_search(self):
        (self.cwd / "first").mkdir()
        (self.cwd / "second").mkdir()
        (self.cwd / ".stsh_history").write_text(
            "".join(f": cmd{i}\n" for i in range(70)) +
            "if true; then\ncd first\nfi\ncd second\n")
        out = self.editor_session([
            b"\x12cd \x12",                    # previous match is the entire if
            b"cd ~", b"cd ~",                  # suppress adjacent duplicate
            b"cd second\x12no-match\x07",      # keep the draft
            b"cd ~\x1b[3~",                    # Delete at EOL is a no-op
        ])
        self.assertTrue(out[1].endswith(b"river@loricaos:~/first$ "), out[1])
        self.assertTrue(out[4].endswith(b"river@loricaos:~/second$ "), out[4])
        history = self.read(".stsh_history")
        self.assertTrue(history.startswith(": cmd12\n"), history)
        self.assertEqual(history.count("if true; then\ncd first\nfi\n"), 2)
        self.assertNotIn("cd ~\ncd ~\n", history)

    def test_prompt_shortens_only_whole_home_components(self):
        home = self.cwd / "river"
        home.mkdir()
        (self.cwd / "riverbank").mkdir()
        out = self.editor_session([b"cd riverbank"], home=home.resolve())
        self.assertTrue(out[-1].endswith(f"{self.cwd.resolve()}/riverbank$ ".encode()), out[-1])

    def test_parent_opens_and_append(self):
        (self.cwd / "in").write_text("hello\n")
        self.run_sh("cat <in >out; cat <in >>out")
        self.assertEqual(self.read("out"), "hello\nhello\n")

    def test_ordered_dup_and_repeated_outputs(self):
        r = self.run_sh("/bin/sh -c 'echo out; echo err >&2' 2>&1 >out")
        self.assertEqual(r.stdout, "err\n")
        self.assertEqual(self.read("out"), "out\n")
        self.run_sh("/bin/sh -c 'echo out; echo err >&2' >both 2>&1")
        self.assertEqual(self.read("both"), "out\nerr\n")
        self.run_sh("echo x >first >second")
        self.assertEqual(self.read("first"), "")
        self.assertEqual(self.read("second"), "x\n")
        r = self.run_sh("echo x >&2")
        self.assertEqual(r.stderr, "x\n")

    def test_failure_order_and_diagnostic_destination(self):
        self.run_sh("echo x <missing >not-created", status=1)
        self.assertFalse((self.cwd / "not-created").exists())
        self.run_sh("echo x >created <missing >not-created", status=1)
        self.assertEqual(self.read("created"), "")
        self.assertFalse((self.cwd / "not-created").exists())
        r = self.run_sh("echo x 2>errors <missing", status=1)
        self.assertIn("missing", self.read("errors"))
        self.assertEqual(r.stderr, "")
        self.run_sh("echo x <missing >$(echo side >side; echo late)", status=1)
        self.assertFalse((self.cwd / "side").exists())

    def test_builtin_restore_after_failure(self):
        r = self.run_sh("true >created <missing; echo restored")
        self.assertEqual(r.stdout, "restored\n")
        self.assertEqual(self.read("created"), "")
        r = self.run_sh("true >a >b; echo restored")
        self.assertEqual(r.stdout, "restored\n")
        self.assertEqual(self.read("a"), "")
        self.assertEqual(self.read("b"), "")

    def test_builtin_restores_closed_standard_descriptors(self):
        self.run_sh("true >first; /bin/cat >second", closed=(1,), input_text="payload\n")
        self.assertEqual(self.read("first"), "")
        self.assertEqual(self.read("second"), "payload\n")
        # Restoration closes descriptors that were initially closed, rather
        # than retaining a redirect or accidentally using another saved fd.
        (self.cwd / "in").write_text("input\n")
        # Some cat implementations reopen a closed stdin on /dev/null.
        # Check the descriptor itself before any runtime could replace it.
        (self.cwd / "probe.c").write_text(
            "#include <errno.h>\n#include <fcntl.h>\n"
            "int main(void) { return !(fcntl(0, F_GETFD) == -1 && errno == EBADF); }\n")
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                       ["probe.c", "-o", "probe"], cwd=self.cwd, check=True)
        self.run_sh("true <in; ./probe >second", closed=(0,))
        self.assertEqual(self.read("second"), "")
        self.run_sh("true <in >first 2>errors; /bin/cat <in >second",
                    closed=(0, 1, 2))
        self.assertEqual(self.read("second"), "input\n")

    def test_command_bypasses_function_during_prepare_and_bootstrap(self):
        r = self.run_sh("""echo() { /bin/echo FUNCTION; }
command echo EXTERNAL
command echo PIPELINE | cat
x=$(command echo CAPTURE)
/bin/echo "$x"
""")
        self.assertEqual(r.stdout, "EXTERNAL\nPIPELINE\nCAPTURE\n")
        r = self.run_sh("""echo() { command echo WRAPPER "$1"; }
echo direct
echo pipe | cat
x=$(echo capture)
/bin/echo "$x"
echo background >wrapped &
""")
        self.assertEqual(r.stdout, "WRAPPER direct\nWRAPPER pipe\nWRAPPER capture\n")
        self.assertEqual(self.read("wrapped"), "WRAPPER background\n")

    def test_interactive_heredocs(self):
        text = ("cat <<'end' | cat >one\nif 'literal\n\nend\n"
                "cat <<a <<-b >two\nfirst\na\n\tsecond\n\tb\n"
                "echo '<<not-a-redirection' >three # <<ignored\n"
                "cat <<unfinished >never\n")
        r = subprocess.run([str(self.shell)], cwd=self.cwd, env={"PATH": "/bin:/usr/bin"},
                           text=True, input=text, capture_output=True, timeout=8)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.read("one"), "if 'literal\n\n")
        self.assertEqual(self.read("two"), "second\n")
        self.assertEqual(self.read("three"), "<<not-a-redirection\n")
        self.assertFalse((self.cwd / "never").exists())
        self.run_sh("cat <<unfinished\n", status=2)

    def test_pty_directory_hint(self):
        (self.cwd / "work 20%").mkdir()
        for opt_in, pty_mode in ((True, True), (False, True), (True, False)):
            env = {"PATH": "/bin:/usr/bin"}
            if opt_in:
                env["LORICA_OSC7"] = "1"
            args = [str(self.shell)] + (["--pty-session"] if pty_mode else [])
            run = subprocess.run(args, cwd=self.cwd, env=env, capture_output=True,
                                 input=b"cd 'work 20%'\nexit\n", timeout=5)
            self.assertEqual(run.returncode, 0, run)
            if opt_in and pty_mode:
                self.assertIn(b"\x1b]7;file:///", run.stdout)
                self.assertIn(b"/work%2020%25\x07", run.stdout)
            else:
                self.assertNotIn(b"\x1b]7;", run.stdout)

    def test_pty_exit_reports_unfinished_children(self):
        for end in ("", "exit 0\n"):
            with self.subTest(end=end):
                run = subprocess.run([str(self.shell), "--pty-session"], cwd=self.cwd,
                                     env={"PATH": "/bin:/usr/bin"}, text=True,
                                     input="/bin/sleep 1 >/dev/null 2>/dev/null &\n" + end,
                                     capture_output=True, timeout=5)
                self.assertEqual(run.returncode, 124, run)
        clean = subprocess.run([str(self.shell), "--pty-session"], cwd=self.cwd,
                               input="exit 124\n", text=True, capture_output=True, timeout=5)
        self.assertEqual(clean.returncode, 0, clean)
        self.run_sh("exit 37",status=37)

    def test_interactive_state_jobs_survive_ctrl_c_and_restore_terminal(self):
        pid, master = pty.fork()
        if pid == 0:
            os.chdir(self.cwd)
            os.execve(str(self.shell), [str(self.shell)], {"PATH": "/bin:/usr/bin"})
        transcript = bytearray()

        def prompt():
            start = len(transcript)
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if b"[HOST] prompt\r\n" in transcript[start:]:
                    return
                if select.select([master], [], [], 0.1)[0]:
                    try:
                        data = os.read(master, 4096)
                    except OSError as error:
                        self.fail(f"interactive shell died: {error}: {bytes(transcript)!r}")
                    self.assertTrue(data, bytes(transcript))
                    transcript.extend(data)
            self.fail(f"no prompt after Ctrl-C: {bytes(transcript)!r}")

        try:
            prompt()
            self.assertEqual(os.tcgetpgrp(master), pid)
            for text in ["( /bin/sleep 5 )", "x=$(/bin/sleep 5)",
                         "( ( /bin/sleep 5 ) )",
                         "f() { x=$(/bin/sleep 5); }; f </dev/null"]:
                os.write(master, (text + "\n").encode())
                deadline = time.monotonic() + 2
                while os.tcgetpgrp(master) == pid and time.monotonic() < deadline:
                    time.sleep(0.01)
                self.assertNotEqual(os.tcgetpgrp(master), pid,
                                    f"state job never gained its own group: {text}")
                os.write(master, b"\x03")
                prompt()
                self.assertEqual(os.tcgetpgrp(master), pid, bytes(transcript))
                os.kill(pid, 0)
                start = len(transcript)
                os.write(master, b"/bin/echo JOB-STATUS:$?\n")
                prompt()
                self.assertIn(b"JOB-STATUS:130\r\n", transcript[start:])
            os.write(master, b"/bin/echo SHELL-SURVIVED\n")
            prompt()
            self.assertIn(b"SHELL-SURVIVED\r\n", transcript)
        finally:
            # An assertion must not leave a stopped shell or foreground job.
            try:
                foreground = os.tcgetpgrp(master)
                if foreground > 1 and foreground != pid:
                    os.killpg(foreground, signal.SIGKILL)
            except OSError:
                pass
            try:
                os.killpg(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            os.close(master)
            os.waitpid(pid, 0)

    def test_console_fallback_is_only_for_missing_process_groups(self):
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        for reason in ("unsupported", "denied"):
            with self.subTest(reason=reason):
                env = {"PATH": "/bin:/usr/bin", "STSH_TEST_GETPGID": reason}
                with subprocess.Popen([str(self.shell)], cwd=self.cwd, env=env, stdin=slave,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                      start_new_session=True) as proc:
                    try:
                        if reason == "unsupported":
                            os.write(master, b"/bin/echo fallback > witness\nexit 0\n")
                        _, errors = proc.communicate(timeout=5)
                    finally:
                        if proc.poll() is None:
                            proc.kill()
                    if reason == "unsupported":
                        self.assertEqual(proc.returncode, 0, errors)
                        self.assertIn(b"no job control", errors)
                        self.assertEqual(self.read("witness"), "fallback\n")
                    else:
                        self.assertNotEqual(proc.returncode, 0)
                        self.assertIn(b"controlling terminal", errors)
                        self.assertNotIn(b"no job control", errors)

    def test_spawned_shell_claims_inherited_slave(self):
        # Like Glyph: open the PTY before starting the new session. pty.fork()
        # would attach the slave for us, masking the missing TIOCSCTTY.
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        with subprocess.Popen([str(self.shell)], cwd=self.cwd, env={"PATH": "/bin:/usr/bin"},
                              stdin=slave, stdout=slave, stderr=slave,
                              start_new_session=True) as proc:
            transcript = bytearray()

            def expect(marker):
                deadline = time.monotonic() + 4
                while marker not in transcript and time.monotonic() < deadline:
                    if select.select([master], [], [], 0.1)[0]:
                        transcript.extend(os.read(master, 4096))
                    elif proc.poll() is not None:
                        break
                self.assertIn(marker, transcript)
                self.assertNotIn(b"stsh: ", transcript)
                transcript.clear()

            try:
                expect(b"[HOST] prompt")
                self.assertEqual(os.tcgetpgrp(master), proc.pid)
                os.write(master, b"/bin/sleep 15 | /bin/cat\n")
                deadline = time.monotonic() + 2
                while os.tcgetpgrp(master) == proc.pid and time.monotonic() < deadline:
                    time.sleep(.01)
                self.assertNotEqual(os.tcgetpgrp(master), proc.pid)
                os.write(master, b"\x03")
                expect(b"[HOST] prompt")
                self.assertEqual(os.tcgetpgrp(master), proc.pid)
                os.write(master, b"/bin/echo STATUS:$?\n")
                expect(b"STATUS:130\r\n")
                os.write(master, b"echo $(/bin/echo restored)\n")
                expect(b"\r\nrestored\r\n")
            finally:
                try:
                    fg = os.tcgetpgrp(master)
                    if fg > 1 and fg != proc.pid:
                        os.killpg(fg, signal.SIGKILL)
                except OSError:
                    pass
                proc.kill()

    def test_literal_heredoc_and_short_writes(self):
        r = self.run_sh("cat <<'END'\n$x 'quoted'\nEND\n",
                        env={"STSH_TEST_SHORT_WRITE": "1", "STSH_TEST_WRITE_EINTR": "1"})
        self.assertEqual(r.stdout, "$x 'quoted'\n")
        r = self.run_sh("cat <<END\n" + "x" * 3999 + "\nEND\n")
        self.assertEqual(r.stdout, "x" * 3999 + "\n")
        r = self.run_sh("cat <<END\n" + "x" * 4000 + "\nEND\n", status=1)
        self.assertIn("heredoc", r.stderr)
        r = self.run_sh("cat <<END\nbody\nEND\n", status=1,
                        env={"STSH_TEST_WRITE_ZERO": "1"})
        self.assertIn("heredoc", r.stderr)

    def test_heredoc_then_input_and_input_then_heredoc(self):
        (self.cwd / "in").write_text("file\n")
        r = self.run_sh("cat <in <<END\nbody\nEND\n")
        self.assertEqual(r.stdout, "body\n")
        r = self.run_sh("cat <<END <in\nbody\nEND\n")
        self.assertEqual(r.stdout, "file\n")
        self.run_sh("cat <missing <<END\nbody\nEND\n", status=1)
        self.run_sh("cat <<END <missing >never\nbody\nEND\n", status=1)
        self.assertFalse((self.cwd / "never").exists())
        r = self.run_sh("cat <<A <<B\nfirst\nA\nsecond\nB\n")
        self.assertEqual(r.stdout, "second\n")
        r = self.run_sh("cat <<-END\n\tbody\n\tEND\n")
        self.assertEqual(r.stdout, "body\n")

    def test_heredoc_pipeline_background_and_capture_roundtrip(self):
        self.run_sh("cat <<END | cat >pipe\nliteral $x\nEND\n")
        self.assertEqual(self.read("pipe"), "literal $x\n")
        self.run_sh("cat <<END >bg &\nbackground\nEND\n")
        self.assertEqual(self.read("bg"), "background\n")
        r = self.run_sh("""f() { cat <<END | cat
raw ' " $x
END
}
x=$(f)
echo "$x"
""")
        self.assertEqual(r.stdout, "raw ' \" $x\n")

    def test_pipeline_and_background(self):
        self.run_sh("echo hello | cat >out")
        self.assertEqual(self.read("out"), "hello\n")
        self.run_sh("echo hello >stage | cat >out")
        self.assertEqual(self.read("stage"), "hello\n")
        self.assertEqual(self.read("out"), "")
        self.run_sh("echo hello | cat <missing >never", status=1)
        self.assertFalse((self.cwd / "never").exists())
        self.run_sh("cat <missing >never &", status=1)
        self.assertFalse((self.cwd / "never").exists())
        self.run_sh("echo bg | cat >bg &")
        self.assertEqual(self.read("bg"), "bg\n")

    def test_fork_and_pipe_failure_cleanup(self):
        # Earlier stage would otherwise run forever; a failed downstream fork
        # must close pipes, kill and reap it, not wait indefinitely.
        self.run_sh("sleep 60 | cat", status=1, env={"STSH_TEST_FORK_FAIL": "2"})
        self.run_sh("sleep 60 | cat | cat", status=1,
                    env={"STSH_TEST_PIPE_FAIL": "2"})
        self.run_sh("echo x | cat >out; echo recovered",
                    env={"STSH_TEST_FORK_FAIL": "2"})
        self.run_sh("/bin/sleep 60 | cat", status=1, fallback=True,
                    env={"STSH_TEST_FORK_FAIL": "2"})

    def test_repeated_pipeline_preparation_does_not_leak_fds(self):
        self.run_sh('i=0; while test "$i" -lt 100; do echo x | cat >out; i=$((i+1)); done',
                    nofile=16)
        self.assertEqual(self.read("out"), "x\n")

    def test_capture_locals_functions_params_status(self):
        r = self.run_sh("""local=private
set -- 'one two' "three'four"
f() { echo "$local:$1"; return 7; }
x=$(f "$2")
echo "$?:$x:$1:$2"
( local=changed; echo "$local:$1"; exit 9 )
echo "$?:$local"
""")
        self.assertEqual(r.stdout,
                         "7:private:three'four:one two:three'four\nchanged:one two\n9:private\n")

    def test_capture_prior_status_arg0_and_literal_tokens(self):
        r = self.run_sh("""set -- 'a b'
f() { cat <<'END'
$literal ' " ; |
END
return 6; }
false
x=$(echo "$?:$0:$1"; f)
echo "$?:$x"
""")
        self.assertEqual(r.stdout, f"6:1:{self.shell}:a b\n$literal ' \" ; |\n")

    def test_no_capless_builtin_in_capture_subshell_pipeline_background(self):
        r = self.run_sh("x=$(caps); echo \"$x\"; ( caps ); caps | cat; caps >bg &")
        self.assertEqual(r.stdout, "fresh-caps\nfresh-caps\nfresh-caps\n")
        self.assertEqual(self.read("bg"), "fresh-caps\n")

    def test_function_pipeline_and_background_argument_quoting(self):
        r = self.run_sh("""v=private
f() { echo "$v:$1"; }
f "a'b;$v" | cat
f 'bg' >bg &
echo "$v"
""")
        self.assertEqual(r.stdout, "private:a'b;private\nprivate\n")
        self.assertEqual(self.read("bg"), "private:bg\n")

    def test_subshell_function_definitions_do_not_escape(self):
        r = self.run_sh("f() { echo original; }; ( f() { echo child; }; f ); f")
        self.assertEqual(r.stdout, "child\noriginal\n")

    def test_subshell_skip_never_expands_or_executes(self):
        r = self.run_sh("""( case "$(echo once >>count; echo x)" in x) echo yes;; esac )
false
( echo "$?" )
""")
        self.assertEqual(r.stdout, "yes\n1\n")
        self.assertEqual(self.read("count"), "once\n")

    def test_empty_params_nested_capture_and_function_status(self):
        r = self.run_sh("""set -- '' 'a b'
f() { echo "$#:$1:$2"; return 4; }
x=$(f "$1" "$2")
echo "$?:$x"
( true )
echo "$?"
""")
        self.assertEqual(r.stdout, "4:2::a b\n0\n")
        r = self.run_sh("( ( false ) )", status=1)
        self.assertEqual(r.stdout, "")

    def test_child_failure_is_reported_by_parent(self):
        r = self.run_sh("echo x >out", status=125, env={"STSH_TEST_DUP2_FAIL": "1"})
        self.assertIn("child setup failed", r.stderr)
        self.assertEqual(self.read("out"), "")
        r = self.run_sh("not-a-command", status=127)
        self.assertIn("exec failed", r.stderr)
        r = self.run_sh("not-a-command & sleep 0.1")
        self.assertIn("background job", r.stderr)

    def test_bounded_state_creation_rejects_oversize(self):
        for i in range(6):
            (self.cwd / f"func{i}").write_text(f"f{i}() {{ : '" + "x" * 12000 + "'; }\n")
        r = self.run_sh("; ".join(f". func{i}" for i in range(6)) + "; x=$(true)",
                        status=2)
        self.assertIn("interpreter state exceeds", r.stderr)

    def test_bootstrap_rejects_malformed_and_oversize(self):
        # state header, status, zero env, arg0, zero params/functions/tokens.
        valid = "5:STSH10:0:1:x0:0:0:"
        for payload in ["", valid[:-1], valid + "junk", "5:STSH20:0:1:x0:0:0:",
                        "5:STSH199999999999:", "x" * 65536,
                        "5:STSH10:0:1:x65:", "5:STSH10:0:1:x0:65:",
                        "5:STSH10:0:1:x0:0:1:999:0:",
                        "5:STSH10:0:1:x0:0:1:1:1:x",
                        "5:STSH10:0:1:x0:2:1:f0:1:f0:0:"]:
            r = subprocess.run([str(self.shell), "--state-v1", payload],
                               text=True, capture_output=True, timeout=8)
            self.assertEqual(r.returncode, 2, payload[:100])
            self.assertIn("interpreter state", r.stderr)
        r = subprocess.run([str(self.shell), "--state-v1", valid],
                           text=True, capture_output=True, timeout=8)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_minimal_shell_parent_opens_order_and_status(self):
        (self.cwd / "in").write_text("fallback\n")
        self.run_sh("cat <in >out", fallback=True)
        self.assertEqual(self.read("out"), "fallback\n")
        self.run_sh("cat <in >>out", fallback=True)
        self.assertEqual(self.read("out"), "fallback\nfallback\n")
        self.run_sh("cat <missing >never", status=1, fallback=True)
        self.assertFalse((self.cwd / "never").exists())
        self.run_sh("echo x >a >b", fallback=True)
        self.assertEqual(self.read("a"), "")
        self.assertEqual(self.read("b"), "x\n")
        self.run_sh("/usr/bin/false" if Path("/usr/bin/false").exists() else "/bin/false",
                    status=1, fallback=True)
        self.run_sh("echo x | cat >pipe", fallback=True)
        self.assertEqual(self.read("pipe"), "x\n")
        emit = self.cwd / "emit"
        emit.write_text("#!/bin/sh\necho out\necho err >&2\n")
        emit.chmod(0o755)
        r = self.run_sh("./emit 2>&1 >out", fallback=True)
        self.assertEqual(r.stdout, "err\n")
        self.assertEqual(self.read("out"), "out\n")
        r = self.run_sh("exec /no-such-command", status=127, fallback=True)
        self.assertIn("exec", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
