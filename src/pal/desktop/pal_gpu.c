/*
 * pal_gpu.c - PAL_Gpu_* by OpenGL 2.1 with framebuffer objects, through SDL2.
 *
 * The picture is drawn into a buffer of its own and copied to the window from there, so that a hidden
 * window (a test) gives the same one and it can be read afterwards.
 *
 * Provenance: original.
 */
#include "../common/etc1.h"
#include "../common/gpu.h"
#include "pal_video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef PAL_HAVE_SDL2
#include <SDL.h>
#include <SDL_opengl.h>

#define FUNCTIONS(F) \
    F(void, ActiveTexture, (GLenum)) \
    F(void, GenBuffers, (GLsizei, GLuint *)) F(void, BindBuffer, (GLenum, GLuint)) \
    F(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    F(GLuint, CreateShader, (GLenum)) F(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    F(void, CompileShader, (GLuint)) F(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    F(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    F(GLuint, CreateProgram, (void)) F(void, AttachShader, (GLuint, GLuint)) \
    F(void, BindAttribLocation, (GLuint, GLuint, const GLchar *)) F(void, LinkProgram, (GLuint)) \
    F(void, GetProgramiv, (GLuint, GLenum, GLint *)) F(void, UseProgram, (GLuint)) \
    F(GLint, GetUniformLocation, (GLuint, const GLchar *)) \
    F(void, Uniform1i, (GLint, GLint)) F(void, Uniform1f, (GLint, GLfloat)) \
    F(void, Uniform2f, (GLint, GLfloat, GLfloat)) F(void, Uniform3fv, (GLint, GLsizei, const GLfloat *)) \
    F(void, Uniform4fv, (GLint, GLsizei, const GLfloat *)) \
    F(void, EnableVertexAttribArray, (GLuint)) F(void, DisableVertexAttribArray, (GLuint)) \
    F(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    F(void, GenFramebuffers, (GLsizei, GLuint *)) F(void, BindFramebuffer, (GLenum, GLuint)) \
    F(void, GenRenderbuffers, (GLsizei, GLuint *)) F(void, BindRenderbuffer, (GLenum, GLuint)) \
    F(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    F(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    F(GLenum, CheckFramebufferStatus, (GLenum)) \
    F(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))
/* The old ones too, so that nothing has to be linked. */
#define BASIC(F) \
    F(void, BindTexture, (GLenum, GLuint)) F(void, GenTextures, (GLsizei, GLuint *)) \
    F(void, DeleteTextures, (GLsizei, const GLuint *)) F(void, TexParameteri, (GLenum, GLenum, GLint)) \
    F(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    F(void, PixelStorei, (GLenum, GLint)) F(GLenum, GetError, (void)) F(const GLubyte *, GetString, (GLenum)) \
    F(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) F(void, Clear, (GLbitfield)) \
    F(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) F(void, ClearDepth, (GLdouble)) \
    F(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) F(void, DepthMask, (GLboolean)) \
    F(void, DepthFunc, (GLenum)) F(void, BlendFunc, (GLenum, GLenum)) F(void, AlphaFunc, (GLenum, GLfloat)) \
    F(void, Enable, (GLenum)) F(void, Disable, (GLenum)) F(void, Color4f, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    F(void, TexEnvi, (GLenum, GLenum, GLint)) F(void, MatrixMode, (GLenum)) F(void, LoadIdentity, (void)) \
    F(void, Begin, (GLenum)) F(void, End, (void)) F(void, TexCoord2f, (GLfloat, GLfloat)) \
    F(void, Vertex2f, (GLfloat, GLfloat)) F(void, DrawElements, (GLenum, GLsizei, GLenum, const void *)) \
    F(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))
#define POINTER(ret, name, args) static ret (APIENTRY *p##name) args;
FUNCTIONS(POINTER)
BASIC(POINTER)

enum { AT_POS, AT_UV, AT_LIGHT, AT_RGBA };
enum { U_EYE, U_RIGHT, U_UP, U_FORWARD, U_SCALE, U_DEPTH, U_SHIFT, U_LIT, U_CUT, U_GREY, U_LIGHTS, U_AT, U_RGB,
       U_AMBIENT, U_TEX, U_LIG, U_GAM, UNIFORMS };
static const char *const g_uniform[UNIFORMS] = {
    "eye", "right", "up", "forward", "scale", "depth", "shift", "lit", "cut", "grey", "lights", "at", "rgb",
    "ambient", "tex", "lig", "gam" };

static struct {
    SDL_GLContext  context;
    GLuint         program, target, color, depth, vertices[2], indices, texture[PAL_GPU_TEXTURES], gamma, over;
    GLint          uniform[UNIFORMS];
    int            w, h, overW, overH;    /* of the picture's buffer and the picture over it */
    int            size[PAL_GPU_TEXTURES][2];
    pal_gpu_vertex vertex[PAL_GPU_VERTICES];
    uint16_t       index[PAL_GPU_INDICES];
    uint32_t       rgba[1024 * 1024];
    int            nvertex, nindex;
} *G;

static const char g_vertexShader[] =
    "#version 120\n"
    "attribute vec3 pos; attribute vec2 uv; attribute vec2 luv; attribute vec4 rgba;\n"
    "uniform vec3 eye, right, up, forward; uniform vec2 scale, depth, shift;\n"
    "varying vec3 where; varying vec2 vuv, vluv; varying vec4 color;\n"
    "void main() {\n"
    "  vec3 d = pos - eye; float w = dot(d, forward);\n"
    "  where = pos; vuv = uv + shift; vluv = luv; color = rgba;\n"
    "  gl_Position = vec4(dot(d, right) * scale.x, dot(d, up) * scale.y, w * depth.x + depth.y, w);\n"
    "}\n";
static const char g_pixelShader[] =
    "#version 120\n"
    "uniform sampler2D tex, lig, gam; uniform int lit, cut, grey, lights; uniform vec4 at[16];\n"
    "uniform vec3 rgb[16]; uniform float ambient;\n"
    "varying vec3 where; varying vec2 vuv, vluv; varying vec4 color;\n"
    "float curve(float c) { return texture2D(gam, vec2((c * 255.0 + 0.5) / 256.0, 0.5)).r; }\n"
    "void main() {\n"
    "  vec4 t = texture2D(tex, vuv); vec3 l = color.rgb;\n"
    "  if (cut != 0 && t.a < 0.5) discard;\n"
    "  if (lit != 0) {\n"
    "    if (grey != 0) l *= texture2D(lig, vluv).r;\n"
    "    for (int i = 0; i < 16; i++) {\n"
    "      if (i >= lights) break;\n"
    "      vec3 d = where - at[i].xyz;\n"
    "      l += rgb[i] * max(0.0, 1.0 - dot(d, d) * at[i].w);\n"
    "    }\n"
    "    l = clamp(l, ambient, 1.0);\n"
    "    l = vec3(curve(l.r), curve(l.g), curve(l.b));\n"
    "  }\n"
    "  gl_FragColor = vec4(t.rgb * l, color.a);\n"
    "}\n";

static GLuint shader(GLenum kind, const char *text)
{
    GLuint s = pCreateShader(kind);
    GLint  ok = 0;
    char   log[900];

    pShaderSource(s, 1, &text, NULL);
    pCompileShader(s);
    pGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        pGetShaderInfoLog(s, sizeof log, NULL, log);
        PAL_Log(log);
        return 0u;
    }
    return s;
}

static void texture_state(int mips, unsigned flags, int nearest)
{
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    nearest ? GL_NEAREST : mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips - 1);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, flags & PAL_GPU_CLAMP_U ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, flags & PAL_GPU_CLAMP_V ? GL_CLAMP_TO_EDGE : GL_REPEAT);
}

/* The picture's own buffer, as large as the window's picture is now. */
static int target_size(void)
{
    int w, h;

    pal_video_picture_size(&w, &h);
    if (G->w == w && G->h == h)
        return 1;
    G->w = w;
    G->h = h;
    pBindFramebuffer(GL_FRAMEBUFFER, G->target);
    pBindRenderbuffer(GL_RENDERBUFFER, G->color);
    pRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    pFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, G->color);
    pBindRenderbuffer(GL_RENDERBUFFER, G->depth);
    pRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    pFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, G->depth);
    return pCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static int start(void)
{
    static const char *const attribute[] = { "pos", "uv", "luv", "rgba" };
    static const uint8_t     white[4] = { 255, 255, 255, 255 };
    GLuint                   v, f;
    GLint                    ok = 0;
    int                      i;

#define FETCH(ret, name, args) \
    if ((p##name = (ret (APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name)) == NULL && \
        (p##name = (ret (APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name "EXT")) == NULL) { \
        PAL_Log("GPU: no gl" #name); return 0; }
    FUNCTIONS(FETCH)
    BASIC(FETCH)
    if ((v = shader(GL_VERTEX_SHADER, g_vertexShader)) == 0u || (f = shader(GL_FRAGMENT_SHADER, g_pixelShader)) == 0u)
        return 0;
    G->program = pCreateProgram();
    pAttachShader(G->program, v);
    pAttachShader(G->program, f);
    for (i = 0; i < 4; i++)
        pBindAttribLocation(G->program, (GLuint)i, attribute[i]);
    pLinkProgram(G->program);
    pGetProgramiv(G->program, GL_LINK_STATUS, &ok);
    if (!ok) {
        PAL_Log("GPU: the shaders do not go together");
        return 0;
    }
    for (i = 0; i < UNIFORMS; i++)
        G->uniform[i] = pGetUniformLocation(G->program, g_uniform[i]);
    pGenBuffers(2, G->vertices);
    pGenBuffers(1, &G->indices);
    pGenFramebuffers(1, &G->target);
    pGenRenderbuffers(1, &G->color);
    pGenRenderbuffers(1, &G->depth);
    pPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    pPixelStorei(GL_PACK_ALIGNMENT, 1);
    pGenTextures(1, &G->texture[0]);
    pBindTexture(GL_TEXTURE_2D, G->texture[0]);
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    texture_state(1, 0u, 1);
    pGenTextures(1, &G->gamma);
    pGenTextures(1, &G->over);
    return target_size() && pGetError() == GL_NO_ERROR;
}

int PAL_Gpu_Open(void)
{
    char        line[200];
    SDL_Window *window;

    if (G != NULL)
        return 1;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    window = pal_video_window_for_gl(1);
    if (window == NULL)
        return 0;
    if ((G = calloc(1, sizeof *G)) == NULL) {
        (void)pal_video_window_for_gl(0);
        return 0;
    }
    G->context = SDL_GL_CreateContext(window);
    if (G->context == NULL || !start()) {
        snprintf(line, sizeof line, "GPU: cannot be used: %.150s", SDL_GetError());
        PAL_Log(line);
        PAL_Gpu_Close();
        return 0;
    }
    (void)SDL_GL_SetSwapInterval(1);
    snprintf(line, sizeof line, "GPU: %.80s, %.80s", (const char *)pGetString(GL_RENDERER),
             (const char *)pGetString(GL_VERSION));
    PAL_Log(line);
    return 1;
}

void PAL_Gpu_Close(void)
{
    if (G == NULL)
        return;
    if (G->context != NULL)
        SDL_GL_DeleteContext(G->context);
    free(G);
    G = NULL;
    (void)pal_video_window_for_gl(0);
}

int PAL_Gpu_Info(pal_gpu_info *out)
{
    if (G == NULL)
        return 0;
    out->width = G->w;                    /* of the last picture: what PAL_Gpu_ReadPixels has */
    out->height = G->h;
    out->lights = 16;
    out->bytes = 256 << 20;
    out->ms = out->hand[0] = out->hand[1] = out->hand[2] = 0.0f;
    out->depth = 0.0f;                    /* a flat screen */
    out->side = 1024;
    out->spare = 1 << 30;
    out->wide = 0;                        /* a window has as many dots as it is large */
    return 1;
}

int PAL_Gpu_Texture(int w, int h, int mips, unsigned flags)
{
    int i;

    for (i = 1; G != NULL && gpu_size_ok(w, h, mips) && i < PAL_GPU_TEXTURES; i++)
        if (G->texture[i] == 0u) {
            pGenTextures(1, &G->texture[i]);
            pBindTexture(GL_TEXTURE_2D, G->texture[i]);
            texture_state(mips, flags, 0);
            G->size[i][0] = w;
            G->size[i][1] = h;
            return i;
        }
    return 0;
}

void PAL_Gpu_TextureLoad(int texture, int mip, const uint8_t *pixels, const uint8_t rgba[256][4])
{
    int      w, h, i;
    uint32_t color[256];

    if (G == NULL || texture <= 0 || texture >= PAL_GPU_TEXTURES || G->texture[texture] == 0u || mip < 0 ||
        mip > 7 || G->size[texture][0] >> mip < 8 || G->size[texture][1] >> mip < 8)
        return;
    memcpy(color, rgba, sizeof color);
    w = G->size[texture][0] >> mip;
    h = G->size[texture][1] >> mip;
    for (i = 0; i < w * h; i++)
        G->rgba[i] = color[pixels[i]];
    pBindTexture(GL_TEXTURE_2D, G->texture[texture]);
    pTexImage2D(GL_TEXTURE_2D, mip, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, G->rgba);
}

int PAL_Gpu_TextureEtc1(int w, int h, int mips, unsigned flags, int alpha, uint8_t *data, const uint8_t *tone)
{
    const int t = PAL_Gpu_Texture(w, h, mips, flags);
    uint8_t  *rgba = t != 0 ? (uint8_t *)malloc((size_t)w * (size_t)h * 4u) : NULL;
    int       k;

    if (rgba == NULL) {
        PAL_Gpu_TextureFree(t);
        return 0;
    }
    pBindTexture(GL_TEXTURE_2D, G->texture[t]);
    for (k = 0; k < mips; k++) {
        etc1_decode(data, w >> k, h >> k, alpha, tone, rgba);
        pTexImage2D(GL_TEXTURE_2D, k, GL_RGBA8, w >> k, h >> k, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        data += etc1_bytes(w >> k, h >> k, alpha);
    }
    free(rgba);
    return t;
}

void PAL_Gpu_TextureFree(int texture)
{
    if (G == NULL || texture <= 0 || texture >= PAL_GPU_TEXTURES || G->texture[texture] == 0u)
        return;
    pDeleteTextures(1, &G->texture[texture]);
    G->texture[texture] = 0u;
}

int PAL_Gpu_LightTexture(int w, int h, const uint8_t *grey)
{
    const int t = PAL_Gpu_Texture(w, h, 1, PAL_GPU_CLAMP_U | PAL_GPU_CLAMP_V);

    if (t != 0)
        pTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, grey);
    return t;
}

int PAL_Gpu_Lasting(const pal_gpu_vertex *v, int n)
{
    if (G == NULL || n > 65536)
        return 0;
    pBindBuffer(GL_ARRAY_BUFFER, G->vertices[0]);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)n * sizeof *v), v, GL_STATIC_DRAW);
    return pGetError() == GL_NO_ERROR;
}

pal_gpu_vertex *PAL_Gpu_Vertices(int n, int *first)
{
    if (G == NULL || G->nvertex + n > PAL_GPU_VERTICES)
        return NULL;
    *first = G->nvertex;
    G->nvertex += n;
    return &G->vertex[*first];
}

uint16_t *PAL_Gpu_Indices(int n, int *first)
{
    if (G == NULL || G->nindex + n > PAL_GPU_INDICES)
        return NULL;
    *first = G->nindex;
    G->nindex += n;
    return &G->index[*first];
}

/* There is no helper here (jobs.c), so nobody writes beside anybody. */
pal_gpu_vertex *PAL_Gpu_VerticesBack(int n, int *first) { return PAL_Gpu_Vertices(n, first); }
uint16_t *PAL_Gpu_IndicesBack(int n, int *first) { return PAL_Gpu_Indices(n, first); }

static void corners(int which)
{
    pBindBuffer(GL_ARRAY_BUFFER, G->vertices[which]);
#define PLACE(m) ((const void *)offsetof(pal_gpu_vertex, m))
    pVertexAttribPointer(AT_POS, 3, GL_FLOAT, GL_FALSE, sizeof(pal_gpu_vertex), PLACE(x));
    pVertexAttribPointer(AT_UV, 2, GL_FLOAT, GL_FALSE, sizeof(pal_gpu_vertex), PLACE(u));
    pVertexAttribPointer(AT_LIGHT, 2, GL_SHORT, GL_TRUE, sizeof(pal_gpu_vertex), PLACE(lu));
    pVertexAttribPointer(AT_RGBA, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(pal_gpu_vertex), PLACE(rgba));
}

/* The lights of one draw, packed to the front. */
static void set_lights(const pal_gpu_picture *p, unsigned mask)
{
    float at[16][4], rgb[16][3];
    int   i, n = 0;

    for (i = 0; i < p->lights && i < 16; i++)
        if (mask >> i & 1u) {
            memcpy(at[n], p->light[i].at, sizeof p->light[i].at);
            at[n][3] = 1.0f / (p->light[i].reach * p->light[i].reach);
            memcpy(rgb[n++], p->light[i].rgb, sizeof rgb[0]);
        }
    pUniform1i(G->uniform[U_LIGHTS], n);
    if (n > 0) {
        pUniform4fv(G->uniform[U_AT], n, at[0]);
        pUniform3fv(G->uniform[U_RGB], n, rgb[0]);
    }
}

/* An 8 bit picture over everything. palette: 768 bytes; `clear`: index 0 is not drawn. */
static void lay_over(const uint8_t *px, int w, int h, int stride, const uint8_t *palette, int clear)
{
    uint32_t color[256];
    int      i, x, y;

    if (w <= 0 || h <= 0 || w > 1024 || h > 1024)
        return;
    for (i = 0; i < 256; i++) {
        const uint8_t c[4] = { palette[i * 3], palette[i * 3 + 1], palette[i * 3 + 2],
                               (uint8_t)(i == 0 && clear ? 0 : 255) };
        memcpy(&color[i], c, 4);
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            G->rgba[y * w + x] = color[px[y * stride + x]];
    pUseProgram(0);
    pBindBuffer(GL_ARRAY_BUFFER, 0);
    pActiveTexture(GL_TEXTURE0);
    pBindTexture(GL_TEXTURE_2D, G->over);
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, G->rgba);
    texture_state(1, PAL_GPU_CLAMP_U | PAL_GPU_CLAMP_V, 1);
    pDisable(GL_DEPTH_TEST);
    pDisable(GL_BLEND);
    pEnable(GL_TEXTURE_2D);
    pEnable(GL_ALPHA_TEST);
    pAlphaFunc(GL_GREATER, 0.5f);
    pColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    pTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    pMatrixMode(GL_PROJECTION); pLoadIdentity();
    pMatrixMode(GL_MODELVIEW); pLoadIdentity();
    pBegin(GL_QUADS);
    pTexCoord2f(0.0f, 1.0f); pVertex2f(-1.0f, -1.0f);
    pTexCoord2f(1.0f, 1.0f); pVertex2f(1.0f, -1.0f);
    pTexCoord2f(1.0f, 0.0f); pVertex2f(1.0f, 1.0f);
    pTexCoord2f(0.0f, 0.0f); pVertex2f(-1.0f, 1.0f);
    pEnd();
    pDisable(GL_ALPHA_TEST);
    pDisable(GL_TEXTURE_2D);
}

static void begin(void)
{
    (void)target_size();
    pBindFramebuffer(GL_FRAMEBUFFER, G->target);
    pViewport(0, 0, G->w, G->h);
    pColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    pDepthMask(GL_TRUE);
    pClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    pClearDepth(1.0);
    pClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void to_window(void)
{
    SDL_Window *window = pal_video_window();
    int         w, h;

    G->nvertex = G->nindex = 0;
    if (window == NULL || (SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN))
        return;
    SDL_GL_GetDrawableSize(window, &w, &h);
    pBindFramebuffer(GL_READ_FRAMEBUFFER, G->target);
    pBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    pClear(GL_COLOR_BUFFER_BIT);
    pBlitFramebuffer(0, 0, G->w, G->h, (w - G->w) / 2, (h - G->h) / 2, (w - G->w) / 2 + G->w,
                     (h - G->h) / 2 + G->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    SDL_GL_SwapWindow(window);
    pBindFramebuffer(GL_FRAMEBUFFER, G->target);
}

void PAL_Gpu_Show(const pal_gpu_picture *p)
{
    const float span = p->far - p->near;
    int         i, buffer = -1;

    if (G == NULL)
        return;
    begin();
    pUseProgram(G->program);
    pUniform3fv(G->uniform[U_EYE], 1, p->eye);
    pUniform3fv(G->uniform[U_RIGHT], 1, p->right);
    pUniform3fv(G->uniform[U_UP], 1, p->up);
    pUniform3fv(G->uniform[U_FORWARD], 1, p->forward);
    pUniform2f(G->uniform[U_SCALE], p->scale[0], p->scale[1]);
    pUniform2f(G->uniform[U_DEPTH], (p->far + p->near) / span, -2.0f * p->far * p->near / span);
    pUniform1f(G->uniform[U_AMBIENT], p->ambient);
    pUniform1i(G->uniform[U_TEX], 0);
    pUniform1i(G->uniform[U_LIG], 1);
    pUniform1i(G->uniform[U_GAM], 2);
    pActiveTexture(GL_TEXTURE2);
    pBindTexture(GL_TEXTURE_2D, G->gamma);
    pTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8, 256, 1, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, p->gamma);
    texture_state(1, PAL_GPU_CLAMP_U | PAL_GPU_CLAMP_V, 1);
    pBindBuffer(GL_ARRAY_BUFFER, G->vertices[1]);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)G->nvertex * sizeof G->vertex[0]), G->vertex, GL_STREAM_DRAW);
    pBindBuffer(GL_ELEMENT_ARRAY_BUFFER, G->indices);
    pBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)G->nindex * sizeof G->index[0]), G->index,
                GL_STREAM_DRAW);
    for (i = 0; i < 4; i++)
        pEnableVertexAttribArray((GLuint)i);
    pEnable(GL_DEPTH_TEST);
    pDepthFunc(GL_LEQUAL);
    pDisable(GL_CULL_FACE);
    pBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (p->greenOnly)
        pColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
    for (i = 0; i < p->draws; i++) {
        const pal_gpu_draw *d = &p->draw[i];

        if (buffer != !d->lasting) {
            buffer = !d->lasting;
            corners(buffer);
        }
        pActiveTexture(GL_TEXTURE1);
        pBindTexture(GL_TEXTURE_2D, G->texture[d->light]);
        pActiveTexture(GL_TEXTURE0);
        pBindTexture(GL_TEXTURE_2D, G->texture[d->texture]);
        pUniform2f(G->uniform[U_SHIFT], d->shift[0], d->shift[1]);
        pUniform1i(G->uniform[U_LIT], d->model == PAL_GPU_LIT);
        pUniform1i(G->uniform[U_GREY], d->light != 0);
        pUniform1i(G->uniform[U_CUT], d->blend != PAL_GPU_SOLID);
        set_lights(p, d->lights);
        if (d->blend == PAL_GPU_BLEND) pEnable(GL_BLEND); else pDisable(GL_BLEND);
        pDrawElements(GL_TRIANGLES, d->count, GL_UNSIGNED_SHORT,
                       (const void *)((size_t)d->first * sizeof G->index[0]));
    }
    pColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    for (i = 0; i < 4; i++)
        pDisableVertexAttribArray((GLuint)i);
    pBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (p->over != NULL)
        lay_over(p->over, p->overWidth, p->overHeight, p->overWidth, p->overPalette, 1);
    to_window();
}

void PAL_Gpu_Wait(void) { }

/* PAL_Video_Update while the chip is in use. */
int pal_gpu_show_plain(const uint8_t *px, int w, int h, int stride, const uint8_t *palette)
{
    if (G == NULL)
        return 0;
    begin();
    lay_over(px, w, h, stride, palette, 0);
    to_window();
    return 1;
}

int PAL_Gpu_ReadPixels(uint8_t *rgb, int w, int h)
{
    int y;

    if (G == NULL || w != G->w || h != G->h)
        return 0;
    pBindFramebuffer(GL_FRAMEBUFFER, G->target);
    for (y = 0; y < h; y++)
        pReadPixels(0, h - 1 - y, w, 1, GL_RGB, GL_UNSIGNED_BYTE, rgb + (size_t)y * (size_t)w * 3u);
    return 1;
}

#else                                   /* no SDL: none */

int  PAL_Gpu_Open(void) { return 0; }
void PAL_Gpu_Close(void) { }
int  PAL_Gpu_Info(pal_gpu_info *out) { (void)out; return 0; }
int  PAL_Gpu_Texture(int w, int h, int mips, unsigned flags) { (void)w; (void)h; (void)mips; (void)flags; return 0; }
int  PAL_Gpu_TextureEtc1(int w, int h, int mips, unsigned flags, int alpha, uint8_t *data, const uint8_t *tone)
{ (void)w; (void)h; (void)mips; (void)flags; (void)alpha; (void)data; (void)tone; return 0; }
void PAL_Gpu_TextureLoad(int t, int mip, const uint8_t *px, const uint8_t rgba[256][4]) { (void)t; (void)mip; (void)px; (void)rgba; }
void PAL_Gpu_TextureFree(int t) { (void)t; }
int  PAL_Gpu_LightTexture(int w, int h, const uint8_t *grey) { (void)w; (void)h; (void)grey; return 0; }
int  PAL_Gpu_Lasting(const pal_gpu_vertex *v, int n) { (void)v; (void)n; return 0; }
pal_gpu_vertex *PAL_Gpu_Vertices(int n, int *first) { (void)n; (void)first; return NULL; }
uint16_t *PAL_Gpu_Indices(int n, int *first) { (void)n; (void)first; return NULL; }
pal_gpu_vertex *PAL_Gpu_VerticesBack(int n, int *first) { (void)n; (void)first; return NULL; }
uint16_t *PAL_Gpu_IndicesBack(int n, int *first) { (void)n; (void)first; return NULL; }
void PAL_Gpu_Show(const pal_gpu_picture *p) { (void)p; }
void PAL_Gpu_Wait(void) { }
int  PAL_Gpu_ReadPixels(uint8_t *rgb, int w, int h) { (void)rgb; (void)w; (void)h; return 0; }

#endif

int PAL_Gpu_Only(void) { return 0; }      /* the player may choose */
