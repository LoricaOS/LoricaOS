#!/usr/bin/env python3
"""Test native QA's response staging with a deterministic curl stand-in."""
from pathlib import Path
import subprocess
import sys
import tempfile

QA = Path(__file__).resolve().parent


def main(tmp):
    runner = tmp / 'fetch'
    runtime = tmp / 'ramfs'
    runtime.mkdir()
    site = runtime / 'lantern-site'
    # Link the real fetch routine in isolation. No VM or network is involved.
    subprocess.run([
        'cc', '-Wall', '-Wextra', '-Werror', '-O2', '-DNATIVE_LIVE',
        f'-DQA_BIN="{tmp}"', f'-DLANTERN_RUNTIME="{runtime}"', QA / 'live.c',
        '-x', 'c', '-', '-o', runner,
    ], check=True, text=True, input=(
        'int fetch_live_site(void);\n'
        'int main(void) { return fetch_live_site() != 0; }\n'
    ))
    curl = tmp / 'curl'
    curl.write_text(f'#!{sys.executable}\n' + """
from pathlib import Path
import sys
root = Path(__file__).parent
args = sys.argv[1:]
if args[-3:-1] != ['--write-out', '%{http_code}']:
    sys.exit(2)
name = {'https://example.com/': 'document', 'https://example.com/s.js': 'script'}[args[-1]]
sys.stdout.buffer.write((root / name).read_bytes())
if (root / ('fail-' + name)).exists():
    sys.exit(28)
""")
    curl.chmod(0o755)

    html = b'<!doctype html><script src=/s.js></script>\r\n'
    script = b'x' * 2997 + b'200'
    (tmp / 'document').write_bytes(html + b'200')

    def run(success):
        process = subprocess.run([runner], capture_output=True, timeout=10)
        if process.returncode != (0 if success else 1):
            raise AssertionError(process.stderr)
        return process.stderr

    for bad in (b'200', b'script404', b'script301', b'x' * 3001 + b'200'):
        (tmp / 'script').write_bytes(bad)
        run(False)
        if list(runtime.iterdir()):
            raise AssertionError('published files after a failed script response')
    (tmp / 'script').write_bytes(script + b'200')
    (tmp / 'fail-script').touch()
    run(False)
    if list(runtime.iterdir()):
        raise AssertionError('curl error accepted despite incomplete transfer')
    (tmp / 'fail-script').unlink()
    run(True)
    if (site / 'index.html').read_bytes() != html or (site / 's.js').read_bytes() != script:
        raise AssertionError('response body changed or contains a status suffix')
    (tmp / 'document').write_bytes(b'replacement200')
    run(False)
    if (site / 'index.html').read_bytes() != html:
        raise AssertionError('existing site was overwritten')
    print('Native QA staging preserved both bodies and rejected invalid responses and stale files.')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as directory:
        main(Path(directory))
