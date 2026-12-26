"""QEMU guestfwd command. Exactly one request and one independent WebKit VM."""
import hashlib
import os
from pathlib import Path
import struct
import sys
import traceback

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'control'))
from protocol import exchange, pixels


def main(log):
    request = sys.stdin.buffer.readline(128)
    if request != b'LANTERN GET https://example.com/\n':
        raise ValueError('unexpected request')
    print(request.decode().rstrip(), file=log, flush=True)
    sources = None
    if os.environ['LANTERN_MODE'] == 'live':
        sources = []
        for size in struct.unpack('<II', sys.stdin.buffer.read(8)):
            if not 0 < size <= 3000:
                raise ValueError('unexpected response length')
            source = sys.stdin.buffer.read(size)
            if len(source) != size:
                raise ValueError('short response')
            print('From LoricaOS', hashlib.sha256(source).hexdigest(), file=log, flush=True)
            sources.append(source)
    lines = exchange(request.rstrip(), sources)
    for line in lines:
        if len(line) < 300 and (b' ' in line or line.startswith(b'[')):
            print(line.decode(errors='replace'), file=log)
    if sources:
        if b'LANTERN SOURCE RECEIVED' not in lines:
            raise ValueError('renderer did not accept the live source')
        for name, body in zip((b'index.html', b's.js'), sources):
            digest = hashlib.sha256(body).hexdigest().encode()
            if digest + b'  /pages/' + name not in lines:
                raise ValueError('renderer source differs from LoricaOS response')
    frame = pixels(lines)
    Path('received.frame').write_bytes(frame)
    print('WPE output', hashlib.sha256(frame).hexdigest(), file=log, flush=True)
    sys.stdout.buffer.write(frame)
    sys.stdout.buffer.flush()


if __name__ == '__main__':
    with open('relay.log', 'x') as log:
        try:
            main(log)
        except Exception:
            traceback.print_exc(file=log)
            sys.exit(1)
