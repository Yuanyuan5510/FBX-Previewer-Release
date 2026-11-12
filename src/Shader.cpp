#include "Shader.h"

namespace {

GLuint compileStage(GLenum type, const char* src, std::string& log) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint len = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        std::string msg(static_cast<size_t>(len > 1 ? len : 1), '\0');
        glGetShaderInfoLog(shader, len, nullptr, msg.data());
        log += (type == GL_VERTEX_SHADER ? "[vertex] " : "[fragment] ") + msg;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

GLuint createProgram(const char* vertexSrc, const char* fragmentSrc, std::string& log) {
    GLuint vs = compileStage(GL_VERTEX_SHADER, vertexSrc, log);
    GLuint fs = compileStage(GL_FRAGMENT_SHADER, fragmentSrc, log);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        GLint len = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &len);
        std::string msg(static_cast<size_t>(len > 1 ? len : 1), '\0');
        glGetProgramInfoLog(program, len, nullptr, msg.data());
        log += "[link] " + msg;
        glDeleteProgram(program);
        return 0;
    }
    return program;
}
