#pragma once
// Minimal OpenGL 3.3 core loader (function pointers resolved through SDL).
#include <GL/glcorearb.h>

#define SKATEIT_GL_FUNCS(X)                                                                         \
    X(PFNGLGETERRORPROC, glGetError)                                                                \
    X(PFNGLGETSTRINGPROC, glGetString)                                                              \
    X(PFNGLGETINTEGERVPROC, glGetIntegerv)                                                          \
    X(PFNGLENABLEPROC, glEnable)                                                                    \
    X(PFNGLDISABLEPROC, glDisable)                                                                  \
    X(PFNGLVIEWPORTPROC, glViewport)                                                                \
    X(PFNGLSCISSORPROC, glScissor)                                                                  \
    X(PFNGLCLEARPROC, glClear)                                                                      \
    X(PFNGLCLEARCOLORPROC, glClearColor)                                                            \
    X(PFNGLCLEARDEPTHPROC, glClearDepth)                                                            \
    X(PFNGLCOLORMASKPROC, glColorMask)                                                              \
    X(PFNGLDEPTHMASKPROC, glDepthMask)                                                              \
    X(PFNGLDEPTHFUNCPROC, glDepthFunc)                                                              \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)                                              \
    X(PFNGLBLENDEQUATIONSEPARATEPROC, glBlendEquationSeparate)                                      \
    X(PFNGLLOGICOPPROC, glLogicOp)                                                                  \
    X(PFNGLCULLFACEPROC, glCullFace)                                                                \
    X(PFNGLFRONTFACEPROC, glFrontFace)                                                              \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                                          \
    X(PFNGLREADPIXELSPROC, glReadPixels)                                                            \
    X(PFNGLFINISHPROC, glFinish)                                                                    \
    X(PFNGLFLUSHPROC, glFlush)                                                                    \
    X(PFNGLGENTEXTURESPROC, glGenTextures)                                                          \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                                                    \
    X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                                                    \
    X(PFNGLBINDTEXTUREPROC, glBindTexture)                                                          \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                                                      \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                                            \
    X(PFNGLTEXIMAGE2DMULTISAMPLEPROC, glTexImage2DMultisample)                                      \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                                                      \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                                                      \
    X(PFNGLTEXPARAMETERFPROC, glTexParameterf)                                                      \
    X(PFNGLGENSAMPLERSPROC, glGenSamplers)                                                          \
    X(PFNGLBINDSAMPLERPROC, glBindSampler)                                                          \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri)                                              \
    X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf)                                              \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                                                  \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                                            \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                                                  \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                                        \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)                                    \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                                                  \
    X(PFNGLDRAWBUFFERSPROC, glDrawBuffers)                                                          \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                                        \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                                        \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                                        \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                                                      \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                                          \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                                                \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                                                      \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                                                      \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                                        \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                                          \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                                        \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                                              \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                                            \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                                            \
    X(PFNGLBINDFRAGDATALOCATIONINDEXEDPROC, glBindFragDataLocationIndexed)                          \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                                            \
    X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex)                                        \
    X(PFNGLUNIFORMBLOCKBINDINGPROC, glUniformBlockBinding)                                          \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                                              \
    X(PFNGLUNIFORM2IPROC, glUniform2i) \
    X(PFNGLUNIFORM3IPROC, glUniform3i) \
    X(PFNGLUNIFORM4FPROC, glUniform4f)                                                              \
    X(PFNGLUNIFORM4IPROC, glUniform4i)                                                              \
    X(PFNGLUNIFORM2FPROC, glUniform2f)                                                              \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                                            \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                                            \
    X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase)                                                    \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                                            \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                                                      \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                                                  \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                                                  \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                                          \
    X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer)                                        \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                                  \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                                            \
    X(PFNGLGENQUERIESPROC, glGenQueries)                                                            \
    X(PFNGLBEGINQUERYPROC, glBeginQuery)                                                            \
    X(PFNGLENDQUERYPROC, glEndQuery)                                                                \
    X(PFNGLGETQUERYOBJECTUIVPROC, glGetQueryObjectuiv)                                              \
    X(PFNGLDELETEQUERIESPROC, glDeleteQueries)                                                      \
    X(PFNGLDRAWELEMENTSPROC, glDrawElements)                                                        \
    X(PFNGLDRAWELEMENTSBASEVERTEXPROC, glDrawElementsBaseVertex)                                    \
    X(PFNGLBINDBUFFERRANGEPROC, glBindBufferRange)                                                  \
    X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange)                                                    \
    X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer)                                                          \
    X(PFNGLFENCESYNCPROC, glFenceSync)                                                              \
    X(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync)                                                    \
    X(PFNGLDELETESYNCPROC, glDeleteSync)

namespace gl {
#define X(type, name) extern type name;
SKATEIT_GL_FUNCS(X)
#undef X
// Resolves all functions; returns false if any is missing.
bool load(void* (*get_proc)(const char*));
// Optional (GL 4.4 / ARB_buffer_storage): persistent buffer mapping.
extern PFNGLBUFFERSTORAGEPROC glBufferStorage;
}  // namespace gl

using namespace gl;
