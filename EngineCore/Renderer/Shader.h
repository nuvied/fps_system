#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>

namespace fps::renderer {

class Shader {
public:
    Shader() = default;
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    // Compiles cross-platform GLSL body (header #version 330 core / #version 300 es added automatically)
    bool Compile(const char* vertexBody, const char* fragmentBody);
    void Destroy();

    void Bind() const;
    [[nodiscard]] int32_t GetUniformLocation(const char* name) const;
    void BindUniformBlock(const char* blockName, uint32_t bindingPoint) const;

    void SetInt(int32_t loc, int value) const;
    void SetFloat(int32_t loc, float value) const;
    void SetVec3(int32_t loc, const glm::vec3& value) const;
    void SetVec4(int32_t loc, const glm::vec4& value) const;
    void SetMat4(int32_t loc, const glm::mat4& value) const;

    [[nodiscard]] bool IsValid() const { return m_program != 0; }

private:
    uint32_t m_program = 0;
};

} // namespace fps::renderer
