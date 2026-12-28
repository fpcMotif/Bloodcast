#!/bin/bash
# Builds each variant and times opening, in turns so that a slow minute of this Mac hits all of them.
set -u
W=$PWD; S=$W/.github/speed; mkdir -p out apps; echo "$(sw_vers -productVersion) on $(uname -m), $(sysctl -n hw.ncpu) cores"
system_profiler SPDisplaysDataType | grep -E 'Chipset|Resolution|UI Looks|Retina' 
clang -w -O2 -fobjc-arc -framework AppKit -framework ScreenCaptureKit -framework CoreMedia -framework CoreVideo $S/opening.m -o opening || exit 1
names=""
for p in $S/variants/*.patch; do
  n=$(basename $p .patch); names="$names $n"
  git -C $W checkout -q -- . ; git apply $p || { echo "$n does not apply"; exit 1; }
  sed -e '/x86_64/d' -e 's/ bloodcast-intel / /' scripts/make-app.sh > /tmp/make-app.sh; cp /tmp/make-app.sh scripts/make-app.sh
  ./scripts/make-app.sh > out/build-$n.txt 2>&1 || { tail -40 out/build-$n.txt; exit 1; }
  rm -rf apps/$n; mkdir apps/$n; cp -R dist/Bloodcast.app apps/$n/
done
git checkout -q -- .
mkdir -p ~/.bloodcast; printf 'updates = off\n' > ~/.bloodcast/settings.txt
rm -f /tmp/bloodcast-marks.txt; : > out/seen.txt
round() { # NAME WARM REST FILM
  open apps/$1/Bloodcast.app; sleep 3; ./opening warm 2 skip > /dev/null
  ./opening warm $2 $1 | tee -a out/seen.txt | grep -E 'stuck|not-hidden'
  ./opening rest $3 $1 | tee -a out/seen.txt | grep -E 'stuck|not-hidden'
  [ $4 -gt 0 ] && ./opening warm-film $4 $1 >> out/seen.txt && ./opening rest-film 4 $1 >> out/seen.txt
  pkill -x bloodcast; sleep 1
}
for turn in $(seq ${TURNS:-3}); do for n in $names; do round $n ${WARM:-10} ${REST:-6} ${FILM:-6}; done; done
if [ -n "${SAMPLE:-}" ]; then for n in $names; do
  open apps/$n/Bloodcast.app; sleep 3; ./opening warm 2 skip >/dev/null
  ( ./opening warm 12 sampled >/dev/null ) & sudo sample "$(pgrep -nx bloodcast)" 14 1 -file out/sample-warm-$n.txt >/dev/null 2>&1; wait
  was=$(pgrep -nx bloodcast); while [ "$(pgrep -nx bloodcast)" = "$was" ]; do sleep 0.2; done; sleep 1.5
  ( sleep 1.2; ./opening warm 1 sampled >/dev/null ) & sudo sample "$(pgrep -nx bloodcast)" 3 1 -file out/sample-rest-$n.txt >/dev/null 2>&1; wait
  screencapture -x out/screen-$n.png; pkill -x bloodcast; sleep 1
done; fi
cp /tmp/bloodcast-marks.txt out/marks.txt
python3 $S/sum.py out/seen.txt out/marks.txt | tee out/summary.txt
