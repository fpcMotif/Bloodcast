sw_vers -productVersion; uname -m; mkdir -p out frames home
PATH="$(./scripts/get-blood.sh "$RUNNER_TEMP/blood"):$PATH"; export PATH
sed -e '/--target x86_64/d' -e 's#^lipo -create.*#cp bloodcast "$APP/Contents/MacOS/bloodcast"#' scripts/make-app.sh > scripts/one.sh
sh scripts/one.sh || exit 1
clang -w -fobjc-arc -framework AppKit -framework ApplicationServices probe/drv.m -o probe/d || exit 1
B=$PWD/dist/Bloodcast.app/Contents/MacOS/bloodcast
echo "== self-check"; HOME=$PWD/home CFFIXED_USER_HOME=$PWD/home BLOODCAST_VERIFY_DIR=$PWD/frames perl -e 'alarm 150; exec @ARGV' "$B" 2>&1 | grep -v "PASS.*png" 
echo "== real apps"
D=probe/d; menus() { $D key 46 0xC0000; sleep 1.5; }; ret() { $D key 36 0; sleep 1.2; }; esc() { $D key 53 0; sleep 0.6; }; shot() { screencapture -x "out/$1.png"; }
echo "hello there menu world" > a.txt; perl -e 'alarm 20; exec @ARGV' open -a TextEdit a.txt; sleep 4
mkdir -p ~/.bloodcast; printf 'view:menus\t\tctrl+option+m\n' > ~/.bloodcast/bindings.tsv
"$B" > app.log 2>&1 & sleep 4; esc; $D see "started, then hidden"
$D front TextEdit; sleep 1
menus; $D see "shortcut over TextEdit"; shot 1-textedit; $D type "select all"; sleep 0.4; shot 2-typed; ret; $D see "chose Select All"; $D app TextEdit
$D key 49 0x80000; sleep 1; $D type "menu items"; sleep 0.5; ret; $D see "opened from the search"; shot 3-from-search; $D type "dupl"; sleep 0.3; ret; $D see "chose Duplicate"; $D app TextEdit; shot 4-duplicated
menus; esc; $D see "Esc leaves the view, the palette stays"; $D type "calc"; sleep 0.4; shot 5-back; $D app TextEdit; esc; esc; $D see "and Esc hides"
menus; $D front Finder; sleep 1; $D see "another app came to the front"
menus; $D see "over Finder"; shot 6-finder; $D type "new finder"; sleep 0.3; ret; $D app Finder
$D front TextEdit; sleep 0.7; menus; $D key 46 0xC0000; sleep 0.6; $D see "the same shortcut hides it"
menus; $D key 43 0x100000; sleep 2; $D see "Settings from the view"; shot 7-settings; $D key 53 0; sleep 1; $D see "Settings closed"
$D front TextEdit; sleep 0.7; menus; $D type "show ruler"; sleep 0.3; shot 8-disabled; esc; esc; esc; $D app TextEdit
for i in 1 2 3 4 5; do menus; $D see "again $i"; esc; esc; done
cat app.log; pkill -x bloodcast; true
