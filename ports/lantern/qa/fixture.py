"""Offline HTTPS fixture. QEMU guestfwd starts one copy per TLS connection."""
from pathlib import Path
import ssl
import subprocess
import sys

HOME = "https://atlas.test/"
FORM = "https://birch.test/"
NOTES = FORM + "notes"
ERROR = FORM + "missing"
PAGES = {
    HOME: ("Atlas", "#1255b7", FORM),
    FORM: ("Birch", "#ae351a", NOTES),
    NOTES: ("Notes", "#66349c", ERROR),
}
CA = "/etc/ssl/certs/ca-certificates.crt"


def prepare(directory):
    # Only the public test root goes in the disposable disk. The leaf and
    # private keys live in a host TemporaryDirectory for the duration of QEMU.
    def openssl(*args):
        subprocess.run(["openssl", *args], check=True, cwd=directory, stderr=subprocess.PIPE)

    key = ("-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes")
    openssl("req", "-x509", *key, "-days", "2", "-subj", "/CN=Lantern QA",
            "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign",
            "-out", "ca.pem", "-keyout", "ca.key")
    openssl("req", "-new", *key, "-subj", "/CN=atlas.test", "-out", "leaf.csr", "-keyout", "leaf.key")
    (directory/"extensions").write_text("subjectAltName=DNS:atlas.test,DNS:birch.test\n"
                                        "basicConstraints=critical,CA:FALSE\nextendedKeyUsage=serverAuth\n")
    openssl("x509", "-req", "-in", "leaf.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-days", "2", "-extfile", "extensions", "-out", "leaf.pem")


def response(url):
    if url not in PAGES:
        return "404 Not Found", b"<!doctype html><title>Missing</title>Missing"
    title, color, target = PAGES[url]
    # Fixed controls stay clickable even if a scroll regression leaves the
    # page halfway down. The contrasting boundary at y=320 moves with it.
    return "200 OK", f"""<!doctype html>
<title>{title}</title>
<style>
body {{margin:0; font:20px sans-serif; background:#ffe080}}
header {{position:fixed; inset:0 0 auto; height:96px; background:#444; color:white}}
a,input,output {{position:absolute; top:16px; height:44px; line-height:44px}}
a {{left:16px; width:150px; background:white; text-align:center}}
input {{left:190px; width:200px; font:inherit}}
output {{left:420px; width:70px; background:#444}}
i {{position:absolute; left:520px; top:16px; width:40px; height:44px}}
span {{position:absolute; left:16px; top:68px}}
section {{height:320px; background:#184868}}
article {{height:1600px; padding:12px}}
</style>
<header><a href="{target}">Next</a>
<form autocomplete="off"><input aria-label="Name"><output></output></form>
<i></i><span></span></header>
<section></section><article>{title} &mdash; below the fold</article>
<script>
const field = document.querySelector('input');
field.oninput = () => document.querySelector('output').style.background =
    field.value === 'lorica' ? '#16c464' : '#444';
let delta = 0;
function report() {{
    document.querySelector('i').style.background = delta > 0 ? '#fc0' : delta < 0 ? '#0ff' : '#fff';
    document.querySelector('span').textContent =
        location.host + location.pathname + '   wheel ' + delta + '   scrollY ' + scrollY;
}}
addEventListener('wheel', e => {{delta = e.deltaY; report()}}, {{passive:true}});
addEventListener('scroll', report);
report();
document.querySelector('header').style.background = '{color}';
</script>""".encode()


def serve(directory, source, sink):
    # guestfwd gives the command stdin/stdout, not a listening host socket.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(directory/"leaf.pem", directory/"leaf.key")
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    tls = context.wrap_bio(incoming, outgoing, server_side=True)

    def flush():
        sink.write(outgoing.read())
        sink.flush()

    request = bytearray()
    while b"\r\n\r\n" not in request:
        try:
            data = tls.read(8192)
            if not data or len(request) + len(data) > 16384:
                return
            request.extend(data)
        except ssl.SSLWantReadError:
            flush()
            chunk = source.read1(16384)
            if not chunk:
                return
            incoming.write(chunk)
    lines = request.decode("latin1").split("\r\n")
    host = next(line.split(":", 1)[1].strip() for line in lines if line.lower().startswith("host:"))
    url = "https://" + host.removesuffix(":443") + lines[0].split()[1]
    status, body = response(url)
    with open("fixture.log", "a") as log:
        print(status, url, file=log)
    tls.write((f"HTTP/1.1 {status}\r\nContent-Type: text/html; charset=utf-8\r\n"
               f"Content-Length: {len(body)}\r\nCache-Control: no-store\r\n"
               "Connection: close\r\n\r\n").encode() + body)
    try:
        tls.unwrap()
    except ssl.SSLWantReadError:
        pass  # Send close_notify without waiting for the peer's reply.
    flush()


if __name__ == "__main__":
    serve(Path(sys.argv[1]), sys.stdin.buffer, sys.stdout.buffer)
