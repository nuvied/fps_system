#include "Renderer/Shader.h"
#include "Renderer/GLApi.h"
#include "Core/Log.h"

#include <glm/gtc/type_ptr.hpp>
#include <string>

namespace fps::renderer {

namespace {

uint32_t CompileStage(GLenum type, const char* body, const char* label) {
#if defined(FPS_USE_GLES3)
    const std::string header = (type == GL_FRAGMENT_SHADER)
        ? "#version 300 es\nprecision mediump float;\nprecision mediump int;\n"
        : "#version 300 es\nprecision highp float;\nprecision highp int;\n";
#else
    const std::string header = "#version 330 core\n";
#endif
    const std::string fullSource = header + body;
    const char* srcPtr = fullSource.c_str();

    const uint32_t shader = glCreateShader(type);
    glShaderSource(shader, 1, &srcPtr, nullptr);
    glCompileShader(shader);

    GLint status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE) {
        char logBuf[1024] = {};
        glGetShaderInfoLog(shader, sizeof(logBuf), nullptr, logBuf);
        FPS_LOG_ERROR("%s shader compile error:\n%s", label, logBuf);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

Shader::~Shader() {
    Destroy();
}

bool Shader::Compile(const char* vertexBody, const char* fragmentBody) {
    Destroy();

    const uint32_t vs = CompileStage(GL_VERTEX_SHADER, vertexBody, "Vertex");
    if (vs == 0) {
        return false;
    }
    const uint32_t fs = CompileStage(GL_FRAGMENT_SHADER, fragmentBody, "Fragment");
    if (fs == 0) {
        glDeleteShader(vs);
        return false;
    }

    const uint32_t program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);

    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
        char logBuf[1024] = {};
        glGetProgramInfoLog(program, sizeof(logBuf), nullptr, logBuf);
        FPS_LOG_ERROR("Shader link error:\n%s", logBuf);
        glDeleteProgram(program);
        return false;
    }

    m_program = program;
    return true;
}

void Shader::Destroy() {
    if (m_program != 0) {
        glDeleteProgram(m_program);
        m_program = 0;
    }
}

void Shader::Bind() const {
    glUseProgram(m_program);
}

int32_t Shader::GetUniformLocation(const char* name) const {
    return glGetUniformLocation(m_program, name);
}

void Shader::BindUniformBlock(const char* blockName, uint32_t bindingPoint) const {
    if (m_program == 0 || !blockName) return;
    const GLuint idx = glGetUniformBlockIndex(m_program, blockName);
    if (idx != GL_INVALID_INDEX) {
        glUniformBlockBinding(m_program, idx, bindingPoint);
    }
}

void Shader::SetInt(int32_t loc, int value) const {
    if (loc >= 0) glUniform1i(loc, value);
}

void Shader::SetFloat(int32_t loc, float value) const {
    if (loc >= 0) glUniform1f(loc, value);
}

void Shader::SetVec3(int32_t loc, const glm::vec3& value) const {
    if (loc >= 0) glUniform3fv(loc, 1, glm::value_ptr(value));
}

void Shader::SetVec4(int32_t loc, const glm::vec4& value) const {
    if (loc >= 0) glUniform4fv(loc, 1, glm::value_ptr(value));
}

void Shader::SetMat4(int32_t loc, const glm::mat4& value) const {
    if (loc >= 0) glUniformMatrix4fv(loc, 1, GL_FALSE, glm::value_ptr(value));
}

} // namespace fps::renderer
