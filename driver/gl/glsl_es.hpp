// Minimal desktop GLSL -> GLSL ES 3.00 translator for PocketNT's OpenGL 3+ daemon.
// Translates desktop `#version` headers (110..460, core/compatibility) into `#version 300 es`,
// adds default precision qualifiers for fragment shaders when missing, and converts simple
// legacy 1.x qualifiers (`attribute`, `varying`, `gl_FragColor`).
#pragma once

#include <string>

namespace pntgl {

// Translates a GLSL shader source string for Android OpenGL ES 3.x compilation.
// Already-ES 3.x shaders are returned unchanged.
std::string translate_glsl_to_es3(const std::string& src, bool is_fragment);

}  // namespace pntgl
