#!/usr/bin/env python3
"""Exercise the Linux control guest, including serial rejection of a bad URL."""
import hashlib
from protocol import EXPECTED, exchange, pixels


def main():
    request = b'LANTERN GET https://example.com/'
    rejected = exchange(request + b'unknown')
    if b'RENDER FAILED' not in rejected or b'BEGIN FRAME' in rejected:
        raise RuntimeError('unexpected response to unsupported URL')
    print('Unsupported URL rejected without publishing pixels', flush=True)

    actual = hashlib.sha256(pixels(exchange(request))).hexdigest()
    if actual != EXPECTED:
        raise ValueError(f'WebKit output changed ({actual}). Inspect the rendered page.')
    print(f'Linux WPE rendering matches the 640x400 reference ({actual})', flush=True)

    empty = exchange(request, (b'', b''))
    if b'RENDER FAILED' not in empty or b'BEGIN FRAME' in empty:
        raise RuntimeError('source mode unexpectedly accepted empty files')
    print('Missing serial source rejected without a fallback page', flush=True)

    # Choose a page visually distinct from the cached fixture. The external JS
    # has to load and override the stylesheet before its frame can pass.
    page = b'<!doctype html><style>html{background:red}</style><script src="/s.js"></script>'
    script = b'document.documentElement.style.background = "#3366cc"'
    reply = exchange(request, (page, script))
    if b'LANTERN SOURCE RECEIVED' not in reply or pixels(reply)[16:] != b'\xcc\x66\x33\xff' * (640 * 400):
        raise RuntimeError('source mode did not render the supplied JavaScript')
    print('Source mode rendered the supplied HTML and external JavaScript')


if __name__ == '__main__':
    main()
