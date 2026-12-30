#!/bin/sh
# Download the Blood release that Bloodcast is built with into the folder $1, and check it against the
# checksum below. Prints the folder to put on PATH.
set -eu
VERSION=0.0.25
DIR=${1:?usage: get-blood.sh FOLDER}
HOST=$(uname -sm)
case "$HOST" in
    "Darwin arm64")
        PLATFORM=macos-arm64
        SHA256=d480f13c805a11a829297fd5dcc9cb0cef71fbcbbacae87725dd3edaabdbe566
        ;;
    "Linux aarch64")
        PLATFORM=linux-arm64
        SHA256=68a0dd09f4386ee8a39c4120857e015fc94afa1830ca98341bb7a0fb294b2249
        ;;
    "Linux x86_64")
        PLATFORM=linux-x86_64
        SHA256=0c5e90877eda2a174500dbe02f37b35b0c5e771a7e60919b3eb42cb517fd7e84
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
