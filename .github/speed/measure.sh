#!/bin/bash
# Builds each variant and times opening, in turns so that a slow minute of this Mac hits all of them.
# PLAN: words NAME:FLAGS:MODE:ROUNDS, done TURNS times. The flags switch parts of the measured builds.
set -u; export SURE=1
W=$PWD; S=$W/.github/speed; mkdir -p out apps; echo "$(sw_vers -productVersion) on $(uname -m), $(sysctl -n hw.ncpu) cores"
clang -w -O2 -fobjc-arc -framework AppKit -framework ScreenCaptureKit -framework CoreMedia -framework CoreVideo $S/opening.m -o opening || exit 1
if [ -z "${APPS:-}" ]; then # Built once, for both kinds of Mac.
names=""
for p in $S/variants/*.patch; do
  n=$(basename $p .patch); names="$names $n"
  git -C $W checkout -q -- . ; git clean -fdq -e out -e apps -e opening; git apply $p || { echo "$n does not apply"; exit 1; }
  ./scripts/make-app.sh > out/build-$n.txt 2>&1 || { grep -E 'error|warning' out/build-$n.txt | head -40; tail -30 out/build-$n.txt; exit 1; }
  grep -E 'warning:' out/build-$n.txt | head
  rm -rf apps/$n; mkdir apps/$n; cp -R dist/Bloodcast.app apps/$n/
done
ditto -c -k --norsrc --noextattr apps apps.zip; exit 0
fi
ditto -x -k "$APPS" apps
git checkout -q -- .
mkdir -p ~/.bloodcast; printf 'updates = off\n' > ~/.bloodcast/settings.txt
rm -f /tmp/bloodcast-marks.txt; : > out/seen.txt
now=""
start() { [ "$now" = "$1" ] && return; pkill -x bloodcast; sleep 1; now=$1; [ -z "$1" ] && return; open apps/${1%%:*}/Bloodcast.app; sleep 3; ./opening warm 2 skip > /dev/null; }
app() { case $2 in *[dg]*) start $1:$2;; *) start $1;; esac; } # These two are read when it starts.
for turn in $(seq ${TURNS:-2}); do for step in $PLAN; do
  IFS=: read n flags mode rounds <<< "$step"
  printf '%s' "$flags" > /tmp/bloodcast-flags; app $n "$flags"
  ./opening $mode $rounds $n${flags:+-$flags} | tee -a out/seen.txt | grep -E 'stuck|not-hidden|^shots'
done; done
# Opened by its own shortcut with the open windows in it. The w lets the measured builds list them without the permission.
start ""
printf 'view:windows\t\tctrl+alt+w\n' > ~/.bloodcast/bindings.tsv; printf w > /tmp/bloodcast-flags
for n in ${WINDOWS:-}; do start $n; KEY=13 MODS="ctrl alt" ./opening warm-windows 10 $n | tee -a out/seen.txt | grep stuck; done
start ""; rm ~/.bloodcast/bindings.tsv
cp /tmp/bloodcast-marks.txt out/marks.txt
python3 $S/sum.py out/seen.txt out/marks.txt | tee out/summary.txt
for n in ${STRIPS:-}; do # Films, as text in the log: `base64 -d` makes pictures of them.
  printf m > /tmp/bloodcast-flags; start $n
  for m in warm rest; do
    STRIP=out/strip-$m-$n.jpg ./opening $m-film 2 strip > /dev/null
    echo "== picture strip-$m-$n.jpg"; base64 -i out/strip-$m-$n.jpg | fold -w 4000; echo "== end"
  done
done
for step in ${SPIES:-}; do # NAME:MODE, twice each.
  printf m > /tmp/bloodcast-flags; start ${step%%:*}; ./opening ${step#*:} 3 ${step%%:*} > /dev/null
done
[ -z "${SPIES:-}" ] || { cat /tmp/spy.log; sudo -n chmod a+r /tmp/spy-*.txt; python3 $S/spy.py /tmp/spy-*-[12].txt; }
for step in ${STACKS:-}; do # NAME:MODE:FLAGS
  IFS=: read n mode flags <<< "$step"
  printf '%s' "${flags}s" > /tmp/bloodcast-flags; app $n "$flags"
  ./opening $mode 2 stacks > /dev/null; rm -f /tmp/bloodcast-stacks.txt; ./opening $mode 1 stacks > /dev/null; sleep 1
  echo "== stacks, $step"; python3 $S/stacks.py /tmp/bloodcast-stacks.txt /tmp/bloodcast-marks.txt | tee out/stacks-$n-$mode.txt
done
start ""
