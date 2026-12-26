#!/bin/sh
# Build the disposable Linux reference image from a --linux-control stage.
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
runtime=$(CDPATH='' cd "${1:?provide the --linux-control stage directory}" && pwd)
out=${CONTROL_DIR:-$here/../../../build/lantern/control}
mkdir -p "$out"
out=$(CDPATH='' cd "$out" && pwd)
tmp=$(mktemp -d "$out/.control.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
root=$tmp/root
cp -R "$runtime/bundle" "$root"
SYSROOT="$runtime/sysroot" OUT="$root/usr/bin/lantern-view" "$here/../view/build.sh"
python3 "$here/../engine/stage.py" --linux-control --check-view "$root/usr/bin/lantern-view" "$runtime"

# The control has no virtual NIC. Fetch the small origin on the host, then
# serve the unmodified HTML and JS with HTTP content types inside the guest.
fetch() {
    if [ -n "${CONTROL_CACHE:-}" ]; then
        cp "$CONTROL_CACHE/$1" "$tmp/$1"
    else
        curl -fsSL --retry 2 --max-time 90 "$2" -o "$tmp/$1"
    fi
}
fetch linux https://deb.debian.org/debian/dists/stable/main/installer-amd64/current/images/netboot/debian-installer/amd64/linux
fetch index.html https://example.com/
fetch s.js https://example.com/s.js
(cd "$tmp" && shasum -a 256 -c "$here/inputs.sha256")
mkdir -p "$root/pages"
for name in bin proc sys dev tmp home run var etc; do mkdir -p "$root/$name"; done
ln -s /usr/bin/busybox "$root/bin/sh"
cp "$here/init" "$here/control" "$root/"
chmod +x "$root/init" "$root/control"
printf 'root:x:0:0:root:/:/bin/sh\nlantern:x:1000:1000:lantern:/home/lantern:/bin/sh\n' >"$root/etc/passwd"
printf 'root:x:0:\nlantern:x:1000:\n' >"$root/etc/group"
printf '127.0.0.1 localhost\n' >"$root/etc/hosts"
printf '7fd11e12106b4b4d8f394abf1562382c\n' >"$root/etc/machine-id"
archive() {
    (cd "$root" && find . -print >"$tmp/paths" &&
        COPYFILE_DISABLE=1 cpio --quiet -o -H newc --owner=0:0 <"$tmp/paths" >"$tmp/$1")
}
# The serial source guest must never contain fallback page data.
archive source.cpio
cp "$tmp/index.html" "$tmp/s.js" "$root/pages/"
archive boot.cpio
mv "$tmp/linux" "$tmp/boot.cpio" "$tmp/source.cpio" "$out/"
echo "Linux control image ready in $out"
