"""Function discovery and symbol recovery for the game DOL.

Usage: python3 tools/analyze.py <main.dol> <decomp symbols.txt or -> <out.json>

1. Collects function entry points from bl targets, the DOL entry point, and
   code pointers stored in data sections (vtables, callback tables).
2. Finds switch jump tables (lis/addi/lwzx/mtctr/bctr idiom) so their targets
   are not mistaken for function entries.
3. Splits text into functions [start, next_start).
4. Recovers names by aligning the decomp's (RVSE69/JP ELF) function size
   sequence with ours; the decomp layout matches early text and then drifts.
"""
import difflib
import json
import re
import bisect
import struct
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
from dol import Dol  # noqa: E402
from ppc import decode, bc_always  # noqa: E402

BLR = 0x4E800020


def load_decomp_symbols(path):
    funcs = []
    objs = []
    if path == "-":
        return funcs, objs
    rx = re.compile(r"(\S+) = (\S+):0x([0-9A-Fa-f]+); // type:(\w+)(?: size:0x([0-9A-Fa-f]+))?")
    for line in open(path):
        m = rx.match(line)
        if not m:
            continue
        name, sec, addr, typ, size = m.groups()
        addr = int(addr, 16)
        size = int(size, 16) if size else 0
        if typ == "function":
            funcs.append((addr, size, name, sec))
        else:
            objs.append((addr, size, name, sec))
    funcs.sort()
    return funcs, objs


def find_jump_tables(dol, insns):
    """Return {bctr_addr: (table_addr, [targets])}.

    MWCC pattern (registers vary):
        cmplwi  rX, N-1 ; bgt default
        lis     rT, table@ha
        slwi    rI, rX, 2
        addi    rT, rT, table@l
        lwzx    rC, rT, rI
        mtctr   rC
        bctr
    """
    tables = {}
    addrs = sorted(insns)
    index = {a: i for i, a in enumerate(addrs)}
    for a in addrs:
        ins = insns[a]
        if ins.op != "bcctr" or ins.lk or not bc_always(ins):
            continue
        i = index[a]
        # walk back to find mtctr, lwzx, addi, lis, and a bound compare
        mtctr_reg = None
        lwzx = None
        regs = {}
        bound = None
        j = i - 1
        while j >= 0 and i - j < 24:
            p = insns[addrs[j]]
            if p.op in ("b", "rfi") or (p.op in ("bclr", "bcctr") and bc_always(p)):
                break
            if p.op == "mtspr" and p.spr == 9 and mtctr_reg is None:
                mtctr_reg = p.rd
            elif p.op == "lwzx" and mtctr_reg is not None and p.rd == mtctr_reg and lwzx is None:
                lwzx = p
            elif p.op == "addi" and lwzx is not None and p.rd in (lwzx.ra, lwzx.rb) and "lo" not in regs:
                regs["lo"] = (p.rd, p.ra, p.imm)
            elif p.op == "addis" and p.ra == 0 and "lo" in regs and p.rd == regs["lo"][1] and "hi" not in regs:
                regs["hi"] = p.uimm << 16
            elif p.op == "cmpli" and bound is None and "lo" in regs:
                bound = p.uimm + 1
            if "hi" in regs and bound is not None:
                break
            j -= 1
        if "lo" in regs and "hi" not in regs:
            # The table base may be hoisted out of a loop: look further back
            # (across branches) for the lis that sets the base register.
            base_reg = regs["lo"][1]
            k = i - 1
            while k >= 0 and i - k < 512:
                p = insns[addrs[k]]
                if p.op == "addis" and p.ra == 0 and p.rd == base_reg:
                    regs["hi"] = p.uimm << 16
                    break
                if p.op == "bclr" and bc_always(p):
                    break  # previous function
                k -= 1
        if "hi" not in regs or "lo" not in regs:
            continue
        table = (regs["hi"] + regs["lo"][2]) & 0xFFFFFFFF
        targets = []
        n = 0
        while True:
            if bound is not None and n >= bound:
                break
            v = dol.read32(table + 4 * n)
            if v is None or not dol.is_text(v) or v & 3:
                break
            # Without a bound, stop when targets leave the plausible range.
            if bound is None and abs(v - a) > 0x10000:
                break
            targets.append(v)
            n += 1
            if n > 4096:
                break
        if targets:
            tables[a] = (table, targets)
    return tables


def main():
    dol_path, sym_path, out_path = sys.argv[1:4]
    dol = Dol(dol_path)
    insns = {}
    for a, w in dol.text_words():
        insns[a] = decode(w, a)

    starts = set([dol.entry])
    for s in dol.text:
        starts.add(s.addr)
    call_targets = set()
    for a, ins in insns.items():
        if ins.op == "b" and ins.lk and ins.target in insns:
            call_targets.add(ins.target)
    starts |= call_targets

    tables = find_jump_tables(dol, insns)
    switch_targets = set()
    table_words = set()
    for bctr, (tab, tg) in tables.items():
        switch_targets.update(tg)
        for k in range(len(tg)):
            table_words.add(tab + 4 * k)

    # Code pointers in data sections.
    data_ptrs = set()
    for s in dol.data:
        for o in range(0, s.size - 3, 4):
            a = s.addr + o
            if a in table_words:
                continue
            v = struct.unpack_from(">I", s.data, o)[0]
            if v in insns and v not in switch_targets:
                prev = insns.get(v - 4)
                ins = insns[v]
                if ins.op == "invalid":
                    continue
                if prev is None or prev.word in (BLR, 0) or prev.op in ("b", "bcctr", "rfi") \
                        or (prev.op == "bclr" and bc_always(prev)):
                    data_ptrs.add(v)
    starts |= data_ptrs

    # Code after an unconditional terminator that is not reached by any
    # intra-function branch also begins a function (covers functions only
    # referenced via @ha/@l pairs in code).
    branch_targets = set()
    for a, ins in insns.items():
        if ins.op in ("b", "bc") and not ins.lk and ins.target is not None:
            branch_targets.add(ins.target)
    branch_targets |= switch_targets

    # addis/addi (or ori/lwz-free) address constructions pointing at code
    hi = {}
    for a in sorted(insns):
        ins = insns[a]
        if ins.op == "addis" and ins.ra == 0:
            hi[ins.rd] = (ins.uimm << 16, a)
        elif ins.op in ("addi", "ori") and ins.ra in hi and a - hi[ins.ra][1] < 64:
            base = hi[ins.ra][0]
            v = (base + (ins.imm if ins.op == "addi" else ins.uimm)) & 0xFFFFFFFF
            # Address-taken code is a function pointer even when it is also
            # branched to (thunks fall into their target with `b .+4`).
            if v in insns and v not in switch_targets:
                prev = insns.get(v - 4)
                if prev is None or prev.word in (BLR, 0) or prev.op in ("b", "bcctr", "rfi") \
                        or (prev.op == "bclr" and bc_always(prev)):
                    starts.add(v)
        elif ins.op in ("b", "bclr", "bcctr"):
            hi = {}

    # `b .+4` ends a thunk that falls into the following function.
    for a, ins in insns.items():
        if ins.op == "b" and not ins.lk and ins.target == a + 4:
            starts.add(a + 4)

    # Case bodies of a known switch span from its bctr to its furthest
    # target; dead instructions between them do not start functions.
    switch_spans = sorted((bctr, max(tg)) for bctr, (tab, tg) in tables.items() if max(tg) > bctr)

    def in_switch_span(a):
        k = bisect.bisect_right(switch_spans, (a, 0xFFFFFFFF)) - 1
        while k >= 0:
            lo, hi_ = switch_spans[k]
            if lo < a <= hi_:
                return True
            if a - lo > 0x4000:
                break
            k -= 1
        return False

    for a, ins in insns.items():
        prev = insns.get(a - 4)
        if prev is None or in_switch_span(a):
            continue
        term = (prev.op == "b" and not prev.lk) or (prev.op == "bclr" and bc_always(prev) and not prev.lk) \
            or (prev.op == "bcctr" and bc_always(prev) and not prev.lk) or prev.op == "rfi"
        # A stack-frame prologue right after a terminator starts a function
        # even when branched to (e.g. reached from a thunk's `b`).
        prologue = ins.op == "stwu" and ins.rd == 1 and ins.ra == 1 and ins.imm < 0
        if term and ins.word != 0 and (a not in branch_targets or prologue):
            starts.add(a)

    text_ranges = [(s.addr, s.addr + s.size) for s in dol.text]

    def build(starts_set):
        st_sorted = sorted(x for x in starts_set if x in insns)
        out = []
        for k, st in enumerate(st_sorted):
            end = st_sorted[k + 1] if k + 1 < len(st_sorted) else None
            for lo, hi_ in text_ranges:
                if lo <= st < hi_:
                    if end is None or end > hi_:
                        end = hi_
            e = end
            while e > st + 4 and insns[e - 4].word == 0:
                e -= 4
            out.append([st, e - st])
        return out

    # Branches (non-linking) that leave their function must land on a
    # function start; split until closed.
    while True:
        funcs = build(starts)
        added = 0
        for st, sz in funcs:
            for a in range(st, st + sz, 4):
                ins = insns[a]
                tgt = None
                if ins.op in ("b", "bc") and not ins.lk:
                    tgt = ins.target
                if tgt is not None and not (st <= tgt < st + sz) and tgt in insns and tgt not in starts:
                    starts.add(tgt)
                    added += 1
            if st + sz - 4 >= st:
                pass
        if not added:
            break
        print(f"split pass added {added} entries")

    # Symbol recovery by aligning size sequences.
    dfuncs, dobjs = load_decomp_symbols(sym_path)
    dfuncs = [f for f in dfuncs if f[3] in (".text", ".init")]
    names = {}
    # exact address+size hits first
    ours = {a: s for a, s in funcs}
    for a, s, n, _ in dfuncs:
        if ours.get(a) == s:
            names[a] = n
    seq_a = [s for _, s in funcs]
    seq_b = [s for _, s, _, _ in dfuncs]
    sm = difflib.SequenceMatcher(None, seq_a, seq_b, autojunk=False)
    for blk in sm.get_matching_blocks():
        if blk.size < 3:
            continue
        for k in range(blk.size):
            fa = funcs[blk.a + k][0]
            names.setdefault(fa, dfuncs[blk.b + k][2])

    out = {
        "entry": dol.entry,
        "functions": [{"addr": a, "size": s, "name": names.get(a)} for a, s in funcs],
        "jump_tables": {str(k): {"table": v[0], "targets": v[1]} for k, v in tables.items()},
    }
    json.dump(out, open(out_path, "w"))
    named = sum(1 for f in out["functions"] if f["name"])
    print(f"functions: {len(funcs)}  named: {named}  decomp: {len(dfuncs)}  jump tables: {len(tables)}")
    print(f"call targets: {len(call_targets)} data ptrs: {len(data_ptrs)}")


if __name__ == "__main__":
    main()
