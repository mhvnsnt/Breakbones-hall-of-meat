"""Prove that the bench can fail. Exit code 0 only if every wrong case is seen, and named.

    python selftest.py
"""
import copy, math, struct, sys
import bench, pcfn
from bench import Layout, Image, PcSide, run_case, bits, real
from cases import CASES
from pcfn import BenchFailure, Machine, HEAP
import capstone, unicorn
from unicorn import x86_const as ux

pcfn_md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
pcfn_md.detail = True

layout, image = Layout(), Image()
by_name = {c.name: c for c in CASES}
bad = []


def check(what, ok, seen=''):
    print(('ok    ' if ok else 'WRONG ') + what + (f': {seen}' if seen else ''))
    if not ok:
        bad.append(what)


def changed(name, **k):
    c = copy.copy(by_name[name])
    c.__dict__.update(k)
    return c


def refused(what, case, *words):
    """The case must stop, and the message must name the cause."""
    try:
        pc = PcSide(case, layout, image)
        for row in bench.make_rows(case, pc, 200):
            pc.run(row)
        check(what, False, 'ran to the end')
    except BenchFailure as e:
        check(what, all(w in str(e) for w in words), str(e))


# Known results.
r = run_case(changed('trace_for_blocking', host='trace_for_blocking~narrow'), layout, image, 4000)
check('a box that is too narrow is red', r.bad > 0, f'{r.bad} of {r.rows} inputs')
check('red on inputs that the game can give', r.natural_bad > 0, r.natural_bad)
c = by_name['trace_for_blocking']
radius = [bench.F('radius', 'f', choices=[bits(30.)]) if f.key == 'radius' else f for f in c.inputs]
r = run_case(changed('trace_for_blocking', host='trace_for_blocking~narrow', inputs=radius), layout, image, 500)
seen = {(real(a), round(real(b), 3)) for k, _, a, b in r.first[2] if k == 'trace.extent+0'}
check('her radius of 30: the PC asks 30, ours 21.213', seen == {(30., 21.213)}, seen)
r = run_case(by_name['trace_for_blocking'], layout, image, 4000)
check('the box of the caller is green', not r.bad and not r.notes, f'{r.bad} of {r.rows} inputs, {sorted(r.worst)}')
r = run_case(by_name['average_speed'], layout, image, 4000)
check('average_speed is green, every branch reached', not r.bad and not r.notes and r.reached == r.edges, f'{len(r.reached)}/{len(r.edges)}')
r = run_case(changed('average_speed', host='average_speed~flip'), layout, image, 4000)
check('one wrong bit on one row is red', r.bad == 1, f'{r.bad} input, {r.worst["ret"][1]} ulp')

# Silence is a failure.
c = by_name['average_speed']
refused('a field that the case forgot', changed('average_speed', inputs=[f for f in c.inputs if f.key != 'self.ASFilterTime']),
        'reads self.ASFilterTime')
c = by_name['trace_for_blocking']
refused('a call that nobody answers', changed('trace_for_blocking', stubs={k: v for k, v in c.stubs.items() if k != 0xC10F70}),
        '00c10f70')
refused('a function that is not allowed to run', changed('trace_for_blocking', code=()), '011f3f40')
refused('a global variable that the case forgot', changed('trace_for_blocking', globals={0x20186E0: 1, 0x20186EC: 2}), '01ffbca4')
refused('a written field that nobody compares', changed('trace_for_blocking', outputs=[o for o in c.outputs if o[0] != 'pawn.bCollideWorld']),
        'writes pawn.')
refused('an argument too few', changed('average_speed', args=[]), 'stack words')

# Our side is watched too. The PC side is left out here: it would refuse the case first.
def host_notes(case, drop):
    pc = PcSide(case, layout, image)
    rows = bench.make_rows(case, pc, 200)
    n = [k for k, _ in pc.columns].index(drop)
    pc.columns = pc.columns[:n] + pc.columns[n + 1:]
    return bench.run_host(case, pc, [x[:n] + x[n + 1:] for x in rows])[1]


notes = host_notes(by_name['average_speed'], 'self.ASFilterTime')
check('a field that ours reads and the case forgot', any('ASFilterTime' in x for x in notes), notes)

# The arithmetic of the processor. The bytes below are ours, not the game's.
m = Machine(layout, image, bench.WORK / 'estimate.dll')
m.load(by_name['average_speed'].pc, by_name['average_speed'].end)
uc, at = m.uc, HEAP + 0x1000
uc.mem_write(at, struct.pack('<dd', 1.0, 3.0))
uc.reg_write(ux.UC_X86_REG_FPCW, pcfn.X87_CONTROL)
program = b'\xdd\x05' + struct.pack('<I', at) + b'\xdc\x35' + struct.pack('<I', at + 8) + b'\xdb\x3d' + struct.pack('<I', at + 16)
uc.mem_write(at + 0x100, program)  # fld 1.0, fdiv 3.0, fstp 80 bits
m.readable.update(range(at, at + 0x200))
m.writable.update(range(at, at + 0x200))
m.ranges, m.range_starts = [(at + 0x100, at + 0x200)], [at + 0x100]
uc.emu_start(at + 0x100, at + 0x100 + len(program))
mantissa = struct.unpack('<Q', uc.mem_read(at + 16, 8))[0]
check('x87 rounds to 53 bits, as in the game', not m.fail and mantissa & 0x7FF == 0 and mantissa == int(math.ldexp(1 / 3, 65)), hex(mantissa))

if pcfn.reference_estimate:
    some = [bits(x) for x in (1., 1.5, 2., 3.9999998, 7.3, 1e-20, 1e30)] + [0x3F800000 + 997 * k for k in range(16000)]
    wrong = [v for v in some if pcfn.measured_root(v) != pcfn.reference_estimate(v, 1)]
    check('the table of the game is rsqrtss of the reference processor', not wrong, f'{len(wrong)} of {len(some)}')
else:
    print(f'skip  the two estimates of the processor: they need {bench.WORK / "estimate.dll"}')
    print(f'{len(bad)} wrong')
    sys.exit(1 if bad else 0)

# The same path as in a function: rsqrtss xmm0, xmm1, then a store of the result.
m.estimate, m.guessed = pcfn.reference_estimate, False  # `average_speed` has no estimate, so the machine did not take it
program = b'\xf3\x0f\x52\xc1' + b'\xf3\x0f\x11\x05' + struct.pack('<I', at + 32)
uc.mem_write(at + 0x180, program)
m.main.estimates[at + 0x180] = next(pcfn_md.disasm(program, at + 0x180))
uc.hook_add(unicorn.UC_HOOK_CODE, m.on_estimate, begin=at + 0x180, end=at + 0x180)
uc.reg_write(ux.UC_X86_REG_XMM1, bits(7.3))
uc.emu_start(at + 0x180, at + 0x180 + len(program))
root = struct.unpack('<I', uc.mem_read(at + 32, 4))[0]
exact = bits(1 / math.sqrt(real(bits(7.3))))
check('rsqrtss comes from the processor, not from the emulator', not m.fail and root == m.estimate(bits(7.3), 1) != exact,
      f'{real(root):.9g}, exact {real(exact):.9g}')

# The fast reciprocal and root: compared with the table that the runtime took from the reference processor.
got = [m.estimate(bits(x), 0) for x in (1., 1.5)]
want = [bits(8190 / 8192), bits(5461 / 8192)]
check('the reciprocal estimate is the one of the reference processor', got == want, [real(x) for x in got])

print(f'{len(bad)} wrong')
sys.exit(1 if bad else 0)
