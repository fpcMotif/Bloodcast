#!/bin/bash
# Builds each variant and times opening, in turns so that a slow minute of this Mac hits all of them.
# PLAN: words NAME:FLAGS:MODE:ROUNDS, done TURNS times. The flags switch parts of the measured builds.
set -u; export SURE=1
W=$PWD; S=$W/.github/speed; mkdir -p out apps; echo "$(sw_vers -productVersion) on $(uname -m), $(sysctl -n hw.ncpu) cores"
clang -w -O2 -fobjc-arc -framework AppKit -framework ScreenCaptureKit -framework CoreMedia -framework CoreVideo $S/opening.m -o opening || exit 1
names=""
for p in $S/variants/*.patch; do
  n=$(basename $p .patch); names="$names $n"
  git -C $W checkout -q -- . ; git clean -fdq -e out -e apps -e opening; git apply $p || { echo "$n does not apply"; exit 1; }
  sed -e '/x86_64/d' -e 's/ bloodcast-intel / /' scripts/make-app.sh > /tmp/make-app.sh; cp /tmp/make-app.sh scripts/make-app.sh
  ./scripts/make-app.sh > out/build-$n.txt 2>&1 || { grep -E 'error|warning' out/build-$n.txt | head -40; tail -30 out/build-$n.txt; exit 1; }
  grep -E 'warning:' out/build-$n.txt | head
  rm -rf apps/$n; mkdir apps/$n; cp -R dist/Bloodcast.app apps/$n/
done
git checkout -q -- .
mkdir -p ~/.bloodcast; printf 'updates = off\n' > ~/.bloodcast/settings.txt
rm -f /tmp/bloodcast-marks.txt; : > out/seen.txt
now=""
start() { [ "$now" = "$1" ] && return; pkill -x bloodcast; sleep 1; now=$1; [ -z "$1" ] && return; open apps/$1/Bloodcast.app; sleep 3; ./opening warm 2 skip > /dev/null; }
for turn in $(seq ${TURNS:-2}); do for step in $PLAN; do
  IFS=: read n flags mode rounds <<< "$step"
  printf '%s' "$flags" > /tmp/bloodcast-flags; start $n
  ./opening $mode $rounds $n${flags:+-$flags} | tee -a out/seen.txt | grep -E 'stuck|not-hidden'
done; done
start ""; : > /tmp/bloodcast-flags
cp /tmp/bloodcast-marks.txt out/marks.txt
python3 $S/sum.py out/seen.txt out/marks.txt | tee out/summary.txt
for n in ${STRIPS:-}; do # Films, as text in the log: `base64 -d` makes pictures of them.
  printf m > /tmp/bloodcast-flags; start $n
  for m in warm rest; do
    STRIP=out/strip-$m-$n.jpg ./opening $m-film 2 strip > /dev/null
    echo "== picture strip-$m-$n.jpg"; base64 -i out/strip-$m-$n.jpg | fold -w 4000; echo "== end"
  done
done
: > /tmp/bloodcast-flags; start ""
for n in ${SAMPLE:-}; do
  start $n
  ( ./opening warm 10 sampled >/dev/null ) & sudo sample "$(pgrep -nx bloodcast)" 12 1 -file out/sample-warm-$n.txt >/dev/null 2>&1; wait
  was=$(pgrep -nx bloodcast); while [ "$(pgrep -nx bloodcast)" = "$was" ]; do sleep 0.2; done; sleep 1.5
  ( sleep 1.2; ./opening warm 1 sampled >/dev/null ) & sudo sample "$(pgrep -nx bloodcast)" 3 1 -file out/sample-rest-$n.txt >/dev/null 2>&1; wait
  for m in warm rest; do echo "== $n, $m: milliseconds the main thread was busy${m/rest/}"; python3 $S/tree.py out/sample-$m-$n.txt $([ $m = warm ] && echo 6 || echo 2) | cut -c1-260 | head -110; done
done
start ""
