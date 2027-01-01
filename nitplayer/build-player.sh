#!/usr/bin/env bash
# Build NitPlayer for 64-bit Windows.
#
# From Linux or WSL, with Docker available:   nitplayer/build-player.sh
# From Windows:   wsl -d Ubuntu --exec bash nitplayer/build-player.sh
#
# The tree is mirrored to a native Linux folder first, because compiling on
# /mnt/c is very slow. Later runs only rebuild what changed.
# The finished player is copied to nitplayer/dist, or to NITPLAYER_DIST.
set -euo pipefail
export LC_ALL=C

SRC="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${NITPLAYER_WORK:-$HOME/nitplayer-build}"
IMAGE="$(sed -n 's/^ *VLC_WIN64_IMAGE: *//p' "$SRC/extras/ci/gitlab-ci.yml" | tr -d '\r')"
TRIPLET=x86_64-w64-mingw32
CONTRIB_URL=https://artifacts.videolan.org/vlc/win64

# Windows checkouts mounted in WSL belong to another user as far as git knows.
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0='*'

mkdir -p "$WORK/build" "$WORK/home"
[ -d "$WORK/vlc/.git" ] || git clone -q "$SRC" "$WORK/vlc"

# Ask Windows git about a Windows checkout: Linux git does not trust the file
# details in its index and would re-read the whole tree over a slow bridge.
srcgit() { git -C "$SRC" "$@"; }
if [[ "$SRC" == /mnt/* ]] && command -v git.exe >/dev/null; then
    srcgit() { (cd "$SRC" && git.exe "$@" </dev/null); }
fi

# Mirror HEAD plus uncommitted edits. Only files whose content differs are
# written, so that make rebuilds no more than it has to.
HEAD="$(srcgit rev-parse HEAD)"
if [ "$(git -C "$WORK/vlc" rev-parse HEAD)" != "$HEAD" ]; then
    git -C "$WORK/vlc" fetch -q "$SRC" HEAD
    # moves HEAD without touching files, the next steps bring them up to date
    git -C "$WORK/vlc" update-ref --no-deref HEAD "$HEAD"
    git -C "$WORK/vlc" read-tree HEAD
fi
{ srcgit diff --name-only --diff-filter=d HEAD; srcgit ls-files -o --exclude-standard; } | sort -u > "$WORK/edited.txt"
# anything else that differs from HEAD in the mirror is an edit since undone
git -C "$WORK/vlc" diff --name-only HEAD | sort | comm -23 - "$WORK/edited.txt" > "$WORK/undone.txt"
[ ! -s "$WORK/undone.txt" ] || git -C "$WORK/vlc" checkout -q HEAD --pathspec-from-file="$WORK/undone.txt"
rsync -rci --files-from="$WORK/edited.txt" "$SRC/" "$WORK/vlc/"
echo "Source mirrored."

# VideoLAN hosts dependencies prebuilt for each upstream commit that touches
# them. Use the newest one there is, as our own commits have none.
SHA="${VLC_CONTRIB_SHA:-}"
[ -n "$SHA" ] || for sha in $(git -C "$WORK/vlc" rev-list -30 HEAD -- extras/tools contrib extras/ci extras/package/win32); do
    pkg="vlc-contrib-$TRIPLET-$sha.tar.zst"
    if [ -s "$WORK/$pkg" ] || curl -sfIL "$CONTRIB_URL/$pkg" -o /dev/null; then
        SHA="$sha"
        break
    fi
done
[ -n "$SHA" ] || { echo "No prebuilt dependencies found" >&2; exit 1; }
PKG="vlc-contrib-$TRIPLET-$SHA.tar.zst"
if [ ! -s "$WORK/$PKG" ]; then
    curl -fL --retry 3 "$CONTRIB_URL/$PKG" -o "$WORK/$PKG.part"
    mv "$WORK/$PKG.part" "$WORK/$PKG"
fi

# Some build tools want to know the home directory of the user.
printf 'root:x:0:0:root:/root:/bin/bash\nbuilder:x:%s:%s::/work/home:/bin/bash\n' \
    "$(id -u)" "$(id -g)" > "$WORK/passwd"

docker run --rm -i -u "$(id -u):$(id -g)" -v "$WORK:/work" -v "$WORK/passwd:/etc/passwd:ro" -w /work/build \
    -e HOME=/work/home -e JOBS="${JOBS:-$(nproc)}" \
    -e VLC_PREBUILT_CONTRIBS_URL="file:///work/$PKG" "$IMAGE" bash -s <<'INNER'
set -e
git config --global --replace-all safe.directory '*'
[ -f win64/config.status ] || ../vlc/extras/package/win32/build.sh -a x86_64 -p </dev/null

# Dependencies that we build differently from VideoLAN
OURS="spirv-cross libplacebo"
recipes="$(cd ../vlc/contrib/src && find $OURS -type f -print0 | sort -z | xargs -0 sha256sum)"
if [ "$recipes" != "$(cat contrib/ours.txt 2>/dev/null)" ]; then
    for lib in $OURS; do
        rm -rf "contrib/contrib-win64/$lib" "contrib/contrib-win64/.$lib"
        make -C contrib/contrib-win64 -j"$JOBS" ".$lib" </dev/null
    done
    # from a copy, because it replaces the script
    (cd win64 && cp config.status recheck.status && ./recheck.status --recheck && ./config.status)
    echo "$recipes" > contrib/ours.txt
fi
make -C win64 -j"$JOBS"
make -C win64 package-win-common > package.log 2>&1 || { tail -40 package.log; exit 1; }
# Debug symbols make the player ten times larger, so ship a stripped copy.
rm -rf stage
cp -r win64/vlc-*/ stage
rm -rf stage/sdk
mv stage/vlc.exe stage/NitPlayer.exe
find stage -type f \( -name '*.dll' -o -name '*.exe' \) -print0 |
    xargs -0 -n 16 -P "$JOBS" x86_64-w64-mingw32-strip --strip-debug
INNER

OUT="$WORK/build/stage"
if [ ! -f "$OUT/NitPlayer.exe" ]; then
    echo "No packaged player found in $OUT" >&2
    exit 1
fi
DIST="${NITPLAYER_DIST:-$SRC/nitplayer/dist}"
mkdir -p "$DIST"
rsync -rc --delete "$OUT/" "$DIST/" || {
    echo "Could not update $DIST. Is the player running from there?" >&2
    exit 1
}
echo "Done: $DIST"
