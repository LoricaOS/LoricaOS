#!/usr/bin/env python3
"""Focused shell migration regressions; stdlib-only, no kernel/custom syscalls."""
import errno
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
        for name in ["main", "run", "lexer", "exec", "env", "complete"]:
            obj = cls.root / (name + ".o")
            subprocess.run(cc + flags + [
                f'-DSTSH_PATH="{cls.shell}"', '-DSTSH_APPS="apps"',
                "-Dfork=test_fork", "-Dpipe=test_pipe", "-Daccess=test_access",
                "-Dopen=test_open", "-Dwrite=test_write", "-Dread=test_read",
                "-Ddup=test_dup", "-Ddup2=test_dup2", "-Dsetpgid=test_setpgid",
                "-Dgetpgid=test_getpgid",
                "-Dmalloc=test_malloc", "-Dcalloc=test_calloc",
                "-Dstrdup=test_strdup", "-Dfree=test_free",
                "-Dfopen=test_fopen", "-c", str(SOURCE / (name + ".c")), "-o", str(obj)],
                check=True)
            objects.append(str(obj))
        subprocess.run(cc + flags + objects + ["-DSTSH_HOST", str(SOURCE / "tests/host_shim.c"),
                                               "-o", str(cls.shell)], check=True)
        cls.fallback = cls.root / "shell"
        fallback_obj = cls.root / "fallback.o"
        # Stable Aegis answers musl's window-size probe even on a pipe.
        tty_shim = cls.root / "fallback-tty.h"
        tty_shim.write_text("#include <unistd.h>\n#define isatty(fd) 1\n")
        subprocess.run(cc + flags + ["-include", str(tty_shim),
                                     "-Dfork=test_fork", "-Dpipe=test_pipe",
                                     "-Dopen=test_open", "-Dwrite=test_write",
                                     "-Dread=test_read", "-Ddup=test_dup", "-Ddup2=test_dup2",
                                     "-Dsetpgid=test_setpgid",
                                     "-c", str(SOURCE.parent / "shell/main.c"),
                                     "-o", str(fallback_obj)], check=True)
        subprocess.run(cc + flags + [str(fallback_obj), str(SOURCE / "tests/host_shim.c"),
                                     "-o", str(cls.fallback)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.work = tempfile.TemporaryDirectory(prefix="stsh-case-")
        self.cwd = Path(self.work.name)
        self.addCleanup(self.work.cleanup)

    def tearDown(self):
        self.assertFalse((self.cwd / ".capless-operation").exists(),
                         "old fork image used authority")

    def run_sh(self, text, status=0, env=None, fallback=False, nofile=None, input_text=None,
               timeout=8):
        e = {"PATH": "/bin:/usr/bin"}
        if env:
            e.update(env)
        def setup():
            resource.setrlimit(resource.RLIMIT_NOFILE, (nofile, nofile))
        with subprocess.Popen([str(self.fallback if fallback else self.shell), "-c", text],
                              cwd=self.cwd, env=e,
                              stdin=subprocess.PIPE if input_text is not None else subprocess.DEVNULL,
                              text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              preexec_fn=setup if nofile else None,
                              start_new_session=True) as proc:
            try:
                out, err = proc.communicate(input=input_text, timeout=timeout)
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.communicate()
                raise
            r = subprocess.CompletedProcess(proc.args, proc.returncode, out, err)
        self.assertEqual(r.returncode, status, (text, r.stdout, r.stderr))
        return r

    def read(self, path):
        return (self.cwd / path).read_text()

    def test_capability_query_and_spawn_mask(self):
        r = self.run_sh("caps 0")
        self.assertEqual(r.stdout, "VFS_OPEN(r) VFS_WRITE(w) CAP_DELEGATE(r) TIME(w) VOLUME(r)\n")
        self.assertIn("permission denied", self.run_sh("caps 1", status=1).stderr)
        self.assertIn(os.strerror(errno.ESRCH), self.run_sh("caps 2", status=1).stderr)
        for pid in ["-1", "123x", "999999999999", "0 1"]:
            self.assertIn("usage", self.run_sh(f"caps {pid}", status=1).stderr)
        self.run_sh("sandbox -allow VFS_OPEN,VFS_WRITE -- probe 'two words'", status=7)
        for names in ["''", "VFS_OPEN,", "VFS_OPEN,VFS_OPEN", "VFS_OPEN,,VFS_WRITE", "UNKNOWN"]:
            r = self.run_sh(f"sandbox -allow {names} -- probe", status=1)
            self.assertIn("invalid or duplicate capability", r.stderr, names)
        r = self.run_sh("sandbox -allow AUTH -- probe", status=1)
        self.assertIn("AUTH not held", r.stderr)
        r = self.run_sh("sandbox -allow VFS_OPEN extra -- probe", status=1)
        self.assertIn("usage: sandbox", r.stderr)
        r = self.run_sh("sandbox -allow VFS_OPEN -- " + "x" * 251, status=1)
        self.assertIn("command path too long", r.stderr)

    def test_read_stops_at_newline_and_restores_stdin(self):
        (self.cwd / "in").write_text("redirected\nleftover\n")
        r = self.run_sh('read x <in; read y; echo "$x:$y"; cat', input_text="parent\nnext\n")
        self.assertEqual(r.stdout, "redirected:parent\nnext\n")

    def test_command_limits_do_not_execute_partial_argv(self):
        for suffix in ["", " | cat", " &"]:
            for args in ["arg " * 64, "x" * 8192, "$many"]:
                self.run_sh(f"echo {args} >side{suffix}", status=2, env={"many": "x " * 64})
                self.assertFalse((self.cwd / "side").exists())
        r = self.run_sh("false && echo " + "arg " * 64 + "; echo ok")
        self.assertEqual(r.stdout, "ok\n")

    def test_unselected_case_and_return_skip_substitutions(self):
        r = self.run_sh("""case ok in
ok|$(echo skipped >side)) echo chosen;;
$(echo skipped >side)) echo bad;;
esac
f() { return 3 || echo bad >side; }
f
echo "$?"
""")
        self.assertEqual(r.stdout, "chosen\n3\n")
        self.assertFalse((self.cwd / "side").exists())

    def test_case_stops_executing_after_control_flow(self):
        r = self.run_sh("""f() {
case x in
x) return 7; echo "$(echo skipped >side)";;
*) echo wrong;;
esac
}
f
""", status=7)
        self.assertEqual(r.stdout, "")
        self.assertFalse((self.cwd / "side").exists())
        for action, expected in [("continue", "y\n"), ("break", "")]:
            with self.subTest(action=action):
                r = self.run_sh(f"""for i in x y; do
case "$i" in
x) {action}; echo skipped;;
*) echo "$i";;
esac
done
""")
                self.assertEqual(r.stdout, expected)

    def test_empty_compound_status_and_last_loop_command(self):
        for command in ["case x in x) ;; esac", "for i in; do false; done",
                        "while false; do false; done", "until true; do false; done"]:
            with self.subTest(command=command):
                self.run_sh(f"false; {command}")
        for condition in ['while test "$i" = 0', 'until test "$i" = 1']:
            with self.subTest(condition=condition):
                self.run_sh(f"i=0; {condition}; do i=1; (exit 7); done", status=7)

    def test_assignment_keeps_current_function_intact_in_substitution(self):
        r = self.run_sh("""f() {
x=$(if test "$1" = outer; then f inner; else echo inner; fi)
echo "$x"
}
f outer
""")
        self.assertEqual(r.stdout, "inner\n")

    def test_redefining_functions_between_prompts_releases_old_bodies(self):
        # Alternate ordinary replacement with replacement from the active
        # function. Each prompt should retain only the latest definition.
        commands = ("f() { : first; }; f\n"
                    "f() { f() { : second; }; : active; }; f\n") * 1024
        r = subprocess.run([str(self.shell)], cwd=self.cwd, input=commands,
                           env={"PATH": "/bin:/usr/bin", "STSH_TEST_ALLOCATIONS": "1"},
                           text=True, capture_output=True, timeout=8)
        self.assertEqual(r.returncode, 0, r.stderr[-500:])
        counts = [int(line.split()[-1]) for line in r.stderr.splitlines()
                  if line.startswith("[HOST] allocations ")]
        self.assertEqual(len(counts), commands.count("\n") + 1)
        self.assertGreater(counts[1], counts[0])
        self.assertEqual((min(counts[1:]), max(counts[1:])), (counts[1], counts[1]))

    def test_replacement_keeps_recursive_callers_alive(self):
        r = self.run_sh("""replace() { f() { echo new; }; }
f() {
case "$1" in
outer) f inner;;
inner) replace;;
esac
echo "$1"
}
( f outer; f )
f outer; f
""")
        self.assertEqual(r.stdout, "inner\nouter\nnew\n" * 2)

    def test_while_read_processes_input_past_one_million_records(self):
        # This many single-byte reads take longer under CPU emulation.
        r = self.run_sh('while read; do last=$REPLY; done; echo "$last"',
                        input_text="\n" * 1_000_000 + "final\n", timeout=90)
        self.assertEqual(r.stdout, "final\n")

    def test_loop_condition_can_stop_at_eof(self):
        r = self.run_sh('while read item || break; do echo "item $item"; done',
                        input_text="one\ntwo\n")
        self.assertEqual(r.stdout, "item one\nitem two\n")
        for loop in ["while", "until"]:
            with self.subTest(loop=loop):
                r = self.run_sh("f() { " + loop + " read || return 7; do echo BAD; done; }; f",
                                status=7)
                self.assertEqual(r.stdout, "")

    def test_stray_loop_control_does_not_poison_later_prompts(self):
        for action in ["break", "continue"]:
            with self.subTest(action=action):
                r = subprocess.run([str(self.shell)], cwd=self.cwd,
                                   input=f"{action}\necho status:$?; echo second\n"
                                         "false || echo recovered\ntrue && echo done\n",
                                   env={"PATH": "/bin:/usr/bin"}, text=True,
                                   capture_output=True, timeout=8)
                self.assertEqual(r.returncode, 0)
                # Ignore a possible host /etc/motd before the first prompt.
                self.assertEqual(r.stdout.split("[HOST] prompt\n")[1:],
                                 ["", "status:2\nsecond\n", "recovered\n", "done\n", ""])
                self.assertIn(action, r.stderr)

    def test_loop_control_levels_are_bounded_by_active_loops(self):
        for action, expected in [("break", "a\n"), ("continue", "a\nb\n")]:
            for count in ["2", "99"]:
                with self.subTest(action=action, count=count):
                    (self.cwd / "stop.sh").write_text(f"{action} {count}; echo WRONG\n")
                    r = self.run_sh("""stop() { . stop.sh; }
for i in a b; do
    echo "$i"
    while true; do stop; echo WRONG; break; done
    echo WRONG
done
true && echo recovered
""")
                    self.assertEqual(r.stdout, expected + "recovered\n")
            for count in ["0", "-1", "bad", "1x", "1 2", "999999999999999999999"]:
                with self.subTest(action=action, count=count):
                    r = self.run_sh(f"for i in a; do {action} {count} || echo status:$?; done")
                    self.assertEqual(r.stdout, "status:2\n")
                    self.assertIn(action, r.stderr)

    def test_if_preserves_control_flow_and_selected_status(self):
        r = self.run_sh("""f() {
    if false; then echo WRONG
    elif read x || return 7; then echo WRONG
    else echo "$(echo WRONG >side)"
    fi
    echo WRONG
}
f || echo returned:$?
if true; then false; else if false; then :; fi; fi || echo failed:$?
for i in a b; do
    if continue; then echo WRONG; fi
done
for i in a b; do
    if break; then echo WRONG; fi
done
""")
        self.assertEqual(r.stdout, "returned:7\nfailed:1\n")
        self.assertFalse((self.cwd / "side").exists())

    def test_incomplete_loops_do_not_start(self):
        for loop in ["while true", "while true; do : >started; break", "until false; do done",
                     "while do :; done"]:
            with self.subTest(loop=loop):
                r = self.run_sh(loop, status=2)
                self.assertFalse((self.cwd / "started").exists())
                self.assertIn("loop", r.stderr)

    def test_nested_loops_and_parameter_changes_keep_original_words(self):
        r = self.run_sh("""for outer in a b; do
for inner in x y; do echo "$outer$inner"; done
done
set -- one two three
for p; do echo "$p"; shift; done
""")
        self.assertEqual(r.stdout, "ax\nay\nbx\nby\none\ntwo\nthree\n")

    def test_invalid_umask_preserves_previous_mask(self):
        r = self.run_sh("umask 077; umask 088; echo $?; umask")
        self.assertEqual(r.stdout, "2\n077\n")

    def test_builtin_argument_errors(self):
        for command in ["set -e", "exit bad", "exit 0 extra", "return 0oops",
                        "return 0 1", "cd / extra", "export bad-key=x", "unset bad-key",
                        "read -bad", "env ignored", "type", "command -v"]:
            with self.subTest(command=command):
                r = self.run_sh(command, status=2, input_text="input\n")
                self.assertTrue(r.stderr)
        self.run_sh("exit -1", status=255)
        self.run_sh("f() { return 258; }; f", status=2)
        self.assertEqual(self.run_sh("command -v true absent false", status=1).stdout,
                         "true\nfalse\n")
        self.assertEqual(self.run_sh("set").stdout, "PATH=/bin:/usr/bin\n")
        for count in ["-1", "3", "x", "1 2", "999999999999999999999"]:
            r = self.run_sh(f'set -- a b; shift {count}; echo "$?:$#:$1:$2"')
            self.assertEqual(r.stdout, "2:2:a:b\n", count)
        self.assertEqual(self.run_sh('set -- a b; shift 0; shift; echo "$#:$1"').stdout, "1:b\n")

    def test_invocation_limits(self):
        for args in [["-c"], ["-c", "echo partial >side", "arg0"] + ["x"] * 65]:
            r = subprocess.run([str(self.shell), *args], cwd=self.cwd, env={"PATH": "/bin"},
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=8)
            self.assertEqual(r.returncode, 2)
            self.assertTrue(r.stderr)
            self.assertFalse((self.cwd / "side").exists())

    def test_incomplete_expansion_never_executes_a_prefix(self):
        for fail in ["STSH_TEST_PIPE_FAIL", "STSH_TEST_FORK_FAIL"]:
            r = self.run_sh("echo $(true) >side", env={fail: "1"}, status=2)
            self.assertTrue(r.stderr)
            self.assertFalse((self.cwd / "side").exists())
        for expr in ["$(cat payload)", "`cat payload`", '"`cat payload`"']:
            for data in [b"x" * 65536, b"abc\0def"]:
                (self.cwd / "payload").write_bytes(data)
                r = self.run_sh(f"echo {expr} >side", status=2)
                self.assertIn("capture complete output", r.stderr)
                self.assertFalse((self.cwd / "side").exists())
            (self.cwd / "payload").write_text("x" * 4095 + "\n\n")
            self.assertEqual(self.run_sh(f"echo {expr}").stdout, "x" * 4095 + "\n")
        for expr in ["$(echo partial >side; " + "x" * 4096 + ")",
                     "`echo partial >side; " + "x" * 4096 + "`"]:
            self.run_sh(f"echo {expr}", status=2)
            self.assertFalse((self.cwd / "side").exists())
        self.run_sh('set -- ' + "x" * 4096 + '; echo "$1" >side', status=2)
        self.assertFalse((self.cwd / "side").exists())
        self.assertEqual(self.run_sh('echo "$(echo useful; false)"').stdout, "useful\n")

    def test_variable_limits_reject_updates_and_skip_command(self):
        full = {f"VAR{i}": str(i) for i in range(63)}  # plus PATH
        for cmd in ["new=x", "export new=x", "read new", "for new in x; do true; done",
                    "new=x echo ignored >side", "echo $((new=2)) >side"]:
            with self.subTest(cmd=cmd):
                r = self.run_sh(f"{cmd} && echo ignored >side", env=full, status=2,
                                input_text="ok\n")
                self.assertIn("env full", r.stderr)
                self.assertFalse((self.cwd / "side").exists())
        self.assertEqual(self.run_sh('VAR1=updated; echo "$VAR1"', env=full).stdout, "updated\n")
        value = "x" * 253  # "v=" plus value and NUL fits exactly
        r = self.run_sh(f'v={value}; export v={value}z; echo "$?:$v"')
        self.assertEqual(r.stdout, f"2:{value}\n")
        r = self.run_sh(f'v=original; v={value}z; echo "$?:$v"')
        self.assertEqual(r.stdout, "2:original\n")
        for line in [value + "z", "z" * 4096, "first\0lost"]:
            r = self.run_sh('v=old; read v; echo "$?:$v"; read; echo "$REPLY"',
                            input_text=line + "\nnext line\n")
            self.assertEqual(r.stdout, "2:old\nnext line\n")

    def test_script_read_errors_never_execute_a_prefix(self):
        for payload in [b"echo partial >side\n#" + b"a" * 262144, b"echo partial >side\n\0true"]:
            (self.cwd / "script").write_bytes(payload)
            r = self.run_sh(". script", status=2)
            self.assertIn("script", r.stderr)
            self.assertFalse((self.cwd / "side").exists())
        r = self.run_sh("source .", status=1)
        self.assertTrue(r.stderr)
        (self.cwd / "script").write_text('echo "$1"\nfalse\n')
        r = self.run_sh('set -- outer; . script inner; echo "$?:$1"')
        self.assertEqual(r.stdout, "inner\n1:outer\n")

    def test_builtin_write_failure_and_exec_redirects(self):
        (self.cwd / "in").write_text("read only\n")
        for cmd in ["help", "env", "caps 0", "command -v true", "type true", "umask"]:
            r = self.run_sh(f"{cmd} <in >&0 && echo ignored >side; echo recovered:$?")
            self.assertEqual(r.stdout, "recovered:1\n", cmd)
            self.assertFalse((self.cwd / "side").exists())
        self.assertEqual(self.read("in"), "read only\n")
        self.run_sh("exec >out; command -v true; echo external")
        self.assertEqual(self.read("out"), "true\nexternal\n")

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
        self.run_sh("caps --close 1 && true >first && caps --closed 1 && /bin/cat >second",
                    input_text="payload\n")
        self.assertEqual(self.read("first"), "")
        self.assertEqual(self.read("second"), "payload\n")
        # Check EBADF before another exec can reopen a closed descriptor.
        (self.cwd / "in").write_text("input\n")
        self.run_sh("caps --close 0 && true <in && caps --closed 0 >second")
        self.assertEqual(self.read("second"), "")
        self.run_sh("caps --close 012 && true <in >first 2>errors && "
                    "caps --closed 012 && /bin/cat <in >second")
        self.assertEqual(self.read("second"), "input\n")
        self.run_sh("caps --close 012 && cat <in | cat >third 2>&1")
        self.assertEqual(self.read("third"), "input\n")

    def test_private_descriptors_do_not_escape_to_fresh_interpreters(self):
        self.run_sh("f() { ( caps ); }; f >out; true >first >$(caps)",
                    env={"STSH_TEST_CHECK_FDS": "1"})
        self.assertEqual(self.read("out"), "fresh-caps\n")
        self.assertEqual(self.read("fresh-caps"), "")

    def test_save_failure_is_not_a_closed_standard_descriptor(self):
        r = self.run_sh("true >out; echo recovered", nofile=5)
        self.assertIn("save descriptors", r.stderr)
        self.assertEqual(r.stdout, "recovered\n")
        self.run_sh("true >&3", status=1)

    def test_command_path_order_app_fallback_and_explicit_paths(self):
        for name in ["apps/probe/probe", "bin/probe", "probe"]:
            script = self.cwd / name
            script.parent.mkdir(parents=True, exist_ok=True)
            script.write_text(f"#!/bin/sh\necho ran {name}\n")
            script.chmod(0o755)
        (self.cwd / "dir/probe").mkdir(parents=True)
        for path, expected in [(":dir::bin:", "bin/probe"), (":dir::", "apps/probe/probe")]:
            r = self.run_sh("command -v probe; type probe; probe; exec probe", env={"PATH": path})
            self.assertEqual(r.stdout, f"{expected}\nprobe is {expected}\n"
                                      f"ran {expected}\nran {expected}\n")
        explicit = "./" * 260 + "probe"
        r = self.run_sh(f"command -v {explicit}; exec {explicit}", env={"PATH": "bin"})
        self.assertEqual(r.stdout, f"{explicit}\nran probe\n")
        self.run_sh("command -v ./missing", status=1, env={"PATH": "bin"})

    def test_empty_and_unset_path_and_exec_retries(self):
        for setup in ["PATH=", "unset PATH"]:
            r = self.run_sh(f"{setup}; command -v echo; type echo; echo normal; exec echo replaced")
            self.assertEqual(r.stdout, "/bin/echo\necho is /bin/echo\nnormal\nreplaced\n")
        # X_OK succeeds for the first candidate, but its interpreter is absent.
        broken = self.cwd / "echo"
        broken.write_text("#!/nonexistent/stsh-test\n")
        broken.chmod(0o755)
        r = self.run_sh("PATH=.:/bin; echo normal; exec echo replaced")
        self.assertEqual(r.stdout, "normal\nreplaced\n")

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

    def test_interactive_state_jobs_survive_ctrl_c_and_restore_terminal(self):
        self.check_interactive(no_groups=False)

    def test_interactive_without_process_group_syscalls(self):
        self.check_interactive(no_groups=True)

    def check_interactive(self, no_groups):
        pid, master = pty.fork()
        if pid == 0:
            os.chdir(self.cwd)
            env = {"PATH": "/bin:/usr/bin"}
            if no_groups:
                env["STSH_TEST_NO_GROUPS"] = "1"
            os.execve(str(self.shell), [str(self.shell)], env)
        transcript = bytearray()

        def prompt(marker=b"[HOST] prompt\r\n"):
            start = len(transcript)
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if marker in transcript[start:]:
                    return
                if select.select([master], [], [], 0.1)[0]:
                    try:
                        data = os.read(master, 4096)
                    except OSError as error:
                        self.fail(f"interactive shell died: {error}: {bytes(transcript)!r}")
                    self.assertTrue(data, bytes(transcript))
                    transcript.extend(data)
            self.fail(f"no {marker!r}: {bytes(transcript)!r}")

        try:
            prompt()
            self.assertEqual(os.tcgetpgrp(master), pid)
            # A process group can own the terminal before its nested job
            # starts. Wait for the actual job on stderr, even in a capture.
            job = "/bin/sh -c 'echo RUNNING >&2; exec /bin/sleep 5'"
            jobs = [job] if no_groups else [
                f"( {job} )", f"x=$({job})", f"( ( {job} ) )",
                f"f() {{ x=$({job}); }}; f </dev/null"]
            for text in jobs:
                os.write(master, (text + "\n").encode())
                prompt(b"\r\nRUNNING\r\n")
                if no_groups:
                    self.assertEqual(os.tcgetpgrp(master), pid)
                else:
                    self.assertNotEqual(os.tcgetpgrp(master), pid,
                                        f"state job never gained its own group: {text}")
                os.write(master, b"\x03")
                prompt()
                self.assertEqual(os.tcgetpgrp(master), pid, bytes(transcript))
                os.kill(pid, 0)
                start = len(transcript)
                os.write(master, b"/bin/echo JOB-STATUS:$?\n")
                prompt()
                self.assertIn(b"JOB-STATUS:130", transcript[start:].splitlines())
            # The PTY echoes the command even if the shell never runs it.
            start = len(transcript)
            os.write(master, b"/bin/echo SHELL-SURVIVED\n")
            prompt()
            self.assertIn(b"SHELL-SURVIVED", transcript[start:].splitlines())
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
        for fallback in [False, True]:
            r = self.run_sh("/bin/sleep 60 | cat", status=1, fallback=fallback,
                            env={"STSH_TEST_FORK_FAIL": "2"})
            self.assertIn("fork: " + os.strerror(errno.EAGAIN), r.stderr)
        r = self.run_sh("sleep 60 | cat | cat", status=1, env={"STSH_TEST_PIPE_FAIL": "2"})
        self.assertIn("pipe: " + os.strerror(errno.EMFILE), r.stderr)
        r = self.run_sh("echo x | cat >out; echo recovered:$?",
                        env={"STSH_TEST_FORK_FAIL": "2"})
        self.assertIn("fork: " + os.strerror(errno.EAGAIN), r.stderr)
        self.assertEqual(r.stdout, "recovered:1\n")
        self.assertEqual(self.read("out"), "")

    def test_repeated_pipeline_preparation_does_not_leak_fds(self):
        r = self.run_sh('i=0; while test "$i" -lt 100; do echo "$i" | cat >>out; i=$((i+1)); done',
                        nofile=16)
        self.assertEqual(r.stderr, "")
        self.assertEqual(self.read("out"), "".join(f"{i}\n" for i in range(100)))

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
        # Keep both records well-formed so only the terminating NUL pushes
        # the second one over the 65536-byte limit. arg0 has five length digits.
        def sized_state(size):
            n = size - len("5:STSH10:0:00000:0:0:0:")
            return f"5:STSH10:0:{n}:" + "x" * n + "0:0:0:"

        for payload in ["", valid[:-1], valid + "junk", "5:STSH20:0:1:x0:0:0:",
                        "5:STSH199999999999:", sized_state(65536),
                        "5:STSH10:0:1:x65:", "5:STSH10:0:1:x0:65:",
                        "5:STSH10:0:1:x0:0:1:999:0:",
                        "5:STSH10:0:1:x0:0:1:1:1:x",
                        "5:STSH10:0:1:x0:2:1:f0:1:f0:0:"]:
            r = subprocess.run([str(self.shell), "--state-v1", payload], cwd=self.cwd,
                               text=True, capture_output=True, timeout=8)
            self.assertEqual(r.returncode, 2, payload[:100])
            self.assertIn("interpreter state", r.stderr)
        for payload in [valid, sized_state(65535)]:
            r = subprocess.run([str(self.shell), "--state-v1", payload], cwd=self.cwd,
                               text=True, capture_output=True, timeout=8)
            self.assertEqual(r.returncode, 0, r.stderr)

    def fallback_input(self, data, status=0, *args):
        r = subprocess.run([self.fallback, *args], cwd=self.cwd, input=data,
                           capture_output=True, timeout=5)
        self.assertEqual(r.returncode, status, (r.stdout, r.stderr))
        return r

    def test_minimal_shell_stdin_belongs_to_command_after_newline(self):
        r = self.fallback_input(b"cat | cat\necho this is data\nlast record")
        self.assertEqual(r.stdout, b"echo this is data\nlast record")
        self.assertEqual(r.stderr, b"")

    def test_minimal_shell_tty_prompt(self):
        piped = self.fallback_input(b"help\n")
        self.assertEqual(piped.stdout, self.run_sh("help", fallback=True).stdout.encode())
        # Even a character device such as /dev/null can be noninteractive.
        quiet = subprocess.run([self.fallback], cwd=self.cwd, stdin=subprocess.DEVNULL,
                               capture_output=True, timeout=5, check=True)
        self.assertEqual(quiet.stdout, b"")
        master, slave = pty.openpty()
        try:
            os.write(master, b"exit 42\n")
            r = subprocess.run([self.fallback], cwd=self.cwd, stdin=slave,
                               capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 42, r.stderr)
            self.assertEqual(r.stdout, b"[SHELL] LoricaOS shell ready\n# ")
        finally:
            os.close(slave)
            os.close(master)

    def test_minimal_shell_input_limits(self):
        for line in [b"echo prefix".ljust(511) + b"echo suffix",
                     b"echo prefix\0ignored", b" " * 512]:
            with self.subTest(line=line[:24]):
                r = self.fallback_input(line + b"\necho ok\n")
                self.assertEqual(r.stdout, b"ok\n")
                self.assertTrue(r.stderr)
                self.fallback_input(line, 2)
        r = self.fallback_input(b"echo ok".ljust(511) + b"\necho end")
        self.assertEqual(r.stdout, b"ok\nend\n")
        self.assertEqual(r.stderr, b"")

    def test_minimal_shell_status_and_missing_command(self):
        self.fallback_input(b"cd missing\n\n \t\n", 1)
        self.fallback_input(b"cd missing\nexit\n", 1)
        self.fallback_input(b"exit 42\n", 2, "-c")
        for command in ["exit 0oops", "exit 1 2", "cd / extra", "help extra", "exec"]:
            self.assertTrue(self.run_sh(command, status=2, fallback=True).stderr)

    def test_minimal_shell_builtin_redirects(self):
        (self.cwd / "sub").mkdir()
        r = self.fallback_input(b"help >usage\ncd sub >before\ncd missing >err 2>&1\n"
                                b"echo here >after\nexit 42 >done\n", 42)
        self.assertEqual((r.stdout, r.stderr), (b"", b""))
        self.assertIn("Builtins:", self.read("usage"))
        self.assertEqual(self.read("before"), "")
        self.assertIn("cd:", self.read("sub/err"))
        self.assertEqual(self.read("sub/after"), "here\n")
        self.assertEqual(self.read("sub/done"), "")

    def test_minimal_shell_failed_exec_restores_stdio(self):
        (self.cwd / "in").write_text("exit 42\n")
        r = self.fallback_input(b"exec ./missing <in >log 2>&1\necho ok\ncd missing\n", 1)
        self.assertEqual(r.stdout, b"ok\n")
        self.assertIn(b"cd:", r.stderr)
        self.assertIn("shell: exec", self.read("log"))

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
