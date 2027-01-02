// Synthetic fixtures shared by the unit tests.
#pragma once

#include "pkg_builder.h"

namespace amrtest {

// Package "TestPkg" with class Thing and one script function:
//   function int AddOne(int A) { return A + 1; }
// compiled the way UE3 does it: Return(Native_146(LocalVariable A, IntOne)).
inline std::vector<uint8_t> build_addone_package(bool bad_token = false) {
    PkgBuilder b;
    const int32_t core = b.import("Core", "Package", 0, "Core");
    const int32_t object = b.import("Core", "Class", core, "Object");
    const int32_t function = b.import("Core", "Class", core, "Function");
    const int32_t intprop = b.import("Core", "Class", core, "IntProperty");

    const int32_t thing = b.add_export(0, object, 0, "Thing");
    const int32_t addone = b.add_export(function, 0, thing, "AddOne");
    const int32_t a = b.add_export(intprop, 0, addone, "A");
    const int32_t ret = b.add_export(intprop, 0, addone, "ReturnValue");

    Bytes& c = b.body(thing);
    c.i32(0).i32(object).i32(0);           // NetIndex, SuperField, Next
    c.i32(addone).i32(0).i32(0);           // Children, script sizes
    c.u64(0).u64(0).u16(0xFFFF).u32(0);    // ProbeMask, IgnoreMask, LabelTableOffset, StateFlags
    c.i32(1);
    b.put_name(c, "AddOne");
    c.i32(addone);                         // FuncMap
    c.u32(0).i32(object);                  // ClassFlags, Within
    b.put_name(c, "None");                 // ConfigName
    c.i32(0).i32(0);                       // component map, interfaces
    b.put_name(c, "None");                 // DLLBindName
    c.i32(0);                              // CDO

    Bytes& f = b.body(addone);
    f.i32(0);
    b.put_name(f, "None");
    f.i32(0).i32(0).i32(a);                // SuperField, Next, Children
    f.i32(16).i32(12);                     // memory size, disk size
    f.u8(0x04).u8(0x92).u8(0x00).i32(a).u8(bad_token ? 0x4C : 0x26).u8(0x16);
    f.u8(0x04).u8(0x0B).u8(0x53);
    f.u16(0).u8(0).u32(0x2);               // iNative, OperPrecedence, FUNC_Defined

    Bytes& pa = b.body(a);
    pa.i32(0);
    b.put_name(pa, "None");
    pa.i32(0).i32(ret).i32(1).u64(0x80);   // SuperField, Next, ArrayDim, CPF_Parm

    Bytes& pr = b.body(ret);
    pr.i32(0);
    b.put_name(pr, "None");
    pr.i32(0).i32(0).i32(1).u64(0x80 | 0x100 | 0x400);
    return b.build();
}

}  // namespace amrtest
