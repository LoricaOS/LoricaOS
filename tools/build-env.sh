# Source from build entry points. Resolve the OS revision, even when the
# caller is outside the checkout or builds components in disposable trees.
umask 022
export LC_ALL=C TZ=UTC
export PATH=$PATH:/usr/sbin:/sbin
if [[ -z ${SOURCE_DATE_EPOCH:-} ]]; then
    SOURCE_DATE_EPOCH=$(git -C "$(dirname "${BASH_SOURCE[0]}")/.." log -1 --format=%ct 2>/dev/null || echo 946684800)
fi
[[ $SOURCE_DATE_EPOCH =~ ^[0-9]+$ ]] || { echo "Invalid SOURCE_DATE_EPOCH" >&2; exit 1; }
export SOURCE_DATE_EPOCH

# New libext2fs prefers SOURCE_DATE_EPOCH, older versions use FAKE_TIME,
# and e2fsck has its own clock. Zero selects real time for some inode fields.
ext2_build_env() {
    if [[ $SOURCE_DATE_EPOCH == 0 ]]; then SOURCE_DATE_EPOCH=1; fi
    export E2FSPROGS_FAKE_TIME=$SOURCE_DATE_EPOCH E2FSCK_TIME=$SOURCE_DATE_EPOCH
}

# Only pass these to archivers creating releases, never to source extraction.
# Preserve the executable distinction while discarding host permissions.
archive_options="--sort=name --mtime=@$SOURCE_DATE_EPOCH --owner=0 --group=0 --numeric-owner --mode=a=rX,u+w"
