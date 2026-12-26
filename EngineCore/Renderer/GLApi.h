#pragma once

#if defined(FPS_USE_GLES3)
#include <GLES3/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES 0
#include <SDL3/SDL_opengl.h>
#endif

namespace fps::renderer {

bool LoadGLFunctions();

#if !defined(FPS_USE_GLES3)
namespace gl {
extern PFNGLGENVERTEXARRAYSPROC GenVertexArrays;
extern PFNGLBINDVERTEXARRAYPROC BindVertexArray;
extern PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays;

extern PFNGLGENBUFFERSPROC GenBuffers;
extern PFNGLBINDBUFFERPROC BindBuffer;
extern PFNGLBUFFERDATAPROC BufferData;
extern PFNGLBUFFERSUBDATAPROC BufferSubData;
extern PFNGLDELETEBUFFERSPROC DeleteBuffers;

extern PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray;
extern PFNGLDISABLEVERTEXATTRIBARRAYPROC DisableVertexAttribArray;
extern PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer;
extern PFNGLVERTEXATTRIBIPOINTERPROC VertexAttribIPointer;
extern PFNGLVERTEXATTRIBDIVISORPROC VertexAttribDivisor;
extern PFNGLDRAWELEMENTSINSTANCEDPROC DrawElementsInstanced;
extern PFNGLCOMPRESSEDTEXIMAGE2DPROC CompressedTexImage2D;
extern PFNGLGETSTRINGIPROC GetStringi;

extern PFNGLCREATESHADERPROC CreateShader;
extern PFNGLSHADERSOURCEPROC ShaderSource;
extern PFNGLCOMPILESHADERPROC CompileShader;
extern PFNGLGETSHADERIVPROC GetShaderiv;
extern PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog;
extern PFNGLDELETESHADERPROC DeleteShader;

extern PFNGLCREATEPROGRAMPROC CreateProgram;
extern PFNGLATTACHSHADERPROC AttachShader;
extern PFNGLLINKPROGRAMPROC LinkProgram;
extern PFNGLGETPROGRAMIVPROC GetProgramiv;
extern PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog;
extern PFNGLDELETEPROGRAMPROC DeleteProgram;
extern PFNGLUSEPROGRAMPROC UseProgram;

extern PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation;
extern PFNGLGETUNIFORMBLOCKINDEXPROC GetUniformBlockIndex;
extern PFNGLUNIFORMBLOCKBINDINGPROC UniformBlockBinding;
extern PFNGLBINDBUFFERBASEPROC BindBufferBase;
extern PFNGLUNIFORM1IPROC Uniform1i;
extern PFNGLUNIFORM1FPROC Uniform1f;
extern PFNGLUNIFORM3FVPROC Uniform3fv;
extern PFNGLUNIFORM4FVPROC Uniform4fv;
extern PFNGLUNIFORMMATRIX4FVPROC UniformMatrix4fv;

extern PFNGLACTIVETEXTUREPROC ActiveTexture;
extern PFNGLGENERATEMIPMAPPROC GenerateMipmap;

extern PFNGLGENFRAMEBUFFERSPROC GenFramebuffers;
extern PFNGLBINDFRAMEBUFFERPROC BindFramebuffer;
extern PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers;
extern PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D;
extern PFNGLGENRENDERBUFFERSPROC GenRenderbuffers;
extern PFNGLBINDRENDERBUFFERPROC BindRenderbuffer;
extern PFNGLDELETERENDERBUFFERSPROC DeleteRenderbuffers;
extern PFNGLRENDERBUFFERSTORAGEPROC RenderbufferStorage;
extern PFNGLFRAMEBUFFERRENDERBUFFERPROC FramebufferRenderbuffer;
extern PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus;
extern PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer;
} // namespace gl
#endif

} // namespace fps::renderer

#if !defined(FPS_USE_GLES3)
#define glGenVertexArrays        ::fps::renderer::gl::GenVertexArrays
#define glBindVertexArray        ::fps::renderer::gl::BindVertexArray
#define glDeleteVertexArrays     ::fps::renderer::gl::DeleteVertexArrays
#define glGenBuffers             ::fps::renderer::gl::GenBuffers
#define glBindBuffer             ::fps::renderer::gl::BindBuffer
#define glBufferData             ::fps::renderer::gl::BufferData
#define glBufferSubData          ::fps::renderer::gl::BufferSubData
#define glDeleteBuffers          ::fps::renderer::gl::DeleteBuffers
#define glEnableVertexAttribArray ::fps::renderer::gl::EnableVertexAttribArray
#define glDisableVertexAttribArray ::fps::renderer::gl::DisableVertexAttribArray
#define glVertexAttribPointer    ::fps::renderer::gl::VertexAttribPointer
#define glVertexAttribIPointer   ::fps::renderer::gl::VertexAttribIPointer
#define glVertexAttribDivisor    ::fps::renderer::gl::VertexAttribDivisor
#define glDrawElementsInstanced  ::fps::renderer::gl::DrawElementsInstanced
#define glCompressedTexImage2D   ::fps::renderer::gl::CompressedTexImage2D
#define glGetStringi             ::fps::renderer::gl::GetStringi
#define glCreateShader           ::fps::renderer::gl::CreateShader
#define glShaderSource           ::fps::renderer::gl::ShaderSource
#define glCompileShader          ::fps::renderer::gl::CompileShader
#define glGetShaderiv            ::fps::renderer::gl::GetShaderiv
#define glGetShaderInfoLog       ::fps::renderer::gl::GetShaderInfoLog
#define glDeleteShader           ::fps::renderer::gl::DeleteShader
#define glCreateProgram          ::fps::renderer::gl::CreateProgram
#define glAttachShader           ::fps::renderer::gl::AttachShader
#define glLinkProgram            ::fps::renderer::gl::LinkProgram
#define glGetProgramiv           ::fps::renderer::gl::GetProgramiv
#define glGetProgramInfoLog      ::fps::renderer::gl::GetProgramInfoLog
#define glDeleteProgram          ::fps::renderer::gl::DeleteProgram
#define glUseProgram             ::fps::renderer::gl::UseProgram
#define glGetUniformLocation     ::fps::renderer::gl::GetUniformLocation
#define glGetUniformBlockIndex   ::fps::renderer::gl::GetUniformBlockIndex
#define glUniformBlockBinding    ::fps::renderer::gl::UniformBlockBinding
#define glBindBufferBase         ::fps::renderer::gl::BindBufferBase
#define glUniform1i              ::fps::renderer::gl::Uniform1i
#define glUniform1f              ::fps::renderer::gl::Uniform1f
#define glUniform3fv             ::fps::renderer::gl::Uniform3fv
#define glUniform4fv             ::fps::renderer::gl::Uniform4fv
#define glUniformMatrix4fv       ::fps::renderer::gl::UniformMatrix4fv
#define glActiveTexture          ::fps::renderer::gl::ActiveTexture
#define glGenerateMipmap         ::fps::renderer::gl::GenerateMipmap
#define glGenFramebuffers        ::fps::renderer::gl::GenFramebuffers
#define glBindFramebuffer        ::fps::renderer::gl::BindFramebuffer
#define glDeleteFramebuffers     ::fps::renderer::gl::DeleteFramebuffers
#define glFramebufferTexture2D   ::fps::renderer::gl::FramebufferTexture2D
#define glGenRenderbuffers       ::fps::renderer::gl::GenRenderbuffers
#define glBindRenderbuffer       ::fps::renderer::gl::BindRenderbuffer
#define glDeleteRenderbuffers    ::fps::renderer::gl::DeleteRenderbuffers
#define glRenderbufferStorage    ::fps::renderer::gl::RenderbufferStorage
#define glFramebufferRenderbuffer ::fps::renderer::gl::FramebufferRenderbuffer
#define glCheckFramebufferStatus ::fps::renderer::gl::CheckFramebufferStatus
#define glBlitFramebuffer        ::fps::renderer::gl::BlitFramebuffer
#endif
