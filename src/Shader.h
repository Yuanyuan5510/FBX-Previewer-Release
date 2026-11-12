#pragma once
#include "GL.h"
#include <string>

// Compiles and links a vertex + fragment shader program.
// Returns 0 on failure and fills `log` with the compiler/linker output.
GLuint createProgram(const char* vertexSrc, const char* fragmentSrc, std::string& log);
