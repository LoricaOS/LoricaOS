"""Serial protocol for a disposable, headless WPE control VM."""
import base64
import gzip
from pathlib import Path
import struct
import subprocess
import threading

RUN = Path(__file__).with_name('run.sh').resolve()
# Inspected WPE 2.54.6 output for inputs.sha256 at 640x400. The book SVG and
# translated paragraphs come from s.js. Rendering only index.html must fail.
EXPECTED = '888217eccc6c40a943857f978bb25e3a51bdbe6263b6d8b813b90f0003eee517'


def exchange(request, source=None):
    mode = '--relay' if source is None else '--source'
    with subprocess.Popen([RUN, mode], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as vm:
        deadline = threading.Timer(200, vm.kill)
        deadline.start()
        try:
            lines = []
            for line in vm.stdout:
                line = line.rstrip(b'\r\n')
                lines.append(line)
                if line == b'LANTERN READY':
                    vm.stdin.write(request + b'\n')
                    vm.stdin.flush()
                if line == b'LANTERN REQUEST ACCEPTED' and source is not None:
                    for data in source:
                        vm.stdin.write(base64.b64encode(data) + b'\n')
                    vm.stdin.flush()
            if vm.wait() or lines.count(b'LANTERN READY') != 1:
                raise RuntimeError(f'Linux control boot failed: {lines[-6:]}')
            return lines
        finally:
            deadline.cancel()


def pixels(reply):
    if (b'RENDER FAILED' in reply or b'LANTERN REQUEST ACCEPTED' not in reply
            or not any(b'load finished (status 200)' in line for line in reply)
            or reply.count(b'BEGIN FRAME') != 1 or reply.count(b'END FRAME') != 1):
        raise RuntimeError(f'WPE did not complete the HTTP test: {reply[-6:]}')
    packed = b''.join(reply[reply.index(b'BEGIN FRAME') + 1:reply.index(b'END FRAME')])
    frame = gzip.decompress(base64.b64decode(packed, validate=True))
    if frame[:16] != struct.pack('<8sII', b'LANTERN1', 640, 400) or len(frame) != 1024016:
        raise ValueError('wrong dimensions, format or length')
    return frame
