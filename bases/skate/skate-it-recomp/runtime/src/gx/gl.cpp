#include "gl.h"

#include "../log.h"

namespace gl {
#define X(type, name) type name = nullptr;
SKATEIT_GL_FUNCS(X)
#undef X

PFNGLBUFFERSTORAGEPROC glBufferStorage = nullptr;

bool load(void* (*get_proc)(const char*)) {
    bool ok = true;
    glBufferStorage = reinterpret_cast<PFNGLBUFFERSTORAGEPROC>(get_proc("glBufferStorage"));
#define X(type, name)                                      \
    name = reinterpret_cast<type>(get_proc(#name));        \
    if (!name) {                                           \
        LOG_ERR("OpenGL function %s not available", #name); \
        ok = false;                                        \
    }
    SKATEIT_GL_FUNCS(X)
#undef X
    return ok;
}
}  // namespace gl
