// UnrealScript bytecode for console v690 and PC v536/43.
//
// The token grammar was checked against the game's own data: every function,
// state and struct of Core, Engine, GameFramework, GFxUI, Kynapse, IpDrv and
// AliceGame must transcode to exactly its stored ScriptBytecodeSize (see
// tests/data_tests.cpp). Jump targets in the bytecode are offsets into the
// in-memory layout, where object references take 8 bytes instead of the
// 4-byte package index stored on disk; the runtime keeps that layout so jump
// offsets stay valid without fixups.
//
// Memory layout used by the VM (host endianness):
//   token        u8
//   object ref   u32 object id (0 = None), padded to 8 bytes only on v690
//   name         u32 global name index + i32 number
//   WORD/INT/FLOAT as stored, byte-swapped to host order
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "names.h"
#include "stream.h"

namespace amr {

class Linker;
class Package;
struct Struct;

enum Tok : uint8_t {
    EX_LocalVariable = 0x00,
    EX_InstanceVariable = 0x01,
    EX_DefaultVariable = 0x02,
    EX_StateVariable = 0x03,
    EX_Return = 0x04,
    EX_Switch = 0x05,
    EX_Jump = 0x06,
    EX_JumpIfNot = 0x07,
    EX_Stop = 0x08,
    EX_Assert = 0x09,
    EX_Case = 0x0A,
    EX_Nothing = 0x0B,
    EX_LabelTable = 0x0C,
    EX_GotoLabel = 0x0D,
    EX_EatReturnValue = 0x0E,
    EX_Let = 0x0F,
    EX_DynArrayElement = 0x10,
    EX_New = 0x11,
    EX_ClassContext = 0x12,
    EX_MetaCast = 0x13,
    EX_LetBool = 0x14,
    EX_EndParmValue = 0x15,
    EX_EndFunctionParms = 0x16,
    EX_Self = 0x17,
    EX_Skip = 0x18,
    EX_Context = 0x19,
    EX_ArrayElement = 0x1A,
    EX_VirtualFunction = 0x1B,
    EX_FinalFunction = 0x1C,
    EX_IntConst = 0x1D,
    EX_FloatConst = 0x1E,
    EX_StringConst = 0x1F,
    EX_ObjectConst = 0x20,
    EX_NameConst = 0x21,
    EX_RotationConst = 0x22,
    EX_VectorConst = 0x23,
    EX_ByteConst = 0x24,
    EX_IntZero = 0x25,
    EX_IntOne = 0x26,
    EX_True = 0x27,
    EX_False = 0x28,
    EX_NativeParm = 0x29,
    EX_NoObject = 0x2A,
    EX_IntConstByte = 0x2C,
    EX_BoolVariable = 0x2D,
    EX_DynamicCast = 0x2E,
    EX_Iterator = 0x2F,
    EX_IteratorPop = 0x30,
    EX_IteratorNext = 0x31,
    EX_StructCmpEq = 0x32,
    EX_StructCmpNe = 0x33,
    EX_UnicodeStringConst = 0x34,
    EX_StructMember = 0x35,
    EX_DynArrayLength = 0x36,
    EX_GlobalFunction = 0x37,
    EX_PrimitiveCast = 0x38,
    EX_DynArrayInsert = 0x39,
    EX_ReturnNothing = 0x3A,
    EX_EqualEqual_DelDel = 0x3B,
    EX_NotEqual_DelDel = 0x3C,
    EX_EqualEqual_DelFunc = 0x3D,
    EX_NotEqual_DelFunc = 0x3E,
    EX_EmptyDelegate = 0x3F,
    EX_DynArrayRemove = 0x40,
    EX_DebugInfo = 0x41,
    EX_DelegateFunction = 0x42,
    EX_DelegateProperty = 0x43,
    EX_LetDelegate = 0x44,
    EX_Conditional = 0x45,
    EX_DynArrayFind = 0x46,
    EX_DynArrayFindStruct = 0x47,
    EX_LocalOutVariable = 0x48,
    EX_DefaultParmValue = 0x49,
    EX_EmptyParmValue = 0x4A,
    EX_InstanceDelegate = 0x4B,
    EX_InterfaceContext = 0x51,
    EX_InterfaceCast = 0x52,
    EX_EndOfScript = 0x53,
    EX_DynArrayAdd = 0x54,
    EX_DynArrayAddItem = 0x55,
    EX_DynArrayRemoveItem = 0x56,
    EX_DynArrayInsertItem = 0x57,
    EX_DynArrayIterator = 0x58,
    EX_DynArraySort = 0x59,
    EX_JumpIfFilterEditorOnly = 0x5A,
    EX_ExtendedNative = 0x60,
    EX_FirstNative = 0x70,
};

const char* tok_name(uint8_t t);
int script_ptr_size(const Struct* node);

constexpr uint16_t kNoSkip = 0xFFFF;  // MAXWORD: EX_Case default label

// Transcodes one struct's on-disk bytecode (disk_size bytes at r) into the
// memory layout. Returns false with *err set when a token is unknown or the
// stream overruns.
bool transcode_script(const Package& pkg, const Linker& lk, Reader& r, int32_t disk_size,
                      std::vector<uint8_t>& out, std::string* err);

// Walks memory-layout bytecode, calling `on_token(offset, token)` for every
// token and `on_native(offset, index)` for native calls (operators, intrinsics).
struct ScriptVisitor {
    std::function<void(int32_t, uint8_t)> on_token;
    std::function<void(int32_t, int)> on_native;
    std::function<void(int32_t, uint32_t)> on_function_ref;  // EX_FinalFunction target id
    std::function<void(int32_t, Name)> on_virtual_call;       // EX_VirtualFunction/Global name
    // EX_Context/EX_ClassContext: stored skip and the memory range of the
    // context's sub-expression [start, end).
    std::function<void(int32_t at, uint16_t skip, int32_t start, int32_t end, uint8_t sub)> on_context;
    std::function<void(int32_t, uint32_t)> on_object_ref;  // any object operand
    std::function<void(int32_t, Name)> on_name_ref;  // any FName operand, including labels
    // Serialized branch destinations in memory offsets. For relative skips
    // with an explicit lexical destination, expected is that offset, else -1.
    std::function<void(int32_t at, int64_t target, int32_t expected)> on_branch;
};
bool walk_script(const std::vector<uint8_t>& code, const ScriptVisitor& v, std::string* err);
bool walk_script(const Struct& node, const ScriptVisitor& v, std::string* err);
// Offset just past the one expression that starts at `at`, or -1 if it does
// not parse. Used to skip an expression without running it.
int32_t script_expr_end(const uint8_t* code, int32_t size, int32_t at, const Struct* node = nullptr);

// Human-readable listing of a struct's bytecode (one token per line).
std::string disassemble(const Linker& lk, const Struct* s);

// Memory-layout readers shared with the VM.
inline uint16_t mem_u16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
inline int32_t mem_i32(const uint8_t* p) { int32_t v; std::memcpy(&v, p, 4); return v; }
inline uint32_t mem_u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline float mem_f32(const uint8_t* p) { float v; std::memcpy(&v, p, 4); return v; }
inline Name mem_name(const uint8_t* p) { return Name{mem_u32(p), mem_i32(p + 4)}; }

}  // namespace amr
