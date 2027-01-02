"""Gekko/Broadway (PowerPC 750CL) instruction decoder.

decode(word, addr) returns an Insn with a mnemonic and the raw fields the
code generator needs. Unknown encodings decode to mnemonic 'invalid'.
"""


def sext16(v):
    return v - 0x10000 if v & 0x8000 else v


def sext12(v):
    return v - 0x1000 if v & 0x800 else v


class Insn:
    __slots__ = ("addr", "word", "op", "rd", "ra", "rb", "rc", "rc_bit", "oe",
                 "imm", "uimm", "sh", "mb", "me", "crfd", "crfs", "bo", "bi",
                 "lk", "aa", "target", "spr", "crm", "w", "i", "fm", "l")

    def __init__(self, addr, word):
        self.addr = addr
        self.word = word
        self.op = "invalid"
        self.rd = (word >> 21) & 31
        self.ra = (word >> 16) & 31
        self.rb = (word >> 11) & 31
        self.rc = (word >> 6) & 31
        self.rc_bit = word & 1
        self.oe = (word >> 10) & 1
        self.imm = sext16(word & 0xFFFF)
        self.uimm = word & 0xFFFF
        self.sh = (word >> 11) & 31
        self.mb = (word >> 6) & 31
        self.me = (word >> 1) & 31
        self.crfd = (word >> 23) & 7
        self.crfs = (word >> 18) & 7
        self.bo = (word >> 21) & 31
        self.bi = (word >> 16) & 31
        self.lk = word & 1
        self.aa = (word >> 1) & 1
        self.target = None
        self.spr = ((word >> 16) & 31) | (((word >> 11) & 31) << 5)
        self.crm = (word >> 12) & 0xFF
        self.w = 0
        self.i = 0
        self.fm = (word >> 17) & 0xFF
        self.l = (word >> 21) & 1

    def __repr__(self):
        return f"{self.addr:08X}: {self.word:08X} {self.op}"


X31 = {
    0: "cmp", 4: "tw", 19: "mfcr", 20: "lwarx", 23: "lwzx", 24: "slw",
    26: "cntlzw", 28: "and", 32: "cmpl", 54: "dcbst", 55: "lwzux", 60: "andc",
    83: "mfmsr", 86: "dcbf", 87: "lbzx", 119: "lbzux", 124: "nor", 144: "mtcrf",
    146: "mtmsr", 150: "stwcx", 151: "stwx", 183: "stwux", 210: "mtsr",
    215: "stbx", 242: "mtsrin", 246: "dcbtst", 247: "stbux", 278: "dcbt",
    279: "lhzx", 284: "eqv", 306: "tlbie", 310: "eciwx", 311: "lhzux",
    316: "xor", 339: "mfspr", 343: "lhax", 370: "tlbia", 371: "mftb",
    375: "lhaux", 407: "sthx", 412: "orc", 438: "ecowx", 439: "sthux",
    444: "or", 467: "mtspr", 470: "dcbi", 476: "nand", 512: "mcrxr",
    533: "lswx", 534: "lwbrx", 535: "lfsx", 536: "srw", 566: "tlbsync",
    567: "lfsux", 595: "mfsr", 597: "lswi", 598: "sync", 599: "lfdx",
    631: "lfdux", 659: "mfsrin", 661: "stswx", 662: "stwbrx", 663: "stfsx",
    695: "stfsux", 725: "stswi", 727: "stfdx", 759: "stfdux", 790: "lhbrx",
    792: "sraw", 824: "srawi", 854: "eieio", 918: "sthbrx", 922: "extsh",
    954: "extsb", 982: "icbi", 983: "stfiwx", 1014: "dcbz",
}

XO31 = {
    8: "subfc", 10: "addc", 11: "mulhwu", 40: "subf", 75: "mulhw",
    104: "neg", 136: "subfe", 138: "adde", 200: "subfze", 202: "addze",
    232: "subfme", 234: "addme", 235: "mullw", 266: "add", 459: "divwu",
    491: "divw",
}

X19 = {
    0: "mcrf", 16: "bclr", 33: "crnor", 50: "rfi", 129: "crandc", 150: "isync",
    193: "crxor", 225: "crnand", 257: "crand", 289: "creqv", 417: "crorc",
    449: "cror", 528: "bcctr",
}

A59 = {18: "fdivs", 20: "fsubs", 21: "fadds", 22: "fsqrts", 24: "fres",
       25: "fmuls", 28: "fmsubs", 29: "fmadds", 30: "fnmsubs", 31: "fnmadds"}

A63 = {18: "fdiv", 20: "fsub", 21: "fadd", 22: "fsqrt", 23: "fsel",
       25: "fmul", 26: "frsqrte", 28: "fmsub", 29: "fmadd", 30: "fnmsub",
       31: "fnmadd"}

X63 = {0: "fcmpu", 12: "frsp", 14: "fctiw", 15: "fctiwz", 32: "fcmpo",
       38: "mtfsb1", 40: "fneg", 64: "mcrfs", 70: "mtfsb0", 72: "fmr",
       134: "mtfsfi", 136: "fnabs", 264: "fabs", 583: "mffs", 711: "mtfsf"}

A4 = {10: "ps_sum0", 11: "ps_sum1", 12: "ps_muls0", 13: "ps_muls1",
      14: "ps_madds0", 15: "ps_madds1", 18: "ps_div", 20: "ps_sub",
      21: "ps_add", 23: "ps_sel", 24: "ps_res", 25: "ps_mul",
      26: "ps_rsqrte", 28: "ps_msub", 29: "ps_madd", 30: "ps_nmsub",
      31: "ps_nmadd"}

X4 = {0: "ps_cmpu0", 32: "ps_cmpo0", 40: "ps_neg", 64: "ps_cmpu1",
      72: "ps_mr", 96: "ps_cmpo1", 136: "ps_nabs", 264: "ps_abs",
      528: "ps_merge00", 560: "ps_merge01", 592: "ps_merge10",
      624: "ps_merge11", 1014: "dcbz_l"}

X4_6 = {6: "psq_lx", 7: "psq_stx", 38: "psq_lux", 39: "psq_stux"}

D_OPS = {
    7: "mulli", 8: "subfic", 10: "cmpli", 11: "cmpi", 12: "addic",
    13: "addic_rc", 14: "addi", 15: "addis", 20: "rlwimi", 21: "rlwinm",
    23: "rlwnm", 24: "ori", 25: "oris", 26: "xori", 27: "xoris", 28: "andi_rc",
    29: "andis_rc", 32: "lwz", 33: "lwzu", 34: "lbz", 35: "lbzu", 36: "stw",
    37: "stwu", 38: "stb", 39: "stbu", 40: "lhz", 41: "lhzu", 42: "lha",
    43: "lhau", 44: "sth", 45: "sthu", 46: "lmw", 47: "stmw", 48: "lfs",
    49: "lfsu", 50: "lfd", 51: "lfdu", 52: "stfs", 53: "stfsu", 54: "stfd",
    55: "stfdu", 3: "twi", 17: "sc",
}


def decode(word, addr):
    ins = Insn(addr, word)
    p = word >> 26
    if p in D_OPS:
        ins.op = D_OPS[p]
    elif p == 18:
        li = word & 0x03FFFFFC
        if li & 0x02000000:
            li -= 0x04000000
        ins.op = "b"
        ins.target = (li if ins.aa else (addr + li)) & 0xFFFFFFFF
    elif p == 16:
        bd = word & 0xFFFC
        if bd & 0x8000:
            bd -= 0x10000
        ins.op = "bc"
        ins.target = (bd if ins.aa else (addr + bd)) & 0xFFFFFFFF
    elif p == 19:
        ins.op = X19.get((word >> 1) & 0x3FF, "invalid")
    elif p == 31:
        xo10 = (word >> 1) & 0x3FF
        xo9 = (word >> 1) & 0x1FF
        if xo10 in X31:
            ins.op = X31[xo10]
        elif xo9 in XO31:
            ins.op = XO31[xo9]
    elif p == 59:
        ins.op = A59.get((word >> 1) & 31, "invalid")
    elif p == 63:
        xo5 = (word >> 1) & 31
        if xo5 & 0x10 and xo5 in A63:
            ins.op = A63[xo5]
        else:
            ins.op = X63.get((word >> 1) & 0x3FF, "invalid")
    elif p == 4:
        xo5 = (word >> 1) & 31
        xo6 = (word >> 1) & 63
        xo10 = (word >> 1) & 0x3FF
        if xo6 in X4_6:
            ins.op = X4_6[xo6]
            ins.w = (word >> 10) & 1
            ins.i = (word >> 7) & 7
        elif xo5 in A4:
            ins.op = A4[xo5]
        elif xo10 in X4:
            ins.op = X4[xo10]
    elif p in (56, 57, 60, 61):
        ins.op = {56: "psq_l", 57: "psq_lu", 60: "psq_st", 61: "psq_stu"}[p]
        ins.w = (word >> 15) & 1
        ins.i = (word >> 12) & 7
        ins.imm = sext12(word & 0xFFF)
    return ins


def is_call(ins):
    return ins.op == "b" and ins.lk


def is_uncond_branch(ins):
    return ins.op == "b" and not ins.lk


def bc_always(ins):
    return (ins.bo & 0x14) == 0x14
