# The main thread of a `sample` file, without waiting, chains of single calls on one line.
import re, sys
least = int(sys.argv[2]) if len(sys.argv) > 2 else 2
rows, on = [], False
for l in open(sys.argv[1], errors="replace"):
    if re.match(r"\s+\d+ Thread_", l):
        on = "main-thread" in l or "Main Thread" in l
        if on: rows = []
        continue
    if l.startswith("Total number"): break
    m = re.match(r"^([\s+!:|]*)(\d+) (.*)", l)
    if on and m: rows.append((len(m[1]), int(m[2]), re.sub(r"\s+\(in ([^)]*)\).*", r" <\1>", m[3]).strip()))
kids, stack, root = {}, [], []
for i, (d, n, name) in enumerate(rows):
    while stack and rows[stack[-1]][0] >= d: stack.pop()
    (kids.setdefault(stack[-1], []) if stack else root).append(i); stack.append(i)
def busy(i):
    k = kids.get(i, []); d, n, name = rows[i]
    if re.match(r"(mach_msg2_trap|mach_msg_trap|__psynch|semaphore_wait_trap|__semwait|kevent)", name) and not k: return 0
    return n - sum(rows[j][1] for j in k) + sum(busy(j) for j in k)
def show(i, depth):
    b = busy(i)
    if b < least: return
    names = [rows[i][2]]; k = [j for j in kids.get(i, []) if busy(j) >= least]
    while len(k) == 1 and busy(k[0]) >= b - 1: names.append(rows[k[0]][2]); k = [j for j in kids.get(k[0], []) if busy(j) >= least]
    if len(names) > 5: names = names[:2] + ["…"] + names[-3:]
    print(f"{' ' * depth}{b} " + " › ".join(n[:70] for n in names))
    for j in sorted(k, key=lambda j: -busy(j)): show(j, depth + 1)
for i in root: show(i, 0)
