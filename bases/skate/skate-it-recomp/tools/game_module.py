"""Writes the glue between the ready-made program and the game module.

The released program contains no game code. The setup compiles the translated
game into a module (a shared library) that the program loads. Each side gets a
table of the other's functions, in the order written here.

Usage: python3 tools/game_module.py host|module <hle.txt> <outdir>
"""
import os
import sys

CTX = "PPCContext& ctx, uint8_t* base"
RUNTIME = [  # return type, name, parameters
    ("void", "rt_call_indirect", CTX + ", uint32_t a"),
    ("void", "rt_bad_jump", CTX + ", uint32_t a, uint32_t b"),
    ("void", "rt_fallthrough", CTX + ", uint32_t a"),
    ("void", "rt_invalid", CTX + ", uint32_t a, uint32_t b"),
    ("void", "rt_unimplemented", CTX + ", uint32_t a, const char* b"),
    ("void", "rt_syscall", CTX + ", uint32_t a"),
    ("void", "rt_rfi", CTX + ", uint32_t a"),
    ("void", "rt_trap", CTX + ", uint32_t a"),
    ("void", "rt_dcbi", CTX + ", uint32_t a"),
    ("uint32_t", "rt_mfspr", CTX + ", uint32_t a"),
    ("void", "rt_mtspr", CTX + ", uint32_t a, uint32_t b"),
    ("uint32_t", "rt_mftb", "PPCContext& ctx, uint32_t a"),
    ("void", "rt_mtmsr", CTX + ", uint32_t a"),
    ("void", "rt_idle", CTX),
    ("void", "rt_check_irq", CTX),
    ("void**", "rt_setjmp_buf", CTX),
    ("uint8_t", "mmio_r8", "uint32_t a"),
    ("uint16_t", "mmio_r16", "uint32_t a"),
    ("uint32_t", "mmio_r32", "uint32_t a"),
    ("uint64_t", "mmio_r64", "uint32_t a"),
    ("void", "mmio_w8", "uint32_t a, uint32_t b"),
    ("void", "mmio_w16", "uint32_t a, uint32_t b"),
    ("void", "mmio_w32", "uint32_t a, uint32_t b"),
    ("void", "mmio_w64", "uint32_t a, uint64_t b"),
]
LIBC = [
    ("double", "sqrt", "double a"),
    ("double", "nearbyint", "double a"),
    ("float", "ldexpf", "float a, int b"),
    ("void*", "memcpy", "void* a, const void* b, size_t c"),
    ("void*", "memmove", "void* a, const void* b, size_t c"),
    ("void*", "memset", "void* a, int b, size_t c"),
]


def names(params):
    return ", ".join(p.split()[-1] for p in params.split(", "))


def read_natives(path):
    """Native name -> addresses of the game functions it replaces."""
    natives = {}
    for line in open(path):
        parts = line.split("#")[0].split()
        if parts and parts[0].startswith("0x"):
            natives.setdefault(parts[1], []).append(int(parts[0], 16))
    return natives


def write_host(natives, out):
    addrs = sorted(a for group in natives.values() for a in group)
    with open(os.path.join(out, "ppc_funcs.h"), "w") as h:
        h.write('#pragma once\n#include "ppc_context.h"\n\n')
        for a in addrs:
            h.write(f"PPC_FUNC(sub_{a:08X}_orig);\n")
        for name, group in sorted(natives.items()):
            h.write(f"PPC_FUNC(hle_{name});\n")
            if len(group) == 1:
                h.write(f"#define orig_{name} sub_{group[0]:08X}_orig\n#define addr_{name} 0x{group[0]:08X}u\n")
    with open(os.path.join(out, "module_host.cpp"), "w") as c:
        c.write('#include <cmath>\n#include <cstring>\n\n#include "game_module.h"\n#include "ppc_funcs.h"\n\n'
                "const PPCFuncEntry* g_ppc_func_table = nullptr;\nsize_t g_ppc_func_count = 0;\n"
                "const PPCSymbol* g_ppc_symbols = nullptr;\nsize_t g_ppc_symbol_count = 0;\n\n"
                "static const PPCFunc* g_orig = nullptr;\n")
        for i, a in enumerate(addrs):
            c.write(f"PPC_FUNC(sub_{a:08X}_orig) {{ PPC_TAILCALL(g_orig[{i}](ctx, base)); }}\n")
        c.write("\nstatic void* const kHost[] = {\n\t(void*)&g_irq_pending,\n")
        c.writelines(f"\t(void*)hle_{name},\n" for name in sorted(natives))
        c.writelines(f"\t(void*){name},\n" for _, name, _ in RUNTIME)
        for ret, name, params in LIBC:
            types = ", ".join(p.rsplit(" ", 1)[0] for p in params.split(", "))
            c.write(f"\t(void*)static_cast<{ret} (*)({types})>({name}),\n")
        c.write("};\n\nvoid link_game_module(GameModuleEntry entry) {\n\tGameModule m{};\n\tentry(kHost, &m);\n"
                "\tg_ppc_func_table = m.functions;\n\tg_ppc_func_count = m.function_count;\n"
                "\tg_ppc_symbols = m.symbols;\n\tg_ppc_symbol_count = m.symbol_count;\n\tg_orig = m.originals;\n}\n")
    with open(os.path.join(out, "sources.cmake"), "w") as s:
        s.write("set(PPC_RECOMP_SOURCES ${CMAKE_CURRENT_LIST_DIR}/module_host.cpp)\n")


def write_module(natives, out):
    addrs = sorted(a for group in natives.values() for a in group)
    with open(os.path.join(out, "module_glue.cpp"), "w") as c:
        c.write('#include "game_module.h"\n#include "ppc_funcs.h"\n\nstatic void* const* g_host;\n'
                "volatile uint32_t* g_irq_pending_ptr;\n\n")
        slot = 1
        for name in sorted(natives):
            c.write(f"PPC_FUNC(hle_{name}) {{ PPC_TAILCALL(((PPCFunc)g_host[{slot}])(ctx, base)); }}\n")
            slot += 1
        for table, linkage in ((RUNTIME, ""), (LIBC, 'extern "C" ')):
            for ret, name, params in table:
                c.write(f"{linkage}{ret} {name}({params}) {{ return (({ret} (*)({params}))g_host[{slot}])({names(params)}); }}\n")
                slot += 1
        c.write("\nstatic const PPCFunc kOriginals[] = {\n")
        c.writelines(f"\tsub_{a:08X}_orig,\n" for a in addrs)
        c.write("};\n\nGAME_MODULE_EXPORT void skateit_game_module(void* const* host, GameModule* m) {\n"
                "\tg_host = host;\n\tg_irq_pending_ptr = (volatile uint32_t*)host[0];\n"
                "\tm->functions = g_ppc_func_table;\n\tm->function_count = g_ppc_func_count;\n"
                "\tm->symbols = g_ppc_symbols;\n\tm->symbol_count = g_ppc_symbol_count;\n\tm->originals = kOriginals;\n}\n"
                "\n#ifdef _WIN32\nextern \"C\" int module_start(void*, unsigned, void*) { return 1; }\n#endif\n")


def main():
    side, hle, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    (write_host if side == "host" else write_module)(read_natives(hle), out)


if __name__ == "__main__":
    main()
