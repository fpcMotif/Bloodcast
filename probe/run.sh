set -u
R=$PWD; mkdir -p out home/.bloodcast
within() { perl -e 'alarm shift; exec @ARGV' "$@"; }
clang -fobjc-arc -Wall probe/slow.m -framework AppKit -o out/slow; clang -fobjc-arc probe/secret.m -framework AppKit -o out/secret
./scripts/make-app.sh 2>&1 | tail -3; wait
show() { within 10 screencapture -x out/$1.png; sips -s format jpeg -s formatOptions 55 --resampleWidth 1000 out/$1.png --out out/i.jpg >/dev/null 2>&1; echo "IMG $1.png $(base64 -i out/i.jpg | tr -d '\n')"; }
keys() { within 8 osascript -e "tell application \"System Events\" to $1"; }
front() { within 8 osascript -e "tell application \"System Events\" to set frontmost of (first process whose unix id is $1) to true"; sleep .6; }
who() { within 8 osascript -e 'tell application "System Events" to name of first process whose frontmost is true'; }
all() { front $C; keys 'keystroke "a" using command down'; sleep .5; echo "[in front: $(who)]"; }
echo '<p>words on a page</p>' > page.html; echo '<input id=i value="typed words"><script>i.focus()</script>' > field.html; echo '<input type=password id=i value="typed secret"><script>i.focus()</script>' > secret.html; echo "hello selected words" > one.txt
n=0
end() { kill $C; wait $C 2>/dev/null; sleep 1; }
chrome() { n=$((n+1)); "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --no-first-run --no-default-browser-check --use-mock-keychain --user-data-dir=$R/out/chrome$n "file://$R/$1" >/dev/null 2>&1 & C=$!; sleep 7; }
fire() { n=$((n+1)); mkdir -p out/fire$n; printf 'user_pref("browser.aboutwelcome.enabled", false);\nuser_pref("browser.preonboarding.enabled", false);\nuser_pref("termsofuse.bypassNotification", true);\nuser_pref("datareporting.policy.dataSubmissionPolicyBypassNotification", true);\nuser_pref("browser.startup.homepage_override.mstone", "ignore");\n' > out/fire$n/user.js; /Applications/Firefox.app/Contents/MacOS/firefox -no-remote -profile $R/out/fire$n "file://$R/$1" >/dev/null 2>&1 & C=$!; sleep 9; }
safari() { within 10 osascript -e 'quit app "Safari"'; sleep 2; within 10 open -a Safari $1; sleep 8; C=$(pgrep -x Safari); }
code() { n=$((n+1)); "/Applications/Visual Studio Code.app/Contents/MacOS/$(defaults read "/Applications/Visual Studio Code.app/Contents/Info" CFBundleExecutable)" --user-data-dir=$R/out/code$n --extensions-dir=$R/out/ext$n --disable-workspace-trust --skip-welcome --skip-release-notes --password-store=basic $R/one.txt >/dev/null 2>&1 & C=$!; sleep 12; keys 'click button "Don’t Allow" of window 1 of process "UserNotificationCenter"' >/dev/null 2>&1; sleep 1; }
within 10 open -a TextEdit one.txt; sleep 4
echo "== the app itself"
export HOME=$R/home CFFIXED_USER_HOME=$R/home
printf 'Say\tshell\tprintf %%s {selection} > '$R'/out/said.txt\n' > home/.bloodcast/commands.tsv; printf 'cmd:Say\t\tctrl+option+s\n' > home/.bloodcast/bindings.tsv; mkdir -p home/.bloodcast/snippets; printf '<<{selection}>>' > home/.bloodcast/snippets/quoted.txt
TCC="/Library/Application Support/com.apple.TCC/TCC.db"
sudo sqlite3 "$TCC" "INSERT OR REPLACE INTO access (service, client, client_type, auth_value, auth_reason, auth_version, flags) VALUES ('kTCCServiceAccessibility', 'io.github.chloevpin.bloodcast', 0, 2, 4, 1, 0)"; sudo killall tccd; sleep 1
within 10 open --env HOME=$HOME --env CFFIXED_USER_HOME=$HOME $R/dist/Bloodcast.app; sleep 4; keys 'key code 53'; sleep 1
say() { : > out/said.txt; keys 'keystroke "s" using {control down, option down}'; sleep 2; echo "$1, by shortcut: '$(cat out/said.txt)', clipboard '$(pbpaste)'"; }
now() { python3 -c 'import time; print(int(time.time() * 1000))'; }
over() { : > out/said.txt; keys 'keystroke " " using option down'; sleep .9; keys 'keystroke "say"'; sleep .6; T=$(now); keys 'key code 36'; for i in $(seq 60); do [ -s out/said.txt ] && break; sleep .03; done; echo "$1, through the palette: '$(cat out/said.txt)' after $(($(now) - T)) ms, clipboard '$(pbpaste)'"; sleep .5; [ -s out/said.txt ] && return; show "$2"; sleep .6; keys 'keystroke "x"'; sleep .4; show "$2-typed"; keys 'key code 53'; keys 'key code 53'; sleep .5; echo "  then in front: $(who)"; }
paste() { keys 'keystroke " " using option down'; sleep .9; keys 'keystroke "quoted"'; sleep .8; keys 'key code 36'; sleep 1.8; show $1; }
export HOME=$(eval echo ~$(whoami)); unset CFFIXED_USER_HOME
kept() { echo "  $1: clipboard '$(pbpaste)' [$(osascript -e 'clipboard info' | tr '\n' ' ' | cut -c1-160)]"; }
slow() { WAIT=$1 out/slow 2>out/slow.log & C=$!; sleep 2; front $C; }
history() { keys 'keystroke " " using option down'; sleep .9; keys 'keystroke "clipboard h"'; sleep .8; keys 'key code 36'; sleep 1.2; show $1; keys 'key code 53'; keys 'key code 53'; keys 'key code 53'; sleep .5; }
esc() { keys 'key code 53'; keys 'key code 53'; keys 'key code 53'; sleep .5; }
printf 'copied by hand' | pbcopy; sleep 2
for i in 1 2; do slow 1000; say "Fails"; say "Again"; sleep 2; kill $C; wait $C 2>/dev/null; sleep 1
echo "in front: $(lsappinfo info -only name $(lsappinfo front))"
keys 'keystroke " " using option down'; sleep .9; show none$i; keys 'keystroke "clipboard h"'; sleep .8; keys 'key code 36'; sleep 1.2; show none$i-history; esc
echo "in front: $(lsappinfo info -only name $(lsappinfo front))"; done
exit 0
