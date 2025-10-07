#pragma once

#include <glad/glad.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <memory>
#include <stdexcept>

namespace globe
{

// RAII wrapper for OpenGL buffer
class GLBuffer
{
private:
    GLuint id_ = 0;

public:
    GLBuffer() { glGenBuffers(1, &id_); }
    ~GLBuffer() { if (id_) glDeleteBuffers(1, &id_); }

    // Move only
    GLBuffer(GLBuffer&& other) noexcept : id_(other.id_) { other.id_ = 0; }
    GLBuffer& operator=(GLBuffer&& other) noexcept {
        if (this != &other)
        {
            if (id_) glDeleteBuffers(1, &id_);
            id_ = other.id_;
            other.id_ = 0;
        }
        return *this;
    }

    // No copy
    GLBuffer(const GLBuffer&) = delete;
    GLBuffer& operator=(const GLBuffer&) = delete;

    GLuint id() const { return id_; }
    void bind(GLenum target) const { glBindBuffer(target, id_); }

    void data(GLenum target, GLsizeiptr size, const void* data, GLenum usage) const {
        bind(target);
        glBufferData(target, size, data, usage);
    }
};

// RAII wrapper for OpenGL VAO
class GLVertexArray
{
private:
    GLuint id_ = 0;

public:
    GLVertexArray() { glGenVertexArrays(1, &id_); }
    ~GLVertexArray() { if (id_) glDeleteVertexArrays(1, &id_); }

    // Move only
    GLVertexArray(GLVertexArray&& other) noexcept : id_(other.id_) { other.id_ = 0; }
    GLVertexArray& operator=(GLVertexArray&& other) noexcept {
        if (this != &other)
        {
            if (id_) glDeleteVertexArrays(1, &id_);
            id_ = other.id_;
            other.id_ = 0;
        }
        return *this;
    }

    // No copy
    GLVertexArray(const GLVertexArray&) = delete;
    GLVertexArray& operator=(const GLVertexArray&) = delete;

    GLuint id() const { return id_; }
    void bind() const { glBindVertexArray(id_); }
    void unbind() const { glBindVertexArray(0); }
};

// RAII wrapper for OpenGL texture
class GLTexture
{
private:
    GLuint id_ = 0;

public:
    GLTexture() { glGenTextures(1, &id_); }
    ~GLTexture() { if (id_) glDeleteTextures(1, &id_); }

    // Move only
    GLTexture(GLTexture&& other) noexcept : id_(other.id_) { other.id_ = 0; }
    GLTexture& operator=(GLTexture&& other) noexcept {
        if (this != &other)
        {
            if (id_) glDeleteTextures(1, &id_);
            id_ = other.id_;
            other.id_ = 0;
        }
        return *this;
    }

    // No copy
    GLTexture(const GLTexture&) = delete;
    GLTexture& operator=(const GLTexture&) = delete;

    GLuint id() const { return id_; }
    void bind(GLenum target = GL_TEXTURE_2D) const { glBindTexture(target, id_); }

    void setParameter(GLenum target, GLenum pname, GLint param) const {
        bind(target);
        glTexParameteri(target, pname, param);
    }

    void upload2D(GLint level, GLint internalFormat, GLsizei width, GLsizei height,
                  GLenum format, GLenum type, const void* data) const {
        bind(GL_TEXTURE_2D);
        glTexImage2D(GL_TEXTURE_2D, level, internalFormat, width, height,
                     0, format, type, data);
    }

    void generateMipmap(GLenum target = GL_TEXTURE_2D) const {
        bind(target);
        glGenerateMipmap(target);
    }
};

// RAII wrapper for shader program
class GLShaderProgram
{
private:
    GLuint id_ = 0;

    static GLuint compileShader(GLenum type, const char* source) {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);

        GLint success;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success)
        {
            char infoLog[512];
            glGetShaderInfoLog(shader, 512, nullptr, infoLog);
            glDeleteShader(shader);
            throw std::runtime_error(std::string("Shader compilation failed: ") + infoLog);
        }
        return shader;
    }

public:
    GLShaderProgram(const char* vertexSource, const char* fragmentSource) {
        GLuint vertexShader = compileShader(GL_VERTEX_SHADER, vertexSource);
        GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragmentSource);

        id_ = glCreateProgram();
        glAttachShader(id_, vertexShader);
        glAttachShader(id_, fragmentShader);
        glLinkProgram(id_);

        GLint success;
        glGetProgramiv(id_, GL_LINK_STATUS, &success);
        if (!success)
        {
            char infoLog[512];
            glGetProgramInfoLog(id_, 512, nullptr, infoLog);
            glDeleteProgram(id_);
            glDeleteShader(vertexShader);
            glDeleteShader(fragmentShader);
            throw std::runtime_error(std::string("Program linking failed: ") + infoLog);
        }

        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
    }

    ~GLShaderProgram() { if (id_) glDeleteProgram(id_); }

    // Move only
    GLShaderProgram(GLShaderProgram&& other) noexcept : id_(other.id_) { other.id_ = 0; }
    GLShaderProgram& operator=(GLShaderProgram&& other) noexcept {
        if (this != &other)
        {
            if (id_) glDeleteProgram(id_);
            id_ = other.id_;
            other.id_ = 0;
        }
        return *this;
    }

    // No copy
    GLShaderProgram(const GLShaderProgram&) = delete;
    GLShaderProgram& operator=(const GLShaderProgram&) = delete;

    GLuint id() const { return id_; }
    void use() const { glUseProgram(id_); }

    GLint getUniformLocation(const char* name) const {
        return glGetUniformLocation(id_, name);
    }

    void setUniform(const char* name, const glm::mat4& matrix) const {
        glUniformMatrix4fv(getUniformLocation(name), 1, GL_FALSE, glm::value_ptr(matrix));
    }

    void setUniform(const char* name, const glm::vec3& vec) const {
        glUniform3fv(getUniformLocation(name), 1, glm::value_ptr(vec));
    }

    void setUniform(const char* name, float value) const {
        glUniform1f(getUniformLocation(name), value);
    }

    void setUniform(const char* name, int value) const {
        glUniform1i(getUniformLocation(name), value);
    }
};

} // namespace globe