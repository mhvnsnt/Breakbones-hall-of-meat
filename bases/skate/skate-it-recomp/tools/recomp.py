"""Static recompiler: Gekko/Broadway PowerPC -> C++.

Usage: python3 tools/recomp.py <main.dol> <functions.json> <hle.txt> <outdir>

Every guest function becomes `PPC_FUNC(sub_XXXXXXXX)`. All guest state lives
in PPCContext, so control transfers between recompiled functions are plain
(tail) calls. Functions listed in hle.txt are routed to native `hle_<name>`
implementations; the recompiled original stays available as
`sub_XXXXXXXX_orig` for HLE code that wants to forward to it.
"""
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from dol import Dol  # noqa: E402
from ppc import decode, bc_always  # noqa: E402

FUNCS_PER_FILE_INSNS = 24000


def mask(mb, me):
    m = 0
    if mb <= me:
        for b in range(mb, me + 1):
            m |= 1 << (31 - b)
    else:
        for b in range(0, me + 1):
            m |= 1 << (31 - b)
        for b in range(mb, 32):
            m |= 1 << (31 - b)
    return m


def r(n):
    return f"ctx.r[{n}]"


def ra0(n):
    return "0u" if n == 0 else f"ctx.r[{n}]"


def f(n):
    return f"ctx.f[{n}]"


def hx(v):
    return f"0x{v & 0xFFFFFFFF:X}u"


class FuncGen:
    def __init__(self, rc, start, size, name):
        self.rc = rc
        self.start = start
        self.end = start + size
        self.name = name
        self.out = []
        self.labels = set()
        self.consts = {}

    def emit(self, s):
        self.out.append("\t" + s)

    # ---- memory helpers -------------------------------------------------
    def ea_d(self, ins):
        if ins.ra == 0:
            return hx(ins.imm)
        if ins.imm == 0:
            return r(ins.ra)
        return f"({r(ins.ra)} + {hx(ins.imm)})"

    def ea_x(self, ins):
        if ins.ra == 0:
            return r(ins.rb)
        return f"({r(ins.ra)} + {r(ins.rb)})"

    def known_addr(self, ins, indexed=False):
        """Return a constant EA if the base register holds a tracked constant."""
        if indexed:
            return None
        if ins.ra == 0:
            return ins.imm & 0xFFFFFFFF
        c = self.consts.get(ins.ra)
        if c is None:
            return None
        return (c + ins.imm) & 0xFFFFFFFF

    def acc(self, ins, indexed=False):
        """Memory accessor suffix: 'm' MMIO-direct, 'u' unchecked, '' checked."""
        k = self.known_addr(ins, indexed)
        if k is not None:
            return ("m", k) if (k >> 26) == 0x33 else ("u", k)
        if ins.ra in (1, 2, 13) and not indexed:
            return ("u", None)
        return ("", None)

    def load(self, bits, ea, kind):
        k, _ = kind
        return {"m": f"mmio_r{bits}({ea})", "u": f"mem_r{bits}u(base, {ea})", "": f"mem_r{bits}(base, {ea})"}[k]

    def store(self, bits, ea, val, kind):
        k, _ = kind
        return {"m": f"mmio_w{bits}({ea}, {val});", "u": f"mem_w{bits}u(base, {ea}, {val});",
                "": f"mem_w{bits}(base, {ea}, {val});"}[k]

    # ---- condition helpers ----------------------------------------------
    def cond(self, bo, bi, pre):
        parts = []
        if not (bo & 4):
            pre.append("ctx.ctr--;")
            parts.append("ctx.ctr == 0" if bo & 2 else "ctx.ctr != 0")
        if not (bo & 0x10):
            parts.append(f"ctx.cr[{bi}]" if bo & 8 else f"!ctx.cr[{bi}]")
        if not parts:
            return "true"
        return " && ".join(f"({p})" for p in parts)

    def rec(self, ins, expr=None):
        if ins.rc_bit:
            self.emit(f"set_cr0(ctx, {expr or r(ins.ra)});")

    def recd(self, ins):
        if ins.rc_bit:
            self.emit(f"set_cr0(ctx, {r(ins.rd)});")

    def call_target(self, tgt, pc):
        fn = self.rc.func_at.get(tgt)
        if fn is not None:
            if fn.get("returns_twice"):
                # setjmp-like: the resume point must live in this frame.
                return (f"if (PPC_SETJMP(rt_setjmp_buf(ctx, base)) == 0) "
                        f"{{ {self.rc.cname(fn)}(ctx, base); }}")
            return f"{self.rc.cname(fn)}(ctx, base);"
        return f"rt_call_indirect(ctx, base, {hx(tgt)});"

    def tail_call(self, tgt):
        fn = self.rc.func_at.get(tgt)
        if fn is not None:
            return f"PPC_TAILCALL({self.rc.cname(fn)}(ctx, base));"
        return f"rt_call_indirect(ctx, base, {hx(tgt)}); return;"

    def jump(self, tgt, pc):
        if self.start <= tgt < self.end:
            s = ""
            if tgt <= pc:
                s = "CHECK_IRQ(); "
                if pc in self.rc.idle_points:
                    s = "rt_idle(ctx, base); " + s
            return s + f"goto loc_{tgt:08X};"
        return self.tail_call(tgt)

    # ---- main -------------------------------------------------------------
    def gen(self):
        rc = self.rc
        insns = [rc.insns[a] for a in range(self.start, self.end, 4)]
        for ins in insns:
            if ins.op in ("b", "bc") and not ins.lk and self.start <= ins.target < self.end:
                self.labels.add(ins.target)
            if ins.op == "bcctr" and ins.addr in rc.jump_tables:
                for t in rc.jump_tables[ins.addr]:
                    if self.start <= t < self.end:
                        self.labels.add(t)
        for ins in insns:
            if ins.addr in self.labels:
                self.out.append(f"loc_{ins.addr:08X}:")
                self.consts = {}
            try:
                if ins.addr in rc.branch_patches:
                    self.emit(f"// patched: {ins.addr:08X} -> {rc.branch_patches[ins.addr]:08X}")
                    self.emit(self.tail_call(rc.branch_patches[ins.addr]))
                    self.track(ins)
                    continue
                self.insn(ins)
            except Exception as e:  # pragma: no cover
                raise RuntimeError(f"{ins} -> {e}")
            self.track(ins)
        last = insns[-1] if insns else None
        if last is not None and not self.terminates(last):
            nxt = self.end
            # skip padding to next function
            while nxt not in rc.func_at and nxt in rc.insns and rc.insns[nxt].word == 0:
                nxt += 4
            if nxt in rc.func_at:
                self.emit(f"PPC_TAILCALL({rc.cname(rc.func_at[nxt])}(ctx, base));")
            else:
                self.emit(f"rt_fallthrough(ctx, base, {hx(self.end)});")

    def terminates(self, ins):
        if ins.op == "b" and not ins.lk:
            return True
        if ins.op in ("bclr", "bcctr") and bc_always(ins) and not ins.lk:
            return True
        return ins.op == "rfi"

    def track(self, ins):
        """Very small constant tracker (block-local) used for MMIO detection."""
        op = ins.op
        c = self.consts
        if op == "addis":
            if ins.ra == 0:
                c[ins.rd] = (ins.uimm << 16) & 0xFFFFFFFF
            elif ins.ra in c:
                c[ins.rd] = (c[ins.ra] + (ins.uimm << 16)) & 0xFFFFFFFF
            else:
                c.pop(ins.rd, None)
            return
        if op == "addi":
            if ins.ra == 0:
                c[ins.rd] = ins.imm & 0xFFFFFFFF
            elif ins.ra in c:
                c[ins.rd] = (c[ins.ra] + ins.imm) & 0xFFFFFFFF
            else:
                c.pop(ins.rd, None)
            return
        if op == "ori" and ins.rd in c:
            c[ins.ra] = c[ins.rd] | ins.uimm
            return
        if op == "or" and ins.rd == ins.rb and ins.rd in c:
            c[ins.ra] = c[ins.rd]
            return
        if op in ("b", "bc") and ins.lk or op in ("bclr", "bcctr") and ins.lk:
            for k in list(c):
                if k in (0,) or 3 <= k <= 12:
                    del c[k]
            return
        # Anything else that writes a GPR invalidates it.
        for reg in written_gprs(ins):
            c.pop(reg, None)

    def insn(self, ins):
        op = ins.op
        pc = ins.addr
        e = self.emit
        d, a, b, c = ins.rd, ins.ra, ins.rb, ins.rc
        s = d  # rS shares the rD field
        imm = ins.imm
        uimm = ins.uimm

        # ---------------- integer arithmetic ----------------
        if op == "addi":
            e(f"{r(d)} = {ra0(a)} + {hx(imm)};")
        elif op == "addis":
            e(f"{r(d)} = {ra0(a)} + {hx(uimm << 16)};")
        elif op == "addic" or op == "addic_rc":
            e(f"{{ uint32_t t = {r(a)}; {r(d)} = t + {hx(imm)}; ctx.xer_ca = {r(d)} < t; }}")
            if op == "addic_rc":
                e(f"set_cr0(ctx, {r(d)});")
        elif op == "subfic":
            e(f"{{ uint32_t t = {r(a)}; {r(d)} = {hx(imm)} - t; ctx.xer_ca = t <= {hx(imm)}; }}")
            if imm == 0:
                self.out[-1] = f"\t{{ uint32_t t = {r(a)}; {r(d)} = 0u - t; ctx.xer_ca = t == 0; }}"
        elif op == "mulli":
            e(f"{r(d)} = (uint32_t)((int32_t){r(a)} * (int32_t){imm});")
        elif op == "add":
            e(f"{r(d)} = {r(a)} + {r(b)};")
            self.recd(ins)
        elif op == "addc":
            e(f"{{ uint64_t t = (uint64_t){r(a)} + {r(b)}; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "adde":
            e(f"{{ uint64_t t = (uint64_t){r(a)} + {r(b)} + ctx.xer_ca; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "addze":
            e(f"{{ uint64_t t = (uint64_t){r(a)} + ctx.xer_ca; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "addme":
            e(f"{{ uint64_t t = (uint64_t){r(a)} + ctx.xer_ca + 0xFFFFFFFFull; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "subf":
            e(f"{r(d)} = {r(b)} - {r(a)};")
            self.recd(ins)
        elif op == "subfc":
            e(f"{{ uint64_t t = (uint64_t)(uint32_t)~{r(a)} + {r(b)} + 1; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "subfe":
            e(f"{{ uint64_t t = (uint64_t)(uint32_t)~{r(a)} + {r(b)} + ctx.xer_ca; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "subfze":
            e(f"{{ uint64_t t = (uint64_t)(uint32_t)~{r(a)} + ctx.xer_ca; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "subfme":
            e(f"{{ uint64_t t = (uint64_t)(uint32_t)~{r(a)} + ctx.xer_ca + 0xFFFFFFFFull; {r(d)} = (uint32_t)t; ctx.xer_ca = (uint32_t)(t >> 32); }}")
            self.recd(ins)
        elif op == "neg":
            e(f"{r(d)} = 0u - {r(a)};")
            self.recd(ins)
        elif op == "mullw":
            e(f"{r(d)} = (uint32_t)((int64_t)(int32_t){r(a)} * (int32_t){r(b)});")
            self.recd(ins)
        elif op == "mulhw":
            e(f"{r(d)} = (uint32_t)(((int64_t)(int32_t){r(a)} * (int32_t){r(b)}) >> 32);")
            self.recd(ins)
        elif op == "mulhwu":
            e(f"{r(d)} = (uint32_t)(((uint64_t){r(a)} * {r(b)}) >> 32);")
            self.recd(ins)
        elif op == "divw":
            e(f"{r(d)} = ppc_divw({r(a)}, {r(b)});")
            self.recd(ins)
        elif op == "divwu":
            e(f"{r(d)} = ppc_divwu({r(a)}, {r(b)});")
            self.recd(ins)

        # ---------------- compare ----------------
        elif op == "cmpi":
            e(f"cmp_s(ctx, {ins.crfd}, (int32_t){r(a)}, {imm});")
        elif op == "cmpli":
            e(f"cmp_u(ctx, {ins.crfd}, {r(a)}, {hx(uimm)});")
        elif op == "cmp":
            e(f"cmp_s(ctx, {ins.crfd}, (int32_t){r(a)}, (int32_t){r(b)});")
        elif op == "cmpl":
            e(f"cmp_u(ctx, {ins.crfd}, {r(a)}, {r(b)});")

        # ---------------- logical ----------------
        elif op == "ori":
            if not (s == 0 and a == 0 and uimm == 0):
                e(f"{r(a)} = {r(s)} | {hx(uimm)};")
        elif op == "oris":
            e(f"{r(a)} = {r(s)} | {hx(uimm << 16)};")
        elif op == "xori":
            e(f"{r(a)} = {r(s)} ^ {hx(uimm)};")
        elif op == "xoris":
            e(f"{r(a)} = {r(s)} ^ {hx(uimm << 16)};")
        elif op == "andi_rc":
            e(f"{r(a)} = {r(s)} & {hx(uimm)};")
            e(f"set_cr0(ctx, {r(a)});")
        elif op == "andis_rc":
            e(f"{r(a)} = {r(s)} & {hx(uimm << 16)};")
            e(f"set_cr0(ctx, {r(a)});")
        elif op in ("and", "or", "xor", "nand", "nor", "eqv", "andc", "orc"):
            expr = {"and": f"{r(s)} & {r(b)}", "or": f"{r(s)} | {r(b)}", "xor": f"{r(s)} ^ {r(b)}",
                    "nand": f"~({r(s)} & {r(b)})", "nor": f"~({r(s)} | {r(b)})",
                    "eqv": f"~({r(s)} ^ {r(b)})", "andc": f"{r(s)} & ~{r(b)}",
                    "orc": f"{r(s)} | ~{r(b)}"}[op]
            e(f"{r(a)} = {expr};")
            self.rec(ins)
        elif op == "extsb":
            e(f"{r(a)} = (uint32_t)(int32_t)(int8_t){r(s)};")
            self.rec(ins)
        elif op == "extsh":
            e(f"{r(a)} = (uint32_t)(int32_t)(int16_t){r(s)};")
            self.rec(ins)
        elif op == "cntlzw":
            e(f"{r(a)} = ppc_cntlzw({r(s)});")
            self.rec(ins)

        # ---------------- rotate/shift ----------------
        elif op == "rlwinm":
            m = mask(ins.mb, ins.me)
            if ins.sh == 0:
                e(f"{r(a)} = {r(s)} & {hx(m)};")
            else:
                e(f"{r(a)} = rotl32({r(s)}, {ins.sh}) & {hx(m)};")
            self.rec(ins)
        elif op == "rlwimi":
            m = mask(ins.mb, ins.me)
            e(f"{r(a)} = (rotl32({r(s)}, {ins.sh}) & {hx(m)}) | ({r(a)} & {hx(~m)});")
            self.rec(ins)
        elif op == "rlwnm":
            m = mask(ins.mb, ins.me)
            e(f"{r(a)} = rotl32({r(s)}, {r(b)} & 31) & {hx(m)};")
            self.rec(ins)
        elif op == "slw":
            e(f"{r(a)} = ({r(b)} & 0x20) ? 0u : ({r(s)} << ({r(b)} & 31));")
            self.rec(ins)
        elif op == "srw":
            e(f"{r(a)} = ({r(b)} & 0x20) ? 0u : ({r(s)} >> ({r(b)} & 31));")
            self.rec(ins)
        elif op == "srawi":
            sh = ins.sh
            if sh == 0:
                e(f"{r(a)} = {r(s)}; ctx.xer_ca = 0;")
            else:
                e(f"{{ int32_t t = (int32_t){r(s)}; ctx.xer_ca = (t < 0) && ((uint32_t)t & {hx((1 << sh) - 1)}); {r(a)} = (uint32_t)(t >> {sh}); }}")
            self.rec(ins)
        elif op == "sraw":
            e(f"ppc_sraw(ctx, {a}, {r(s)}, {r(b)});")
            self.rec(ins)

        # ---------------- loads/stores ----------------
        elif op in ("lwz", "lwzu", "lbz", "lbzu", "lhz", "lhzu", "lha", "lhau"):
            bits = {"w": 32, "b": 8, "h": 16}[op[1]]
            k = self.acc(ins)
            ea = self.ea_d(ins)
            val = self.load(bits, "ea" if op.endswith("u") else ea, k)
            if op.startswith("lha"):
                val = f"(uint32_t)(int32_t)(int16_t){val}"
            if op.endswith("u"):
                e(f"{{ uint32_t ea = {ea}; {r(d)} = {val}; {r(a)} = ea; }}")
            else:
                e(f"{r(d)} = {val};")
        elif op in ("lwzx", "lwzux", "lbzx", "lbzux", "lhzx", "lhzux", "lhax", "lhaux"):
            bits = {"w": 32, "b": 8, "h": 16}[op[1]]
            k = self.acc(ins, True)
            val = self.load(bits, "ea", k)
            if op.startswith("lha"):
                val = f"(uint32_t)(int32_t)(int16_t){val}"
            upd = f" {r(a)} = ea;" if "ux" in op else ""
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; {r(d)} = {val};{upd} }}")
        elif op in ("stw", "stwu", "stb", "stbu", "sth", "sthu"):
            bits = {"w": 32, "b": 8, "h": 16}[op[2]]
            k = self.acc(ins)
            ea = self.ea_d(ins)
            if op.endswith("u"):
                e(f"{{ uint32_t ea = {ea}; {self.store(bits, 'ea', r(s), k)} {r(a)} = ea; }}")
            else:
                e(self.store(bits, ea, r(s), k))
        elif op in ("stwx", "stwux", "stbx", "stbux", "sthx", "sthux"):
            bits = {"w": 32, "b": 8, "h": 16}[op[2]]
            k = self.acc(ins, True)
            upd = f" {r(a)} = ea;" if "ux" in op else ""
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; {self.store(bits, 'ea', r(s), k)}{upd} }}")
        elif op == "lwbrx":
            e(f"{r(d)} = bswap32(mem_r32(base, {self.ea_x(ins)}));")
        elif op == "lhbrx":
            e(f"{r(d)} = bswap16((uint16_t)mem_r16(base, {self.ea_x(ins)}));")
        elif op == "stwbrx":
            e(f"mem_w32(base, {self.ea_x(ins)}, bswap32({r(s)}));")
        elif op == "sthbrx":
            e(f"mem_w16(base, {self.ea_x(ins)}, bswap16((uint16_t){r(s)}));")
        elif op == "lwarx":
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; {r(d)} = mem_r32(base, ea); ctx.reserve = ea; }}")
        elif op == "stwcx":
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; mem_w32(base, ea, {r(s)}); set_cr0_eq(ctx); }}")
        elif op == "lmw":
            e(f"{{ uint32_t ea = {self.ea_d(ins)}; for (int i = {d}; i < 32; i++, ea += 4) ctx.r[i] = mem_r32(base, ea); }}")
        elif op == "stmw":
            e(f"{{ uint32_t ea = {self.ea_d(ins)}; for (int i = {d}; i < 32; i++, ea += 4) mem_w32(base, ea, ctx.r[i]); }}")
        elif op == "lswi":
            nb = ins.rb or 32
            e(f"ppc_lswi(ctx, base, {ra0(a)}, {d}, {nb});")
        elif op == "stswi":
            nb = ins.rb or 32
            e(f"ppc_stswi(ctx, base, {ra0(a)}, {d}, {nb});")
        elif op in ("lswx", "stswx"):
            e(f"rt_unimplemented(ctx, base, {hx(pc)}, \"{op}\");")

        # ---------------- float loads/stores ----------------
        elif op in ("lfs", "lfsu", "lfd", "lfdu"):
            k = self.acc(ins)
            ea = self.ea_d(ins)
            upd = op.endswith("u")
            eaname = "ea" if upd else ea
            if op.startswith("lfs"):
                body = f"{{ double v = (double)u2f({self.load(32, eaname, k)}); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}"
            else:
                body = f"{f(d)}.u0 = {self.load(64, eaname, k)};"
            if upd:
                e(f"{{ uint32_t ea = {ea}; {body} {r(a)} = ea; }}")
            else:
                e(body)
        elif op in ("lfsx", "lfsux", "lfdx", "lfdux"):
            k = self.acc(ins, True)
            upd = f" {r(a)} = ea;" if "ux" in op else ""
            if op.startswith("lfs"):
                body = f"double v = (double)u2f({self.load(32, 'ea', k)}); {f(d)}.ps0 = v; {f(d)}.ps1 = v;"
            else:
                body = f"{f(d)}.u0 = {self.load(64, 'ea', k)};"
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; {body}{upd} }}")
        elif op in ("stfs", "stfsu", "stfd", "stfdu"):
            k = self.acc(ins)
            ea = self.ea_d(ins)
            upd = op.endswith("u")
            eaname = "ea" if upd else ea
            if op.startswith("stfs"):
                body = self.store(32, eaname, f"f2u((float){f(s)}.ps0)", k)
            else:
                body = self.store(64, eaname, f"{f(s)}.u0", k)
            if upd:
                e(f"{{ uint32_t ea = {ea}; {body} {r(a)} = ea; }}")
            else:
                e(body)
        elif op in ("stfsx", "stfsux", "stfdx", "stfdux"):
            k = self.acc(ins, True)
            upd = f" {r(a)} = ea;" if "ux" in op else ""
            if op.startswith("stfs"):
                body = self.store(32, "ea", f"f2u((float){f(s)}.ps0)", k)
            else:
                body = self.store(64, "ea", f"{f(s)}.u0", k)
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; {body}{upd} }}")
        elif op == "stfiwx":
            e(f"mem_w32(base, {self.ea_x(ins)}, (uint32_t){f(s)}.u0);")

        # ---------------- paired-single loads/stores ----------------
        elif op in ("psq_l", "psq_lu"):
            ea = self.ea_d(ins)
            e(f"{{ uint32_t ea = {ea}; psq_load(ctx, base, ea, {ins.w}, {ins.i}, {d});{f' {r(a)} = ea;' if op == 'psq_lu' else ''} }}")
        elif op in ("psq_st", "psq_stu"):
            ea = self.ea_d(ins)
            e(f"{{ uint32_t ea = {ea}; psq_store(ctx, base, ea, {ins.w}, {ins.i}, {s});{f' {r(a)} = ea;' if op == 'psq_stu' else ''} }}")
        elif op in ("psq_lx", "psq_lux"):
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; psq_load(ctx, base, ea, {ins.w}, {ins.i}, {d});{f' {r(a)} = ea;' if op == 'psq_lux' else ''} }}")
        elif op in ("psq_stx", "psq_stux"):
            e(f"{{ uint32_t ea = {self.ea_x(ins)}; psq_store(ctx, base, ea, {ins.w}, {ins.i}, {s});{f' {r(a)} = ea;' if op == 'psq_stux' else ''} }}")

        # ---------------- floating point ----------------
        elif op in ("fadd", "fsub", "fmul", "fdiv"):
            o = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}[op]
            rhs = f(c) if op == "fmul" else f(b)
            e(f"{f(d)}.ps0 = {f(a)}.ps0 {o} {rhs}.ps0;")
            self.frec(ins)
        elif op in ("fadds", "fsubs", "fmuls", "fdivs"):
            o = {"fadds": "+", "fsubs": "-", "fmuls": "*", "fdivs": "/"}[op]
            rhs = f(c) if op == "fmuls" else f(b)
            e(f"{{ double v = rnd_s({f(a)}.ps0 {o} {rhs}.ps0); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}")
            self.frec(ins)
        elif op in ("fmadd", "fmsub", "fnmadd", "fnmsub"):
            expr = {"fmadd": f"{f(a)}.ps0 * {f(c)}.ps0 + {f(b)}.ps0",
                    "fmsub": f"{f(a)}.ps0 * {f(c)}.ps0 - {f(b)}.ps0",
                    "fnmadd": f"-({f(a)}.ps0 * {f(c)}.ps0 + {f(b)}.ps0)",
                    "fnmsub": f"-({f(a)}.ps0 * {f(c)}.ps0 - {f(b)}.ps0)"}[op]
            e(f"{f(d)}.ps0 = {expr};")
            self.frec(ins)
        elif op in ("fmadds", "fmsubs", "fnmadds", "fnmsubs"):
            expr = {"fmadds": f"{f(a)}.ps0 * {f(c)}.ps0 + {f(b)}.ps0",
                    "fmsubs": f"{f(a)}.ps0 * {f(c)}.ps0 - {f(b)}.ps0",
                    "fnmadds": f"-({f(a)}.ps0 * {f(c)}.ps0 + {f(b)}.ps0)",
                    "fnmsubs": f"-({f(a)}.ps0 * {f(c)}.ps0 - {f(b)}.ps0)"}[op]
            e(f"{{ double v = rnd_s({expr}); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}")
            self.frec(ins)
        elif op == "fsqrt":
            e(f"{f(d)}.ps0 = sqrt({f(b)}.ps0);")
        elif op == "fsqrts":
            e(f"{{ double v = rnd_s(sqrt({f(b)}.ps0)); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}")
        elif op == "fres":
            e(f"{{ double v = rnd_s(1.0 / {f(b)}.ps0); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}")
            self.frec(ins)
        elif op == "frsqrte":
            e(f"{f(d)}.ps0 = 1.0 / sqrt({f(b)}.ps0);")
            self.frec(ins)
        elif op == "fsel":
            e(f"{f(d)}.ps0 = ({f(a)}.ps0 >= 0.0) ? {f(c)}.ps0 : {f(b)}.ps0;")
            self.frec(ins)
        elif op == "frsp":
            e(f"{{ double v = rnd_s({f(b)}.ps0); {f(d)}.ps0 = v; {f(d)}.ps1 = v; }}")
            self.frec(ins)
        elif op in ("fctiw", "fctiwz"):
            fn = "ppc_fctiwz" if op == "fctiwz" else "ppc_fctiw"
            e(f"{f(d)}.u0 = 0xFFF8000000000000ull | (uint32_t){fn}({f(b)}.ps0);")
            self.frec(ins)
        elif op == "fmr":
            e(f"{f(d)}.u0 = {f(b)}.u0;")
            self.frec(ins)
        elif op == "fneg":
            e(f"{f(d)}.u0 = {f(b)}.u0 ^ 0x8000000000000000ull;")
            self.frec(ins)
        elif op == "fabs":
            e(f"{f(d)}.u0 = {f(b)}.u0 & 0x7FFFFFFFFFFFFFFFull;")
            self.frec(ins)
        elif op == "fnabs":
            e(f"{f(d)}.u0 = {f(b)}.u0 | 0x8000000000000000ull;")
            self.frec(ins)
        elif op in ("fcmpu", "fcmpo"):
            e(f"cmp_f(ctx, {ins.crfd}, {f(a)}.ps0, {f(b)}.ps0);")
        elif op == "mffs":
            e(f"{f(d)}.u0 = 0xFFF8000000000000ull | ctx.fpscr;")
        elif op == "mtfsf":
            e(f"ppc_mtfsf(ctx, {ins.fm}, (uint32_t){f(b)}.u0);")
        elif op == "mtfsb0":
            e(f"ctx.fpscr &= ~(0x80000000u >> {d});")
        elif op == "mtfsb1":
            e(f"ctx.fpscr |= (0x80000000u >> {d});")
        elif op == "mtfsfi":
            sh = 28 - 4 * ins.crfd
            e(f"ctx.fpscr = (ctx.fpscr & ~(0xFu << {sh})) | ({(ins.word >> 12) & 0xF}u << {sh});")
        elif op == "mcrfs":
            e(f"ppc_mcrfs(ctx, {ins.crfd}, {ins.crfs});")

        # ---------------- paired singles ----------------
        elif op.startswith("ps_") or op == "dcbz_l":
            self.ps(ins)

        # ---------------- condition register ----------------
        elif op in ("crand", "cror", "crxor", "crnand", "crnor", "creqv", "crandc", "crorc"):
            A = f"ctx.cr[{a}]"
            B = f"ctx.cr[{b}]"
            expr = {"crand": f"{A} & {B}", "cror": f"{A} | {B}", "crxor": f"{A} ^ {B}",
                    "crnand": f"!({A} & {B})", "crnor": f"!({A} | {B})",
                    "creqv": f"!({A} ^ {B})", "crandc": f"{A} & !{B}",
                    "crorc": f"{A} | !{B}"}[op]
            e(f"ctx.cr[{d}] = (uint8_t)(({expr}) & 1);")
        elif op == "mcrf":
            e(f"memcpy(&ctx.cr[{ins.crfd * 4}], &ctx.cr[{ins.crfs * 4}], 4);")
        elif op == "mfcr":
            e(f"{r(d)} = ppc_mfcr(ctx);")
        elif op == "mtcrf":
            e(f"ppc_mtcrf(ctx, {ins.crm}, {r(s)});")
        elif op == "mcrxr":
            f4 = ins.crfd * 4
            e(f"ctx.cr[{f4}] = ctx.xer_so; ctx.cr[{f4 + 1}] = ctx.xer_ov; ctx.cr[{f4 + 2}] = ctx.xer_ca; ctx.cr[{f4 + 3}] = 0; ctx.xer_so = ctx.xer_ov = ctx.xer_ca = 0;")

        # ---------------- SPR / system ----------------
        elif op == "mfspr":
            spr = ins.spr
            if spr == 8:
                e(f"{r(d)} = ctx.lr;")
            elif spr == 9:
                e(f"{r(d)} = ctx.ctr;")
            elif spr == 1:
                e(f"{r(d)} = ppc_get_xer(ctx);")
            elif 912 <= spr <= 919:
                e(f"{r(d)} = ctx.gqr[{spr - 912}];")
            else:
                e(f"{r(d)} = rt_mfspr(ctx, base, {spr});")
        elif op == "mtspr":
            spr = ins.spr
            if spr == 8:
                e(f"ctx.lr = {r(s)};")
            elif spr == 9:
                e(f"ctx.ctr = {r(s)};")
            elif spr == 1:
                e(f"ppc_set_xer(ctx, {r(s)});")
            elif 912 <= spr <= 919:
                e(f"ctx.gqr[{spr - 912}] = {r(s)};")
            else:
                e(f"rt_mtspr(ctx, base, {spr}, {r(s)});")
        elif op == "mftb":
            e(f"{r(d)} = rt_mftb(ctx, {ins.spr});")
        elif op == "mfmsr":
            e(f"{r(d)} = ctx.msr;")
        elif op == "mtmsr":
            e(f"rt_mtmsr(ctx, base, {r(s)});")
        elif op in ("mfsr", "mfsrin"):
            e(f"{r(d)} = 0;")
        elif op in ("mtsr", "mtsrin", "sync", "isync", "eieio", "dcbf", "dcbst", "dcbt", "dcbtst",
                    "icbi", "tlbie", "tlbsync", "tlbia", "eciwx", "ecowx"):
            if op in ("eciwx",):
                e(f"{r(d)} = 0;")
            else:
                e(f"/* {op} */")
        elif op == "dcbi":
            e(f"rt_dcbi(ctx, base, {self.ea_x(ins)});")
        elif op == "dcbz":
            e(f"ppc_dcbz(base, {self.ea_x(ins)});")
        elif op == "sc":
            e(f"rt_syscall(ctx, base, {hx(pc)});")
        elif op == "rfi":
            e(f"rt_rfi(ctx, base, {hx(pc)}); return;")
        elif op == "tw":
            e(f"if (ppc_trap_cond({ins.rd}, {r(a)}, {r(b)})) rt_trap(ctx, base, {hx(pc)});")
        elif op == "twi":
            e(f"if (ppc_trap_cond({ins.rd}, {r(a)}, {hx(imm)})) rt_trap(ctx, base, {hx(pc)});")

        # ---------------- branches ----------------
        elif op == "b":
            if ins.lk:
                e(f"ctx.lr = {hx(pc + 4)};")
                e(self.call_target(ins.target, pc))
            else:
                e(self.jump(ins.target, pc))
        elif op == "bc":
            pre = []
            cnd = self.cond(ins.bo, ins.bi, pre)
            for p in pre:
                e(p)
            if ins.lk:
                e(f"if ({cnd}) {{ ctx.lr = {hx(pc + 4)}; {self.call_target(ins.target, pc)} }}")
            else:
                e(f"if ({cnd}) {{ {self.jump(ins.target, pc)} }}")
        elif op == "bclr":
            pre = []
            cnd = self.cond(ins.bo, ins.bi, pre)
            for p in pre:
                e(p)
            if ins.lk:
                body = f"{{ uint32_t t = ctx.lr; ctx.lr = {hx(pc + 4)}; rt_call_indirect(ctx, base, t); }}"
            else:
                body = "return;"
            if cnd == "true":
                e(body)
            else:
                e(f"if ({cnd}) {body}")
        elif op == "bcctr":
            pre = []
            cnd = self.cond(ins.bo | 4, ins.bi, pre)
            if ins.lk:
                body = f"{{ ctx.lr = {hx(pc + 4)}; rt_call_indirect(ctx, base, ctx.ctr); }}"
            elif pc in self.rc.jump_tables:
                cases = []
                for t in sorted(set(self.rc.jump_tables[pc])):
                    cases.append(f"case {hx(t)}: {self.jump(t, pc)}")
                body = "switch (ctx.ctr) {\n\t" + "\n\t".join(cases) + \
                    f"\n\tdefault: rt_bad_jump(ctx, base, {hx(pc)}, ctx.ctr); return;\n\t}}"
            else:
                body = "{ rt_call_indirect(ctx, base, ctx.ctr); return; }"
            if cnd == "true":
                e(body)
            else:
                e(f"if ({cnd}) {body}")
        elif op == "invalid":
            e(f"rt_invalid(ctx, base, {hx(pc)}, {hx(ins.word)});")
        else:
            raise RuntimeError("unhandled op " + op)

    def frec(self, ins):
        if ins.rc_bit:
            self.emit("ppc_set_cr1(ctx);")

    def ps(self, ins):
        e = self.emit
        op = ins.op
        d, a, b, c = ins.rd, ins.ra, ins.rb, ins.rc
        A, B, C, D = f(a), f(b), f(c), f(d)

        def lanes(e0, e1, single=True):
            if single:
                e(f"{{ double v0 = rnd_s({e0}); double v1 = rnd_s({e1}); {D}.ps0 = v0; {D}.ps1 = v1; }}")
            else:
                e(f"{{ double v0 = {e0}; double v1 = {e1}; {D}.ps0 = v0; {D}.ps1 = v1; }}")

        if op in ("ps_add", "ps_sub", "ps_mul", "ps_div"):
            o = {"ps_add": "+", "ps_sub": "-", "ps_mul": "*", "ps_div": "/"}[op]
            rhs = C if op == "ps_mul" else B
            lanes(f"{A}.ps0 {o} {rhs}.ps0", f"{A}.ps1 {o} {rhs}.ps1")
        elif op in ("ps_madd", "ps_msub", "ps_nmadd", "ps_nmsub"):
            t = {"ps_madd": "({a}*{c}+{b})", "ps_msub": "({a}*{c}-{b})",
                 "ps_nmadd": "-({a}*{c}+{b})", "ps_nmsub": "-({a}*{c}-{b})"}[op]
            lanes(t.format(a=f"{A}.ps0", b=f"{B}.ps0", c=f"{C}.ps0"),
                  t.format(a=f"{A}.ps1", b=f"{B}.ps1", c=f"{C}.ps1"))
        elif op == "ps_muls0":
            lanes(f"{A}.ps0 * {C}.ps0", f"{A}.ps1 * {C}.ps0")
        elif op == "ps_muls1":
            lanes(f"{A}.ps0 * {C}.ps1", f"{A}.ps1 * {C}.ps1")
        elif op == "ps_madds0":
            lanes(f"{A}.ps0 * {C}.ps0 + {B}.ps0", f"{A}.ps1 * {C}.ps0 + {B}.ps1")
        elif op == "ps_madds1":
            lanes(f"{A}.ps0 * {C}.ps1 + {B}.ps0", f"{A}.ps1 * {C}.ps1 + {B}.ps1")
        elif op == "ps_sum0":
            lanes(f"{A}.ps0 + {B}.ps1", f"{C}.ps1")
        elif op == "ps_sum1":
            lanes(f"{C}.ps0", f"{A}.ps0 + {B}.ps1")
        elif op == "ps_sel":
            lanes(f"({A}.ps0 >= 0.0) ? {C}.ps0 : {B}.ps0", f"({A}.ps1 >= 0.0) ? {C}.ps1 : {B}.ps1", False)
        elif op == "ps_res":
            lanes(f"1.0 / {B}.ps0", f"1.0 / {B}.ps1")
        elif op == "ps_rsqrte":
            lanes(f"1.0 / sqrt({B}.ps0)", f"1.0 / sqrt({B}.ps1)", False)
        elif op == "ps_neg":
            e(f"{D}.u0 = {B}.u0 ^ 0x8000000000000000ull; {D}.u1 = {B}.u1 ^ 0x8000000000000000ull;")
        elif op == "ps_abs":
            e(f"{D}.u0 = {B}.u0 & 0x7FFFFFFFFFFFFFFFull; {D}.u1 = {B}.u1 & 0x7FFFFFFFFFFFFFFFull;")
        elif op == "ps_nabs":
            e(f"{D}.u0 = {B}.u0 | 0x8000000000000000ull; {D}.u1 = {B}.u1 | 0x8000000000000000ull;")
        elif op == "ps_mr":
            e(f"{D}.u0 = {B}.u0; {D}.u1 = {B}.u1;")
        elif op.startswith("ps_merge"):
            x, y = op[-2], op[-1]
            src0 = f"{A}.ps0" if x == "0" else f"{A}.ps1"
            src1 = f"{B}.ps0" if y == "0" else f"{B}.ps1"
            # merge01 keeps exact bits; others round to single on Gekko but
            # values in PS registers are already single-representable.
            lanes(src0, src1, False)
        elif op in ("ps_cmpu0", "ps_cmpo0"):
            e(f"cmp_f(ctx, {ins.crfd}, {A}.ps0, {B}.ps0);")
        elif op in ("ps_cmpu1", "ps_cmpo1"):
            e(f"cmp_f(ctx, {ins.crfd}, {A}.ps1, {B}.ps1);")
        elif op == "dcbz_l":
            e(f"ppc_dcbz(base, {self.ea_x(ins)});")
        else:
            raise RuntimeError("unhandled ps op " + op)
        if ins.rc_bit and op != "dcbz_l" and not op.startswith("ps_cmp"):
            e("ppc_set_cr1(ctx);")


def written_gprs(ins):
    op = ins.op
    if op in ("stw", "stb", "sth", "stfs", "stfd", "stwx", "stbx", "sthx", "stfsx", "stfdx",
              "stmw", "psq_st", "psq_stx", "stfiwx", "stwbrx", "sthbrx", "stwcx", "cmp", "cmpl",
              "cmpi", "cmpli", "b", "bc", "bclr", "bcctr", "mtspr", "mtcrf", "mtmsr"):
        return []
    if op.endswith("u") or op.endswith("ux") or op in ("psq_stu", "psq_lu"):
        regs = [ins.ra]
        if op.startswith("l"):
            regs.append(ins.rd)
        return regs
    if op in ("lmw",):
        return list(range(ins.rd, 32))
    if op in ("ori", "oris", "xori", "xoris", "andi_rc", "andis_rc", "and", "or", "xor", "nand",
              "nor", "eqv", "andc", "orc", "extsb", "extsh", "cntlzw", "rlwinm", "rlwimi", "rlwnm",
              "slw", "srw", "srawi", "sraw"):
        return [ins.ra]
    if op.startswith("f") or op.startswith("ps_") or op.startswith("cr") or op.startswith("lf"):
        return []
    return [ins.rd]


class Recompiler:
    def __init__(self, dol, funcs, jump_tables, hle):
        self.dol = dol
        self.funcs = funcs
        self.jump_tables = jump_tables
        self.hle = hle
        self.insns = {}
        for a, w in dol.text_words():
            self.insns[a] = decode(w, a)
        self.func_at = {fn["addr"]: fn for fn in funcs}
        self.idle_points = set()
        self.branch_patches = {}

    def cname(self, fn):
        if fn.get("hle"):
            return f"hle_{fn['hle']}"
        return f"sub_{fn['addr']:08X}"


def safe_comment(s):
    return re.sub(r"[^A-Za-z0-9_<>,:.~@$ ]", "?", s or "")[:200]


def main():
    dol_path, funcs_path, hle_path, outdir = sys.argv[1:5]
    dol = Dol(dol_path)
    info = json.load(open(funcs_path))
    funcs = info["functions"]
    jt = {int(k): v["targets"] for k, v in info["jump_tables"].items()}
    hle = {}
    idle_points = set()
    branch_patches = {}
    for line in open(hle_path):
        line = line.split("#")[0].strip()
        if not line:
            continue
        parts = line.split()
        if parts[0] == "@branch":
            # Replace the instruction at FROM with a jump to TO (TO becomes a
            # function entry). Used to skip boot-time sequences.
            branch_patches[int(parts[1], 16)] = int(parts[2], 16)
            continue
        if parts[0] == "@idle":
            # Back-edge of a busy-wait loop: the runtime may sleep there.
            idle_points.add(int(parts[1], 16))
            continue
        hle[parts[0]] = (parts[1] if len(parts) > 1 else parts[0], set(parts[2:]))
    by_name = {}
    for fn in funcs:
        if fn["name"]:
            by_name.setdefault(fn["name"], fn)
    missing = []
    for name, (native, flags) in hle.items():
        if name.startswith("0x"):
            fn = next((x for x in funcs if x["addr"] == int(name, 16)), None)
        else:
            fn = by_name.get(name)
        if fn is None:
            missing.append(name)
            continue
        if "orig" not in flags:
            fn["hle"] = native
        if "setjmp" in flags:
            fn["returns_twice"] = True
    if missing:
        print("HLE targets not found:", ", ".join(missing))

    # Branch targets must be function entries: split functions at them.
    for to in set(branch_patches.values()):
        if any(fn["addr"] == to for fn in funcs):
            continue
        for fn in funcs:
            if fn["addr"] < to < fn["addr"] + fn["size"]:
                funcs.append({"addr": to, "size": fn["addr"] + fn["size"] - to, "name": None})
                fn["size"] = to - fn["addr"]
                break
        else:
            raise SystemExit(f"@branch target {to:08X} is not inside a function")
    funcs.sort(key=lambda f: f["addr"])
    rc = Recompiler(dol, funcs, jt, hle)
    rc.idle_points = idle_points
    rc.branch_patches = branch_patches
    os.makedirs(outdir, exist_ok=True)

    # header with all prototypes
    with open(os.path.join(outdir, "ppc_funcs.h"), "w") as h:
        h.write("#pragma once\n#include \"ppc_context.h\"\n\n")
        for fn in funcs:
            h.write(f"PPC_FUNC(sub_{fn['addr']:08X});\n")
            if fn.get("hle"):
                h.write(f"PPC_FUNC(sub_{fn['addr']:08X}_orig);\n")
        natives = {}
        for fn in funcs:
            if fn.get("hle"):
                natives.setdefault(fn["hle"], []).append(fn)
        for native in sorted(natives):
            h.write(f"PPC_FUNC(hle_{native});\n")
            if len(natives[native]) == 1:
                h.write(f"#define orig_{native} sub_{natives[native][0]['addr']:08X}_orig\n")
                h.write(f"#define addr_{native} 0x{natives[native][0]['addr']:08X}u\n")

    file_idx = 0
    cur = None
    cur_count = 0
    sources = []

    def open_file():
        nonlocal cur, file_idx, cur_count
        if cur:
            cur.close()
        path = os.path.join(outdir, f"ppc_recomp_{file_idx:03d}.cpp")
        sources.append(os.path.basename(path))
        cur = open(path, "w")
        cur.write("#include \"ppc_funcs.h\"\n#include \"ppc_inline.h\"\n\n")
        file_idx += 1
        cur_count = 0

    open_file()
    for fn in funcs:
        if cur_count > FUNCS_PER_FILE_INSNS:
            open_file()
        g = FuncGen(rc, fn["addr"], fn["size"], fn["name"])
        g.gen()
        fname = f"sub_{fn['addr']:08X}"
        if fn.get("hle"):
            cur.write(f"// {safe_comment(fn['name'])} -> hle_{fn['hle']}\n")
            cur.write(f"PPC_FUNC({fname}) {{ PPC_TAILCALL(hle_{fn['hle']}(ctx, base)); }}\n")
            fname += "_orig"
        cur.write(f"// {safe_comment(fn['name'])}\nPPC_FUNC({fname}) {{\n")
        cur.write("\n".join(g.out))
        cur.write("\n}\n\n")
        cur_count += fn["size"] // 4
    cur.close()

    with open(os.path.join(outdir, "ppc_func_table.cpp"), "w") as t:
        t.write("#include \"ppc_funcs.h\"\n\n")
        t.write("const PPCFuncEntry g_ppc_func_table[] = {\n")
        for fn in funcs:
            t.write(f"\t{{0x{fn['addr']:08X}u, sub_{fn['addr']:08X}}},\n")
        t.write("};\n")
        t.write(f"const size_t g_ppc_func_count = {len(funcs)};\n")
        t.write("const PPCSymbol g_ppc_symbols[] = {\n")
        for fn in funcs:
            if fn["name"]:
                t.write(f"\t{{0x{fn['addr']:08X}u, \"{safe_comment(fn['name'])}\"}},\n")
        t.write("\t{0, \"\"}};\n")
        t.write("const size_t g_ppc_symbol_count = sizeof(g_ppc_symbols) / sizeof(g_ppc_symbols[0]) - 1;\n")
    sources.append("ppc_func_table.cpp")
    with open(os.path.join(outdir, "sources.cmake"), "w") as s:
        s.write("set(PPC_RECOMP_SOURCES\n")
        for src in sources:
            s.write(f"\t${{CMAKE_CURRENT_LIST_DIR}}/{src}\n")
        s.write(")\n")
    print(f"wrote {len(sources)} files, {len(funcs)} functions")


if __name__ == "__main__":
    main()
