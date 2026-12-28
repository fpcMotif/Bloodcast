# What the main thread did after the last key press, from the stacks and marks that a measured build wrote. Neighbours that do the same are one line.
import re, sys
marks = [l.split(None, 2) for l in open(sys.argv[2])]
stacks = [l.rstrip("\n").split("\t") for l in open(sys.argv[1])]
if not stacks: sys.exit("no stacks")
last = int(stacks[-1][0]); t0 = max(int(m[1]) for m in marks if m[2].startswith("POST") and int(m[1]) < last)
dull = re.compile(r"^(\?|_mh_execute_header|start|main|CFRunLoopRun\w*|_CFRunLoop\w*|__CFRunLoop\w*|__CFRUNLOOP\w*|ReceiveNext\w*|RunCurrent\w*|_BlockUntil\w*|_DPS\w*|-\[NSApplication\((NSEvent|NSEventRouting|NSAppKitVersion)\w*\) .*|blood_ui_\w+|_dispatch_\w+|\S*block_invoke\S*|mach_msg\w*|objc_msgSend\w*)$")
items = [((int(m[1]) - t0) / 1e6, "      * " + m[2].strip()) for m in marks if 0 <= int(m[1]) - t0 < 420e6 and not m[2].startswith("POST")]
run = None
def end():
    if run: items.append((run[0], f"{run[1] - run[0] + 1:6.1f}  {run[3]}"))
for s in stacks:
    at = (int(s[0]) - t0) / 1e6
    if at < 0: continue
    leaf = s[1]; names = [n for n in reversed(s[1:]) if not dull.match(n)]
    idle = not names and leaf.startswith("mach_msg")
    path = ["idle"] if idle else names or ["(own code) " + leaf]
    key = tuple(path[:5])
    if run and run[2] == key: run[1] = at; continue
    end(); show = path if len(path) <= 8 else path[:5] + ["…"] + path[-2:]
    run = [at, at, key, " › ".join(n[:75] for n in show) + ("" if idle else f"  [{leaf[:40]}]")]
end()
for at, what in sorted(items, key=lambda x: x[0]): print(f"{at:7.1f} {what}"[:330])
