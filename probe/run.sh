sw_vers -productVersion; uname -m
clang -w -fobjc-arc -framework AppKit -framework ApplicationServices probe/focus.m -o probe/f || exit 1
p() { perl -e 'alarm 40; exec @ARGV' probe/f "$@"; echo "exit $?"; }
o() { perl -e 'alarm 20; exec @ARGV' open -a "$@"; }
echo "hello there menu world" > a.txt
o TextEdit a.txt; sleep 4
p TextEdit "Edit>Select All"
p Finder "File>New Folder"
o Safari; sleep 5; p Safari "View>Show Sidebar"
