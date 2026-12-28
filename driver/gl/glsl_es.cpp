#include "glsl_es.hpp"

#include <cctype>
#include <cstring>
#include <sstream>
#include <string>

namespace pntgl {

namespace {

bool is_ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool starts_with_word(const std::string& s, size_t pos, const char* word) {
    const size_t len = std::strlen(word);
    if (pos + len > s.size()) return false;
    if (s.compare(pos, len, word) != 0) return false;
    if (pos + len < s.size() && is_ident_char(s[pos + len])) return false;
    return true;
}

bool contains_word(const std::string& s, const char* word) {
    const size_t len = std::strlen(word);
    size_t pos = 0;
    while ((pos = s.find(word, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || !is_ident_char(s[pos - 1]);
        const bool right_ok = (pos + len == s.size()) || !is_ident_char(s[pos + len]);
        if (left_ok && right_ok) return true;
        pos += len;
    }
    return false;
}

// Replaces standalone identifier tokens outside `//` and `/* ... */` comments.
std::string replace_token_code_only(const std::string& src, const char* from, const char* to) {
    const size_t flen = std::strlen(from);
    std::string out;
    out.reserve(src.size());
    bool in_block = false;
    size_t i = 0;
    while (i < src.size()) {
        if (in_block) {
            if (i + 1 < src.size() && src[i] == '*' && src[i + 1] == '/') {
                out.append("*/");
                i += 2;
                in_block = false;
            } else {
                out.push_back(src[i++]);
            }
            continue;
        }
        if (i + 1 < src.size() && src[i] == '/' && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') out.push_back(src[i++]);
            continue;
        }
        if (i + 1 < src.size() && src[i] == '/' && src[i + 1] == '*') {
            out.append("/*");
            i += 2;
            in_block = true;
            continue;
        }
        const bool left_ok = (i == 0) || !is_ident_char(src[i - 1]);
        if (left_ok && starts_with_word(src, i, from)) {
            out.append(to);
            i += flen;
        } else {
            out.push_back(src[i++]);
        }
    }
    return out;
}

// Strips `binding = N` from `layout(...)` qualifiers because GLSL ES 3.00 does not
// support explicit binding qualifiers (added in ES 3.10). Other qualifiers such as
// `location = N` and `std140` are preserved.
std::string strip_layout_binding(const std::string& line) {
    std::string out;
    out.reserve(line.size());
    size_t i = 0;
    while (i < line.size()) {
        const bool left_ok = (i == 0) || !is_ident_char(line[i - 1]);
        if (left_ok && starts_with_word(line, i, "layout")) {
            size_t p = i + 6;
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
            if (p < line.size() && line[p] == '(') {
                const size_t close = line.find(')', p + 1);
                if (close != std::string::npos) {
                    const std::string inside = line.substr(p + 1, close - p - 1);
                    std::string kept;
                    size_t item_start = 0;
                    while (item_start <= inside.size()) {
                        const size_t comma = inside.find(',', item_start);
                        const size_t item_end = (comma == std::string::npos) ? inside.size() : comma;
                        size_t a = item_start;
                        size_t b = item_end;
                        while (a < b && std::isspace(static_cast<unsigned char>(inside[a]))) ++a;
                        while (b > a && std::isspace(static_cast<unsigned char>(inside[b - 1]))) --b;
                        const std::string item = inside.substr(a, b - a);
                        if (!item.empty() && !starts_with_word(item, 0, "binding")) {
                            if (!kept.empty()) kept += ", ";
                            kept += item;
                        }
                        if (comma == std::string::npos) break;
                        item_start = comma + 1;
                    }
                    if (!kept.empty()) {
                        out += "layout(" + kept + ")";
                    } else {
                        // Trim trailing space after removed empty layout()
                        size_t after = close + 1;
                        while (after < line.size() && (line[after] == ' ' || line[after] == '\t')) ++after;
                        i = after;
                        continue;
                    }
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(line[i++]);
    }
    return out;
}

bool is_desktop_only_extension(const std::string& line, size_t first) {
    if (!starts_with_word(line, first, "#extension")) return false;
    static const char* const kDesktopExts[] = {
        "GL_ARB_explicit_attrib_location",
        "GL_ARB_separate_shader_objects",
        "GL_ARB_shading_language_420pack",
        "GL_ARB_uniform_buffer_object",
        "GL_ARB_texture_storage",
    };
    for (const char* ext : kDesktopExts) {
        if (contains_word(line, ext)) return true;
    }
    return false;
}

}  // namespace

std::string translate_glsl_to_es3(const std::string& src, bool is_fragment) {
    if (src.empty()) return src;

    std::istringstream in(src);
    std::string line;
    int version = 0;
    bool is_es = false;
    bool has_version = false;
    bool has_precision_float = false;
    bool has_precision_int = false;
    bool has_precision_sampler2d = false;
    bool uses_frag_color = false;
    bool uses_frag_data = false;
    std::string header_prefix;
    std::string body;

    bool seen_non_empty = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t first = 0;
        while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;

        if (!has_version && !seen_non_empty && first < line.size() && line[first] == '#') {
            if (starts_with_word(line, first, "#version")) {
                has_version = true;
                size_t p = first + 8;
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                while (p < line.size() && std::isdigit(static_cast<unsigned char>(line[p]))) {
                    version = version * 10 + (line[p] - '0');
                    ++p;
                }
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                if (starts_with_word(line, p, "es")) is_es = true;
                // Already ES 3.x: keep source untouched.
                if (is_es && version >= 300) return src;
                seen_non_empty = true;
                continue;
            }
        }
        if (first < line.size() && line.compare(first, 2, "//") != 0) {
            seen_non_empty = true;
        }
        if (is_desktop_only_extension(line, first)) {
            // Comment out instead of deleting so compiler error line numbers remain aligned.
            body += "// ";
            body += line;
            body.push_back('\n');
            continue;
        }
        if (starts_with_word(line, first, "precision")) {
            if (contains_word(line, "float")) has_precision_float = true;
            if (contains_word(line, "int")) has_precision_int = true;
            if (contains_word(line, "sampler2D")) has_precision_sampler2d = true;
        }
        if (is_fragment) {
            if (contains_word(line, "gl_FragColor")) uses_frag_color = true;
            if (contains_word(line, "gl_FragData")) uses_frag_data = true;
        }

        if (!has_version && !seen_non_empty) {
            header_prefix += line;
            header_prefix.push_back('\n');
        } else {
            body += strip_layout_binding(line);
            body.push_back('\n');
        }
    }

    // Desktop-only interpolation qualifier unsupported in GLSL ES 3.00.
    body = replace_token_code_only(body, "noperspective", "");

    // Legacy GLSL 1.10 / 1.20 qualifiers and sampling builtins.
    if (version == 0 || version < 130) {
        if (!is_fragment) {
            body = replace_token_code_only(body, "attribute", "in");
            body = replace_token_code_only(body, "varying", "out");
        } else {
            body = replace_token_code_only(body, "varying", "in");
        }
        body = replace_token_code_only(body, "texture2D", "texture");
        body = replace_token_code_only(body, "texture2DProj", "textureProj");
        body = replace_token_code_only(body, "texture2DLod", "textureLod");
        body = replace_token_code_only(body, "textureCube", "texture");
        body = replace_token_code_only(body, "texture3D", "texture");
    }

    if (is_fragment && (uses_frag_color || uses_frag_data)) {
        body = replace_token_code_only(body, "gl_FragColor", "pnt_FragColor");
        // Map legacy gl_FragData[0] to pnt_FragColor.
        size_t pos = 0;
        while ((pos = body.find("gl_FragData[0]", pos)) != std::string::npos) {
            body.replace(pos, 14, "pnt_FragColor");
            pos += 13;
        }
    }

    std::string out = header_prefix;
    out += "#version 300 es\n";
    if (is_fragment) {
        if (!has_precision_float) out += "precision highp float;\n";
        if (!has_precision_int) out += "precision highp int;\n";
        if (!has_precision_sampler2d && contains_word(body, "sampler2D")) {
            out += "precision highp sampler2D;\n";
        }
        if (uses_frag_color || uses_frag_data) {
            out += "out vec4 pnt_FragColor;\n";
        }
    }
    out += body;
    return out;
}

}  // namespace pntgl
