# What macOS itself did in the second around an opening, from `sample`: the busy parts of each thread.
import sys, re
for path in sys.argv[1:]:
    text = open(path, errors="replace").read(); i = text.find("Call graph:"); j = text.find("Total number in stack")
    print("== spy", path, "" if i >= 0 else text[:300])
    shown = 0
    for l in text[i:j].splitlines()[1:]:
        m = re.match(r"([ +!:|]*)(\d+) (.*)", l)
        if not m: continue
        depth, n, what = len(m[1]), int(m[2]), re.sub(r"\s+\[0x.*", "", m[3])
        if "Thread_" in what: total = n; print(f"{n} {what[:110]}"); continue
        if n < 12 or shown > 260: continue
        shown += 1; print(" " * min(depth // 2, 60) + f"{n} {what[:120]}")
    k = text.find("Sort by top of stack"); print(text[k:k + 2500])
