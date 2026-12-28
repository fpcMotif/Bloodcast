sw_vers -productVersion; uname -m
mkdir -p out
cat > probe/util.m <<'M'
#import "../native/shared.h"
NSString *bloodcast_text_of(const uint8_t *b, size_t n) { return [[NSString alloc] initWithBytes:b length:n encoding:4]; }
M
clang -Wall -Wextra -fobjc-arc -framework AppKit -framework ApplicationServices native/mac/menusearch.m probe/util.m probe/probe.m -o probe/p || exit 1
p() { perl -e 'alarm 40; exec @ARGV' probe/p "$@"; echo "exit $?"; }
echo "hello there menu world" > a.txt
open -a TextEdit a.txt; sleep 4
p TextEdit "Edit > Select All" "File > Duplicate" "Format > Make Rich Text" "Edit > Undo" "File > New" "File › Open Recent > Clear Menu"
p Finder "File > New Finder Window" "View > as Columns" "Finder > Empty Trash…"
open -a Safari; sleep 5; QUIET= p Safari "File > New Window" "Safari > Settings…"
open -a "Google Chrome" --args --no-first-run; sleep 6; p "Google Chrome" "File > New Window"
