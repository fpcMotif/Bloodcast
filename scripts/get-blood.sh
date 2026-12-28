#!/bin/sh
# Download the Blood release that Bloodcast is built with into the folder $1, and check it against the
# checksum below. Prints the folder to put on PATH.
set -eu
VERSION=0.0.23
DIR=${1:?usage: get-blood.sh FOLDER}
HOST=$(uname -sm)
case "$HOST" in
    "Darwin arm64")
        PLATFORM=macos-arm64
        SHA256=f211878a859e2c230a952092a10b07979783afc18d68ab321f4ea927c3e34355
        ;;
    "Linux aarch64")
        PLATFORM=linux-arm64
        SHA256=d91624e00ac7560d213b17b6e0e44bd147710971a15a4fbd6985bf6efb506d7e
        ;;
    "Linux x86_64")
        PLATFORM=linux-x86_64
        SHA256=22bc7b4896607dfc0d69dab91db54416b94367b81646e77d12054f682866ec9a
        ;;
    *)
        echo "get-blood.sh: unsupported platform: $HOST" >&2
        exit 1
        ;;
esac
mkdir -p "$DIR"
ARCHIVE="$DIR/blood.tar.gz"
curl --fail --silent --show-error --location --proto '=https' --retry 3 --output "$ARCHIVE" \
    "https://github.com/anomalyco/blood/releases/download/v$VERSION/blood-$VERSION-$PLATFORM.tar.gz"
echo "$SHA256  $ARCHIVE" | shasum -a 256 --check --status || { echo "get-blood.sh: wrong checksum" >&2; exit 1; }
tar -xzf "$ARCHIVE" -C "$DIR"
rm "$ARCHIVE"
BLOOD=$(find "$DIR" -maxdepth 3 -type f -name blood -perm -u+x | head -1)
[ -n "$BLOOD" ] || { echo "get-blood.sh: no blood in the archive" >&2; exit 1; }
dirname "$BLOOD"
