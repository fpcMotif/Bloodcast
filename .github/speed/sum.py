# Medians of what opening.m printed, and of the times between the marks inside the app.
import sys, collections, statistics as st
def q(x): x = sorted(x); return f"{st.median(x):7.1f}  ({x[len(x)//4]:.1f} to {x[(3*len(x))//4]:.1f}, n={len(x)})"
seen = collections.OrderedDict()
for l in open(sys.argv[1]):
    p = l.split()
    if len(p) == 5 and p[2].isdigit() and int(p[2]) > 0: seen.setdefault((p[1], p[3], p[0]), []).append(float(p[4]))
print("== every one, sorted"); [print(f"{k[0]:10} {k[1]:12} {k[2]:12} " + " ".join(f"{x:.0f}" for x in sorted(v))) for k, v in sorted(seen.items()) if k[1] in ("on-screen", "there", "gap", "flash")]
print("== outside, ms from the key press"); [print(f"{k[0]:10} {k[1]:12} {k[2]:12} {q(v)}") for k, v in sorted(seen.items())]
marks = [l.split() for l in open(sys.argv[2])]
marks = sorted(([int(m[1]), " ".join(m[2:])] for m in marks), key=lambda m: m[0])
runs, cur = [], None
for at, name in marks:
    if name.startswith("POST"):
        _, label, mode, i = name.split(); cur = [label, mode, int(i), at, []]; runs.append(cur)
    elif cur and at - cur[3] < 900e6: cur[4].append((name, (at - cur[3]) / 1e6))
steps = collections.OrderedDict()
for label, mode, i, at, ms in runs:
    if i == 0 or "film" in mode: continue
    n = collections.Counter(); before = 0.0
    for name, t in ms:
        n[name] += 1
        if n[name] <= 2: steps.setdefault((mode, label), collections.OrderedDict()).setdefault(name + ("" if n[name] == 1 else " #2"), []).append((t, t - before))
        before = t
for k, names in steps.items():
    print(f"== inside, {k[1]}, {k[0]}: at, and since the mark before")
    for name, v in sorted(names.items(), key=lambda x: st.median(a for a, _ in x[1])):
        print(f"  {name:22} {st.median(a for a, _ in v):7.1f}  +{st.median(b for _, b in v):6.2f}  n={len(v)}")
for label, mode, i, at, ms in runs: # Every one after a rest, with when it was on screen.
    if mode == "rest-calm" and i: print(f"== {label}, {mode}, {i}:", " ".join(f"{n}:{t:.0f}" for n, t in ms if "icon" not in n))
for want in ("rest", "warm", "warm-windows"):
    for label in ("before", "new"):
        last = [r for r in runs if r[0] == label and r[1] == want][-1:]
        for r in last: print(f"== the last round, {label}, {want}:", " ".join(f"{n}:{t:.0f}" for n, t in r[4]))
