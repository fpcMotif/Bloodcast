#!/bin/bash
set -euo pipefail

bundle_bytes() {
    find "$1" -type f -exec stat -f '%z' {} + | awk '{total += $1} END {printf "%.0f\n", total}'
}

app=dist/Bloodcast.app
exe=Contents/MacOS/bloodcast
binary=$(stat -f '%z' "$app/$exe")
bundle=$(bundle_bytes "$app")

if [[ -z "${BASE_SHA:-}" ]]; then
    printf '### Package size (bytes)\n\n| Item | Current |\n| --- | ---: |\n'
    printf '| Executable | %d |\n| Bloodcast.app | %d |\n' "$binary" "$bundle"
    exit 0
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive "$BASE_SHA" | tar -xf - -C "$tmp"
base_blood=$("$tmp/scripts/get-blood.sh" "$tmp/blood")
(cd "$tmp" && PATH="$base_blood:$PATH" BLOODCAST_SIGN_ID=- ./scripts/make-app.sh) >&2
base_binary=$(stat -f '%z' "$tmp/$app/$exe")
base_bundle=$(bundle_bytes "$tmp/$app")

printf '### Package size (bytes)\n\n| Item | Base | PR merge | Change |\n| --- | ---: | ---: | ---: |\n'
printf '| Executable | %d | %d | %+d |\n' "$base_binary" "$binary" "$((binary - base_binary))"
printf '| Bloodcast.app | %d | %d | %+d |\n' "$base_bundle" "$bundle" "$((bundle - base_bundle))"
