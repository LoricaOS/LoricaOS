#!/usr/bin/env bash
# Assemble separate Pages trees without touching the deployment checkouts.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
if [[ $# != 1 ]]; then
    echo 'Usage: bash docs/website/stage.sh NEW_DIRECTORY' >&2
    exit 2
fi
mkdir "$1"
dest=$(cd "$1" && pwd)
mkdir "$dest"/{org-landing-page,com-landing-page,public}
cp -R "$here/shared/." "$here/community/." "$dest/org-landing-page/"
cp -R "$here/shared/." "$here/enterprise/." "$dest/com-landing-page/"
fonts=("$here/../../assets/"{LoricaSans,LoricaMono}-Regular.ttf)
for site in org-landing-page com-landing-page; do
    cp "${fonts[@]}" "$dest/$site/assets/"
done
bash "$dest/org-landing-page/tools/build-pages.sh"
cp -R "$dest/org-landing-page/_site" "$dest/public/org"
cp -R "$dest/com-landing-page" "$dest/public/com"

# The manual is an overlay for the existing MkDocs project (not a second
# copy of the reference book). Only accept a matching, exported source tree.
if [[ -n ${DOCS_SOURCE:-} ]]; then
    [[ -f "$DOCS_SOURCE/mkdocs.yml" && ! -e "$DOCS_SOURCE/.git" ]] || {
        echo 'DOCS_SOURCE must be a clean docs source export, not a checkout' >&2
        exit 1
    }
    cp -R "$DOCS_SOURCE" "$dest/docs"
    (
        cd "$dest"
        # Do not let git apply find the surrounding OS worktree.
        export GIT_CEILING_DIRECTORIES="$(dirname "$dest")"
        git apply --no-index --include='docs/*' "$here/../v2-public-sites.patch"
        cp "$here/manual/index.md" "$here/../"{getting-started.md,v2-release-1.6.2.png} docs/docs/
        cp "$here/manual/"{extra.css,labels.js} \
           "$here/shared/assets/"{mark.png,ridge.webp} "${fonts[@]}" docs/docs/assets/
        mkdocs build --strict -f docs/mkdocs.yml -d "$dest/public/docs"
    )
fi
printf 'Review: python3 -m http.server 8000 --bind 127.0.0.1 --directory "%s/public"\n' "$dest"
