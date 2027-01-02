"""Replay SP01 input predicates and property destruction on Cortex-A9.

Run at the repo root. 'prepare' writes host probes in a private build directory.
Link those three sources against the base amr_core. Redirect stdout to a private
file, then run 'compare' with that file and two pairs of ARM objects.
"""
import argparse
import collections
import hashlib
import io
from pathlib import Path
import struct
import subprocess
import tempfile

from elftools.elf.elffile import ELFFile
import unicorn as uc
from unicorn import arm_const as arm

BASE = "34b4f1e2"
DESTROY = "_ZN3amr12prop_destroyEPKNS_8PropertyEPh"
PREDICATE = "_ZN3amr2Vm17execute_fast_bodyERKNS0_8FastBodyERNS_5FrameEPh"

# The linker relocates the two production entries. Unused calls into the rest of
# the engine resolve to zero, outside mapped memory. Observe free's argument at
# the allocator boundary. memset is the actual VitaSDK routine.
LINK = """
SECTIONS {
 __dso_handle = 0;
 . = 0x10000;
 .text : { *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss : { *(.bss*) }
 /DISCARD/ : { *(.init_array*) *(.ctors*) *(.ARM.exidx*) *(.ARM.extab*) }
}
"""
LAYOUT = """
#include "vm.h"
using namespace amr;
#define OFF(t,f) __builtin_offsetof(t,f)
extern "C" const unsigned layout[] = {
    OFF(Vm,stats_), OFF(Vm,skipped_optional_), OFF(Function,fast_body),
    OFF(Object,props), OFF(Object,kind), OFF(Property,pk), OFF(Property,offset),
    OFF(Property,ref), OFF(Property,array_dim), OFF(Property,elem_size),
    OFF(ScriptStruct,trivial_destroy), OFF(Struct,props_size)
};
extern "C" void free(void*) noexcept { asm volatile("" ::: "memory"); }
"""

PROBES = {
    "props": ("void prop_destroy(", r"""
    if (capture_vm && p && value && p->array_dim == 1) {
        const auto* a = reinterpret_cast<const ScriptArray*>(value);
        const auto* inner = prop_inner(p);
        const bool descriptor = p->pk == PropKind::Str || p->pk == PropKind::Array;
        // An owning struct needs the complete nested layout. Leave those to
        // the host trace. No addresses or nested allocations are replayed.
        if ((descriptor || !prop_requires_destroy(p)) &&
            !(descriptor && a->data && inner && prop_requires_destroy(inner)) &&
            !(descriptor && a->data && inner && inner->pk == PropKind::Struct)) {
            std::printf("del %d %d %d %d %d %d %d %d %d ", int(p->pk), p->array_dim,
                        p->elem_size, prop_requires_destroy(p), descriptor && a->data,
                        descriptor ? a->num : 0, descriptor ? a->max : 0,
                        inner ? int(inner->pk) : 0, inner ? inner->elem_size : 0);
            if (!descriptor)
                for (int i = 0; i < p->elem_size; ++i) std::printf("%02x", value[i]);
            std::printf("\n");
        }
    }
"""),
    "vm_fastpath": ("void Vm::execute_fast_body(", r"""
    if (capture_vm && body.fn->fast_body >= IgnoreButton) {
        auto* field = body.operands[0];
        std::printf("pred %u ", unsigned(body.fn->fast_body));
        for (int i = 0; i < f.code_size; ++i) std::printf("%02x", f.code[i]);
        std::printf(" %d:%u:%02x\n", field->offset, field->bool_mask, f.object->props[field->offset]);
    }
"""),
}


def prepare(out):
    out.mkdir(parents=True, exist_ok=True)
    for name, (entry, probe) in PROBES.items():
        src = subprocess.check_output(["git", "show", f"{BASE}:src/core/{name}.cpp"]).decode()
        at = src.index("{", src.index(entry)) + 1
        src = "#include <cstdio>\nextern bool capture_vm;\n" + src[:at] + probe + src[at:]
        (out / (name + ".cpp")).write_text(src, encoding="utf-8")
    main = Path(__file__).with_name("vm_script.cpp").read_text(encoding="utf-8")
    start = main.index("        if (!session.tick")
    end = main.index("        const auto elapsed", start)
    main = "bool capture_vm;\n" + main[:start] + "capture_vm = true;\n" + main[start:end] + "capture_vm = false;\n" + main[end:]
    (out / "vm_script.cpp").write_text(main, encoding="utf-8")


def machine(sdk, work, objects):
    elf = work / "run.elf"
    subprocess.run([sdk / "bin/arm-vita-eabi-ld", "--gc-sections", "-T", work / "link.ld",
                    "-e", PREDICATE, "-u", DESTROY, "-u", "layout", "-u", "free",
                    "--unresolved-symbols=ignore-all", work / "layout.o", *objects,
                    sdk / "arm-vita-eabi/lib/libc.a", "-o", elf], check=True)
    image = ELFFile(io.BytesIO(elf.read_bytes()))
    cpu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
    cpu.ctl_set_cpu_model(arm.UC_CPU_ARM_CORTEX_A9)
    cpu.mem_map(0x10000, 0x1000000)
    for section in image.iter_sections():
        if section["sh_flags"] & 2:
            cpu.mem_write(section["sh_addr"], section.data())

    def symbol(name):
        return image.get_section_by_name(".symtab").get_symbol_by_name(name)[0]["st_value"]

    layout = struct.unpack("<12I", cpu.mem_read(symbol("layout"), 48))
    stats, skipped, fast, storage, kind, pk, offset, ref, dim, stride, trivial, size = layout
    cpu.reg_write(arm.UC_ARM_REG_C1_C0_2, 0xf00000)
    cpu.reg_write(arm.UC_ARM_REG_FPEXC, 0x40000000)
    counts, frees = [], []
    free = symbol("free") & ~1

    def instruction(emu, pc, width, user):
        counts[0] += 1
        if pc == free:
            address = emu.reg_read(arm.UC_ARM_REG_R0)
            if address:
                frees.append(address)

    def access(emu, op, address, width, value, user):
        counts[1 if op == uc.UC_MEM_READ else 2] += 1

    cpu.hook_add(uc.UC_HOOK_CODE, instruction)
    cpu.hook_add(uc.UC_HOOK_MEM_READ | uc.UC_HOOK_MEM_WRITE, access)
    entries = {name: symbol(name) for name in (PREDICATE, DESTROY)}

    def call(name, *args):
        counts[:] = [0, 0, 0]
        frees.clear()
        for reg, value in zip((arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2,
                               arm.UC_ARM_REG_R3, arm.UC_ARM_REG_SP, arm.UC_ARM_REG_LR),
                              (*args, 0xfa0000, 0xfb0001)):
            cpu.reg_write(reg, value)
        cpu.emu_start(entries[name] | 1, 0xfb0000, count=200000)
        assert cpu.reg_read(arm.UC_ARM_REG_PC) == 0xfb0000
        return tuple(counts)

    def write(addr, *values):
        cpu.mem_write(addr, struct.pack("<" + "I" * len(values), *values))

    def field(addr, typ, width):
        write(addr + kind, 8)  # ObjKind::Property
        write(addr + pk, typ)
        write(addr + dim, 1)
        write(addr + stride, width)

    def replay(row):
        vm, fn, body, obj, props = 0x200000, 0x300000, 0x300200, 0x300300, 0x400000
        frame, code, out, p, inner, data = 0x500000, 0x500080, 0x500200, 0x600000, 0x600100, 0x700000
        cpu.mem_write(p, bytes(4096))
        cpu.mem_write(out - 16, b"\xaa" * 1056)
        if row[0] == "pred":
            slot, mask, byte = row[3].split(":")
            assert 9 <= int(row[1]) <= 11 and int(mask) == 0 and len(byte) == 2
            cpu.mem_write(vm, bytes(256))
            write(vm + skipped, 1)
            write(vm + stats, 0xfffffffe, 2, 10, 0, 0xffffffff, 0)  # exercise both carries
            write(fn + fast, int(row[1]))
            write(obj + storage, props)
            write(body, fn, 4096, p)
            write(frame, fn, obj, code, 0, len(row[2]) // 2)
            cpu.mem_write(code, bytes.fromhex(row[2]))
            write(p + offset, int(slot))
            cpu.mem_write(props + int(slot), bytes.fromhex(byte))
            cost = call(PREDICATE, vm, body, frame, out)
            assert not frees and cpu.mem_read(frame + 12, 4) == struct.pack("<I", 14)
            return cost, bytes(cpu.mem_read(vm, 256) + cpu.mem_read(frame, 48) + cpu.mem_read(out - 16, 36))

        typ, count, width, owns, live, num, cap, item, step = map(int, row[1:10])
        assert count == 1 and (not owns or typ in (9, 11))
        # Rebase pointer-sized slots and descriptors to the 32-bit ABI.
        if typ in (9, 11):
            width = 12
        if typ in (5, 6, 7):
            width = 4
        if item in (5, 6, 7):
            step = 4
        assert 0 < width <= 1024
        field(p, typ, width)
        if typ in (9, 11):
            write(out, data if live else 0, num, cap)
            if item:
                assert not live or item not in (9, 10, 11)
                field(inner, item, step)
                write(p + ref, inner)
        else:
            if typ == 10:
                write(p + ref, inner)
                write(inner + kind, 3)  # ObjKind::ScriptStruct
                write(inner + trivial, 1)
                write(inner + size, width)
            cpu.mem_write(out, bytes.fromhex(row[10])[:width])
        cost = call(DESTROY, p, out, 0, 0)
        assert frees == ([data] if live else [])
        result = bytes(cpu.mem_read(out - 16, width + 32))
        assert result == b"\xaa" * 16 + bytes(width) + b"\xaa" * 16
        return cost, result

    return replay


def compare(args, work):
    (work / "layout.cpp").write_text(LAYOUT, encoding="utf-8")
    (work / "link.ld").write_text(LINK, encoding="utf-8")
    subprocess.run([args.sdk / "bin/arm-vita-eabi-g++", "-std=c++17", "-D__vita__", "-DME_VITA",
                    "-DNDEBUG", "-Isrc", "-Isrc/core", "-mcpu=cortex-a9", "-mfloat-abi=hard",
                    "-mthumb", "-mfpu=neon", "-O3", "-fno-access-control", "-Wno-invalid-offsetof",
                    "-c", work / "layout.cpp", "-o", work / "layout.o"], check=True)
    before, after = [machine(args.sdk, work, pair) for pair in (args.before, args.after)]
    lines = args.trace.read_text(encoding="utf-8").splitlines()
    assert "errors 0 missing 0" in lines and sum(line.startswith("tick ") for line in lines) == 180
    cases = collections.Counter(tuple(line.split()) for line in lines if line.startswith(("pred ", "del ")))
    totals = collections.defaultdict(lambda: [0] * 7)
    digest = hashlib.sha256()
    for row, n in cases.items():
        a, old = before(row)
        b, new = after(row)
        assert old == new and all(x <= y for x, y in zip(b, a)), (row[:2], a, b)
        digest.update(new * n)
        for key in (row[:2], "total"):
            for i, value in enumerate((1, *a, *b)):
                totals[key][i] += n * value
    assert ("del", "11") in totals and ("pred", "9") in totals
    print(len(cases), "cases", digest.hexdigest())
    for key, values in totals.items():
        print(key, *values)


if __name__ == "__main__":
    if not __debug__ or uc.__version__ != "2.1.4":
        raise RuntimeError("Enable Python assertions and use Unicorn 2.1.4")
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    modes.add_parser("prepare").add_argument("out", type=Path)
    run = modes.add_parser("compare")
    run.add_argument("sdk", type=Path)
    run.add_argument("trace", type=Path)
    for option in ("--before", "--after"):
        run.add_argument(option, required=True, type=Path, nargs=2, metavar=("VM_FASTPATH_O", "PROPS_O"))
    args = parser.parse_args()
    if args.mode == "prepare":
        prepare(args.out)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            compare(args, Path(tmp))
