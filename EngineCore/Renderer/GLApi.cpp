#include "Renderer/GLApi.h"
#include "Core/Log.h"

#include <SDL3/SDL_video.h>

namespace fps::renderer {

#if !defined(FPS_USE_GLES3)
namespace gl {
PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays = nullptr;

PFNGLGENBUFFERSPROC GenBuffers = nullptr;
PFNGLBINDBUFFERPROC BindBuffer = nullptr;
PFNGLBUFFERDATAPROC BufferData = nullptr;
PFNGLBUFFERSUBDATAPROC BufferSubData = nullptr;
PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;

PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
PFNGLDISABLEVERTEXATTRIBARRAYPROC DisableVertexAttribArray = nullptr;
PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
PFNGLVERTEXATTRIBIPOINTERPROC VertexAttribIPointer = nullptr;
PFNGLVERTEXATTRIBDIVISORPROC VertexAttribDivisor = nullptr;
PFNGLDRAWELEMENTSINSTANCEDPROC DrawElementsInstanced = nullptr;
PFNGLCOMPRESSEDTEXIMAGE2DPROC CompressedTexImage2D = nullptr;
PFNGLGETSTRINGIPROC GetStringi = nullptr;

PFNGLCREATESHADERPROC CreateShader = nullptr;
PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
PFNGLCOMPILESHADERPROC CompileShader = nullptr;
PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
PFNGLDELETESHADERPROC DeleteShader = nullptr;

PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
PFNGLATTACHSHADERPROC AttachShader = nullptr;
PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog = nullptr;
PFNGLDELETEPROGRAMPROC DeleteProgram = nullptr;
PFNGLUSEPROGRAMPROC UseProgram = nullptr;

PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
PFNGLGETUNIFORMBLOCKINDEXPROC GetUniformBlockIndex = nullptr;
PFNGLUNIFORMBLOCKBINDINGPROC UniformBlockBinding = nullptr;
PFNGLBINDBUFFERBASEPROC BindBufferBase = nullptr;
PFNGLUNIFORM1IPROC Uniform1i = nullptr;
PFNGLUNIFORM1FPROC Uniform1f = nullptr;
PFNGLUNIFORM3FVPROC Uniform3fv = nullptr;
PFNGLUNIFORM4FVPROC Uniform4fv = nullptr;
PFNGLUNIFORMMATRIX4FVPROC UniformMatrix4fv = nullptr;

PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
PFNGLGENERATEMIPMAPPROC GenerateMipmap = nullptr;

PFNGLGENFRAMEBUFFERSPROC GenFramebuffers = nullptr;
PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D = nullptr;
PFNGLGENRENDERBUFFERSPROC GenRenderbuffers = nullptr;
PFNGLBINDRENDERBUFFERPROC BindRenderbuffer = nullptr;
PFNGLDELETERENDERBUFFERSPROC DeleteRenderbuffers = nullptr;
PFNGLRENDERBUFFERSTORAGEPROC RenderbufferStorage = nullptr;
PFNGLFRAMEBUFFERRENDERBUFFERPROC FramebufferRenderbuffer = nullptr;
PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus = nullptr;
PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer = nullptr;
} // namespace gl

namespace {
template <typename T>
bool LoadProc(T& fn, const char* name) {
    fn = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    if (!fn) {
        FPS_LOG_ERROR("Failed to load OpenGL function: %s", name);
        return false;
    }
    return true;
}
} // namespace
#endif

bool LoadGLFunctions() {
#if !defined(FPS_USE_GLES3)
    bool ok = true;
    ok &= LoadProc(gl::GenVertexArrays, "glGenVertexArrays");
    ok &= LoadProc(gl::BindVertexArray, "glBindVertexArray");
    ok &= LoadProc(gl::DeleteVertexArrays, "glDeleteVertexArrays");

    ok &= LoadProc(gl::GenBuffers, "glGenBuffers");
    ok &= LoadProc(gl::BindBuffer, "glBindBuffer");
    ok &= LoadProc(gl::BufferData, "glBufferData");
    ok &= LoadProc(gl::BufferSubData, "glBufferSubData");
    ok &= LoadProc(gl::DeleteBuffers, "glDeleteBuffers");

    ok &= LoadProc(gl::EnableVertexAttribArray, "glEnableVertexAttribArray");
    ok &= LoadProc(gl::DisableVertexAttribArray, "glDisableVertexAttribArray");
    ok &= LoadProc(gl::VertexAttribPointer, "glVertexAttribPointer");
    ok &= LoadProc(gl::VertexAttribIPointer, "glVertexAttribIPointer");
    ok &= LoadProc(gl::VertexAttribDivisor, "glVertexAttribDivisor");
    ok &= LoadProc(gl::DrawElementsInstanced, "glDrawElementsInstanced");
    ok &= LoadProc(gl::CompressedTexImage2D, "glCompressedTexImage2D");
    ok &= LoadProc(gl::GetStringi, "glGetStringi");

    ok &= LoadProc(gl::CreateShader, "glCreateShader");
    ok &= LoadProc(gl::ShaderSource, "glShaderSource");
    ok &= LoadProc(gl::CompileShader, "glCompileShader");
    ok &= LoadProc(gl::GetShaderiv, "glGetShaderiv");
    ok &= LoadProc(gl::GetShaderInfoLog, "glGetShaderInfoLog");
    ok &= LoadProc(gl::DeleteShader, "glDeleteShader");

    ok &= LoadProc(gl::CreateProgram, "glCreateProgram");
    ok &= LoadProc(gl::AttachShader, "glAttachShader");
    ok &= LoadProc(gl::LinkProgram, "glLinkProgram");
    ok &= LoadProc(gl::GetProgramiv, "glGetProgramiv");
    ok &= LoadProc(gl::GetProgramInfoLog, "glGetProgramInfoLog");
    ok &= LoadProc(gl::DeleteProgram, "glDeleteProgram");
    ok &= LoadProc(gl::UseProgram, "glUseProgram");

    ok &= LoadProc(gl::GetUniformLocation, "glGetUniformLocation");
    ok &= LoadProc(gl::GetUniformBlockIndex, "glGetUniformBlockIndex");
    ok &= LoadProc(gl::UniformBlockBinding, "glUniformBlockBinding");
    ok &= LoadProc(gl::BindBufferBase, "glBindBufferBase");
    ok &= LoadProc(gl::Uniform1i, "glUniform1i");
    ok &= LoadProc(gl::Uniform1f, "glUniform1f");
    ok &= LoadProc(gl::Uniform3fv, "glUniform3fv");
    ok &= LoadProc(gl::Uniform4fv, "glUniform4fv");
    ok &= LoadProc(gl::UniformMatrix4fv, "glUniformMatrix4fv");

    ok &= LoadProc(gl::ActiveTexture, "glActiveTexture");
    ok &= LoadProc(gl::GenerateMipmap, "glGenerateMipmap");

    ok &= LoadProc(gl::GenFramebuffers, "glGenFramebuffers");
    ok &= LoadProc(gl::BindFramebuffer, "glBindFramebuffer");
    ok &= LoadProc(gl::DeleteFramebuffers, "glDeleteFramebuffers");
    ok &= LoadProc(gl::FramebufferTexture2D, "glFramebufferTexture2D");
    ok &= LoadProc(gl::GenRenderbuffers, "glGenRenderbuffers");
    ok &= LoadProc(gl::BindRenderbuffer, "glBindRenderbuffer");
    ok &= LoadProc(gl::DeleteRenderbuffers, "glDeleteRenderbuffers");
    ok &= LoadProc(gl::RenderbufferStorage, "glRenderbufferStorage");
    ok &= LoadProc(gl::FramebufferRenderbuffer, "glFramebufferRenderbuffer");
    ok &= LoadProc(gl::CheckFramebufferStatus, "glCheckFramebufferStatus");
    ok &= LoadProc(gl::BlitFramebuffer, "glBlitFramebuffer");

    if (!ok) {
        return false;
    }
#endif

    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    FPS_LOG_INFO("GL Renderer: %s | Version: %s", renderer ? renderer : "unknown", version ? version : "unknown");
    return true;
}

} // namespace fps::renderer
