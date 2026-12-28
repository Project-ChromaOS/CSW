// pntgl: Android-side OpenGL ES 3.x probe and triangle self-test daemon.
// First step toward OpenGL 3+ for Windows programs (mGBA, Teeworlds, etc.):
// verifies hardware-accelerated EGL + GLES 3.x directly on the phone's GPU
// before adding the Windows ICD / GLSL translation layer.
//
// Usage:
//   pntgl --probe      prints vendor, renderer, version, glsl, ok
//   pntgl --triangle   renders a 64x64 offscreen red triangle and verifies pixels
#include "glsl_es.hpp"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr int kSize = 64;

struct EglContext {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;

    ~EglContext() {
        if (display != EGL_NO_DISPLAY) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
            eglTerminate(display);
        }
    }

    bool init(int width, int height) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display == EGL_NO_DISPLAY) {
            std::puts("no: eglGetDisplay failed");
            return false;
        }
        EGLint major = 0, minor = 0;
        if (!eglInitialize(display, &major, &minor)) {
            std::puts("no: eglInitialize failed");
            return false;
        }
        if (!eglBindAPI(EGL_OPENGL_ES_API)) {
            std::puts("no: eglBindAPI(GLES) failed");
            return false;
        }

        const EGLint cfg_attr[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8,
            EGL_NONE,
        };
        EGLConfig cfg = nullptr;
        EGLint num = 0;
        if (!eglChooseConfig(display, cfg_attr, &cfg, 1, &num) || num < 1) {
            std::puts("no: no EGL OpenGL ES 3 config");
            return false;
        }

        const EGLint pbuf_attr[] = {
            EGL_WIDTH, width,
            EGL_HEIGHT, height,
            EGL_NONE,
        };
        surface = eglCreatePbufferSurface(display, cfg, pbuf_attr);
        if (surface == EGL_NO_SURFACE) {
            std::puts("no: eglCreatePbufferSurface failed");
            return false;
        }

        const EGLint ctx_attr[] = {
            EGL_CONTEXT_CLIENT_VERSION, 3,
            EGL_NONE,
        };
        context = eglCreateContext(display, cfg, EGL_NO_CONTEXT, ctx_attr);
        if (context == EGL_NO_CONTEXT) {
            std::puts("no: eglCreateContext(ES3) failed");
            return false;
        }

        if (!eglMakeCurrent(display, surface, surface, context)) {
            std::puts("no: eglMakeCurrent failed");
            return false;
        }
        return true;
    }
};

GLuint compile_shader(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    if (!sh) return 0;
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
        std::printf("no: shader compile failed: %s\n", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

int run_probe(EglContext& egl) {
    if (!egl.init(1, 1)) return 1;
    const auto str = [](GLenum e) {
        const GLubyte* s = glGetString(e);
        return s ? reinterpret_cast<const char*>(s) : "unknown";
    };
    GLint major = 0, minor = 0, max_tex = 0, max_ubo = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &max_ubo);
    std::printf("vendor %s\nrenderer %s\nversion %s\nglsl %s\ngles %d.%d\nmax_texture %d\nmax_ubo %d\nok\n",
                str(GL_VENDOR), str(GL_RENDERER), str(GL_VERSION), str(GL_SHADING_LANGUAGE_VERSION),
                major, minor, max_tex, max_ubo);
    return 0;
}

int run_triangle(EglContext& egl) {
    if (!egl.init(kSize, kSize)) return 1;
    const GLubyte* renderer = glGetString(GL_RENDERER);
    std::printf("gpu %s\n", renderer ? reinterpret_cast<const char*>(renderer) : "unknown");

    // Author as desktop OpenGL 3.3 Core and translate to GLSL ES 3.00 to test the full path.
    static const char* kVertSrc =
        "#version 330 core\n"
        "void main() {\n"
        "    vec2 p = vec2(0.0, 0.6);\n"
        "    if (gl_VertexID == 0) p = vec2(-0.6, -0.6);\n"
        "    else if (gl_VertexID == 1) p = vec2(0.6, -0.6);\n"
        "    gl_Position = vec4(p, 0.0, 1.0);\n"
        "}\n";
    static const char* kFragSrc =
        "#version 330 core\n"
        "out vec4 outColor;\n"
        "void main() {\n"
        "    outColor = vec4(1.0, 0.0, 0.0, 1.0);\n"
        "}\n";

    const std::string vs_es = pntgl::translate_glsl_to_es3(kVertSrc, false);
    const std::string fs_es = pntgl::translate_glsl_to_es3(kFragSrc, true);
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_es.c_str());
    GLuint fs = vs ? compile_shader(GL_FRAGMENT_SHADER, fs_es.c_str()) : 0;
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 1;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512] = {};
        glGetProgramInfoLog(prog, sizeof(log) - 1, nullptr, log);
        std::printf("no: program link failed: %s\n", log);
        glDeleteProgram(prog);
        return 1;
    }

    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);

    glViewport(0, 0, kSize, kSize);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(prog);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glFinish();

    std::vector<uint8_t> pixels(static_cast<size_t>(kSize) * kSize * 4, 0);
    glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    glBindVertexArray(0);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(prog);

    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        std::printf("no: GL error 0x%x\n", static_cast<unsigned>(err));
        return 1;
    }

    const size_t center_off = (static_cast<size_t>(kSize / 2) * kSize + (kSize / 2)) * 4;
    const uint8_t cr = pixels[center_off], cg = pixels[center_off + 1], cb = pixels[center_off + 2];
    const uint8_t br = pixels[0], bg = pixels[1], bb = pixels[2];
    std::printf("center %u,%u,%u\ncorner %u,%u,%u\n", cr, cg, cb, br, bg, bb);

    const bool center_red = cr > 200 && cg < 50 && cb < 50;
    const bool corner_black = br < 50 && bg < 50 && bb < 50;
    if (center_red && corner_black) {
        std::puts("triangle ok");
        return 0;
    }
    std::puts("no: unexpected triangle pixels");
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    EglContext egl;
    if (argc > 1 && std::strcmp(argv[1], "--triangle") == 0) {
        return run_triangle(egl);
    }
    return run_probe(egl);
}
