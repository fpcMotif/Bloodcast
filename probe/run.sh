sw_vers -productVersion; uname -m
grep -n "kMenu.*Modifier\|kMenu.*Glyph" "$(xcrun --show-sdk-path)"/System/Library/Frameworks/Carbon.framework/Frameworks/HIToolbox.framework/Headers/Menus.h | head -90
grep -rn -A12 "AXMenuItemModifier" "$(xcrun --show-sdk-path)"/System/Library/Frameworks/ApplicationServices.framework/Frameworks/HIServices.framework/Headers/AXAttributeConstants.h "$(xcrun --show-sdk-path)"/System/Library/Frameworks/ApplicationServices.framework/Frameworks/HIServices.framework/Headers/AXValueConstants.h | head -40
mkdir -p out
# the helpers the module takes from bloodcast_mac.m
cat > probe/util.m <<'M'
#import "../native/shared.h"
NSString *bloodcast_text_of(const uint8_t *b, size_t n) { return [[NSString alloc] initWithBytes:b length:n encoding:4]; }
M
clang -Wall -Wextra -fobjc-arc -framework AppKit -framework ApplicationServices native/mac/menusearch.m probe/util.m probe/probe.m -o probe/p || exit 1
echo "hello there menu world" > a.txt
open -a TextEdit a.txt; sleep 6
ALL=1 probe/p TextEdit "Edit > Select All" "Format > Make Rich Text" "View > Zoom In" "File > Duplicate"
osascript -e 'tell application "TextEdit" to get name of every document'
probe/p Finder "File > New Finder Window" "View > as Columns" "View > as List"
open -a Safari; sleep 8; probe/p Safari "File > New Tab" "Safari > Settings…"
open -a "Google Chrome"; sleep 10; probe/p "Google Chrome" "File > New Tab"
open -a Xcode; sleep 25; probe/p Xcode
open -a Preview; sleep 5; probe/p Preview
