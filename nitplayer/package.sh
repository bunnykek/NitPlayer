#!/usr/bin/env bash
# Make the files that people download, from a player that build-player.sh built:
#   NitPlayer-VERSION-setup.exe       installer
#   NitPlayer-VERSION-portable.zip    keeps its settings in its own folder
#
# From Linux or WSL, with Docker available:   nitplayer/package.sh 1.0.0
# From Windows:   wsl -d Ubuntu --exec bash nitplayer/package.sh 1.0.0
#
# The player is taken from nitplayer/dist or NITPLAYER_DIST, and the results are
# in nitplayer/packages. Set QUICK=1 for a larger installer that takes less time.
set -euo pipefail
export LC_ALL=C

VERSION="${1:-}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Usage: $0 VERSION (such as 1.0.0)" >&2; exit 1; }

HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$(dirname "$HERE")"
DIST="${NITPLAYER_DIST:-$HERE/dist}"
WORK="${NITPLAYER_WORK:-$HOME/nitplayer-build}/package"
IMAGE="$(sed -n 's/^ *VLC_WIN64_IMAGE: *//p' "$SRC/extras/ci/gitlab-ci.yml" | tr -d '\r')"
[ -f "$DIST/NitPlayer.exe" ] || { echo "No player in $DIST, run build-player.sh first" >&2; exit 1; }

rm -rf "$WORK"
mkdir -p "$WORK/NitPlayer" "$HERE/packages"
# neither settings nor a plugin cache, which is made where the player is installed
rsync -r --exclude=/portable --exclude=plugins.dat "$DIST/" "$WORK/NitPlayer/"
cp "$HERE/installer.nsi" "$HERE/installer-sidebar.bmp" "$SRC/share/icons/vlc.ico" "$WORK/"

cd "$WORK"
# List the files, so that only these are removed afterwards
(cd NitPlayer
 find . -type d | sort | while read -r dir; do
     win="$(echo "${dir#.}" | tr / '\\')"
     echo "SetOutPath \"\$INSTDIR$win\""
     find "$dir" -maxdepth 1 -type f -printf 'File "${STAGE}/%P"\n' | sort | sed "s|/\([^/]*\)\"\$|${dir#.}/\1\"|"
 done) > files-install.nsh
{ (cd NitPlayer && find . -type f -printf '%P\n') | sort | tr / '\\' | sed 's/.*/Delete "$INSTDIR\\&"/'
  echo 'Delete "$INSTDIR\plugins\plugins.dat"'
  (cd NitPlayer && find . -mindepth 1 -type d -printf '%P\n') | sort -r | tr / '\\' | sed 's/.*/RMDir "$INSTDIR\\&"/'
} > files-uninstall.nsh

# The file types that VLC registers, without archives and disc images
types() {
    tr -d '\r' < "$SRC/extras/package/win32/NSIS/helpers/extensions.nsh" |
        sed -n "s/^ *!insertmacro \${_action} \(Audio\|Video\|Other\) \"\(\.[^\"]*\)\".*/!insertmacro $1 \"\2\" \"\1\"/p" |
        sed '/"\.\(iso\|zip\|rar\)"/d; s/"Other"$/"Playlist"/' | sort -u
}
types RegisterExtension > types-install.nsh
types UnregisterExtension > types-uninstall.nsh
[ -s types-install.nsh ] || { echo "No file types found" >&2; exit 1; }

docker run --rm -i -u "$(id -u):$(id -g)" -v "$WORK:/work" -w /work -e VERSION="$VERSION" -e QUICK="${QUICK:-}" "$IMAGE" bash -s <<'INNER'
set -e
# Nobody debugs these, and symbols are more than half of the size
find NitPlayer -type f \( -name '*.dll' -o -name '*.exe' \) -print0 |
    xargs -0 -n 16 -P "$(nproc)" x86_64-w64-mingw32-strip --strip-all
# ZIP files have a precision of 2 seconds
find NitPlayer -exec touch -h -d "@$(( $(date +%s) / 900 * 900 ))" {} +
makensis -V2 ${QUICK:+-DQUICK} -DVERSION="$VERSION" -DSTAGE=NitPlayer -DICON=vlc.ico -DSIDEBAR=installer-sidebar.bmp \
    -DOUTFILE="NitPlayer-$VERSION-setup.exe" installer.nsi &
installer=$!
# The player keeps its settings in a folder with this name, if there is one
mkdir -p zip
cp -rp NitPlayer "zip/NitPlayer-$VERSION-portable"
# Without a list of the plugins, the first start loads them all, and waits for the
# antivirus to check each one. The installer makes this list on the computer.
export HOME=/work/home WINEDEBUG=-all
mkdir -p "$HOME"
(cd "zip/NitPlayer-$VERSION-portable" && wine vlc-cache-gen.exe plugins && ls -l plugins/plugins.dat)
mkdir "zip/NitPlayer-$VERSION-portable/portable"
printf 'The settings of NitPlayer are kept in this folder. Without it, they are kept in the\r\nprofile of the user, as with the installed player.\r\n' \
    > "zip/NitPlayer-$VERSION-portable/portable/README.txt"
(cd zip && zip -q -r -9 "../NitPlayer-$VERSION-portable.zip" .)
wait $installer
INNER

cp "NitPlayer-$VERSION-setup.exe" "NitPlayer-$VERSION-portable.zip" "$HERE/packages/"
cd "$HERE/packages"
sha256sum "NitPlayer-$VERSION-setup.exe" "NitPlayer-$VERSION-portable.zip" > "NitPlayer-$VERSION-sha256.txt"
ls -l "NitPlayer-$VERSION"*
