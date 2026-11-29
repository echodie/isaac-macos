#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLES3/gl3.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "gl.h"
#include "win32.h"

// the game draws through libepoxy with these 74 functions: desktop gl 2/3 done on gles 3,
// client-side arrays in guest memory. we report desktop gl 3.0, which these make true
#define HOST_FUNCTIONS(X) \
    X(glActiveTexture, PFNGLACTIVETEXTUREPROC) \
    X(glAttachShader, PFNGLATTACHSHADERPROC) \
    X(glBindFramebuffer, PFNGLBINDFRAMEBUFFERPROC) \
    X(glBindRenderbuffer, PFNGLBINDRENDERBUFFERPROC) \
    X(glBindTexture, PFNGLBINDTEXTUREPROC) \
    X(glBlendEquation, PFNGLBLENDEQUATIONPROC) \
    X(glBlendFuncSeparate, PFNGLBLENDFUNCSEPARATEPROC) \
    X(glCheckFramebufferStatus, PFNGLCHECKFRAMEBUFFERSTATUSPROC) \
    X(glClear, PFNGLCLEARPROC) \
    X(glClearColor, PFNGLCLEARCOLORPROC) \
    X(glCompileShader, PFNGLCOMPILESHADERPROC) \
    X(glCreateProgram, PFNGLCREATEPROGRAMPROC) \
    X(glCreateShader, PFNGLCREATESHADERPROC) \
    X(glCullFace, PFNGLCULLFACEPROC) \
    X(glDeleteFramebuffers, PFNGLDELETEFRAMEBUFFERSPROC) \
    X(glDeleteProgram, PFNGLDELETEPROGRAMPROC) \
    X(glDeleteRenderbuffers, PFNGLDELETERENDERBUFFERSPROC) \
    X(glDeleteShader, PFNGLDELETESHADERPROC) \
    X(glDeleteTextures, PFNGLDELETETEXTURESPROC) \
    X(glDepthFunc, PFNGLDEPTHFUNCPROC) \
    X(glDisable, PFNGLDISABLEPROC) \
    X(glDisableVertexAttribArray, PFNGLDISABLEVERTEXATTRIBARRAYPROC) \
    X(glDrawElements, PFNGLDRAWELEMENTSPROC) \
    X(glEnable, PFNGLENABLEPROC) \
    X(glEnableVertexAttribArray, PFNGLENABLEVERTEXATTRIBARRAYPROC) \
    X(glFramebufferRenderbuffer, PFNGLFRAMEBUFFERRENDERBUFFERPROC) \
    X(glFramebufferTexture2D, PFNGLFRAMEBUFFERTEXTURE2DPROC) \
    X(glGenFramebuffers, PFNGLGENFRAMEBUFFERSPROC) \
    X(glGenRenderbuffers, PFNGLGENRENDERBUFFERSPROC) \
    X(glGenTextures, PFNGLGENTEXTURESPROC) \
    X(glGetAttribLocation, PFNGLGETATTRIBLOCATIONPROC) \
    X(glGetIntegerv, PFNGLGETINTEGERVPROC) \
    X(glGetProgramInfoLog, PFNGLGETPROGRAMINFOLOGPROC) \
    X(glGetProgramiv, PFNGLGETPROGRAMIVPROC) \
    X(glGetRenderbufferParameteriv, PFNGLGETRENDERBUFFERPARAMETERIVPROC) \
    X(glGetShaderInfoLog, PFNGLGETSHADERINFOLOGPROC) \
    X(glGetShaderiv, PFNGLGETSHADERIVPROC) \
    X(glGetString, PFNGLGETSTRINGPROC) \
    X(glGetUniformLocation, PFNGLGETUNIFORMLOCATIONPROC) \
    X(glLinkProgram, PFNGLLINKPROGRAMPROC) \
    X(glReadPixels, PFNGLREADPIXELSPROC) \
    X(glRenderbufferStorage, PFNGLRENDERBUFFERSTORAGEPROC) \
    X(glShaderSource, PFNGLSHADERSOURCEPROC) \
    X(glTexImage2D, PFNGLTEXIMAGE2DPROC) \
    X(glTexParameteri, PFNGLTEXPARAMETERIPROC) \
    X(glTexSubImage2D, PFNGLTEXSUBIMAGE2DPROC) \
    X(glUniform1fv, PFNGLUNIFORM1FVPROC) \
    X(glUniform1i, PFNGLUNIFORM1IPROC) \
    X(glUniform1iv, PFNGLUNIFORM1IVPROC) \
    X(glUniform1uiv, PFNGLUNIFORM1UIVPROC) \
    X(glUniform2fv, PFNGLUNIFORM2FVPROC) \
    X(glUniform2iv, PFNGLUNIFORM2IVPROC) \
    X(glUniform2uiv, PFNGLUNIFORM2UIVPROC) \
    X(glUniform3fv, PFNGLUNIFORM3FVPROC) \
    X(glUniform3iv, PFNGLUNIFORM3IVPROC) \
    X(glUniform3uiv, PFNGLUNIFORM3UIVPROC) \
    X(glUniform4fv, PFNGLUNIFORM4FVPROC) \
    X(glUniform4iv, PFNGLUNIFORM4IVPROC) \
    X(glUniform4uiv, PFNGLUNIFORM4UIVPROC) \
    X(glUniformMatrix2fv, PFNGLUNIFORMMATRIX2FVPROC) \
    X(glUniformMatrix2x3fv, PFNGLUNIFORMMATRIX2X3FVPROC) \
    X(glUniformMatrix2x4fv, PFNGLUNIFORMMATRIX2X4FVPROC) \
    X(glUniformMatrix3fv, PFNGLUNIFORMMATRIX3FVPROC) \
    X(glUniformMatrix3x2fv, PFNGLUNIFORMMATRIX3X2FVPROC) \
    X(glUniformMatrix3x4fv, PFNGLUNIFORMMATRIX3X4FVPROC) \
    X(glUniformMatrix4fv, PFNGLUNIFORMMATRIX4FVPROC) \
    X(glUniformMatrix4x2fv, PFNGLUNIFORMMATRIX4X2FVPROC) \
    X(glUniformMatrix4x3fv, PFNGLUNIFORMMATRIX4X3FVPROC) \
    X(glUseProgram, PFNGLUSEPROGRAMPROC) \
    X(glVertexAttribPointer, PFNGLVERTEXATTRIBPOINTERPROC) \
    X(glViewport, PFNGLVIEWPORTPROC)

#define DECLARE(name, type) static type host_##name;
HOST_FUNCTIONS(DECLARE)
static PFNGLCLEARDEPTHFPROC host_glClearDepthf;

// es 3 never clamps float colours and has fbos and textures of any size
static const char *const EXTENSIONS[] = {
    "GL_ARB_color_buffer_float",
    "GL_ARB_framebuffer_object",
    "GL_ARB_texture_non_power_of_two",
};

enum { CLAMP = 0x2900, GENERATE_MIPMAP = 0x8191, DESKTOP_DEPTH_COMPONENT = 0x1902 };

#define A(i) arg(c, i)

static void *P(const Cpu *c, int i) { return arg(c, i) ? (void *)GUEST(arg(c, i)) : 0; }
static GLfloat F(const Cpu *c, int i) { return f32_bits(arg(c, i)); }

#define CALL1(name) \
    static void g_##name(Cpu *c) \
    { \
        host_##name(A(0)); \
        stdcall_return(c, 0, 1); \
    }

#define CALL2(name) \
    static void g_##name(Cpu *c) \
    { \
        host_##name(A(0), A(1)); \
        stdcall_return(c, 0, 2); \
    }

#define OBJECTS(name) \
    static void g_##name(Cpu *c) \
    { \
        host_##name((GLsizei)A(0), P(c, 1)); \
        stdcall_return(c, 0, 2); \
    }

#define UNIFORM_VECTOR(name) \
    static void g_##name(Cpu *c) \
    { \
        host_##name((GLint)A(0), (GLsizei)A(1), P(c, 2)); \
        stdcall_return(c, 0, 3); \
    }

#define UNIFORM_MATRIX(name) \
    static void g_##name(Cpu *c) \
    { \
        host_##name((GLint)A(0), (GLsizei)A(1), (GLboolean)A(2), P(c, 3)); \
        stdcall_return(c, 0, 4); \
    }

CALL1(glActiveTexture)
CALL2(glAttachShader)
CALL2(glBindFramebuffer)
CALL2(glBindRenderbuffer)
CALL2(glBindTexture)
CALL1(glBlendEquation)
CALL1(glClear)
CALL1(glCompileShader)
CALL1(glCullFace)
CALL1(glDeleteProgram)
CALL1(glDeleteShader)
CALL1(glDepthFunc)
CALL1(glDisableVertexAttribArray)
CALL1(glEnableVertexAttribArray)
CALL1(glLinkProgram)
CALL2(glUniform1i)
CALL1(glUseProgram)
OBJECTS(glDeleteFramebuffers)
OBJECTS(glDeleteRenderbuffers)
OBJECTS(glDeleteTextures)
OBJECTS(glGenFramebuffers)
OBJECTS(glGenRenderbuffers)
OBJECTS(glGenTextures)
UNIFORM_VECTOR(glUniform1fv)
UNIFORM_VECTOR(glUniform1iv)
UNIFORM_VECTOR(glUniform1uiv)
UNIFORM_VECTOR(glUniform2fv)
UNIFORM_VECTOR(glUniform2iv)
UNIFORM_VECTOR(glUniform2uiv)
UNIFORM_VECTOR(glUniform3fv)
UNIFORM_VECTOR(glUniform3iv)
UNIFORM_VECTOR(glUniform3uiv)
UNIFORM_VECTOR(glUniform4fv)
UNIFORM_VECTOR(glUniform4iv)
UNIFORM_VECTOR(glUniform4uiv)
UNIFORM_MATRIX(glUniformMatrix2fv)
UNIFORM_MATRIX(glUniformMatrix2x3fv)
UNIFORM_MATRIX(glUniformMatrix2x4fv)
UNIFORM_MATRIX(glUniformMatrix3fv)
UNIFORM_MATRIX(glUniformMatrix3x2fv)
UNIFORM_MATRIX(glUniformMatrix3x4fv)
UNIFORM_MATRIX(glUniformMatrix4fv)
UNIFORM_MATRIX(glUniformMatrix4x2fv)
UNIFORM_MATRIX(glUniformMatrix4x3fv)

static void g_glBlendFuncSeparate(Cpu *c)
{
    host_glBlendFuncSeparate(A(0), A(1), A(2), A(3));
    stdcall_return(c, 0, 4);
}

static void g_glCheckFramebufferStatus(Cpu *c) { stdcall_return(c, host_glCheckFramebufferStatus(A(0)), 1); }

// es 3 doesn't clamp float colours anyway
static void g_glClampColorARB(Cpu *c) { stdcall_return(c, 0, 2); }

static void g_glClearColor(Cpu *c)
{
    host_glClearColor(F(c, 0), F(c, 1), F(c, 2), F(c, 3));
    stdcall_return(c, 0, 4);
}

static void g_glClearDepth(Cpu *c)
{
    host_glClearDepthf((GLfloat)f64_bits((uint64_t)A(1) << 32 | A(0)));
    stdcall_return(c, 0, 2);
}

static void g_glCreateProgram(Cpu *c) { stdcall_return(c, host_glCreateProgram(), 0); }
static void g_glCreateShader(Cpu *c) { stdcall_return(c, host_glCreateShader(A(0)), 1); }

// fixed-function caps do nothing with shaders, and es has none of them
static bool es_capability(GLenum capability)
{
    switch (capability) {
    case GL_BLEND:
    case GL_CULL_FACE:
    case GL_DEPTH_TEST:
    case GL_DITHER:
    case GL_POLYGON_OFFSET_FILL:
    case GL_PRIMITIVE_RESTART_FIXED_INDEX:
    case GL_RASTERIZER_DISCARD:
    case GL_SAMPLE_ALPHA_TO_COVERAGE:
    case GL_SAMPLE_COVERAGE:
    case GL_SCISSOR_TEST:
    case GL_STENCIL_TEST:
        return true;
    default:
        return false;
    }
}

static void g_glEnable(Cpu *c)
{
    if (es_capability(A(0)))
        host_glEnable(A(0));
    stdcall_return(c, 0, 1);
}

static void g_glDisable(Cpu *c)
{
    if (es_capability(A(0)))
        host_glDisable(A(0));
    stdcall_return(c, 0, 1);
}

static void g_glDrawElements(Cpu *c)
{
    if (A(0) > GL_TRIANGLE_FAN)
        rt_fatal("glDrawElements with mode 0x%x has no OpenGL ES equivalent", A(0));

    host_glDrawElements(A(0), (GLsizei)A(1), A(2), P(c, 3));
    stdcall_return(c, 0, 4);
}

static void g_glFramebufferRenderbuffer(Cpu *c)
{
    host_glFramebufferRenderbuffer(A(0), A(1), A(2), A(3));
    stdcall_return(c, 0, 4);
}

static void g_glFramebufferTexture2D(Cpu *c)
{
    host_glFramebufferTexture2D(A(0), A(1), A(2), A(3), (GLint)A(4));
    stdcall_return(c, 0, 5);
}

static void g_glGetAttribLocation(Cpu *c) { stdcall_return(c, (uint32_t)host_glGetAttribLocation(A(0), P(c, 1)), 2); }

static void g_glGetIntegerv(Cpu *c)
{
    GLint *value = P(c, 1);

    switch (A(0)) {
    case GL_NUM_EXTENSIONS:
        *value = sizeof EXTENSIONS / sizeof *EXTENSIONS;
        break;
    case GL_MAJOR_VERSION:
        *value = 3;
        break;
    case GL_MINOR_VERSION:
        *value = 0;
        break;
    default:
        host_glGetIntegerv(A(0), value);
    }

    stdcall_return(c, 0, 2);
}

static void g_glGetProgramInfoLog(Cpu *c)
{
    host_glGetProgramInfoLog(A(0), (GLsizei)A(1), P(c, 2), P(c, 3));
    stdcall_return(c, 0, 4);
}

static void g_glGetProgramiv(Cpu *c)
{
    host_glGetProgramiv(A(0), A(1), P(c, 2));
    stdcall_return(c, 0, 3);
}

static void g_glGetRenderbufferParameteriv(Cpu *c)
{
    host_glGetRenderbufferParameteriv(A(0), A(1), P(c, 2));
    stdcall_return(c, 0, 3);
}

static void g_glGetShaderInfoLog(Cpu *c)
{
    host_glGetShaderInfoLog(A(0), (GLsizei)A(1), P(c, 2), P(c, 3));
    stdcall_return(c, 0, 4);
}

static void g_glGetShaderiv(Cpu *c)
{
    host_glGetShaderiv(A(0), A(1), P(c, 2));
    stdcall_return(c, 0, 3);
}

// strings go to guest memory once; the version is desktop 3.0 plus what angle reports
static uint32_t guest_string(const char *text)
{
    static struct {
        char *text;
        uint32_t copy;
    } strings[16];

    for (size_t i = 0; i < 16; i++) {
        if (strings[i].text && !strcmp(strings[i].text, text))
            return strings[i].copy;

        if (!strings[i].text) {
            strings[i].text = strdup(text);
            strings[i].copy = rt_strdup(text);
            return strings[i].copy;
        }
    }

    return rt_strdup(text);
}

static void g_glGetString(Cpu *c)
{
    char text[512];

    switch (A(0)) {
    case GL_VERSION:
        snprintf(text, sizeof text, "3.0 (%s)", host_glGetString(GL_VERSION));
        break;
    case GL_SHADING_LANGUAGE_VERSION:
        snprintf(text, sizeof text, "1.30");
        break;
    case GL_EXTENSIONS: {
        size_t length = 0;
        text[0] = 0;
        for (size_t i = 0; i < sizeof EXTENSIONS / sizeof *EXTENSIONS; i++)
            length += (size_t)snprintf(text + length, sizeof text - length, "%s%s", i ? " " : "", EXTENSIONS[i]);
        break;
    }
    default: {
        const GLubyte *host = host_glGetString(A(0));
        if (!host) {
            stdcall_return(c, 0, 1);
            return;
        }
        snprintf(text, sizeof text, "%s", host);
    }
    }

    stdcall_return(c, guest_string(text), 1);
}

static void g_glGetStringi(Cpu *c)
{
    uint32_t index = A(1);
    bool known = A(0) == GL_EXTENSIONS && index < sizeof EXTENSIONS / sizeof *EXTENSIONS;
    stdcall_return(c, known ? guest_string(EXTENSIONS[index]) : 0, 2);
}

static void g_glGetUniformLocation(Cpu *c) { stdcall_return(c, (uint32_t)host_glGetUniformLocation(A(0), P(c, 1)), 2); }

static void g_glReadPixels(Cpu *c)
{
    host_glReadPixels((GLint)A(0), (GLint)A(1), (GLsizei)A(2), (GLsizei)A(3), A(4), A(5), P(c, 6));
    stdcall_return(c, 0, 7);
}

// es 3 only takes sized renderbuffer formats
static GLenum sized_renderbuffer(GLenum format)
{
    switch (format) {
    case GL_RGBA:
        return GL_RGBA8;
    case GL_RGB:
        return GL_RGB8;
    case DESKTOP_DEPTH_COMPONENT:
        return GL_DEPTH_COMPONENT24;
    case GL_DEPTH_STENCIL:
        return GL_DEPTH24_STENCIL8;
    default:
        return format;
    }
}

static void g_glRenderbufferStorage(Cpu *c)
{
    host_glRenderbufferStorage(A(0), sized_renderbuffer(A(1)), (GLsizei)A(2), (GLsizei)A(3));
    stdcall_return(c, 0, 4);
}

// unversioned desktop glsl is glsl es 1.00 to angle, but es fragment shaders need a default float
// precision before the first declaration; desktop version lines get dropped
static void g_glShaderSource(Cpu *c)
{
    GLuint shader = A(0);
    GLsizei count = (GLsizei)A(1);
    uint32_t strings = A(2), lengths = A(3);
    GLint type = 0;
    size_t size = 0;

    for (GLsizei i = 0; i < count; i++) {
        uint32_t string = ld32(strings + 4 * (uint32_t)i);
        int32_t length = lengths ? (int32_t)ld32(lengths + 4 * (uint32_t)i) : -1;
        size += length < 0 ? strlen(text(string)) : (size_t)length;
    }

    char *source = malloc(size + 1), *at = source;

    for (GLsizei i = 0; i < count; i++) {
        uint32_t string = ld32(strings + 4 * (uint32_t)i);
        int32_t length = lengths ? (int32_t)ld32(lengths + 4 * (uint32_t)i) : -1;
        size_t bytes = length < 0 ? strlen(text(string)) : (size_t)length;
        memcpy(at, text(string), bytes);
        at += bytes;
    }
    *at = 0;

    if (!strncmp(source, "#version", 8)) {
        size_t line = strcspn(source, "\n");
        int version = atoi(source + 8);

        const char *es = strstr(source, " es");

        if (version != 100 && !(es && (size_t)(es - source) < line))
            memset(source, ' ', line);
    }

    host_glGetShaderiv(shader, GL_SHADER_TYPE, &type);
    const char *parts[3] = {source, "", ""};

    if (type == GL_FRAGMENT_SHADER && !strstr(source, "precision ")) {
        char *line = source;

        while (*line) {
            const char *start = line + strspn(line, " \t\r");
            if (*start && *start != '#' && *start != '\n' && strncmp(start, "//", 2) != 0)
                break;
            char *next = strchr(line, '\n');
            line = next ? next + 1 : line + strlen(line);
        }

        const GLint lengths[] = {(GLint)(line - source), -1, -1};
        parts[1] = "precision highp float;\n";
        parts[2] = line;
        host_glShaderSource(shader, 3, parts, lengths);
    } else {
        host_glShaderSource(shader, 1, parts, 0);
    }

    free(source);
    stdcall_return(c, 0, 4);
}

// desktop formats es 3 spells differently: component counts, unsized float formats
static GLint es_internal_format(GLint format, GLenum type)
{
    switch (format) {
    case 1:
        return GL_LUMINANCE;
    case 2:
        return GL_LUMINANCE_ALPHA;
    case 3:
        return type == GL_FLOAT ? GL_RGB32F : GL_RGB;
    case 4:
    case GL_RGBA:
        return type == GL_FLOAT ? GL_RGBA32F : type == GL_HALF_FLOAT ? GL_RGBA16F : GL_RGBA;
    case GL_RGB:
        return type == GL_FLOAT ? GL_RGB32F : type == GL_HALF_FLOAT ? GL_RGB16F : GL_RGB;
    default:
        return format;
    }
}

// desktop gl converts sub-images to the texture's format, es 3 takes only that format. the game
// streams video frames as rgb into rgba textures, so each texture keeps the format it was made in
static GLenum *g_texture_formats;
static GLuint g_texture_count;
static uint8_t *g_rgba;
static size_t g_rgba_size;

static GLuint bound_texture(void)
{
    GLint name = 0;
    host_glGetIntegerv(GL_TEXTURE_BINDING_2D, &name);
    return (GLuint)name;
}

static void g_glTexImage2D(Cpu *c)
{
    if (A(0) == GL_TEXTURE_2D) {
        GLuint name = bound_texture();

        if (name >= g_texture_count) {
            GLuint count = name + 256;
            g_texture_formats = realloc(g_texture_formats, count * sizeof *g_texture_formats);
            memset(g_texture_formats + g_texture_count, 0, (count - g_texture_count) * sizeof *g_texture_formats);
            g_texture_count = count;
        }

        g_texture_formats[name] = A(6);
    }

    host_glTexImage2D(A(0), (GLint)A(1), es_internal_format((GLint)A(2), A(7)), (GLsizei)A(3), (GLsizei)A(4),
                      (GLint)A(5), A(6), A(7), P(c, 8));
    stdcall_return(c, 0, 9);
}

// rgb rows come 4-byte aligned: the game never changes the unpack alignment
static const uint8_t *rgba_from_rgb(const uint8_t *rgb, size_t width, size_t height)
{
    size_t stride = (width * 3 + 3) & ~(size_t)3;

    if (width * height * 4 > g_rgba_size) {
        g_rgba_size = width * height * 4;
        g_rgba = realloc(g_rgba, g_rgba_size);
    }

    for (size_t y = 0; y < height; y++) {
        const uint8_t *from = rgb + y * stride;
        uint8_t *to = g_rgba + y * width * 4;

        for (size_t x = 0; x < width; x++, from += 3, to += 4)
            to[0] = from[0], to[1] = from[1], to[2] = from[2], to[3] = 255;
    }

    return g_rgba;
}

static void g_glTexParameteri(Cpu *c)
{
    GLint value = (GLint)A(2);

    if (A(1) != GENERATE_MIPMAP)
        host_glTexParameteri(A(0), A(1), value == CLAMP ? GL_CLAMP_TO_EDGE : value);

    stdcall_return(c, 0, 3);
}

static void g_glTexSubImage2D(Cpu *c)
{
    GLenum format = A(6);
    const void *pixels = P(c, 8);

    if (A(0) == GL_TEXTURE_2D && format == GL_RGB && A(7) == GL_UNSIGNED_BYTE && pixels) {
        GLuint name = bound_texture();

        if (name < g_texture_count && g_texture_formats[name] == GL_RGBA) {
            pixels = rgba_from_rgb(pixels, A(4), A(5));
            format = GL_RGBA;
        }
    }

    host_glTexSubImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLsizei)A(4), (GLsizei)A(5), format, A(7), pixels);
    stdcall_return(c, 0, 9);
}

// the game never binds a buffer, so the pointer is a client array in guest memory
static void g_glVertexAttribPointer(Cpu *c)
{
    host_glVertexAttribPointer(A(0), (GLint)A(1), A(2), (GLboolean)A(3), (GLsizei)A(4), P(c, 5));
    stdcall_return(c, 0, 6);
}

static void g_glViewport(Cpu *c)
{
    host_glViewport((GLint)A(0), (GLint)A(1), (GLsizei)A(2), (GLsizei)A(3));
    stdcall_return(c, 0, 4);
}

// the game also sets vsync straight through wgl right after glfwSwapInterval
static void g_wglSwapIntervalEXT(Cpu *c)
{
    glfwSwapInterval((int)A(0));
    stdcall_return(c, 1, 1);
}

#define ENTRY(name, type) {#name, g_##name},

static const struct {
    const char *name;
    Lifted *function;
} g_functions[] = {
    HOST_FUNCTIONS(ENTRY)
    {"glClampColorARB", g_glClampColorARB},
    {"glClearDepth", g_glClearDepth},
    {"glGetStringi", g_glGetStringi},
    {"wglSwapIntervalEXT", g_wglSwapIntervalEXT},
};

uint32_t gl_proc_address(const char *name)
{
    for (size_t i = 0; i < sizeof g_functions / sizeof *g_functions; i++)
        if (!strcmp(g_functions[i].name, name))
            return rt_token(g_functions[i].function);

    return 0;
}

// epoxy gets gl newer than 1.1 here and the older ones via GetProcAddress on opengl32, same answers
STDCALL(opengl32, wglGetProcAddress, uint32_t name) { return gl_proc_address(text(name)); }

// host gl functions come from angle's egl once a context exists
void gl_bind(GLFWwindow *window)
{
    if (host_glClear)
        return;

    GLFWwindow *previous = glfwGetCurrentContext();
    glfwMakeContextCurrent(window);

#define RESOLVE(name, type) \
    if (!(host_##name = (type)glfwGetProcAddress(#name))) \
        rt_fatal("ANGLE has no %s", #name);
    HOST_FUNCTIONS(RESOLVE)
    RESOLVE(glClearDepthf, PFNGLCLEARDEPTHFPROC)

    glfwMakeContextCurrent(previous);
}
