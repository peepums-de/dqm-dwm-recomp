// Diorama mode's drawing (diorama.h), in the GL context of SDL's renderer (OpenGL 3.3 on a desktop, OpenGL
// ES 3.0 on Android): a shadow map from the sun, the scene into a multisampled buffer, then depth of
// field (tilt-shift around the player's depth), bloom, sun glare (light shafts, a warm haze from the
// sun's side, lens ghosts) and a vignette. Taken from the Oracles port's voxel mode; the water, the
// leaves, the glare, the fade and the camera that follows the player are DWM's.
//
// SDL's renderer keeps its own idea of the GL state; the caller flushes it first (SDL_FlushRenderer
// also tells it to forget what it cached), and everything SDL relies on that this file changes is
// put back before returning.
#include "diorama/diorama.h"
#include "diorama/battle_fx.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "diorama/env_once.h"

// --- GL, loaded through SDL (no GL headers: the desktop and ES ones differ) -------------------------

#if defined(_WIN32)
#define VGL_API __stdcall
#else
#define VGL_API
#endif

typedef unsigned int GLenum_;
typedef unsigned int GLuint_;
typedef int GLint_;
typedef int GLsizei_;
typedef float GLfloat_;
typedef unsigned char GLboolean_;
typedef ptrdiff_t GLsizeiptr_;
typedef ptrdiff_t GLintptr_;

enum {
  GL_NO_ERROR_ = 0, GL_TRIANGLES_ = 0x0004, GL_DEPTH_BUFFER_BIT_ = 0x0100, GL_COLOR_BUFFER_BIT_ = 0x4000,
  GL_LEQUAL_ = 0x0203, GL_LESS_ = 0x0201, GL_GREATER_ = 0x0204, GL_SRC_ALPHA_ = 0x0302, GL_ONE_MINUS_SRC_ALPHA_ = 0x0303, GL_CULL_FACE_ = 0x0B44, GL_DEPTH_TEST_ = 0x0B71, GL_BLEND_ = 0x0BE2, GL_SCISSOR_TEST_ = 0x0C11,
  GL_VIEWPORT_ = 0x0BA2, GL_UNPACK_ALIGNMENT_ = 0x0CF5, GL_UNPACK_ROW_LENGTH_ = 0x0CF2, GL_TEXTURE_2D_ = 0x0DE1,
  GL_UNSIGNED_BYTE_ = 0x1401, GL_SHORT_ = 0x1402, GL_UNSIGNED_INT_ = 0x1405, GL_FLOAT_ = 0x1406,
  GL_DEPTH_COMPONENT_ = 0x1902, GL_RGBA_ = 0x1908, GL_VERSION_ = 0x1F02, GL_RENDERER_ = 0x1F01,
  GL_NEAREST_ = 0x2600, GL_LINEAR_ = 0x2601, GL_TEXTURE_MAG_FILTER_ = 0x2800, GL_TEXTURE_MIN_FILTER_ = 0x2801,
  GL_TEXTURE_WRAP_S_ = 0x2802, GL_TEXTURE_WRAP_T_ = 0x2803, GL_POLYGON_OFFSET_FILL_ = 0x8037, GL_RGBA8_ = 0x8058,
  GL_TEXTURE_BINDING_2D_ = 0x8069, GL_CLAMP_TO_EDGE_ = 0x812F, GL_DEPTH_COMPONENT24_ = 0x81A6, GL_TEXTURE0_ = 0x84C0,
  GL_ACTIVE_TEXTURE_ = 0x84E0, GL_VERTEX_ARRAY_BINDING_ = 0x85B5, GL_TEXTURE_COMPARE_MODE_ = 0x884C, GL_TEXTURE_COMPARE_FUNC_ = 0x884D,
  GL_COMPARE_REF_TO_TEXTURE_ = 0x884E, GL_ARRAY_BUFFER_ = 0x8892, GL_ELEMENT_ARRAY_BUFFER_ = 0x8893, GL_ARRAY_BUFFER_BINDING_ = 0x8894,
  GL_STREAM_DRAW_ = 0x88E0, GL_STATIC_DRAW_ = 0x88E4, GL_FRAGMENT_SHADER_ = 0x8B30, GL_VERTEX_SHADER_ = 0x8B31,
  GL_COMPILE_STATUS_ = 0x8B81, GL_LINK_STATUS_ = 0x8B82, GL_CURRENT_PROGRAM_ = 0x8B8D, GL_READ_FRAMEBUFFER_ = 0x8CA8,
  GL_DRAW_FRAMEBUFFER_ = 0x8CA9, GL_DRAW_FRAMEBUFFER_BINDING_ = 0x8CA6, GL_READ_FRAMEBUFFER_BINDING_ = 0x8CAA,
  GL_FRAMEBUFFER_COMPLETE_ = 0x8CD5, GL_COLOR_ATTACHMENT0_ = 0x8CE0, GL_DEPTH_ATTACHMENT_ = 0x8D00, GL_FRAMEBUFFER_ = 0x8D40,
  GL_RENDERBUFFER_ = 0x8D41, GL_MAX_SAMPLES_ = 0x8D57, GL_RENDERBUFFER_BINDING_ = 0x8CA7,
};

#define GL_FUNCS(X) \
  X(const unsigned char *, GetString, (GLenum_)) \
  X(GLenum_, GetError, (void)) \
  X(void, GetIntegerv, (GLenum_, GLint_ *)) \
  X(GLboolean_, IsEnabled, (GLenum_)) \
  X(void, Enable, (GLenum_)) \
  X(void, Disable, (GLenum_)) \
  X(void, Viewport, (GLint_, GLint_, GLsizei_, GLsizei_)) \
  X(void, Clear, (unsigned int)) \
  X(void, Scissor, (GLint_, GLint_, GLsizei_, GLsizei_)) \
  X(void, ClearColor, (GLfloat_, GLfloat_, GLfloat_, GLfloat_)) \
  X(void, DepthFunc, (GLenum_)) \
  X(void, BlendFunc, (GLenum_, GLenum_)) \
  X(void, DepthMask, (GLboolean_)) \
  X(void, ColorMask, (GLboolean_, GLboolean_, GLboolean_, GLboolean_)) \
  X(void, PolygonOffset, (GLfloat_, GLfloat_)) \
  X(void, PixelStorei, (GLenum_, GLint_)) \
  X(void, GenTextures, (GLsizei_, GLuint_ *)) \
  X(void, DeleteTextures, (GLsizei_, const GLuint_ *)) \
  X(void, BindTexture, (GLenum_, GLuint_)) \
  X(void, ActiveTexture, (GLenum_)) \
  X(void, TexImage2D, (GLenum_, GLint_, GLint_, GLsizei_, GLsizei_, GLint_, GLenum_, GLenum_, const void *)) \
  X(void, TexSubImage2D, (GLenum_, GLint_, GLint_, GLint_, GLsizei_, GLsizei_, GLenum_, GLenum_, const void *)) \
  X(void, TexParameteri, (GLenum_, GLenum_, GLint_)) \
  X(void, GenFramebuffers, (GLsizei_, GLuint_ *)) \
  X(void, DeleteFramebuffers, (GLsizei_, const GLuint_ *)) \
  X(void, BindFramebuffer, (GLenum_, GLuint_)) \
  X(void, FramebufferTexture2D, (GLenum_, GLenum_, GLenum_, GLuint_, GLint_)) \
  X(void, FramebufferRenderbuffer, (GLenum_, GLenum_, GLenum_, GLuint_)) \
  X(GLenum_, CheckFramebufferStatus, (GLenum_)) \
  X(void, GenRenderbuffers, (GLsizei_, GLuint_ *)) \
  X(void, DeleteRenderbuffers, (GLsizei_, const GLuint_ *)) \
  X(void, BindRenderbuffer, (GLenum_, GLuint_)) \
  X(void, RenderbufferStorageMultisample, (GLenum_, GLsizei_, GLenum_, GLsizei_, GLsizei_)) \
  X(void, BlitFramebuffer, (GLint_, GLint_, GLint_, GLint_, GLint_, GLint_, GLint_, GLint_, unsigned int, GLenum_)) \
  X(GLuint_, CreateShader, (GLenum_)) \
  X(void, DeleteShader, (GLuint_)) \
  X(void, ShaderSource, (GLuint_, GLsizei_, const char *const *, const GLint_ *)) \
  X(void, CompileShader, (GLuint_)) \
  X(void, GetShaderiv, (GLuint_, GLenum_, GLint_ *)) \
  X(void, GetShaderInfoLog, (GLuint_, GLsizei_, GLsizei_ *, char *)) \
  X(GLuint_, CreateProgram, (void)) \
  X(void, DeleteProgram, (GLuint_)) \
  X(void, AttachShader, (GLuint_, GLuint_)) \
  X(void, LinkProgram, (GLuint_)) \
  X(void, GetProgramiv, (GLuint_, GLenum_, GLint_ *)) \
  X(void, GetProgramInfoLog, (GLuint_, GLsizei_, GLsizei_ *, char *)) \
  X(void, UseProgram, (GLuint_)) \
  X(GLint_, GetUniformLocation, (GLuint_, const char *)) \
  X(void, Uniform1i, (GLint_, GLint_)) \
  X(void, Uniform1f, (GLint_, GLfloat_)) \
  X(void, Uniform2f, (GLint_, GLfloat_, GLfloat_)) \
  X(void, Uniform3f, (GLint_, GLfloat_, GLfloat_, GLfloat_)) \
  X(void, Uniform4f, (GLint_, GLfloat_, GLfloat_, GLfloat_, GLfloat_)) \
  X(void, Uniform4fv, (GLint_, GLsizei_, const GLfloat_ *)) \
  X(void, UniformMatrix4fv, (GLint_, GLsizei_, GLboolean_, const GLfloat_ *)) \
  X(void, GenVertexArrays, (GLsizei_, GLuint_ *)) \
  X(void, DeleteVertexArrays, (GLsizei_, const GLuint_ *)) \
  X(void, BindVertexArray, (GLuint_)) \
  X(void, GenBuffers, (GLsizei_, GLuint_ *)) \
  X(void, DeleteBuffers, (GLsizei_, const GLuint_ *)) \
  X(void, BindBuffer, (GLenum_, GLuint_)) \
  X(void, BufferData, (GLenum_, GLsizeiptr_, const void *, GLenum_)) \
  X(void, VertexAttribPointer, (GLuint_, GLint_, GLenum_, GLboolean_, GLsizei_, const void *)) \
  X(void, EnableVertexAttribArray, (GLuint_)) \
  X(void, DrawElements, (GLenum_, GLsizei_, GLenum_, const void *)) \
  X(void, DrawArrays, (GLenum_, GLint_, GLsizei_)) \
  X(void, ReadPixels, (GLint_, GLint_, GLsizei_, GLsizei_, GLenum_, GLenum_, void *))

#define GL_DECLARE(ret, name, args) typedef ret(VGL_API *PFN_##name) args; static PFN_##name gl##name;
GL_FUNCS(GL_DECLARE)

static bool loaded, usable, es;

// where a program's uniform is (12-24): asked of the driver by name 140 to 280 times a picture, each a search
// through the program's names, though the answer never changes while the program lives. Kept here by program
// and by the name's own address: every name in this file is a string constant, so one address is one name
// (the one name made up as it goes, u_lava[k], asks the driver itself). Forgotten when the programs are made.
enum { UNIFORM_SLOTS = 2048 };
static struct { const char *name; GLuint_ prog; GLint_ at; } uniform_slot[UNIFORM_SLOTS];
static GLint_ uniform_at(GLuint_ prog, const char *name) {
  size_t h = (((size_t)name * 2654435761u ^ (size_t)prog * 40503u) >> 4) & (UNIFORM_SLOTS - 1);
  for (int tries = 0; tries < 64; tries++, h = (h + 1) & (UNIFORM_SLOTS - 1)) {
    if (uniform_slot[h].name == name && uniform_slot[h].prog == prog) return uniform_slot[h].at;
    if (!uniform_slot[h].name) {
      uniform_slot[h].name = name, uniform_slot[h].prog = prog;
      return uniform_slot[h].at = glGetUniformLocation(prog, name);
    }
  }
  return glGetUniformLocation(prog, name);   // (the table is crowded there: as before)
}
#define glGetUniformLocation(prog, name) uniform_at(prog, name)

// the depth every fragment gets (draw_island_sky): GLES has the one that takes floats, GL 3.3 the one that takes doubles
static void(VGL_API *glDepthRangef)(GLfloat_, GLfloat_);
static void(VGL_API *glDepthRange)(double, double);
// GLES 3.0 and GL 4.3 (else null): what a buffer holds is no longer wanted. A tile-based GPU (every phone's)
// keeps a frame buffer in fast memory a tile at a time; without being told it copies each tile's old contents
// in before drawing and all of them out after, also a depth buffer nobody reads again (the multisampled
// scene's: 33 MB a frame at 1080p) and a picture that is about to be drawn over whole (12-24).
static void(VGL_API *glInvalidateFramebuffer)(GLenum_, GLsizei_, const GLenum_ *);
static void unwanted(GLenum_ target, GLenum_ attachment) {
  if (glInvalidateFramebuffer) glInvalidateFramebuffer(target, 1, &attachment);
}

// DWM_FIG_SEEN=1 (a test render): how many samples of each card of a figure pass the scenery's depth, of
// how many it has, to stderr (tools/tiles/figures.py; 12-23, round 23)
static void figures_seen(int n) {
  static void(VGL_API *gen)(GLsizei_, GLuint_ *), (VGL_API *begin)(GLenum_, GLuint_), (VGL_API *end)(GLenum_), (VGL_API *get)(GLuint_, GLenum_, GLuint_ *);
  static GLuint_ q;
  if (!q) {
    gen = (void(VGL_API *)(GLsizei_, GLuint_ *))SDL_GL_GetProcAddress("glGenQueries");
    begin = (void(VGL_API *)(GLenum_, GLuint_))SDL_GL_GetProcAddress("glBeginQuery");
    end = (void(VGL_API *)(GLenum_))SDL_GL_GetProcAddress("glEndQuery");
    get = (void(VGL_API *)(GLuint_, GLenum_, GLuint_ *))SDL_GL_GetProcAddress("glGetQueryObjectuiv");
    if (!gen || !begin || !end || !get) return;
    gen(1, &q);
  }
  enum { SAMPLES_PASSED = 0x8914, QUERY_RESULT = 0x8866, ALWAYS = 0x0207 };
  glDepthMask(0), glColorMask(0, 0, 0, 0);
  for (int i = 0; i < n; i++) {
    GLuint_ r[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
      glDepthFunc(k ? ALWAYS : GL_LESS_);
      begin(SAMPLES_PASSED, q), glDrawArrays(GL_TRIANGLES_, i * 6, 6), end(SAMPLES_PASSED);
      get(q, QUERY_RESULT, &r[k]);
    }
    fprintf(stderr, "figs %d %u %u\n", i, (unsigned)r[0], (unsigned)r[1]);
  }
  fprintf(stderr, "figs end\n");
  glDepthFunc(GL_LESS_), glDepthMask(1), glColorMask(1, 1, 1, 1);
}

static bool load_gl(void) {
  bool ok = true;
#define GL_LOAD(ret, name, args) gl##name = (PFN_##name)SDL_GL_GetProcAddress("gl" #name); if (!gl##name) { fprintf(stderr, "diorama: no gl%s\n", #name); ok = false; }
  GL_FUNCS(GL_LOAD)
  return ok;
}

// --- small matrix helpers (column-major, as GL takes them) ----------------------------------------

typedef struct { float m[16]; } Mat;
typedef struct { float x, y, z; } Vec;

static Vec vsub(Vec a, Vec b) { return (Vec){a.x - b.x, a.y - b.y, a.z - b.z}; }
static Vec vadd(Vec a, Vec b) { return (Vec){a.x + b.x, a.y + b.y, a.z + b.z}; }
static Vec vscale(Vec a, float s) { return (Vec){a.x * s, a.y * s, a.z * s}; }
static float vdot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec vcross(Vec a, Vec b) { return (Vec){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static Vec vnorm(Vec a) { float l = sqrtf(vdot(a, a)); return l > 0 ? vscale(a, 1 / l) : a; }

static Mat mmul(Mat a, Mat b) {
  Mat r;
  for (int c = 0; c < 4; c++)
    for (int rr = 0; rr < 4; rr++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
      r.m[c * 4 + rr] = s;
    }
  return r;
}

static Mat look_at(Vec eye, Vec at, Vec up) {
  Vec f = vnorm(vsub(at, eye)), s = vnorm(vcross(f, up)), u = vcross(s, f);
  Mat r = {{s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0, -vdot(s, eye), -vdot(u, eye), vdot(f, eye), 1}};
  return r;
}

static Mat perspective(float fovy, float aspect, float n, float f) {
  float t = 1.0f / tanf(fovy / 2);
  Mat r = {{t / aspect, 0, 0, 0, 0, t, 0, 0, 0, 0, (f + n) / (n - f), -1, 0, 0, 2 * f * n / (n - f), 0}};
  return r;
}

static Mat ortho(float l, float r, float b, float t, float n, float f) {
  Mat m = {{2 / (r - l), 0, 0, 0, 0, 2 / (t - b), 0, 0, 0, 0, -2 / (f - n), 0, -(r + l) / (r - l), -(t + b) / (t - b), -(f + n) / (f - n), 1}};
  return m;
}

static Vec transform(Mat m, Vec p) {
  return (Vec){m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12], m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
               m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]};
}

// --- shaders --------------------------------------------------------------------------------------

// The world crumbling away (a battle starting) and coming back (the battle's ground): the plane in
// 16 x 16 chunks, each falling and tumbling in its turn, the far ones first.
static const char *const crumble_glsl =
  "uniform vec4 u_crumble;\n"   // how far (0 whole, 1 all fallen), the centre x and z, the reach
  // (a room's upper floor, DioramaScene.upper: how high it is comes in the chunk's x, chunk_up)
  "float chunk_up(vec2 chunk) { return floor((chunk.x + 144.0) / 800.0); }\n"
  "vec3 crumble(vec3 p, vec2 chunk, inout vec3 n) {\n"
  "  float up = chunk_up(chunk);\n"
  "  chunk.x -= up * 800.0; p.y += up;\n"
  "  if (u_crumble.x <= 0.0) return p;\n"
  "  float d = clamp(length(chunk - u_crumble.yz) / u_crumble.w, 0.0, 1.0);\n"
  "  float h = fract(sin(dot(chunk, vec2(12.9898, 78.233))) * 43758.5453);\n"
  "  float start = (1.0 - d) * 0.62 + h * 0.13;\n"
  "  float t = clamp((u_crumble.x - start) / 0.25, 0.0, 1.0);\n"
  "  if (t <= 0.0) return p;\n"
  "  vec3 c = vec3(chunk.x, 0.0, chunk.y);\n"
  "  float a1 = t * t * (h - 0.5) * 2.8, a2 = t * t * (fract(h * 7.31) - 0.5) * 2.8;\n"
  "  mat3 rx = mat3(1.0, 0.0, 0.0, 0.0, cos(a1), sin(a1), 0.0, -sin(a1), cos(a1));\n"
  "  mat3 rz = mat3(cos(a2), sin(a2), 0.0, -sin(a2), cos(a2), 0.0, 0.0, 0.0, 1.0);\n"
  "  n = rz * rx * n;\n"
  // a shudder as it breaks loose, then the fall
  "  float shake = sin(t * 60.0 + h * 40.0) * 0.8 * (1.0 - smoothstep(0.0, 0.25, t));\n"
  "  return c + rz * rx * (p - c) + vec3(0.0, shake - t * t * 170.0, 0.0);\n"
  "}\n";

static const char *const terrain_vs =
  "uniform int u_oblique;\n"
  "layout(location = 0) in vec4 a_pos;\n"
  "layout(location = 1) in vec2 a_chunk;\n"   // the centre of the 16 x 16 chunk it belongs to (the crumble)
  "uniform mat4 u_vp, u_light, u_view;\n"
  "uniform vec2 u_inv_size;\n"
  "uniform vec4 u_sea;\n"
  "uniform float u_round;\n"
  "uniform vec3 u_eye;\n"
  "out vec3 v_world; out vec3 v_n; out vec4 v_light; out vec2 v_uv; out float v_viewz; out vec3 v_ground;\n"
  "out float v_front; out float v_far; out float v_sky; flat out vec4 v_side;\n"
  // (in a room: read inside the face's own edge. A pixel half on a wall's edge is shaded at its middle,
  // past the edge, and read the floor in front: a pale line along every wall's top, round 20)
  "centroid out vec2 v_uvc; centroid out vec3 v_groundc;\n"
  "uniform vec4 u_side[48];\n"   // a room's side walls (DioramaScene.side_pat, DIORAMA_SIDE_PATS): x, z, w, h (below 0: in u_facade)
  "uniform float u_mirror, u_water_y;\n"   // the reflection pass: the world upside down under the water
  "const vec3 N[5] = vec3[5](vec3(0.0, 1.0, 0.0), vec3(1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0), vec3(0.0, 0.0, 1.0), vec3(0.0, 0.0, -1.0));\n"
  "void main() {\n"
  // a_pos.w: the face's direction in the low 3 bits; a face towards the camera also carries its
  // top height above them (build_mesh)
  "  int code = int(a_pos.w + 0.5);\n"
  "  int ni = code & 7;\n"
  "  vec3 n = N[ni == 7 && u_oblique != 0 ? 3 : ni >= 5 ? 0 : ni];\n"
  "  vec2 p = a_pos.xz - n.xz * 0.5;\n"
  // a face towards the camera shows the rows above its edge, a row per pixel of height: the
  // game draws a wall's front as the bottom rows of the wall seen from above, so they become its
  // facade (brick fronts, pillar bases, doors) instead of its edge pixel smeared down
  "  float top = float(((code >> 3) & 255) - 64);\n"
  "  if (ni == 3) p.y = a_pos.z - 0.5 - (top - a_pos.y);\n"
  // a furniture front (DioramaScene.front): the row in front of the edge, its picture in u_facade
  "  int fk = (code >> 11) & 3;\n"
  // (N_UNDER, a hedge over its trunks: the dark under it, 3, or the ground there, 4)
  "  v_front = ni == 7 ? 3.0 + float(fk) : ni == 0 ? 0.0 : fk == 2 ? 2.0 : fk > 0 ? 1.0 : 0.0;\n"
  "  if (fk == 1 && ni != 7) p.y = a_pos.z + (top - a_pos.y);\n"
  // standing furniture (DioramaScene.stand): its picture upright, its foot at the ground
  // (bits 13-14: its rows 16 further up, or from the column 16 to its left or right: diorama_scene.c step 4, 5, 6)
  "  int off = (code >> 13) & 3;\n"
  "  if (fk == 2) p = vec2(p.x + (off == 2 ? -16.0 : off == 3 ? 16.0 : 0.0), a_pos.z - 0.5 - a_pos.y - (off == 1 ? 16.0 : 0.0));\n"
  // a picture set into a wall (DioramaScene.stand inset, 8 to 32 pixels tall in bits 13-14): its rows
  // upright, squeezed onto the wall's height
  "  if (fk == 3 && top > 0.0) p.y = a_pos.z - 0.5 - a_pos.y * float(((code >> 13) & 3) * 8 + 8) / top;\n"
  // an oblique map (DioramaScene.oblique): every point shows the picture's row z - y
  "  if (u_oblique != 0) { p = a_pos.xz - n.xz * 0.5; p.y -= a_pos.y; v_front = ni == 0 && fk == 2 ? 4.0 : 0.0; }\n"
  "  v_uv = p * u_inv_size;\n"
  "  v_side = u_oblique == 0 && (ni == 1 || ni == 2) && (code >> 3) > 0 ? u_side[(code >> 3) - 1] : vec4(0.0);\n"
  // (a wall's front, z 0: its height, for its rows below the ground)
  "  if (ni == 3 && fk == 0 && top >= 4.0) v_side.x = top;\n"
  // a cave behind it all (N_CAVE, DioramaScene.wall_rows)
  "  if (ni == 7 && u_oblique != 0) v_side.y = 1.0;\n"
  "  v_ground = a_pos.xyz; v_groundc = v_ground; v_uvc = v_uv;\n"
  "  vec3 w = (u_sea.w > 0.5 || u_round > 0.5) && ni == 0 && fk == 3 ? a_pos.xyz : crumble(a_pos.xyz, a_chunk, n);\n"
  // a backdrop (N_FAR): out along the eye's ray, the same on the screen, behind it all, in the haze
  "  v_far = ni == 6 ? 1.0 : 0.0;\n"
  "  v_sky = ni == 0 && fk == 3 ? 1.0 : 0.0;\n"   // (N_SKY)
  "  if (ni == 6) w = u_eye + (w - u_eye) * 1.6;\n"
  "  v_world = w; v_world.y -= chunk_up(a_chunk); v_n = ni == 5 ? vec3(0.0, 0.0, 1.0) : n;\n"
  "  v_light = u_light * vec4(w, 1.0);\n"
  "  if (u_mirror > 0.5) w.y = 2.0 * u_water_y - w.y;\n"
  "  v_viewz = -(u_view * vec4(w, 1.0)).z;\n"
  "  gl_Position = u_vp * vec4(w, 1.0);\n"
  "}\n";

// the light both kinds of surface share: a cool sky everywhere, a warm sun where the shadow map sees it
static const char *const lighting =
  "uniform sampler2DShadow u_shadow;\n"
  "uniform vec3 u_L, u_sun, u_amb, u_haze;\n"
  "uniform vec2 u_depth;\n"      // near, far
  "uniform vec2 u_fog;\n"        // start, end (view distance)
  "uniform float u_shadow_texel;\n"
  "#ifndef u_mirror\nuniform float u_mirror;\n#endif\n"   // the reflection pass (coverage in alpha, not depth)
  "uniform float u_water_y;\n"
  "float shadow_at(vec4 lp, float bias) {\n"
  "  vec3 p = lp.xyz / lp.w * 0.5 + 0.5;\n"
  "  if (p.x < 0.0 || p.y < 0.0 || p.x > 1.0 || p.y > 1.0) return 1.0;\n"
  "  float s = 0.0, t = u_shadow_texel * 1.5;\n"
  "  s += texture(u_shadow, vec3(p.xy + vec2(-t, -t), p.z - bias));\n"
  "  s += texture(u_shadow, vec3(p.xy + vec2( t, -t), p.z - bias));\n"
  "  s += texture(u_shadow, vec3(p.xy + vec2(-t,  t), p.z - bias));\n"
  "  s += texture(u_shadow, vec3(p.xy + vec2( t,  t), p.z - bias));\n"
  "  s += texture(u_shadow, vec3(p.xy, p.z - bias)) * 2.0;\n"
  "  return s / 6.0;\n"
  "}\n"
  // (a battle's effects: the stage darker by u_fxdim, up to four lights at u_fxp, their reach in w; in steps, as the pixels are)
  "uniform mat4 u_fxinv; uniform vec2 u_fxres; uniform float u_fxdim; uniform vec4 u_fxp[4]; uniform vec4 u_fxc[4];\n"
  "vec4 finish(vec3 c, float viewz) {\n"
  "  if (u_mirror < 0.5 && (u_fxdim < 0.999 || u_fxp[0].w > 0.0)) {\n"
  "    vec4 q = u_fxinv * vec4(gl_FragCoord.xy / u_fxres * 2.0 - 1.0, gl_FragCoord.z * 2.0 - 1.0, 1.0); vec3 w = q.xyz / q.w; vec3 add = vec3(0.0);\n"
  "    for (int i = 0; i < 4; i++) { if (u_fxp[i].w <= 0.0) continue; float d = length((w - u_fxp[i].xyz) * vec3(1.0, 0.7, 1.25)) / u_fxp[i].w; float a = clamp(1.0 - d * d, 0.0, 1.0); a = floor(a * a * 10.0 + 0.5) / 10.0; add += u_fxc[i].rgb * a; }\n"
  "    vec3 lf = min(vec3(u_fxdim) + add * 0.36, vec3(0.90)); c = c * lf + 0.04 * min(add, vec3(1.0)); }\n"
  "  c = mix(c, u_haze, smoothstep(u_fog.x, u_fog.y, viewz) * 0.45);\n"
  "  return vec4(c, u_mirror > 0.5 ? 1.0 : clamp((viewz - u_depth.x) / (u_depth.y - u_depth.x), 0.0, 1.0));\n"
  "}\n";

static const char *const terrain_fs =
  // (12-24: a uniform under #ifndef is one that terrain_kinds makes a constant for a kind of map, and IS_SKY
  // to WATER_IS are what a kind's mesh or picture never has: what is left compiles to far less. With nothing
  // defined this is the whole shader, for every map)
  "uniform vec2 u_leaf;\n"
  "#ifndef u_oblique\nuniform int u_oblique;\n#endif\n"
  "uniform float u_shaft;\n"   // the height a shaft's edges end at (DioramaScene.shaft + 16), 0 none
  "#ifndef u_lobed\nuniform float u_lobed;\n#endif\n"   // DioramaScene.lobed, warm
  "#ifndef u_warm\nuniform float u_warm;\n#endif\n"
  "#ifndef u_plain\nuniform float u_plain;\n#endif\n"
  "#ifndef IS_SKY\n#define IS_SKY (v_sky > 0.5)\n#define NOT_SKY (v_sky < 0.5)\n#endif\n"       // (N_SKY quads)
  "#ifndef IS_FAR\n#define IS_FAR (v_far > 0.5)\n#define NOT_FAR (v_far < 0.5)\n#endif\n"       // (N_FAR quads)
  "#ifndef IS_SIDE\n#define IS_SIDE (v_side.z > 0.5)\n#define NOT_SIDE (v_side.z < 0.5)\n#endif\n"   // (a room's side walls, u_side)
  "#ifndef CAVE_IS\n#define CAVE_IS(x) (x)\n#endif\n"     // (N_CAVE)
  "#ifndef WATER_IS\n#define WATER_IS(x) (x)\n#endif\n"   // (water in the picture)
  "uniform sampler2D u_world;\n"
  "uniform sampler2D u_shore;\n"  // r: water's distance to the shore (16ths of 16 pixels)
  "uniform vec2 u_inv_size;\n"
  "uniform vec3 u_eye;\n"
  "uniform float u_time;\n"
  "#ifndef u_red\nuniform float u_red;\n#endif\n"
  "#ifndef u_round\nuniform float u_round;\n#endif\n"      // DioramaScene.round
  "uniform vec2 u_lava[24], u_spike;\n"
  "#ifndef u_sea\nuniform vec4 u_sea;\n#endif\n"         // DioramaScene.sea_rgb; w: 1 a sea round the map, 2 as it crumbles
  "uniform float u_sunk;\n"        // the lowest floor (0, or DioramaScene.sunk)
  "#ifndef u_mark\nuniform vec4 u_mark;\n#endif\n"        // flag mode's block: x0, z0, x1, z1 (x1 < x0: none)
  "uniform vec2 u_bark;\n"
  "uniform float u_deep_rows;\n"   // how many of the bottom rows repeat below the picture
  "#ifndef u_sky_at\nuniform vec2 u_sky_at; uniform float u_sky_h;\n#endif\n"     // DioramaScene.sky_x, sky_z
  "uniform vec3 u_sky;\n"
  "in float v_far; in float v_sky;\n"
  "in vec3 v_world; in vec3 v_n; in vec4 v_light; in vec2 v_uv; in float v_viewz; in vec3 v_ground;\n"
  "in float v_front; flat in vec4 v_side;\n"
  "centroid in vec2 v_uvc; centroid in vec3 v_groundc;\n"
  "#ifndef u_room\nuniform int u_room;\n#endif\n"
  "#ifndef u_under\nuniform vec2 u_under;\n#endif\n"      // the floor block shown under a hedge (DioramaScene.hang_x, hang_z; x -1 none on this map)
  "uniform sampler2D u_facade;\n"
  "uniform sampler2D u_reflect;\n"  // the reflection pass's picture (alpha: something there)
  "uniform vec2 u_inv_screen;\n"
  "uniform float u_has_reflect;\n"
  "out vec4 o;\n"
  "float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
  "float noise(vec2 p) {\n"
  "  vec2 i = floor(p), f = fract(p);\n"
  "  f = f * f * (3.0 - 2.0 * f);\n"
  "  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);\n"
  "}\n"
  // the slope of a few travelling waves (gradient of their height)
  "vec2 waves(vec2 q, float t) {\n"
  "  vec2 g = vec2(0.0);\n"
  "  vec2 k[4] = vec2[4](vec2(0.83, 0.55), vec2(-0.47, 0.88), vec2(0.97, -0.24), vec2(-0.71, -0.70));\n"
  "  float f[4] = float[4](0.21, 0.33, 0.52, 0.81);\n"
  "  float a[4] = float[4](0.26, 0.17, 0.10, 0.06);\n"
  "  float s[4] = float[4](1.1, 1.5, 2.1, 2.9);\n"
  "  for (int i = 0; i < 4; i++) g += a[i] * f[i] * k[i] * cos(dot(k[i], q) * f[i] * 3.0 + t * s[i]);\n"
  "  return g;\n"
  "}\n"
  "void main() {\n"
  "  float fw = fwidth(v_ground.z);\n"
  // an oblique map's trunk goes on below the picture: its last two tile rows again, down and down
  "  vec2 uv = u_room != 0 || (u_under.x >= 0.0 && u_oblique == 0) ? v_uvc : v_uv;\n"
  // a room's wall over the void goes on down below the floor in its own rows: past them it showed the
  // floor's picture behind it, red and brown stains under 47's front corners (12-22, round 20)
  "  if (u_room != 0 && v_n.z > 0.5 && NOT_SIDE && v_side.x > 3.5 && v_groundc.y < 0.0)\n"
  "    uv.y = (floor(v_ground.z + 0.5) - 0.5 - floor(mod(v_side.x - v_groundc.y, v_side.x))) * u_inv_size.y;\n"
  "  bool below = u_oblique != 0 && v_front < 0.5 && uv.y > 1.0;\n"
  "  if (below) uv.y = 1.0 - (u_deep_rows - mod((uv.y - 1.0) / u_inv_size.y, u_deep_rows)) * u_inv_size.y;\n"
  // the cave behind it all (4e): its own picture (diorama_scene.c cave_wall) again and again, each one
  // beside the last moved down, so no row of it comes twice side by side (round 20)
  "  bool cave = CAVE_IS(v_side.y > 0.5 && u_oblique != 0);\n"
  "  if (cave) {\n"
  "    vec2 s = 1.0 / u_inv_size, q = floor(v_uv * s);\n"
  "    q.y += floor(q.x / s.x) * 101.0;\n"
  "    uv = (mod(q, s) + 0.5) * u_inv_size;\n"
  "    below = false;\n"
  "  }\n"
  // (ground that goes on to the grid's edge (44's lava, 4b's swamp and path) is no trunk: its rows as they are)
  "  if (v_n.y > 0.5) below = false;\n"
  // and above it (the tree's crown going on up, diorama_scene.c crown_h): its top two tile rows again
  "  if (u_oblique != 0 && NOT_FAR && uv.y < 0.0) uv.y = mod(uv.y / u_inv_size.y, 16.0) * u_inv_size.y;\n"
  // a backdrop past the picture's side: its last 16 columns again
  "  if (IS_FAR && uv.x > 1.0) uv.x = 1.0 - (16.0 - mod((uv.x - 1.0) / u_inv_size.x, 16.0)) * u_inv_size.x;\n"
  // (a room's wall going on down at the map's edge, under the floor's level: its front's rows back up
  // again, not its last row drawn out in stripes; 12-22, round 20)
  "  if (u_oblique == 0 && v_front > 1.5 && v_groundc.y < -3.5) uv.y += 2.0 * v_groundc.y * u_inv_size.y;\n"
  // (a wall's outer face over the open sky, past the picture's bottom: its last tile row again; round 23)
  "  if (u_oblique == 0 && v_front > 0.5 && v_front < 1.5 && uv.y > 1.0) uv.y = 1.0 - (8.0 - mod((uv.y - 1.0) / u_inv_size.y, 8.0)) * u_inv_size.y;\n"
  "  vec4 w = v_front > 0.5 || cave ? texture(u_facade, uv) : texture(u_world, uv);\n"
  // a room's patterned sky, all round the room and under it: faint, and one colour further off, so the
  // room stays what one looks at
  // (a moat's sheet round the map: its own tiles at random, a spike now and then; a path that leaves the map goes
  // on in the picture's last two tiles; round 23)
  "  if (u_round > 0.5) {\n"
  "    vec2 g = floor(v_ground.xz), b = floor(g / 16.0), s = 1.0 / u_inv_size;\n"
  "    if (IS_SKY) {\n"
  "      float h = fract(sin(dot(b, vec2(12.9898, 78.233))) * 43758.5453), h2 = fract(sin(dot(floor(g / 8.0), vec2(39.346, 11.135))) * 24634.6345);\n"
  "      vec2 at = h < 0.045 && u_spike.x >= 0.0 ? u_spike + mod(g, 16.0) : u_lava[int(h2 * 23.99)] + mod(g, 8.0);\n"
  "      w = texelFetch(u_world, ivec2(at), 0), uv = (at + 0.5) * u_inv_size;\n"
  "    } else if (v_ground.x < 0.0 || v_ground.x > s.x || v_ground.z > s.y) {\n"
  "      vec2 q = floor(v_uv * s);\n"
  "      if (q.x < 0.0) q.x = mod(q.x, 16.0); else if (q.x >= s.x) q.x = s.x - 16.0 + mod(q.x - s.x, 16.0);\n"
  "      if (q.y >= s.y) q.y = s.y - 16.0 + mod(q.y - s.y, 16.0);\n"
  "      w = texelFetch(u_world, ivec2(q), 0), uv = (q + 0.5) * u_inv_size;\n"
  "    }\n"
  "  }\n"
  "  else if (IS_SKY && u_sea.w > 0.5) w = vec4(u_sea.rgb, 0.5);\n"   // (the sea round the map)
  "  else if (IS_SKY) {\n"
  "    if (u_sky_at.x < 0.0 || (v_ground.y > -8.0) != (u_sky_h > 0.0) || (u_sky_h > 0.0 && abs(v_ground.z) > u_sky_h)) discard;\n"
  "    if (u_sky_h > 0.0) {\n"
  "      w = texture(u_world, vec2(u_sky_at.x + floor(mod(v_ground.x, 16.0)) + 0.5, min(floor(abs(v_ground.z)), u_sky_h - 1.0) + 0.5) * u_inv_size);\n"
  // (past the picture's top the same bands back again: its first row over and over was a white sheet;
  // to the sides it thins out into the plain sky)
  "      float past = max(-v_ground.x, v_ground.x - 1.0 / u_inv_size.x);\n"
  "      w.rgb = mix(w.rgb, u_sky, smoothstep(60.0, 180.0, past));\n"
  "    }\n"
  "    else {\n"
  "    w = texture(u_world, (u_sky_at + floor(mod(v_ground.xz, 16.0)) + 0.5) * u_inv_size);\n"
  "    vec2 off = max(max(-v_ground.xz, v_ground.xz - 1.0 / u_inv_size), 0.0);\n"
  "    w.rgb = mix(u_sky, w.rgb, 0.3 * (1.0 - smoothstep(0.0, 110.0, length(off))));\n"
  "    }\n"
  "  }\n"
  // (its own cells far below the room: the plain sky shows, not a second sunset)
  // (and a pattern's cells the same: brighter stripes under 47's front corners, round 23)
  "  if ((u_sky_h > 0.0 || u_sky_at.x >= 0.0) && NOT_SKY && v_n.y > 0.5 && v_ground.y < -40.0) discard;\n"
  // and in under the trunk: its own leaves, 16 columns at a time to the right
  "  for (int k = 0; IS_FAR && k < 4 && (w.a < 0.7 || w.a > 0.8); k++) { uv.x += 16.0 * u_inv_size.x; w = texture(u_world, uv); }\n"
  // below the picture the trunk goes on in its column's lowest bark (16 rows at a time up from the
  // bottom), never its planks, rims or signs (DIORAMA_MAT_DECK)
  "  float row0 = uv.y;\n"
  "  for (int k = 0; below && NOT_FAR && k < 6 && w.a < 0.99; k++) { uv.y -= 16.0 * u_inv_size.y; w = texture(u_world, uv); }\n"
  // none there: the widest run of plain bark on the bottom rows (u_bark: its first column, width)
  "  if (below && NOT_FAR && w.a < 0.99 && u_bark.y > 0.0) {\n"
  "    uv = vec2((u_bark.x + mod(v_uv.x / u_inv_size.x, u_bark.y)) * u_inv_size.x, row0);\n"
  "    w = texture(u_world, uv);\n"
  "  }\n"
  "  if (below && NOT_FAR && w.a < 0.99) discard;\n"
  // an oblique map's side (a cliff's or the trunk's edge seen from the side): the front's own
  // pixels beside the edge, further in the further back it goes (to and fro over 12), so it is bark
  // like the front instead of the edge pixel drawn out into lines
  // (an island's sides are leaves: a piece of the picture that is all leaves)
  // (between 02's deep lobes such a side is a sliver on the screen, its leaves squeezed to thin upright
  // streaks: there the leaves as they lie on the ground's plane behind it, seen from the eye; round 20)
  // (not as it crumbles, u_lobed 0: the pieces turn, and it drew them in long stripes)
  "  if (u_lobed > 0.5 && abs(v_n.x) > 0.5 && v_ground.y < 0.0) {\n"
  "    vec2 g = u_eye.xz + (v_ground.xz - u_eye.xz) * (u_eye.y / (u_eye.y - v_ground.y));\n"
  "    w = texture(u_world, (u_leaf + mod(floor(g * vec2(1.0, 1.2)), 16.0) + 0.5) * u_inv_size);\n"
  "    w.rgb *= 0.8;\n"   // (in the shade of the edge over it, a side)
  "  } else if (u_oblique == 2 && abs(v_n.x) > 0.5 && v_ground.y < 0.0)\n"
  "    w = texture(u_world, (u_leaf + mod(vec2(v_ground.z, -v_ground.y), 16.0)) * u_inv_size);\n"
  "  else if (u_oblique != 0 && abs(v_n.x) > 0.5) {\n"
  "    float back = 12.0 - abs(mod(v_ground.z, 24.0) - 12.0);\n"
  "    vec2 q = vec2(v_ground.x - v_n.x * (0.5 + back), v_ground.z - v_ground.y) * u_inv_size;\n"
  "    if (q.y < 0.0) q.y = mod(q.y / u_inv_size.y, 16.0) * u_inv_size.y;\n"
  "    vec4 s = texture(u_world, q);\n"
  "    if (q.x >= 0.0 && q.x <= 1.0 && q.y >= 0.0 && q.y <= 1.0 && s.a > 0.99) w = s;\n"
  // (a step in the crown is leaves down its side too, not a seam of bark; round 9)
  "    else if (q.x >= 0.0 && q.x <= 1.0 && q.y >= 0.0 && q.y <= 1.0 && s.a > 0.7 && s.a < 0.8 && w.a > 0.7 && w.a < 0.8) {\n"
  // (seen edge-on, many leaves to a screen pixel: their mean, a patch of the crown's top 16 rows (all
  // leaves) round the column it reads; a thin side drew a streaked sliver through the crown, 12-19)
  "      w = s;\n"
  "      if (fw > 1.5) {\n"
  "        vec3 avg = vec3(0.0);\n"
  "        for (int i = 0; i < 4; i++)\n"
  "          for (int j = 0; j < 4; j++) avg += texture(u_world, vec2(q.x + (float(i) - 1.5) * u_inv_size.x, (mod(-v_ground.y + float(j) * 4.0, 16.0) + 0.5) * u_inv_size.y)).rgb;\n"
  "        w.rgb = mix(s.rgb, avg / 16.0, clamp((fw - 1.5) / 1.5, 0.0, 1.0));\n"
  "      }\n"
  "    }\n"
  // a side is bark: never the leaves, mist or planks beside the edge (then the trunk's own bark)
  "    else if (w.a < 0.99 && u_bark.y > 0.0)\n"
  "      w = texture(u_world, vec2((u_bark.x + mod(v_ground.z, u_bark.y)) * u_inv_size.x, 1.0 - (mod(v_ground.y, 16.0) + 0.5) * u_inv_size.y));\n"
  "  }\n"
  // a room's side wall (DioramaScene.side): a piece of the wall's front along it, the right way up and
  // read from left to right by who looks at it; four samples across the pixel (it is seen at a slant)
  "  if (IS_SIDE) {\n"
  "    vec2 g0 = vec2(-v_n.x * v_groundc.z, v_groundc.y), g1 = vec2(-v_n.x * v_ground.z, v_ground.y), gx = dFdx(g1), gy = dFdy(g1);\n"
  "    vec3 sum = vec3(0.0);\n"
  "    for (int i = 0; i < 4; i++) {\n"
  "      vec2 q = g0 + gx * (float(i & 1) * 0.5 - 0.25) + gy * (float(i >> 1) * 0.5 - 0.25);\n"
  "      ivec2 t = ivec2(int(v_side.x) + int(mod(floor(q.x), v_side.z)), int(v_side.y) - 1 - int(mod(floor(q.y), abs(v_side.w))));\n"
  "      sum += v_side.w < 0.0 ? texelFetch(u_facade, t, 0).rgb : texelFetch(u_world, t, 0).rgb;\n"
  "    }\n"
  "    w = vec4(sum * 0.25, w.a);\n"
  "    if (u_shaft > 0.5) w.rgb *= clamp((v_ground.z - v_ground.y) / 16.0, 0.0, 1.0);\n"   // (fading at its top where its front does, and the wall behind: all end at the row they stand on)
  "  }\n"
  // (a hedge's front where the rows above its edge run out of leaves, onto the ground behind a hedge a
  // block deep: its last eight again)
  "  if (u_under.x >= 0.0 && u_oblique == 0 && v_front < 0.5 && v_n.z > 0.5 && v_side.x > 3.5 && w.a > 0.9)\n"
  "    w = texture(u_world, vec2(v_uvc.x, (floor(v_ground.z + 0.5) - 0.5 - floor(mod(v_side.x - v_groundc.y, 8.0))) * u_inv_size.y));\n"
  // (and its front's outermost columns, where the picture has the ground beside the crown: the nearest
  // leaves to either side; grey specks at the front hedges' feet)
  "  if (u_under.x >= 0.0 && u_oblique == 0 && v_front < 0.5 && v_n.z > 0.5 && v_groundc.y > 0.0)\n"
  "    for (int k = 2; k < 14 && w.b > 0.4; k++) w = texture(u_world, vec2(v_uvc.x + float((k & 1) * 2 - 1) * float(k / 2) * u_inv_size.x, uv.y));\n"
  "  if (v_front > 3.5) w = vec4(texelFetch(u_world, ivec2(u_under + mod(floor(v_ground.xz), 16.0)), 0).rgb, 1.0);\n"
  "  else if (v_front > 2.5) w = vec4(0.05, 0.075, 0.03, 1.0);\n"
  "  vec3 alb = w.rgb;\n"
  "  float mat = w.a;\n"            // 1 plain, 0.75 leaves, 0.5 water, 0.25 sky (diorama.h)
  // oblique: off the picture, or its sky (the sky colour is behind), is nothing
  "  if (u_oblique != 0 && v_front < 3.5 && (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || (uv.y > 1.0 && !below) || (mat > 0.15 && mat < 0.35))) discard;\n"
  // below the picture only bark goes on (no leaves, water or sky)
  "  if (u_oblique != 0 && u_round < 0.5 && v_front < 0.5 && NOT_FAR && v_uv.y > 1.0 && mat < 0.9 && v_side.y < 0.5) discard;\n"
  "  vec3 n = v_n;\n"
  // an oblique map's walls seen from behind (through a slot in the trunk's top, the inside of a side
  // that goes on down deep) are nothing: round 10, a long strip leaning in the sky by the trunk
  // (east, west and north faces only: a +z normal is also a leaning face's tread, N_UPF, a lid)
  "  if (u_oblique != 0 && NOT_FAR && (abs(n.x) > 0.5 || n.z < -0.5) && dot(n, u_eye - v_world) < 0.0) discard;\n"
  "  bool sky = mat > 0.15 && mat < 0.35 && n.y > 0.5;\n"
  "  bool water = WATER_IS(mat > 0.4 && mat < 0.6 && n.y > 0.5);\n"
  "  if (u_mirror > 0.5 && (water || v_world.y < u_water_y + 0.05)) discard;\n"
  "  if (!water) {\n"
  "    float ndl = max(dot(n, u_L), 0.0);\n"
  // planks the game drew on an oblique map's wall (a nub of deck under its front; the plank colours
  // are the light ones, red over 0.8, the bark's are darker): lit
  // as the deck they belong to, so they read as planks, not a pale patch on the bark (round 10)
  "    if (u_oblique != 0 && mat > 0.976 && mat < 0.99 && n.y < 0.5 && (w.r > 0.8 || mat > 0.982)) ndl = max(u_L.y, 0.0);\n"
  // an oblique map's leaves (the crown, one mass) take the same light on every side, so its
  // fronts, tops and sides read as one body of leaves, not boxes (round 12)
  "    if (u_oblique != 0 && NOT_FAR && mat > 0.6 && mat < 0.9) ndl = max(u_L.y, 0.0);\n"
  // and its bark's sides (a corner where the wall steps back, seen edge-on) the light of the fronts
  // beside them, so a corner doesn't stand out of the bark as a pale ridge (round 12)
  "    else if (u_oblique != 0 && NOT_FAR && abs(n.x) > 0.5) ndl = max(u_L.z, 0.0);\n"
  // (a dais's steps, DIORAMA_MAT_STEP, are a pixel high each: past their own shadows, which lay over
  // every light tread and turned the picture's cream lines grey; a figure's or a wall's stays; round 19)
  // (a wall's top that climbs, DIORAMA_MAT_RAMP: the steps' fronts as their tops)
  "    bool ramp = u_oblique == 0 && v_front < 0.5 && mat > 0.991 && mat < 0.994;\n"
  "    if (ramp && n.z > 0.5) ndl = max(u_L.y, 0.0);\n"
  "    float bias = ramp || (u_oblique == 0 && mat > 0.986 && mat < 0.991) ? 0.012 : 0.0015;\n"
  // a hedge's rounded top in a room (05) is one body of leaves: the little steps down its sides take
  // its top's light (in their own shade they were a grey comb; round 20)
  "    bool hedge = u_room != 0 && mat > 0.6 && mat < 0.9 && abs(n.x) > 0.5 && NOT_SIDE;\n"
  "    if (hedge) ndl = max(u_L.y, 0.0) * 0.8;\n"
  // (a wall's top right in front of the back wall's, DIORAMA_MAT_LEDGE: the step up threw a grey block over each
  // joint, five in a row in 41; round 21)
  "    bool ledge = u_room != 0 && v_front < 0.5 && n.y > 0.5 && mat > 0.982 && mat < 0.986;\n"
  "    float sh = IS_FAR || hedge || ledge ? 1.0 : ndl > 0.0 ? shadow_at(v_light, bias) : 0.0;\n"
  // an oblique map's tall trunk throws long hard shadows across the decks: half as dark, so a deck
  // still reads as one floor
  // (an island is a flat meadow in the open sun: the shadows on it as on any other map)
  "    if (u_oblique == 1 || (u_oblique == 2 && v_n.y < 0.5)) sh = mix(0.7, 1.0, sh);\n"
  // a hedge over its trunks: the shade between its trees on the ground (DioramaScene.dusk), a warm dark
  // brown, the drawing's tan; darker still under the leaves; and the seams between its crowns
  "    if (u_under.x >= 0.0 && u_oblique == 0) {\n"
  "      vec3 dk = texture(u_shore, v_ground.xz * u_inv_size).rgb;\n"
  "      if (n.y > 0.5 && v_ground.y < 0.5 && v_front < 3.5) alb = mix(alb, vec3(0.30, 0.205, 0.085), min(dk.g * 1.3, 1.0));\n"
  "      else if (v_front > 3.5) alb = mix(alb, mix(vec3(0.36, 0.25, 0.10), vec3(0.06, 0.043, 0.02), smoothstep(0.6, 0.98, dk.g)), min(dk.g * 1.3, 1.0));\n"
  "      else if (v_front > 2.5) alb = vec3(0.045, 0.034, 0.018);\n"
  "      else if (mat > 0.6 && mat < 0.9) alb *= 1.0 - 0.55 * dk.b;\n"
  "    }\n"
  // (the sun's shadow on this ground as warm as that shade, less so where it thins out: a grey edge
  // stood round the brown, the user)
  "    vec3 amb = u_amb;\n"
  "    if (u_under.x >= 0.0 && u_oblique == 0 && n.y > 0.5 && v_ground.y < 0.5 && (v_front < 0.5 || v_front > 3.5))\n"
  "      amb *= mix(vec3(1.0), mix(vec3(1.20, 1.0, 0.72), vec3(1.16, 0.96, 0.62), min(texture(u_shore, v_ground.xz * u_inv_size).g * 3.0, 1.0)), 1.0 - sh);\n"
  "    if (u_warm > 0.5 && n.y > 0.5) amb *= mix(vec3(1.0), vec3(1.22, 1.02, 0.66), (1.0 - sh) * smoothstep(0.0, 0.14, alb.r - alb.b));\n"   // (materials.txt shade=warm; blue stone stays blue)
  // the shade on a red or orange room's floor (DioramaScene.red_floor) as warm, not lighter: the cool fill turned the
  // cream lines grey-blue there, 3e's bricks along the parapet, 48's steps (12-22, round 20; not a
  // blue thing's own colour, and nothing in the sun)
  // (and on a cream floor with orange or brown lines, less: cream_floor in diorama_scene.c; round 21)
  "    float red = u_red;\n"
  "    if (u_room != 0 && u_under.x < 0.0 && n.y > 0.5 && v_ground.y < 7.0) red = max(red, texture(u_shore, v_ground.xz * u_inv_size).g);\n"
  "    if (red > 0.0 && n.y > 0.5 && alb.r > alb.b - 0.02) amb *= mix(vec3(1.0), vec3(1.20, 0.97, 0.62), red * (1.0 - sh));\n"
  "    vec3 c = alb * (amb + u_sun * ndl * sh);\n"
  // (and the bark in shade keeps its grain: never below half its own colour; 12-18 round 8)
  "    if (u_oblique == 1 || (u_oblique == 2 && v_n.y < 0.5)) c = max(c, alb * 0.68);\n"
  // (4c, blue pillars on black: the rock's dark blues went to a purple black; round 23)
  "    if (u_plain > 0.5 && v_n.y < 0.9) c = max(c, alb * vec3(1.10, 1.12, 1.18));\n"
  // a room's upright walls and furniture fronts (v_front 2) in shade keep most of their colour: 06's
  // rock-face gate, the room's centrepiece, went murky brown under the sun's grazing light (round 11)
  "    if (u_oblique == 0 && v_front > 1.5 && v_front < 2.5) c = max(c, alb * 0.8);\n"
  // (and a picture set in a wall: 3a's gold plaques were grey in it; round 23)
  "    else if (u_room != 0 && n.z > 0.5 && v_front > 0.5 && v_front < 1.5 && v_ground.y > -1.0) c = max(c, alb * 0.76);\n"
  // (46's throne, a room in the sea: its red cushions went dark brown under its bright red back; round 23)
  "    if (u_room == 0 && u_red > 0.0 && v_ground.y > 1.5 && alb.r > alb.g * 2.6) c = max(c, alb * 0.74);\n"
  // (a lit sign on a wall's front, materials.txt inset.glow: its own colours, 36's "casino" went grey on
  // purple in the shade; 12-22 round 20)
  "    if (u_oblique == 0 && v_front > 0.5 && v_front < 2.5 && mat > 0.990 && mat < 0.994) c = max(c, alb * 1.02);\n"
  // (a warp's swirl on the floor, flat.glow: the back wall's shadow cut 2d's in two)
  "    if (u_room != 0 && v_front < 0.5 && n.y > 0.5 && mat > 0.995 && mat < 0.998) c = alb * 1.08;\n"
  // and its side walls: a shade darker than the fronts, never black
  "    if (IS_SIDE) c = max(c, alb * 0.62);\n"
  // open sky far below: its own light, no shadow falls on it
  "    if (sky) c = alb * 1.02;\n"
  // the forest far below (a backdrop): in open daylight, as bright as the game draws it
  "    if (IS_FAR) c = alb;\n"
  // leaves: light through their edges, warmer where the sun reaches
  "    if (mat > 0.6 && mat < 0.9) c += alb * u_sun * 0.18 * sh * (1.0 - n.y * 0.5);\n"
  "    o.rgb = c;\n"
  // mist on an oblique map's bark (DIORAMA_MAT_MIST + how much the game drew): soft cream drifting
  // through where the game drew it, on the bark itself, so it never covers what is in front
  "    if (u_oblique != 0 && mat > 0.905 && mat < 0.975 && abs(v_n.x) < 0.5) {\n"
  "      float a0 = texture(u_world, v_uv).a * 255.0 - 232.0;\n"
  // (softened over 9 x 9 pixels when the colours were made: build_colours)
  "      float m = clamp(a0, 0.0, 15.0) / 15.0;\n"
  "      vec2 pp = v_uv / u_inv_size;\n"
  "      float f = 0.6 * noise(pp * vec2(0.05, 0.11) + vec2(-u_time * 0.35, 0.0)) + 0.4 * noise(pp * vec2(0.13, 0.26) + vec2(-u_time * 0.8, u_time * 0.1));\n"
  "      float k = smoothstep(0.10, 0.45, m * (0.6 + 0.6 * f));\n"
  "      vec3 mc = mix(vec3(0.93, 0.90, 0.82), vec3(1.0, 0.98, 0.92), f);\n"
  // (its thin edge a warm tan, so the dark bark under it never turns grey; round 12)
  "      mc = mix(vec3(0.86, 0.70, 0.46), mc, smoothstep(0.2, 0.8, k));\n"
  "      o.rgb = mix(o.rgb, mc * (u_amb + u_sun * 0.8), k * 0.92);\n"
  "    }\n"
  "  } else {\n"
  // water: the game's colour only as a hue; long swells and fine ripples tilt it, the world above
  // and the sky show in it (the reflection pass), the sun glints; clear with light on the bottom in
  // the shallows, deep further out, foam along the shore
  "    vec2 q = v_ground.xz;\n"
  "    float t = u_time;\n"
  "    vec2 g = waves(q, t) * 0.55;\n"
  "    g += 0.30 * (vec2(noise(q * 0.45 + vec2(t * 0.55, t * 0.25)), noise(q * 0.45 + vec2(-t * 0.35, t * 0.5) + 17.0)) - 0.5);\n"
  "    g += 0.16 * (vec2(noise(q * 1.25 - t * 0.9), noise(q.yx * 1.25 + t * 0.8 + 5.0)) - 0.5);\n"
  "    n = normalize(vec3(-g.x, 1.0, -g.y));\n"
  "    float shore = texture(u_shore, v_uv).r * 16.0;\n"
  "    if (IS_SKY) shore = min(shore + length(max(max(-v_uv, v_uv - 1.0), 0.0) / u_inv_size), 15.0);\n"
  "    if (IS_SKY && u_sea.w > 1.5) shore = 15.0;\n"   // (the sea under a crumbling map: no foam where it stood)
  "    float deep_t = smoothstep(0.4, 8.0, shore);\n"
  "    if (u_sea.w > 0.5) deep_t *= 0.5;\n"   // (a whole view of deep water was navy, where the game draws a bright blue)
  "    vec3 tint = vec3(0.0);\n"
  "    for (int i = -1; i <= 2; i++)\n"
  "      for (int j = -1; j <= 2; j++) tint += texture(u_world, v_uv + (vec2(float(i), float(j)) - 0.5) * 7.0 * u_inv_size).rgb;\n"
  "    tint /= 16.0;\n"
  // (a sea is one colour in and out of the picture; past it the shore is as far as the picture's edge
  // and what that is from the shore)
  "    if (u_sea.w > 0.5) tint = u_sea.rgb;\n"
  "    vec3 hue = tint / max(max(tint.r, max(tint.g, tint.b)), 0.05);\n"
  "    vec3 deep = mix(vec3(0.03, 0.20, 0.44), hue * 0.36, 0.25);\n"
  "    vec3 shallow = mix(vec3(0.16, 0.62, 0.68), hue * 0.70, 0.25);\n"
  "    vec3 body = mix(shallow, deep, deep_t);\n"
  "    float sh = shadow_at(v_light, 0.0015);\n"
  "    float ndl = max(dot(n, u_L), 0.0);\n"
  "    vec3 c = body * (u_amb * 1.05 + u_sun * (0.30 + 0.70 * ndl) * sh);\n"
  // light caught on the bottom in the shallows: a web that drifts
  // (12-24: only where it adds anything. Past 8.5 from the shore deep_t is 1, and in full shadow sh is 0: there
  // it added exactly nothing, at the price of two of the nine noises a water pixel ran. A sea's deep_t is halved)
  "    if ((shore < 8.5 || u_sea.w > 0.5) && sh > 0.0) {\n"
  "    vec2 cp = q * 0.42 + g * 2.0;\n"
  "    float c1 = noise(cp + vec2(t * 0.30, t * 0.18)), c2 = noise(cp * 1.6 - vec2(t * 0.22, -t * 0.27) + 3.1);\n"
  "    float cau = pow(clamp(1.0 - abs(c1 - c2) * 3.0, 0.0, 1.0), 5.0);\n"
  "    c += vec3(0.75, 0.95, 0.90) * cau * (1.0 - deep_t) * 0.30 * sh;\n"
  "    }\n"
  "    vec3 V = normalize(u_eye - v_world);\n"
  "    vec3 R = reflect(-V, n);\n"
  "    vec3 sky = mix(u_haze * vec3(0.92, 0.96, 1.02), vec3(0.38, 0.56, 0.86), clamp(R.y * 1.2, 0.0, 1.0));\n"
  "    if (u_haze.b < 0.3) sky = u_haze * 1.4;\n"
  "    float ndv = max(dot(n, V), 0.0);\n"
  "    float fres = 0.20 + 0.65 * pow(1.0 - ndv, 3.0);\n"
  "    c = mix(c, sky, fres);\n"
  // what stands by the water, mirrored in it, clearer than the sky (calm water at a slant)
  "    if (u_has_reflect > 0.0) {\n"
  "      vec4 rf = texture(u_reflect, gl_FragCoord.xy * u_inv_screen + n.xz * vec2(0.012, 0.018));\n"
  "      c = mix(c, rf.rgb * vec3(0.84, 0.91, 0.97), rf.a * min(fres + 0.50, 0.85) * u_has_reflect);\n"
  "    }\n"
  // the sun: a sharp glint and a soft sheen
  "    float rl = max(dot(R, u_L), 0.0);\n"
  "    if (sh > 0.0) c += u_sun * (pow(rl, 700.0) * 2.6 + pow(rl, 60.0) * 0.22) * sh;\n"   // (in full shadow: nothing)
  // foam: a soft broken line that comes and goes along the shore
  // (12-24: only within 2.75 of the shore. `edge` is at least shore - 0.7 - 0.4, so further out it is past 1.6,
  // the first factor is 1 - 1 and the foam exactly nothing: three more noises a pixel for most of the water)
  "    if (shore < 2.75) {\n"
  "    float edge = shore + 0.7 * sin(t * 1.3 + q.x * 0.27 + q.y * 0.19) + 0.8 * (noise(q * 0.5 + t * 0.3) - 0.5);\n"
  "    float foam = (1.0 - smoothstep(0.0, 1.6, edge)) * smoothstep(0.30, 0.75, noise(q * 0.9 - t * 0.6) * 0.6 + noise(q * 2.3 + t * 0.4) * 0.4);\n"
  "    c = mix(c, vec3(0.95, 0.97, 1.0) * (u_amb + u_sun * sh), clamp(foam, 0.0, 1.0) * 0.7);\n"
  "    }\n"
  "    o.rgb = c;\n"
  "  }\n"
  "  vec3 c = o.rgb;\n"
  // below the ground: darker the deeper (holes read as holes). Not on an oblique map: there the
  // trunk goes on below the lowest deck and stays bark in the same light (round 12: it went near
  // black with a hard edge at height 0)
  "  if (!sky && NOT_FAR && u_oblique == 0) c *= mix(0.35, 1.0, clamp((v_ground.y - u_sunk + 14.0) / 14.0, 0.0, 1.0));\n"
  // a soft dark band at the foot of anything standing (cheap ambient occlusion; flat maps' ground is 0)
  "  if (v_n.y < 0.5 && u_oblique == 0) c *= mix(0.72, 1.0, clamp((v_world.y - u_sunk) / 6.0 + 0.4, 0.0, 1.0));\n"
  // flag mode: the block glows, its outline pulses yellow (tops and sides alike)
  "  if (u_mark.z > u_mark.x) {\n"
  "    vec2 q = v_world.xz - v_n.xz * 0.5;\n"
  "    if (q.x >= u_mark.x && q.x <= u_mark.z && q.y >= u_mark.y && q.y <= u_mark.w) {\n"
  "      float e = min(min(q.x - u_mark.x, u_mark.z - q.x), min(q.y - u_mark.y, u_mark.w - q.y));\n"
  "      float pulse = 0.5 + 0.5 * sin(u_time * 6.0);\n"
  "      c = mix(c, vec3(1.0, 0.9, 0.2), 0.30 + 0.15 * pulse);\n"
  "      if (e < 1.6 || (v_n.y < 0.5 && fract(v_world.y / 4.0) < 0.15)) c = mix(c, vec3(1.0, 0.95, 0.3), 0.6 + 0.4 * pulse);\n"
  "    }\n"
  "  }\n"
  "  o = finish(c, v_viewz);\n"
  "  if (IS_SKY && u_sky_h > 0.0) o.rgb = c;\n"   // (no haze on it: it is the air itself)
  "}\n";

enum { SPRITE_FLOATS = 21 };   // a sprite card's vertex: a_foot, a_uv, a_fx, a_leaf, a_refl, a_flat, a_rise, a_behind, a_cell

static const char *const sprite_vs =
  "layout(location = 0) in vec4 a_foot;\n"   // foot x, foot z, dx, dy (dy up the card from the ground)
  "layout(location = 1) in vec2 a_uv;\n"
  "layout(location = 2) in vec3 a_fx;\n"     // flash towards white, alpha, z for the depth (DioramaSprite.depth_z)
  "layout(location = 3) in vec4 a_leaf;\n"
  "layout(location = 4) in float a_refl;\n"
  "layout(location = 6) in float a_rise;\n"   // DioramaSprite.rise: the ground's height under it
  "layout(location = 5) in float a_flat;\n"  // DioramaSprite.flat: 0 standing, else 1 + the ground it lies on  // DioramaSprite.refl_dz   // DioramaSprite.leaf_x/z + 1 (0 none: a bush card leaves it unset), leaf_h, leaf_row
  "layout(location = 7) in float a_deep;\n"  // a room's card: how far behind its foot its shadow is cast from (unset on figures)
  "layout(location = 8) in float a_behind;\n"   // DioramaSprite.behind: how much less near its depth is (unset on cards)
  // its picture's first and last pixel in the atlas (unset, 0 0 0 1, on the other cards): what the fragment shaders read
  // is kept inside them. centroid (below) alone left a line of the floor between the halves of a figure on the Thor's
  // GPU, on the steps that put its middle on a row of the screen: the read fell just past the edge, on a clear row (12-27)
  "layout(location = 9) in vec4 a_cell;\n"
  "flat out vec4 v_cell;\n"
  "uniform mat4 u_vp, u_light, u_view;\n"
  "uniform vec3 u_up;\n"                     // the camera's up: the card faces the camera
  "uniform int u_upright;\n"                 // the shadow pass: cards stand straight up
  "uniform float u_sink;\n"                 // the shadow pass: how far a room's props stand in the ground
  "uniform float u_near_by;\n"              // how much nearer than where it stands its depth is (20; an oblique map's cliffs, more)
  "uniform vec3 u_eye;\n"
  "uniform float u_mirror, u_water_y, u_water_level;\n"   // the reflection pass; the mirror, the water's surface
  // centroid: with multisampling a pixel on a card's edge is shaded at its centre, outside the
  // card, and would read the next picture in the atlas (mostly clear: a see-through seam where two
  // cards of a figure meet, or a stray line of another piece)
  "centroid out vec2 v_uv; out vec4 v_light; out float v_viewz; out float v_depth; out vec2 v_fx;\n"
  "out vec2 v_card; flat out vec4 v_leaf;\n"
  "void main() {\n"
  "  v_fx = a_fx.xy;\n"
  "  v_cell = a_cell;\n"
  "  v_leaf = a_leaf;\n"
  "  v_card = vec2(a_foot.x + a_foot.z, a_foot.w);\n"
  "  vec3 upright = vec3(a_foot.x + a_foot.z, a_rise + a_foot.w, a_foot.y);\n"
  "  vec3 facing = vec3(a_foot.x + a_foot.z, a_rise, a_foot.y) + u_up * a_foot.w;\n"
  "  v_uv = a_uv;\n"
  "  v_light = u_light * vec4(upright - vec3(0.0, 0.0, a_deep), 1.0);\n"   // (as far back: not in its own shadow)
  "  v_viewz = -(u_view * vec4(upright, 1.0)).z;\n"
  "  vec4 cu = u_vp * vec4(upright - vec3(0.0, u_sink, a_deep), 1.0);\n"
  // depth: as if a little nearer the camera than where it stands. The game draws a figure over
  // the wall row in front of its block (it stands on a ledge, at a counter); only scenery well in
  // front of it hides it (12 hid the legs of whoever stood right behind a wall, see-through: a third of
  // the player in every dungeon corridor, more of a follower; 12-23, round 23)
  // (right behind a wall 12, a_behind: its legs are behind the wall, faintly through it; the owner's choice, 12-23, "3B")
  "  bool over = a_fx.z >= 150.0;\n"          // a battler drawn over the scenery in its way: before all of it, and among what is there as it stands
  "  vec3 at = upright + vec3(0.0, 0.0, over ? 0.0 : a_fx.z);\n"
  "  vec4 cb = u_vp * vec4(at + normalize(u_eye - at) * min(u_near_by - a_behind, 0.7 * length(u_eye - at)), 1.0);\n"
  "  v_depth = (cb.z / cb.w * 0.5 + 0.5) * (over ? 0.02 : 1.0);\n"
  // the reflection pass: the card as it is drawn (facing the camera), flipped down (an upright card
  // mirrored would be squashed to a sliver from this high camera): a figure's from the water's
  // edge just in front of it, so the bank doesn't hide it, none away from the water (a_refl < 0:
  // hung from its feet a whole figure's length would still reach water a tile off); a bush's
  // (a_refl 0, unset) from its foot
  "  if (u_mirror > 0.5) {\n"
  "    vec3 f = vec3(a_foot.x + a_foot.z, 2.0 * u_water_y, a_foot.y);\n"
  "    if (a_refl > 0.0) f += vec3(0.0, u_water_level - u_water_y, a_refl);\n"
  "    cu = a_refl < 0.0 ? vec4(0.0, 0.0, -2.0, 1.0) : u_vp * vec4(f - u_up * a_foot.w, 1.0);\n"
  "  }\n"
  "  gl_Position = u_upright != 0 || u_mirror > 0.5 ? cu : u_vp * vec4(facing, 1.0);\n"
  // a card lying flat (DioramaSprite.flat: a warp's swirl over the floor's): on the ground, its top
  // row away from the camera as the game draws it; no reflection
  "  if (a_flat > 0.5) {\n"
  "    vec3 lie = vec3(a_foot.x + a_foot.z, a_rise + a_flat - 1.0 + 0.05, a_foot.y - a_foot.w);\n"
  "    v_light = u_light * vec4(lie, 1.0);\n"
  "    v_viewz = -(u_view * vec4(lie, 1.0)).z;\n"
  "    vec4 cl = u_vp * vec4(lie + normalize(u_eye - lie) * 0.3, 1.0);\n"
  "    v_depth = cl.z / cl.w * 0.5 + 0.5;\n"
  "    gl_Position = u_mirror > 0.5 ? vec4(0.0, 0.0, -2.0, 1.0) : u_vp * vec4(lie, 1.0);\n"
  "  }\n"
  "}\n";

static const char *const sprite_fs =
  "uniform sampler2D u_atlas;\n"
  "uniform float u_least;\n"   // the least of the sun a figure gets (a card 0)
  "uniform int u_ghost;\n"     // the second pass: what scenery hides, as a see-through silhouette
  "centroid in vec2 v_uv; in vec4 v_light; in float v_viewz; in float v_depth; in vec2 v_fx;\n"
  "in vec2 v_card; flat in vec4 v_leaf, v_cell;\n"
  // the bushes (u_facade: their pictures, alpha 1 on a leaf), as the foliage cards draw them
  "uniform sampler2D u_facade;\n"
  "uniform vec2 u_inv_size;\n"
  "uniform float u_time, u_rustle;\n"
  "uniform vec2 u_player;\n"
  "out vec4 o;\n"
  // A figure standing in a bush has its legs in the leaves, as in grass: its lowest 6 pixels, all
  // across, take the bush's picture (its columns repeated across the figure), so no edge of a
  // bush cuts through a figure. The bushes write no depth: no other bush hides a figure (the game
  // draws them over every bush; a bush in front would cut pieces out of one behind it). A figure
  // in a dirt mound has its feet in the earth the same way (its lowest 3 pixels).
  "vec4 leaf_at() {\n"
  "  if (v_leaf.x < 0.5 || v_card.y >= v_leaf.z) return vec4(0.0);\n"
  "  float bx = v_leaf.x - 1.0, z0 = v_leaf.y - 1.0, s = max(v_card.y, 0.0);\n"
  "  float sway = 0.0;\n"
  "  if (v_leaf.z > 4.0) {\n"
  "    sway = 0.7 * sin(u_time * 1.7 + bx * 0.21 + z0 * 0.13);\n"
  "    float dp = length(u_player - vec2(bx + 8.0, z0 + 10.0));\n"
  "    if (dp < 12.0) sway += 1.6 * u_rustle * (1.0 - dp / 12.0) * sin(u_time * 15.0 + bx);\n"
  "  }\n"
  "  vec2 p = vec2(bx + mod(floor(v_card.x - sway * s / 16.0) - bx, 16.0), v_leaf.w - floor(s)) + 0.5;\n"
  "  vec4 l = texture(u_facade, p * u_inv_size);\n"
  "  return l.a > 254.5 / 255.0 ? l : vec4(0.0);\n"
  "}\n"
  "void main() {\n"
  "  vec4 t = texture(u_atlas, v_cell.z > 0.0 ? clamp(v_uv, v_cell.xy, v_cell.zw) : v_uv);\n"
  "  if (t.a < 0.5) discard;\n"
  "  vec4 leaf = leaf_at();\n"
  "  if (leaf.a > 0.5) t.rgb = leaf.rgb;\n"
  // see-through as a screen door, so depth stays simple
  "  if (v_fx.y < 0.999 && fract(sin(dot(floor(gl_FragCoord.xy), vec2(12.9898, 78.233))) * 43758.5453) > v_fx.y) discard;\n"
  // (a figure takes a third of any shadow lying on it, its own on the ground stays: a room's boss in the shade of
  // its throne or a column was the dimmest thing there, 49, 43, 3c, 46; 12-23, round 23)
  "  float sh = mix(u_least, 1.0, shadow_at(v_light, 0.004));\n"
  "  vec3 c = t.rgb * (u_amb * 1.12 + u_sun * 0.55 * sh);\n"
  // (a card's flame, diorama_scene.c alpha 0xfc: its own colour, bright in any light)
  "  if (t.a > 0.985 && t.a < 0.99) c = max(c, t.rgb * 1.05);\n"
  "  c = mix(c, vec3(1.0, 0.97, 0.92), v_fx.x);\n"
  "  o = finish(c, v_viewz);\n"
  // (a battle's hit is as white on the darkened stage)
  "  if (u_mirror < 0.5 && (u_fxdim < 0.999 || u_fxp[0].w > 0.0)) o.rgb = mix(o.rgb, vec3(0.97, 0.95, 0.90), v_fx.x);\n"
  "  if (u_ghost != 0) o = vec4(mix(c, vec3(0.55, 0.65, 1.0), 0.35), 0.5);\n"
  "  gl_FragDepth = u_mirror > 0.5 ? gl_FragCoord.z : v_depth;\n"
  "}\n";

// the dirt mounds (DioramaScene.mounds): domes over the plane, coloured by the ground's picture under
// them. a_pos.w: the height above the ground there
static const char *const mound_vs =
  "layout(location = 0) in vec4 a_pos;\n"
  "layout(location = 1) in vec2 a_chunk;\n"
  "layout(location = 2) in vec3 a_n;\n"
  "uniform mat4 u_vp, u_light, u_view;\n"
  "uniform vec2 u_inv_size;\n"
  "out vec3 v_n; out vec4 v_light; out vec2 v_uv; out float v_viewz; out float v_rise;\n"
  "uniform float u_mirror, u_water_y;\n"
  "void main() {\n"
  "  vec3 n = a_n;\n"
  "  v_uv = a_pos.xz * u_inv_size;\n"
  "  v_rise = a_pos.w;\n"
  "  vec3 w = crumble(a_pos.xyz, a_chunk, n);\n"
  "  v_n = n;\n"
  "  v_light = u_light * vec4(w, 1.0);\n"
  "  if (u_mirror > 0.5) w.y = 2.0 * u_water_y - w.y;\n"
  "  v_viewz = -(u_view * vec4(w, 1.0)).z;\n"
  "  gl_Position = u_vp * vec4(w, 1.0);\n"
  "}\n";

static const char *const mound_fs =
  "uniform sampler2D u_world;\n"
  "in vec3 v_n; in vec4 v_light; in vec2 v_uv; in float v_viewz; in float v_rise;\n"
  "out vec4 o;\n"
  "void main() {\n"
  "  vec3 alb = texture(u_world, v_uv).rgb;\n"
  "  vec3 n = normalize(v_n);\n"
  "  float ndl = max(dot(n, u_L), 0.0);\n"
  "  float sh = ndl > 0.0 ? shadow_at(v_light, 0.003) : 0.0;\n"
  // a little darker where it meets the ground, as earth heaped up
  "  float ao = mix(0.78, 1.0, smoothstep(0.0, 2.5, v_rise));\n"
  "  vec3 c = alb * (u_amb * (0.75 + 0.25 * n.y) * ao + u_sun * ndl * sh);\n"
  "  o = finish(c, v_viewz);\n"
  "}\n";

// Props (DioramaScene.prop, modelled in Big Baba Asset Studio): their meshes in map pixels, each
// corner showing a pixel of the picture (u_facade, alpha 0 where the background is cut away) or
// its own colour, lit like the terrain. The shadow pass draws them with u_vp the light's.
static const char *const prop_vs =
  "layout(location = 0) in vec3 a_pos;\n"
  "layout(location = 1) in vec2 a_uv;\n"      // map pixels; x < 0: none, the colour
  "layout(location = 2) in vec3 a_n;\n"
  "layout(location = 3) in vec3 a_col;\n"
  "layout(location = 4) in vec2 a_chunk;\n"   // the crumble: the prop falls as one
  "uniform mat4 u_vp, u_light, u_view;\n"
  "uniform vec2 u_inv_size;\n"
  "uniform float u_mirror, u_water_y;\n"
  "uniform float u_near_by;\n"   // (a floor's chests: as near as the figures are taken, sprite_vs, or a wall in front hides them)
  "uniform vec3 u_eye;\n"
  "uniform vec3 u_L;\n"
  "out vec3 v_world; out vec3 v_n; out vec4 v_light; out vec2 v_uv; out float v_viewz; out vec3 v_col; out float v_tex; out float v_facing; out float v_warm; out float v_open; out float v_fade; out float v_cloth;\n"
  "void main() {\n"
  "  v_tex = a_uv.x < -0.5 ? 0.0 : 1.0;\n"
  // (a face on a pixel's edge shows the pixel inside it, as the terrain's sides do)
  "  v_uv = (a_uv - a_n.xz * 0.5) * u_inv_size;\n"
  "  v_col = a_col;\n"
  // how a face with a picture is lit (diorama.h DIORAMA_PROP_FLAME, _GLOW, _WALL, _FIGURE, _RIM): 2 ... 6; _WARM a wall (4) with v_warm, _OPEN one with v_open
  "  if (v_tex > 0.5 && a_col.r + a_col.g < 0.001 && a_col.b < 0.069) v_tex = 1.0 + floor(a_col.b * 255.0 + 0.5);\n"
  "  bool rock = v_tex > 16.5 && v_tex < 17.5; if (rock) v_tex = 5.0;\n"   // (DIORAMA_PROP_ROCK)
  "  v_cloth = v_tex > 17.5 ? 0.0 : v_tex > 15.5 ? 2.0 : v_tex > 14.5 ? 1.0 : 0.0; if (v_cloth > 0.5) v_tex = 1.0;\n"   // (DIORAMA_PROP_CLOTH, DIORAMA_PROP_GROUND)
  "  v_fade = v_tex > 11.5 ? v_tex - 11.0 : 0.0; if (v_tex > 11.5) v_tex = 4.0;\n"   // (DIORAMA_PROP_FADE 1, DIORAMA_PROP_LOW 2: a wall else)
  "  v_open = v_tex > 10.5 ? 1.0 : 0.0; if (v_tex > 10.5) v_tex = 4.0;\n"
  "  if (v_fade > 3.5) v_fade = 3.0; else if (v_fade > 2.5) v_fade = 0.0, v_open = 2.0;\n"   // (DIORAMA_PROP_DEEP 3; DIORAMA_PROP_SHADE)
  "  if (v_tex > 9.5) v_tex = 5.25;\n"   // (DIORAMA_PROP_NO_SHADOW: a figure (5), left out by depth_prop_fs)
  "  bool chest = a_uv.x < -1.5;\n"
  "  v_warm = v_tex > 6.5 ? (v_tex - 6.0) / 3.0 : 0.0; if (v_tex > 6.5) v_tex = 4.0;\n"
  "  if (rock) v_warm = -1.0;\n"
  "  if (chest) v_warm = -2.0;\n"
  "  vec3 n = a_n;\n"
  "  vec3 w = crumble(a_pos, a_chunk, n);\n"
  "  v_world = w; v_world.y -= chunk_up(a_chunk); v_n = n;\n"
  // (as a figure: in the shade of what stands between it and the sun, itself not counted)
  "  v_light = u_light * vec4(v_tex > 4.5 ? w + u_L * 22.0 : w, 1.0);\n"
  "  if (u_mirror > 0.5) w.y = 2.0 * u_water_y - w.y, n.y = -n.y;\n"
  "  vec3 vw = (u_view * vec4(w, 1.0)).xyz;\n"
  "  v_viewz = -vw.z;\n"
  "  v_facing = -dot(mat3(u_view) * n, vw);\n"
  // (an outline's own steps never show over the thing: it goes back along the line of sight, not into the floor)
  "  if (v_tex > 5.5) w += normalize(transpose(mat3(u_view)) * vw) * clamp(a_pos.y, 0.0, 4.0);\n"
  "  gl_Position = u_vp * vec4(w, 1.0);\n"
  "  if (u_near_by > 0.0) {\n"
  "    vec4 cb = u_vp * vec4(w + normalize(u_eye - w) * min(u_near_by, 0.7 * length(u_eye - w)), 1.0);\n"
  "    gl_Position.z = cb.z / cb.w * gl_Position.w;\n"
  "  }\n"
  "}\n";
static const char *const prop_fs =
  "uniform sampler2D u_facade, u_ground;\n"
  "in vec3 v_world; in vec3 v_n; in vec4 v_light; in vec2 v_uv; in float v_viewz; in vec3 v_col; in float v_tex; in float v_facing; in float v_warm; in float v_open; in float v_fade; in float v_cloth;\n"
  "uniform vec3 u_behind;\n"   // the colour behind it all
  "uniform vec3 u_deep;\n"     // and of the clouds under it (DioramaScene.bank_rgb)
  "uniform float u_warm;\n"   // DioramaScene.warm
  "out vec4 o;\n"
  "void main() {\n"
  "  if (v_tex > 5.5 && v_facing > 0.0) discard;\n"
  "  vec3 alb = v_col;\n"
  "  if (v_tex > 0.5) { vec4 t = v_cloth > 0.5 ? vec4(texture(u_ground, v_uv).rgb, 1.0) : texture(u_facade, v_uv); if (t.a < 0.5) discard; alb = t.rgb;\n"
  "    if (v_tex > 1.5 && v_tex < 2.5 && abs(t.a - 252.0 / 255.0) > 0.002) discard; }\n"
  "  if (u_mirror > 0.5 && v_world.y < u_water_y + 0.05) discard;\n"
  "  vec3 n = normalize(v_n);\n"
  "  float ndl = max(dot(n, u_L), 0.0);\n"
  "  float sh = ndl > 0.0 ? shadow_at(v_light, 0.0015) : 0.0;\n"
  "  vec3 amb = u_amb;\n"
  // (ground a prop lays, 32's town: its shade as warm as the ground's beside it, terrain_fs)
  "  if ((u_warm > 0.5 || v_cloth > 1.5) && n.y > 0.999 && v_tex > 0.5 && v_tex < 1.5) amb *= mix(vec3(1.0), vec3(1.22, 1.02, 0.66), (1.0 - sh) * smoothstep(0.0, 0.14, alb.r - alb.b));\n"
  "  vec3 c = alb * (amb + u_sun * ndl * sh);\n"
  "  if (v_tex > 3.5 && v_tex < 4.5) c = max(c, alb * 0.8);\n"   // (terrain_fs, a room's upright walls)
  // (a figure's light, sprite_fs; its tops a little brighter than its sides, so its steps show)
  "  if (v_tex > 4.5) {\n"
  "    c = alb * (u_amb * 1.12 + u_sun * (n.y > 0.5 ? 0.85 : 0.6) * shadow_at(v_light, 0.004));\n"
  "    c = max(c, alb * (n.y > 0.5 ? 0.8 : 0.7));\n"
  // (a gate floor's columns and peaks: lit from the left, so they are round and folded; round 23)
  "    if (v_warm < -0.5) c = alb * (u_amb + u_sun * (n.y > 0.9 ? 0.72 : 0.78 - 0.42 * n.x) * mix(0.7, 1.0, shadow_at(v_light, 0.004)));\n"
  "  }\n"
  // (08's roots: the wall grows out of the floor, so its foot has the floor's own light and turns to a
  // wall's over 40 pixels; a curved line showed where they meet. Round 19)
  "  if (v_open > 0.5) c = mix(alb * (u_amb + u_sun * u_L.y * shadow_at(v_light, 0.0015)), alb * 0.8, smoothstep(0.0, 40.0, v_world.y));\n"
  // (08's throne: its back a tone under its seat, both are cream; 12-22)
  "  if (v_open > 1.5) c = alb * (n.y > 0.5 ? vec3(0.9) : vec3(0.74, 0.68, 0.64));\n"
  // (a fire's light on the bricks behind it: orange, never as bright as the flame; round 19)
  "  if (v_warm > 0.0) c = mix(c, min(alb * vec3(1.95, 0.95, 0.28), vec3(0.92, 0.52, 0.14)), v_warm);\n"
  // (an arena's tiers: a warm shade, the sky's made grey bands of their red and cream; round 23)
  "  if (v_cloth > 0.5 && v_cloth < 1.5) c = alb * mix(vec3(0.78, 0.66, 0.60), vec3(1.0, 0.97, 0.92), min(ndl * sh / 0.7, 1.0));\n"
  // (a treasure chest: its front, away from the sun, as bright as a figure beside it; 12-24)
  "  if (v_warm < -1.5) c = max(c, alb * (n.y > 0.5 ? 0.85 : 0.78));\n"
  // the terrain's dark band at the foot of anything standing
  "  if (n.y < 0.5 && v_cloth < 0.5 && v_tex < 4.5 && v_open < 0.5) c *= mix(0.72, 1.0, clamp(v_world.y / 6.0 + 0.4, 0.0, 1.0));\n"
  // (a flame and the wall it lights: their own colour, as a card's flame)
  "  if (v_tex > 1.5 && v_tex < 3.5) c = max(c, alb * 1.05);\n"
  "  o = finish(c, v_viewz);\n"
  // (49's columns run up out of the picture: into the dark, no lid; 12-22, round 20)
  "  if (v_fade > 0.5 && v_fade < 1.5) o = mix(o, vec4(u_behind, 1.0), smoothstep(40.0, 88.0, v_world.y));\n"
  // (45's palace stands in the clouds: what is under its floor goes down into them; 12-23, round 23)
  "  if (v_fade > 2.5) o = mix(o, vec4(u_deep, 1.0), 0.94 * smoothstep(-12.0, -62.0, v_world.y));\n"
  "}\n";
// clouds (DioramaScene.cloud): soft puffs facing the camera, drifting through the rows the picture's
// clouds were in. a_pos: world position; a_uv: 0..1 over the puff; a_seed: its own shape
static const char *const cloud_vs =
  "layout(location = 0) in vec3 a_pos;\n"
  "layout(location = 1) in vec2 a_uv;\n"
  "layout(location = 2) in float a_seed;\n"
  "uniform mat4 u_vp;\n"
  "out vec2 v_uv; flat out float v_seed; out vec2 v_ndc;\n"
  "void main() { v_uv = a_uv; v_seed = a_seed; gl_Position = u_vp * vec4(a_pos, 1.0); v_ndc = gl_Position.xy / gl_Position.w; }\n";
static const char *const cloud_fs =
  "uniform float u_time;\n"
  "uniform vec3 u_sun, u_amb;\n"
  "uniform vec3 u_player_ndc;\n"   // the player on the screen (x, y) and the screen's aspect
  "in vec2 v_uv; flat in float v_seed; in vec2 v_ndc;\n"
  "out vec4 o;\n"
  "float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
  "float noise(vec2 p) {\n"
  "  vec2 i = floor(p), f = fract(p);\n"
  "  f = f * f * (3.0 - 2.0 * f);\n"
  "  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);\n"
  "}\n"
  "float fbm(vec2 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 5; i++) { s += a * noise(p); p = p * 2.03 + 1.7; a *= 0.5; } return s; }\n"
  "void main() {\n"
  "  vec2 q = (v_uv - 0.5) * vec2(2.0, 2.0);\n"
  // a flat-bottomed heap: round lobes on top, the base cut softly
  "  vec2 p = v_uv * vec2(3.0, 1.6) + vec2(v_seed * 13.1, v_seed * 7.3) + vec2(u_time * 0.02, 0.0);\n"
  "  float n = fbm(p);\n"
  "  float body = 1.0 - length(q * vec2(1.0, 1.25 + 0.6 * step(0.0, -q.y)));\n"
  "  float d = body + (n - 0.5) * 0.9;\n"
  "  float a = smoothstep(0.02, 0.32, d);\n"
  "  if (a < 0.01) discard;\n"
  // lit from above, a grey-blue underside, brighter where thick
  "  float lit = clamp(0.6 + 0.6 * v_uv.y + 0.35 * (n - 0.5), 0.0, 1.0);\n"
  "  vec3 c = mix(vec3(0.80, 0.84, 0.94), vec3(1.0, 1.0, 0.98), lit);\n"
  // never over the player: clear round them on the screen
  "  vec2 dp = (v_ndc - u_player_ndc.xy) * vec2(u_player_ndc.z, 1.0);\n"
  "  a *= smoothstep(0.22, 0.5, length(dp));\n"
  "  if (a < 0.01) discard;\n"
  "  o = vec4(c, a * 0.7);\n"
  "}\n";

// an island's bank of cloud (DioramaScene.bank), on the ground's plane before anything else is drawn: the
// picture's own clouds, soft, drifting to and fro; cream, a tone under white (it washed the farm out, round 19)
static const char *const bank_fs =
  "uniform float u_time;\n"
  "uniform sampler2D u_bank;\n"
  "uniform vec2 u_size;\n"
  "uniform vec3 u_tone;\n"
  "in vec2 v_uv; flat in float v_seed; in vec2 v_ndc;\n"
  "out vec4 o;\n"
  "float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
  "float noise(vec2 p) {\n"
  "  vec2 i = floor(p), f = fract(p);\n"
  "  f = f * f * (3.0 - 2.0 * f);\n"
  "  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);\n"
  "}\n"
  "float fbm(vec2 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 4; i++) { s += a * noise(p); p = p * 2.03 + 1.7; a *= 0.5; } return s / 0.94; }\n"
  "void main() {\n"
  "  vec2 p = v_uv + vec2(10.0 * sin(u_time * 0.07), 0.0);\n"
  "  float n = fbm(v_uv * vec2(0.045, 0.11) + vec2(u_time * 0.03, 0.0));\n"
  "  p += (vec2(n, noise(v_uv * vec2(0.05, 0.12) + 31.0 + u_time * 0.02)) - 0.5) * vec2(12.0, 2.0);\n"
  // past the picture's sides its clouds again, mirrored; below it its last row
  "  p.x = mod(p.x, u_size.x * 2.0); p.x = min(p.x, u_size.x * 2.0 - p.x);\n"
  "  float d = texture(u_bank, vec2(p.x, clamp(p.y, 0.5, u_size.y - 0.5)) / u_size).r;\n"
  "  float a = smoothstep(0.38, 0.92, d + (n - 0.5) * 0.30 * step(0.02, d));\n"
  "  if (a < 0.01) discard;\n"
  // thick parts cream, thin ones and the hollows towards the sky's blue
  "  vec3 c = mix(u_tone * vec3(0.82, 0.95, 1.10), u_tone, smoothstep(0.45, 0.95, d) * smoothstep(0.25, 0.6, n));\n"
  "  o = vec4(c, a * 0.94);\n"
  "}\n";

// far scenery (DioramaScene.far_rgba) over the whole picture before anything else: upright, its rows where the
// map's rows are at the view's middle, over and over to both sides (12-23, round 23)
static const char *const far_vs =
  "layout(location = 0) in vec3 a_pos;\n"
  "out vec2 v_ndc;\n"
  "void main() { v_ndc = a_pos.xy; gl_Position = vec4(a_pos.xy, 0.0, 1.0); }\n";
static const char *const far_fs =
  "uniform sampler2D u_far;\n"
  "uniform vec4 u_at;\n"       // the map's column and row at the picture's middle, and map pixels a half picture across and down
  "uniform vec4 u_strip;\n"    // its width, height, first row on the map, rows that go on below
  "in vec2 v_ndc;\n"
  "out vec4 o;\n"
  "void main() {\n"
  "  vec2 p = vec2(u_at.x + v_ndc.x * u_at.z, u_at.y - v_ndc.y * u_at.w - u_strip.z);\n"
  "  float row = p.y > u_strip.y ? u_strip.y - u_strip.w + mod(p.y - u_strip.y, u_strip.w) : max(p.y, 0.5);\n"
  "  o = vec4(texelFetch(u_far, ivec2(int(mod(p.x, u_strip.x)), p.y < 0.0 ? 0 : int(row)), 0).rgb, 1.0);\n"
  "}\n";

// an island's sky (draw_island_sky): each band of four rows of the screen in its own colour (u_rows: a texel a band)
static const char *const skyband_fs =
  "uniform sampler2D u_rows;\n"
  "out vec4 o;\n"
  "void main() { o = texelFetch(u_rows, ivec2(0, int(gl_FragCoord.y) / 4), 0); }\n";

static const char *const depth_prop_fs =
  "uniform sampler2D u_facade;\n"
  "in vec2 v_uv; in vec3 v_world; in float v_tex; in float v_open; in float v_fade; in float v_cloth;\n"
  "out vec4 o;\n"
  // (52's stands: their backs, over 36 high, throw no shadow across to the sand; 12-23, round 23)
  "void main() { if ((v_cloth > 0.5 && v_world.y > 36.0) || (v_fade > 0.5 && v_world.y > (v_fade < 1.5 ? 40.0 : 24.0)) || v_open > 0.5 || v_tex > 5.1 || (v_tex > 1.5 && v_tex < 3.5) || (v_tex > 0.5 && v_cloth < 0.5 && texture(u_facade, v_uv).a < 0.5)) discard; o = vec4(1.0); }\n";

static const char *const depth_terrain_vs =
  "layout(location = 0) in vec4 a_pos;\n"
  "layout(location = 1) in vec2 a_chunk;\n"
  "uniform mat4 u_light;\n"
  "uniform float u_cap;\n"   // walls higher than this cast shadows as if they ended there (a shaft's, over its room)
  "uniform vec2 u_inv_size;\n"
  "out vec2 v_uv;\n"
  "const vec2 NXZ[8] = vec2[8](vec2(0.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0), vec2(0.0), vec2(0.0), vec2(0.0));\n"
  "void main() {\n"
  "  vec2 p = a_pos.xz - NXZ[int(a_pos.w + 0.5) & 7] * 0.5; p.y -= a_pos.y; v_uv = p * u_inv_size;\n"
  "  vec3 n = vec3(0.0, 1.0, 0.0); gl_Position = u_light * vec4(crumble(vec3(a_pos.x, min(a_pos.y, u_cap), a_pos.z), a_chunk, n), 1.0);\n"
  "  if ((int(a_pos.w + 0.5) & 7) == 6) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"   // a backdrop casts no shadow
  "}\n";
// the plane's shadow: on an oblique map its sky and what is off the picture cast none
static const char *const depth_terrain_fs =
  "uniform sampler2D u_world;\n"
  "uniform int u_oblique;\n"
  "in vec2 v_uv;\n"
  "out vec4 o;\n"
  "void main() {\n"
  "  if (u_oblique != 0) {\n"
  "    float m = texture(u_world, v_uv).a;\n"
  "    if (v_uv.x < 0.0 || v_uv.y < 0.0 || v_uv.x > 1.0 || v_uv.y > 1.0 || (m > 0.15 && m < 0.35)) discard;\n"
  "  }\n"
  "  o = vec4(1.0);\n"
  "}\n";
static const char *const depth_fs = "out vec4 o;\nvoid main() { o = vec4(1.0); }\n";
static const char *const depth_sprite_fs =
  "uniform sampler2D u_atlas;\n"
  "centroid in vec2 v_uv; in vec4 v_light; in float v_viewz; in float v_depth; in vec2 v_fx;\n"
  "flat in vec4 v_cell;\n"
  "out vec4 o;\n"
  "void main() { if (texture(u_atlas, v_cell.z > 0.0 ? clamp(v_uv, v_cell.xy, v_cell.zw) : v_uv).a < 0.5 || v_fx.y < 0.5) discard; o = vec4(1.0); }\n";

static const char *const post_vs =
  "out vec2 v_uv;\n"
  "void main() {\n"
  "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
  "  v_uv = p;\n"
  "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
  "}\n";

static const char *const down_fs =
  "uniform sampler2D u_src; uniform vec2 u_texel; uniform float u_threshold;\n"
  "in vec2 v_uv; out vec4 o;\n"
  "void main() {\n"
  "  vec4 c = 0.25 * (texture(u_src, v_uv + u_texel * vec2(-0.5, -0.5)) + texture(u_src, v_uv + u_texel * vec2(0.5, -0.5)) +\n"
  "                   texture(u_src, v_uv + u_texel * vec2(-0.5, 0.5)) + texture(u_src, v_uv + u_texel * vec2(0.5, 0.5)));\n"
  // a pixel that is not a number or past white (a GPU's rounding: the Thor's Adreno, 12-20) would
  // spread over the whole picture through the bloom and glare: the screen flashed on every other step
  "  if (any(isnan(c)) || any(isinf(c))) c = vec4(0.0);\n"
  "  c = clamp(c, 0.0, 1.0);\n"
  "  if (u_threshold > 0.0) { float l = dot(c.rgb, vec3(0.299, 0.587, 0.114)); c.rgb *= smoothstep(u_threshold, 1.0, l); }\n"
  "  o = c;\n"
  "}\n";

static const char *const blur_fs =
  "uniform sampler2D u_src; uniform vec2 u_step;\n"
  "in vec2 v_uv; out vec4 o;\n"
  "void main() {\n"
  "  vec4 c = texture(u_src, v_uv) * 0.227027;\n"
  "  c += (texture(u_src, v_uv + u_step * 1.384615) + texture(u_src, v_uv - u_step * 1.384615)) * 0.316216;\n"
  "  c += (texture(u_src, v_uv + u_step * 3.230769) + texture(u_src, v_uv - u_step * 3.230769)) * 0.070270;\n"
  "  o = c;\n"
  "}\n";

// The sun's glare off the bright parts (the bloom, u_src): light shafts, the bloom smeared towards the sun,
// and lens ghosts, the bloom mirrored through the middle, tinted. 31 reads of the bloom for each pixel, and
// the bloom is a quarter-size picture blurred twice, so the sum is as smooth as it is: made once at the
// bloom's own size (12-24; it was summed anew at every pixel of the whole picture, 64 million reads a
// picture at 1080p) and read by composite_fs with one read. Kept in half floats where the GL draws into
// them, else in 10 bits a channel (steps of a third of an 8-bit one), times GLARE_SCALE to fit under 1 (at
// most 1.32: 12.4 of shafts by 0.09, 3 ghosts by 0.12). Against summing at every pixel: 1 of 255 off on
// 3% of the pixels (10 bits: 13%), along the lines where a smooth tone rounds up or down; never more than 2.
static const char *const glare_scale = "#define GLARE_SCALE 0.75\n";
static const char *const glare_fs =
  "uniform sampler2D u_src;\n"
  "uniform vec2 u_sun_uv;\n"      // where the sun is on the picture (off it, usually: above)
  "in vec2 v_uv; out vec4 o;\n"
  "void main() {\n"
  // light shafts: the bright parts smeared towards the sun
  "  vec2 dir = (u_sun_uv - v_uv) / 28.0;\n"
  "  vec2 p = v_uv;\n"
  "  vec3 shafts = vec3(0.0);\n"
  "  float wgt = 1.0;\n"
  "  for (int i = 0; i < 28; i++) {\n"
  "    p += dir;\n"
  "    shafts += texture(u_src, p).rgb * wgt;\n"
  "    wgt *= 0.93;\n"
  "  }\n"
  // lens ghosts: the bright parts mirrored through the middle, tinted
  "  vec2 g = vec2(1.0) - v_uv;\n"
  "  vec2 gd = (vec2(0.5) - g);\n"
  "  vec3 ghosts = vec3(0.0);\n"
  "  for (int i = 1; i <= 3; i++) {\n"
  "    vec2 gp = g + gd * (float(i) * 0.45);\n"
  "    float fall = 1.0 - smoothstep(0.0, 0.75, length(vec2(0.5) - gp));\n"
  "    ghosts += texture(u_src, gp).rgb * fall;\n"
  "  }\n"
  "  o = vec4((shafts * vec3(1.0, 0.86, 0.62) * 0.09 + ghosts * vec3(0.55, 0.75, 1.0) * 0.12) * GLARE_SCALE, 1.0);\n"
  "}\n";

static const char *const composite_fs =
  "uniform sampler2D u_scene, u_blur, u_bloom, u_glare_tex;\n"
  "uniform float u_focus, u_focus_range, u_most, u_bloom_amount;\n"   // u_most: how much of the blurred copy at most (the Miniature blur setting)
  "uniform vec2 u_sun_uv;\n"       // where the sun is on the picture (off it, usually: above)
  "uniform float u_aspect, u_glare, u_fade, u_void;\n"   // u_void: 1 where nothing is drawn the picture is the dark round a room
  // a hole's screen effect (DioramaScene.warp_*): per Game Boy line, where its picture comes from
  "uniform vec4 u_warp[32];\n"
  "uniform int u_warp_mode;\n"
  "uniform float u_wipe;\n"
  "uniform vec3 u_blank;\n"
  "in vec2 v_uv; out vec4 o;\n"
  "void main() {\n"
  "  vec2 uv = v_uv;\n"
  "  bool blank = v_uv.x < u_wipe || v_uv.x > 1.0 - u_wipe;\n"
  "  if (u_warp_mode != 0) {\n"
  "    float y = (1.0 - v_uv.y) * 128.0;\n"
  "    int li = int(clamp(floor(y), 0.0, 127.0));\n"
  "    float off = u_warp[li / 4][li % 4];\n"
  "    if (u_warp_mode == 1) {\n"
  "      float src = y + off;\n"
  "      blank = blank || src < 0.0 || src >= 128.0;\n"
  "      uv.y = 1.0 - src / 128.0;\n"
  "    } else {\n"
  "      float src = v_uv.x * 160.0 + off;\n"
  "      uv.x = clamp(src / 160.0, 0.0, 1.0);\n"
  "    }\n"
  "  }\n"
  "  vec4 s = texture(u_scene, uv);\n"
  "  vec4 b = texture(u_blur, uv);\n"
  "  if (any(isnan(s)) || any(isinf(s))) s = vec4(0.0, 0.0, 0.0, 1.0);\n"
  "  if (any(isnan(b)) || any(isinf(b))) b = s;\n"
  "  s.rgb = clamp(s.rgb, 0.0, 1.0); b.rgb = clamp(b.rgb, 0.0, 1.0);\n"
  // the blur's own depth too, so a sharp near edge does not halo over a blurred background
  "  float d = max(abs(s.a - u_focus), abs(b.a - u_focus) * 0.5);\n"
  "  float coc = u_most * smoothstep(u_focus_range * 0.25, u_focus_range, d);\n"
  // (the dark round a room, nothing drawn there: a third of the blur and the bloom, or each bright edge
  // against it had a glowing outline, 65's and 42's wall tops, 38's floor; 12-23, round 23)
  "  float dim = 1.0 - 0.67 * u_void * smoothstep(0.985, 1.0, s.a);\n"
  "  vec3 c = mix(s.rgb, b.rgb, coc * dim);\n"
  "  c += texture(u_bloom, uv).rgb * u_bloom_amount * dim;\n"
  // sun glare: the light shafts and the lens ghosts (glare_fs: made small, read here once)
  "  c += texture(u_glare_tex, v_uv).rgb * (u_glare / GLARE_SCALE);\n"
  // a warm haze from the sun's side
  "  vec2 ds = (v_uv - u_sun_uv) * vec2(u_aspect, 1.0);\n"
  "  float r = length(ds);\n"
  "  c += vec3(1.0, 0.78, 0.48) * (0.42 * exp(-r * 1.5) + 0.14 * exp(-r * 0.5)) * u_glare;\n"
  "  vec2 q = v_uv - 0.5;\n"
  "  c *= 1.0 - dot(q, q) * 0.55;\n"
  // a touch more contrast and warmth, as a diorama under studio light
  "  c = clamp(c, 0.0, 1.0);\n"
  "  c = mix(c, c * c * (3.0 - 2.0 * c), 0.22);\n"
  "  if (blank) c = u_blank;\n"
  // the game's own fade to black or white
  "  c = u_fade < 0.0 ? c * (1.0 + u_fade) : mix(c, vec3(1.0), u_fade);\n"
  "  o = vec4(c, 1.0);\n"
  "}\n";

// a battle's effects (battle_fx.c: cards and lights)
static const char *const fx_vs =
    "layout(location=0) in vec3 a_p; layout(location=1) in vec2 a_uv; layout(location=2) in vec4 a_c;\n"
    "uniform mat4 u_vp; uniform vec3 u_eye; uniform float u_front; out vec2 v_uv; out vec4 v_c;\n"
    "void main(){ gl_Position=u_vp*vec4(a_p,1.0); vec4 b=u_vp*vec4(a_p+normalize(u_eye-a_p)*20.0,1.0); float z=b.z/b.w; if(u_front>=150.0) z=(z+1.0)*0.02-1.0; gl_Position.z=z*gl_Position.w; v_uv=a_uv; v_c=a_c; }\n";
static const char *const fx_fs =
    "uniform sampler2D u_t; in vec2 v_uv; in vec4 v_c; uniform float u_da; out vec4 o;\n"
    "void main(){ if(v_uv.x>=2.0){ vec2 q=v_uv-vec2(3.0,1.0); float r=clamp(1.0-dot(q,q),0.0,1.0); o=vec4(v_c.rgb*v_c.a*r*r,1.0); return; }\n"
    " vec4 t=v_uv.x<0.0?vec4(1.0):texture(u_t,v_uv); if(t.a<0.02) discard; o=vec4(t.rgb*v_c.rgb,t.a*v_c.a); if(u_da>=0.0){ if(o.a<0.5) discard; o.a=u_da; } }\n";

// --- GL objects -----------------------------------------------------------------------------------

typedef struct { GLuint_ fbo, tex; int w, h; } Target;

static struct {
  GLuint_ terrain, sprite, depth_terrain, depth_sprite, down, blur, composite, glare, mound, prop, depth_prop, cloud, bank;
  int bank_version;   // the scene's bank bank_tex holds
  int far_version;    // and the scene's far scenery far_tex holds
  GLuint_ far, far_tex;
  GLuint_ sky, sky_tex;              // an island's sky in bands (draw_island_sky)
  GLuint_ fx, fx_vao, fx_vbo, fx_tex;   // a battle's effects (fx_draw)
  GLuint_ vao_cloud, vbo_cloud;
  GLuint_ vao_chest, vbo_chest;                     // a floor's chests (DioramaScene.chest), as the props
  int chest_verts;
  uint32_t chest_version;
  bool chests_ok;
  GLuint_ vao_prop, vbo_prop;                       // the props' meshes (DioramaScene.prop)
  int prop_verts;
  uint32_t props_version;
  bool props_ok;
  GLuint_ vao_mound, vbo_mound, ibo_mound;          // the dirt mounds' domes
  int mound_indices;
  uint32_t mounds_version;
  bool mounds_ok;
  GLuint_ vao_terrain, vbo_terrain, ibo_terrain, vao_sprite, vbo_sprite, vao_empty;
  GLuint_ vao_split, vbo_split, ibo_split;          // the plane in chunks, for the crumble
  int split_indices;
  uint32_t split_version;
  bool split_ok;
  GLuint_ world_tex, atlas_tex, shore_tex, bank_tex;
  GLuint_ foliage_tex, vao_foliage, vbo_foliage;   // the stood-up bushes
  uint32_t foliage_version;
  int foliage_w, foliage_h;
  int world_w, world_h;
  GLuint_ shadow_fbo, shadow_tex;
  GLuint_ msaa_fbo, msaa_color, msaa_depth;
  int samples;
  Target scene, half[2], quarter[2];
  Target shine;                     // the glare off the bloom (glare_fs), the bloom's size
  Target refl;                      // the world mirrored under the water, at half size
  GLuint_ refl_depth;
  bool has_water;                   // any water in the plane (else no reflection pass)
  bool atlas_sent;                  // atlas_tex holds an atlas (diorama_gl_draw keeps a copy to compare)
  // terrain_fs again for the commonest kinds of map (terrain_kinds): state 0 none, 1 being built, 2 ready, -1 failed
  struct { GLuint_ prog, fs; int state; uint64_t asked; } kind[6];
  GLuint_ kind_vs;
  bool kinds_async;                 // GL_KHR_parallel_shader_compile: the driver builds them on its own threads
  bool wet, deep, far_cells;        // what the plane holds now (plane_facts)
  int front_first;                  // over 0: the whole plane's index buffer holds its quads a second time, those in front first (build_mesh): how many indices of them are drawn "less or equal"
  int scene_w, scene_h;
  uint32_t heights_version, colours_version;
  bool mesh_ok, whole_ok, shore_ok;   // mesh_ok: built at all; whole, shore: for the current heights
  int indices;
} g;

enum { SHADOW_SIZE = 2048, VERT_SIZE = 12, PROP_VERT = 13 };   // VERT_SIZE: a plane vertex (Vert); PROP_VERT: floats a prop vertex
// the reflection's mirror: the banks' level (the water is 3 below), as if the water came up to
// them; a reflection from the water's own level shows hardly anything from this camera
#define WATER_Y 0.0f
#define WATER_LEVEL (-3.0f)   // the water's own surface (diorama_scene.c: K_WATER's height)

// DWM_SHADER_TRACE=1: how long each program took to build, and when a kind's terrain shader was ready (stderr).
// Another number: also a line of its own in every shader, so a driver's store of built shaders has none of them
// (give one it hasn't seen: the times are then those of a first start)
static int shader_trace(void) {
  static int on = -1;
  if (on < 0) on = getenv("DWM_SHADER_TRACE") ? atoi(getenv("DWM_SHADER_TRACE")) : 0;
  return on;
}
static double ms_since(uint64_t t0) { return (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

static GLuint_ shader_start(GLenum_ type, const char *const *parts, int n) {
  const char *src[9];
  char salt[48];
  int k = 0;
  src[k++] = es ? "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision mediump sampler2DShadow;\n" : "#version 330 core\n";
  if (shader_trace() > 1) snprintf(salt, sizeof salt, "#define TRACE_RUN %d\n", shader_trace()), src[k++] = salt;
  for (int i = 0; i < n && k < 9; i++) src[k++] = parts[i];
  GLuint_ s = glCreateShader(type);
  glShaderSource(s, k, src, NULL);
  glCompileShader(s);
  return s;
}

static GLuint_ compile(GLenum_ type, const char *const *parts, int n) {
  GLuint_ s = shader_start(type, parts, n);
  GLint_ ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS_, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof log, NULL, log);
    fprintf(stderr, "diorama: shader: %s\n", log);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

static GLuint_ program(const char *name, const char *const *vs, int nvs, const char *const *fs, int nfs) {
  uint64_t t0 = SDL_GetPerformanceCounter();
  GLuint_ v = compile(GL_VERTEX_SHADER_, vs, nvs), f = compile(GL_FRAGMENT_SHADER_, fs, nfs);
  if (!v || !f) return 0;
  GLuint_ p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint_ ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS_, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, sizeof log, NULL, log);
    fprintf(stderr, "diorama: link: %s\n", log);
    glDeleteProgram(p);
    return 0;
  }
  if (shader_trace()) fprintf(stderr, "diorama: shader %-13s %6.1f ms\n", name, ms_since(t0));
  return p;
}

// --- terrain_fs for one kind of map (12-24) ---------------------------------------------------------
// terrain_fs is every map's shader in one: each pixel runs past every kind's branches, and its `discard`s (an
// oblique map's, a patterned sky's, the mirror's) keep the GPU from leaving out pixels that are hidden. On the
// Thor it was 6 to 9 ms of a 16.7 ms frame. For the commonest kinds of map the same text is compiled again with
// what never changes there as constants (TERRAIN_KINDS); the picture is the same. A map that fits none (a
// forest's hedges, a moat, a sea, a patterned sky, flag mode) is drawn by the whole shader as before, and so is
// the reflection pass.
// No hitch: all are asked for once, as the other programs are made. With GL_KHR_parallel_shader_compile the
// driver builds them on its own threads and each is used from the frame it is ready (kinds_poll; the whole
// shader until then); without, they are built there and then, before the first picture. Never in play.
// DWM_TERRAIN_KINDS=0: none, the whole shader for everything.
#define KIND_COMMON \
  "#define u_under vec2(-1.0, 0.0)\n#define u_sea vec4(0.0)\n#define u_round 0.0\n#define u_sky_at vec2(-1.0, 0.0)\n#define u_sky_h 0.0\n" \
  "#define u_warm 0.0\n#define u_mark vec4(0.0, 0.0, -1.0, -1.0)\n#define u_mirror 0.0\n#define IS_SKY false\n#define NOT_SKY true\n"
#define KIND_FLAT KIND_COMMON "#define u_oblique 0\n#define u_lobed 0.0\n#define u_plain 0.0\n#define IS_FAR false\n#define NOT_FAR true\n#define CAVE_IS(x) false\n"
#define KIND_FLOOR KIND_FLAT "#define u_room 0\n#define u_red 0.0\n"
#define KIND_ROOM KIND_FLAT "#define u_room 1\n"
#define KIND_OBLIQUE KIND_COMMON "#define u_room 0\n#define u_red 0.0\n#define IS_SIDE false\n#define NOT_SIDE true\n#define WATER_IS(x) false\n"
#define KIND_DRY "#define WATER_IS(x) false\n"
enum { KIND_NONE = -1, K_FLOOR, K_FLOOR_WET, K_ROOM, K_ROOM_WET, K_TREE, K_ISLAND, KINDS };
static const struct { const char *name, *defs; } TERRAIN_KINDS[KINDS] = {
  {"floor", KIND_FLOOR KIND_DRY},           // a gate floor, a field: flat, no room (its walls' sides as the map has them)
  {"floor, water", KIND_FLOOR},
  {"room", KIND_ROOM KIND_DRY},             // (its side walls, red floor and shaft as the map has them)
  {"room, water", KIND_ROOM},
  {"tree", KIND_OBLIQUE "#define u_oblique 1\n#define u_lobed 0.0\n"},   // an oblique map (01, 4a, 4c, 4e: backdrop, cave, shade=none as the map has them)
  {"island", KIND_OBLIQUE "#define u_oblique 2\n#define u_plain 0.0\n#define IS_FAR false\n#define NOT_FAR true\n#define CAVE_IS(x) false\n"},   // 02, 04
};
_Static_assert(sizeof g.kind / sizeof g.kind[0] == KINDS, "a slot for each kind");

// what the plane holds that a kind may not: water (a material terrain_fs reads as water, mat 0.4 to 0.6), a top
// far below (the patterned sky's cells; terrain_fs discards under -40), a backdrop's cells
static void plane_colours_facts(const DioramaScene *v) {
  g.wet = v->sea;
  for (int i = 0, n = v->w * v->h; i < n && !g.wet; i++) { uint32_t m = v->rgba[i] >> 24; g.wet = m > 101 && m < 154; }
}
static void plane_heights_facts(const DioramaScene *v) {
  g.deep = g.far_cells = false;
  for (int i = 0, n = v->w * v->h; i < n; i++) {
    if (v->height[i] != DIORAMA_VOID && v->height[i] <= -40) g.deep = true;
    if (v->oblique && v->step[i] == 2) g.far_cells = true;
  }
}

// the kind whose constants are all true of this map as it is now, or KIND_NONE
static int terrain_kind(const DioramaScene *v) {
  if (v->mark_on || v->hangs || v->moat || v->sea || v->warm) return KIND_NONE;
  if (g.deep && (v->room || v->sky_x >= 0 || v->sky_h > 0)) return KIND_NONE;   // (N_SKY quads, or tops the sky's discard takes)
  if (v->oblique) {
    if (v->room || g.wet) return KIND_NONE;
    if (v->leaf_x < 0) return v->lobed ? KIND_NONE : K_TREE;
    return g.far_cells || v->wall_rows || v->plain ? KIND_NONE : K_ISLAND;
  }
  if (v->plain || v->lobed) return KIND_NONE;
  if (v->room) return g.wet ? K_ROOM_WET : K_ROOM;
  return g.wet ? K_FLOOR_WET : K_FLOOR;
}

// those being built that are done: ready, or failed (the whole shader goes on for that kind)
static void kinds_poll(bool wait) {
  for (int k = 0; k < KINDS; k++) {
    if (g.kind[k].state != 1) continue;
    GLint_ done = 1, ok = 0;
    if (g.kinds_async && !wait) glGetProgramiv(g.kind[k].prog, 0x91B1 /* GL_COMPLETION_STATUS_KHR */, &done);
    if (!done) continue;
    glGetProgramiv(g.kind[k].prog, GL_LINK_STATUS_, &ok);
    if (!ok) {
      char log[2048];
      glGetShaderInfoLog(g.kind[k].fs, sizeof log, NULL, log);
      fprintf(stderr, "diorama: shader (%s): %s\n", TERRAIN_KINDS[k].name, log);
      glGetProgramInfoLog(g.kind[k].prog, sizeof log, NULL, log);
      fprintf(stderr, "diorama: link (%s): %s\n", TERRAIN_KINDS[k].name, log);
      glDeleteProgram(g.kind[k].prog);
      g.kind[k].prog = 0;
    }
    glDeleteShader(g.kind[k].fs);
    g.kind[k].fs = 0;
    g.kind[k].state = ok ? 2 : -1;
    if (shader_trace()) fprintf(stderr, "diorama: shader terrain, %-12s %6.1f ms%s\n", TERRAIN_KINDS[k].name, ms_since(g.kind[k].asked), g.kinds_async ? " after it was asked for (built aside)" : "");
  }
}

static void kinds_begin(void) {
  const char *off = getenv("DWM_TERRAIN_KINDS");
  if (off && off[0] == '0') return;
  const char *const vss[2] = {crumble_glsl, terrain_vs};
  g.kind_vs = compile(GL_VERTEX_SHADER_, vss, 2);
  if (!g.kind_vs) return;
  const char *sync = getenv("DWM_SHADER_SYNC");   // (tests: as a driver without the extension)
  g.kinds_async = !(sync && sync[0] == '1') && (SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") || SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile"));
  if (g.kinds_async) {
    // (how many of its threads: NVIDIA's builds nothing aside until it is told a number)
    void(VGL_API *threads)(GLuint_) = (void(VGL_API *)(GLuint_))SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR");
    if (!threads) threads = (void(VGL_API *)(GLuint_))SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB");
    const char *n = getenv("DWM_SHADER_THREADS");
    if (threads) threads(n ? (GLuint_)atoi(n) : 2);
  }
  if (shader_trace()) fprintf(stderr, "diorama: the kinds' terrain shaders are built %s\n", g.kinds_async ? "aside (parallel_shader_compile)" : "now");
  for (int k = 0; k < KINDS; k++) {
    const char *const fss[3] = {TERRAIN_KINDS[k].defs, lighting, terrain_fs};
    g.kind[k].asked = SDL_GetPerformanceCounter();
    g.kind[k].fs = shader_start(GL_FRAGMENT_SHADER_, fss, 3);
    g.kind[k].prog = glCreateProgram();
    glAttachShader(g.kind[k].prog, g.kind_vs);
    glAttachShader(g.kind[k].prog, g.kind[k].fs);
    glLinkProgram(g.kind[k].prog);
    g.kind[k].state = 1;
    if (shader_trace() && g.kinds_async) fprintf(stderr, "diorama: asking for terrain, %s took %.1f ms\n", TERRAIN_KINDS[k].name, ms_since(g.kind[k].asked));
    if (!g.kinds_async) kinds_poll(true);
  }
}

// DWM_GPU_TIME=1: the graphics chip's milliseconds in each pass, averages on stderr every 300 pictures
// (GL 3.3's timer queries, on GLES EXT_disjoint_timer_query). The results are read six pictures later, so nothing waits.
enum { T_SHADOW, T_MIRROR, T_SCENE, T_RESOLVE, T_BLUR, T_BLOOM, T_GLARE, T_TOGETHER, T_PASSES, T_RING = 6 };
static struct {
  int state, ring, pictures, open;       // state: 0 not asked yet, 1 on, -1 off; open: the pass being timed, + 1
  GLuint_ q[T_RING][T_PASSES];
  bool used[T_RING][T_PASSES];
  double ns[T_PASSES];
  void(VGL_API *gen)(GLsizei_, GLuint_ *), (VGL_API *begin)(GLenum_, GLuint_), (VGL_API *end)(GLenum_), (VGL_API *get)(GLuint_, GLenum_, GLuint_ *);
} gpu_time;
static void time_pass(int k) {           // the pass that starts here (-1: none, the picture is done)
  enum { TIME_ELAPSED = 0x88BF, QUERY_RESULT = 0x8866 };
  if (!gpu_time.state) {
    gpu_time.state = -1;
    if (getenv("DWM_GPU_TIME") && (!es || SDL_GL_ExtensionSupported("GL_EXT_disjoint_timer_query"))) {
      gpu_time.gen = (void(VGL_API *)(GLsizei_, GLuint_ *))SDL_GL_GetProcAddress("glGenQueries");
      gpu_time.begin = (void(VGL_API *)(GLenum_, GLuint_))SDL_GL_GetProcAddress("glBeginQuery");
      gpu_time.end = (void(VGL_API *)(GLenum_))SDL_GL_GetProcAddress("glEndQuery");
      gpu_time.get = (void(VGL_API *)(GLuint_, GLenum_, GLuint_ *))SDL_GL_GetProcAddress("glGetQueryObjectuiv");
      if (gpu_time.gen && gpu_time.begin && gpu_time.end && gpu_time.get) {
        for (int r = 0; r < T_RING; r++) gpu_time.gen(T_PASSES, gpu_time.q[r]);
        gpu_time.state = 1;
      }
    }
  }
  if (gpu_time.state < 0) return;
  if (gpu_time.open) gpu_time.end(TIME_ELAPSED), gpu_time.open = 0;
  if (k >= 0) {
    gpu_time.begin(TIME_ELAPSED, gpu_time.q[gpu_time.ring][k]);
    gpu_time.used[gpu_time.ring][k] = true, gpu_time.open = k + 1;
    return;
  }
  gpu_time.ring = (gpu_time.ring + 1) % T_RING;
  for (int i = 0; i < T_PASSES; i++)
    if (gpu_time.used[gpu_time.ring][i]) {
      GLuint_ ns = 0;
      gpu_time.get(gpu_time.q[gpu_time.ring][i], QUERY_RESULT, &ns);
      gpu_time.ns[i] += ns, gpu_time.used[gpu_time.ring][i] = false;
    }
  if (++gpu_time.pictures < 300) return;
  double all = 0, *t = gpu_time.ns;
  for (int i = 0; i < T_PASSES; i++) t[i] /= 300 * 1e6, all += t[i];
  fprintf(stderr, "gpu ms: all %.3f shadow %.3f mirror %.3f scene %.3f resolve %.3f blur %.3f bloom %.3f glare %.3f together %.3f\n",
          all, t[T_SHADOW], t[T_MIRROR], t[T_SCENE], t[T_RESOLVE], t[T_BLUR], t[T_BLOOM], t[T_GLARE], t[T_TOGETHER]);
  memset(gpu_time.ns, 0, sizeof gpu_time.ns), gpu_time.pictures = 0;
}

static void tex_params(GLenum_ filter) {
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MIN_FILTER_, (GLint_)filter);
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MAG_FILTER_, (GLint_)filter);
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_S_, GL_CLAMP_TO_EDGE_);
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_T_, GL_CLAMP_TO_EDGE_);
}

static bool probe_float(void) {
  static int on = -1;
  if (on < 0) on = getenv("DWM_PROBE_FLOAT") != NULL;
  return on;
}

// deep: for a picture that is added to another: 2 half floats (GLES 3.0 draws into them only with
// EXT_color_buffer_half_float or _float: the buffer is incomplete without), 1 10 bits a channel (GL_RGB10_A2:
// a colour buffer in both GLs)
static bool target_make(Target *t, int w, int h, bool mirrored, int deep) {
  if (!t->tex) glGenTextures(1, &t->tex);
  if (!t->fbo) glGenFramebuffers(1, &t->fbo);
  glBindTexture(GL_TEXTURE_2D_, t->tex);
  if (deep == 2) glTexImage2D(GL_TEXTURE_2D_, 0, 0x881A /* GL_RGBA16F */, w, h, 0, GL_RGBA_, 0x140B /* GL_HALF_FLOAT */, NULL);
  else if (deep) glTexImage2D(GL_TEXTURE_2D_, 0, 0x8059, w, h, 0, GL_RGBA_, 0x8368 /* GL_UNSIGNED_INT_2_10_10_10_REV */, NULL);
  else glTexImage2D(GL_TEXTURE_2D_, 0, probe_float() ? 0x881A : GL_RGBA8_, w, h, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, NULL);
  tex_params(GL_LINEAR_);
  // past its edge a picture goes on mirrored (12-23): held at its last row (clamped), a bright row that the
  // camera's step brought to the edge filled everything the glare looked for out there, and the whole
  // picture lit up for one frame and went dark again the next (composite_fs's shafts and ghosts, the blurs)
  if (mirrored) {
    glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_S_, 0x8370);   // GL_MIRRORED_REPEAT
    glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_T_, 0x8370);
  }
  glBindFramebuffer(GL_FRAMEBUFFER_, t->fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_TEXTURE_2D_, t->tex, 0);
  t->w = w, t->h = h;
  return glCheckFramebufferStatus(GL_FRAMEBUFFER_) == GL_FRAMEBUFFER_COMPLETE_;
}

static bool init_objects(void) {
  memset(uniform_slot, 0, sizeof uniform_slot);   // (new programs: an old one's number may be given again)
  const char *const lit_terrain_fs[2] = {lighting, terrain_fs}, *const lit_sprite_fs[2] = {lighting, sprite_fs};
  const char *const terrain_vss[2] = {crumble_glsl, terrain_vs}, *const depth_terrain_vss[2] = {crumble_glsl, depth_terrain_vs};
  g.terrain = program("terrain", terrain_vss, 2, lit_terrain_fs, 2);
  g.sprite = program("sprite", &sprite_vs, 1, lit_sprite_fs, 2);
  g.depth_terrain = program("depth_terrain", depth_terrain_vss, 2, &depth_terrain_fs, 1);
  g.depth_sprite = program("depth_sprite", &sprite_vs, 1, &depth_sprite_fs, 1);
  const char *const mound_vss[2] = {crumble_glsl, mound_vs}, *const lit_mound_fs[2] = {lighting, mound_fs};
  g.mound = program("mound", mound_vss, 2, lit_mound_fs, 2);
  const char *const prop_vss[2] = {crumble_glsl, prop_vs}, *const lit_prop_fs[2] = {lighting, prop_fs};
  g.prop = program("prop", prop_vss, 2, lit_prop_fs, 2);
  g.depth_prop = program("depth_prop", prop_vss, 2, &depth_prop_fs, 1);
  g.cloud = program("cloud", &cloud_vs, 1, &cloud_fs, 1);
  g.bank = program("bank", &cloud_vs, 1, &bank_fs, 1);
  g.far = program("far", &far_vs, 1, &far_fs, 1);
  g.sky = program("sky", &post_vs, 1, &skyband_fs, 1);
  g.down = program("down", &post_vs, 1, &down_fs, 1);
  g.blur = program("blur", &post_vs, 1, &blur_fs, 1);
  const char *const glare_fss[2] = {glare_scale, glare_fs}, *const composite_fss[2] = {glare_scale, composite_fs};
  g.glare = program("glare", &post_vs, 1, glare_fss, 2);
  g.composite = program("composite", &post_vs, 1, composite_fss, 2);
  // (a battle's effects: made here with the rest. Made at the first frame of the first battle, the program's
  // build was part of that frame, a hitch; 12-24)
  g.fx = program("fx", &fx_vs, 1, &fx_fs, 1);
  if (!g.terrain || !g.sprite || !g.depth_terrain || !g.depth_sprite || !g.mound || !g.down || !g.blur || !g.composite || !g.glare || !g.prop || !g.depth_prop || !g.sky || !g.fx) return false;
  glGenVertexArrays(1, &g.fx_vao);
  glGenBuffers(1, &g.fx_vbo);
  glGenTextures(1, &g.fx_tex);
  glBindVertexArray(g.fx_vao);
  glBindBuffer(GL_ARRAY_BUFFER_, g.fx_vbo);
  for (int i = 0, o = 0, z[3] = {3, 2, 4}; i < 3; o += z[i++]) {
    glVertexAttribPointer(i, z[i], GL_FLOAT_, 0, sizeof(BattleFxVertex), (void *)(size_t)(o * 4));
    glEnableVertexAttribArray(i);
  }
  glBindTexture(GL_TEXTURE_2D_, g.fx_tex);
  glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, BATTLE_FX_W, BATTLE_FX_H, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, 0);
  tex_params(GL_NEAREST_);
  kinds_begin();

  glGenVertexArrays(1, &g.vao_terrain);
  glGenBuffers(1, &g.vbo_terrain);
  glGenBuffers(1, &g.ibo_terrain);
  glBindVertexArray(g.vao_terrain);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_terrain);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER_, g.ibo_terrain);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_SHORT_, 0, VERT_SIZE, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_SHORT_, 0, VERT_SIZE, (const void *)8);
  glGenVertexArrays(1, &g.vao_split);
  glGenBuffers(1, &g.vbo_split);
  glGenBuffers(1, &g.ibo_split);
  glBindVertexArray(g.vao_split);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_split);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER_, g.ibo_split);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_SHORT_, 0, VERT_SIZE, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_SHORT_, 0, VERT_SIZE, (const void *)8);
  glGenVertexArrays(1, &g.vao_sprite);
  glGenBuffers(1, &g.vbo_sprite);
  glBindVertexArray(g.vao_sprite);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_sprite);
  enum { STRIDE = SPRITE_FLOATS * 4 };
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT_, 0, STRIDE, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT_, 0, STRIDE, (const void *)16);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 3, GL_FLOAT_, 0, STRIDE, (const void *)24);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT_, 0, STRIDE, (const void *)36);
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 1, GL_FLOAT_, 0, STRIDE, (const void *)52);
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(5, 1, GL_FLOAT_, 0, STRIDE, (const void *)56);
  glEnableVertexAttribArray(6);
  glVertexAttribPointer(6, 1, GL_FLOAT_, 0, STRIDE, (const void *)60);
  glEnableVertexAttribArray(8);
  glVertexAttribPointer(8, 1, GL_FLOAT_, 0, STRIDE, (const void *)64);
  glEnableVertexAttribArray(9);
  glVertexAttribPointer(9, 4, GL_FLOAT_, 0, STRIDE, (const void *)68);
  glGenVertexArrays(1, &g.vao_mound);
  glGenBuffers(1, &g.vbo_mound);
  glGenBuffers(1, &g.ibo_mound);
  glBindVertexArray(g.vao_mound);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_mound);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER_, g.ibo_mound);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT_, 0, 36, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT_, 0, 36, (const void *)16);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 3, GL_FLOAT_, 0, 36, (const void *)24);
  glGenVertexArrays(1, &g.vao_foliage);
  glGenBuffers(1, &g.vbo_foliage);
  glBindVertexArray(g.vao_foliage);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_foliage);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT_, 0, 40, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT_, 0, 40, (const void *)16);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT_, 0, 40, (const void *)24);
  glEnableVertexAttribArray(6);   // a_rise: the floor a card stands on (DioramaScene.card rise)
  glVertexAttribPointer(6, 1, GL_FLOAT_, 0, 40, (const void *)32);
  glEnableVertexAttribArray(7);   // a_deep
  glVertexAttribPointer(7, 1, GL_FLOAT_, 0, 40, (const void *)36);
  glGenVertexArrays(1, &g.vao_cloud);
  glGenBuffers(1, &g.vbo_cloud);
  glBindVertexArray(g.vao_cloud);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_cloud);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT_, 0, 24, (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT_, 0, 24, (const void *)12);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 1, GL_FLOAT_, 0, 24, (const void *)20);
  glGenVertexArrays(1, &g.vao_prop);
  glGenBuffers(1, &g.vbo_prop);
  glGenVertexArrays(1, &g.vao_chest);
  glGenBuffers(1, &g.vbo_chest);
  for (int k = 0; k < 2; k++) {
    glBindVertexArray(k ? g.vao_chest : g.vao_prop);
    glBindBuffer(GL_ARRAY_BUFFER_, k ? g.vbo_chest : g.vbo_prop);
    const int size[5] = {3, 2, 3, 3, 2};
    for (int a = 0, at = 0; a < 5; at += size[a++]) {
      glEnableVertexAttribArray((GLuint_)a);
      glVertexAttribPointer((GLuint_)a, size[a], GL_FLOAT_, 0, PROP_VERT * 4, (const void *)(size_t)(at * 4));
    }
  }
  glGenVertexArrays(1, &g.vao_empty);
  glBindVertexArray(0);

  glGenTextures(1, &g.world_tex);
  glGenTextures(1, &g.shore_tex);
  glGenTextures(1, &g.bank_tex);
  glGenTextures(1, &g.far_tex);
  glGenTextures(1, &g.sky_tex);
  glGenTextures(1, &g.foliage_tex);
  glGenTextures(1, &g.atlas_tex);
  glBindTexture(GL_TEXTURE_2D_, g.atlas_tex);
  glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, DIORAMA_ATLAS_W, DIORAMA_ATLAS_H, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, NULL);
  tex_params(GL_NEAREST_);

  glGenTextures(1, &g.shadow_tex);
  glBindTexture(GL_TEXTURE_2D_, g.shadow_tex);
  glTexImage2D(GL_TEXTURE_2D_, 0, GL_DEPTH_COMPONENT24_, SHADOW_SIZE, SHADOW_SIZE, 0, GL_DEPTH_COMPONENT_, GL_UNSIGNED_INT_, NULL);
  tex_params(GL_LINEAR_);
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_COMPARE_MODE_, GL_COMPARE_REF_TO_TEXTURE_);
  glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_COMPARE_FUNC_, GL_LEQUAL_);
  glGenFramebuffers(1, &g.shadow_fbo);
  glBindFramebuffer(GL_FRAMEBUFFER_, g.shadow_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER_, GL_DEPTH_ATTACHMENT_, GL_TEXTURE_2D_, g.shadow_tex, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER_) != GL_FRAMEBUFFER_COMPLETE_) { fprintf(stderr, "diorama: shadow buffer incomplete\n"); return false; }
  GLint_ max_samples = 0;
  glGetIntegerv(GL_MAX_SAMPLES_, &max_samples);
  g.samples = max_samples >= 4 ? 4 : 0;
  return true;
}

// Light detail leaves out what costs most (timed pass by pass, DWM_GPU_TIME, on a GeForce RTX 3070 at 4K): the 3D
// picture is drawn at three quarters of the size each way and made larger as the passes are put together (the 3D
// scene is half of all the time and goes with its pixels), no world mirrored in the water (a tenth, where there
// is water), no sun shafts and lens ghosts. The multisampling (3%) and the shadow map (1 to 5%) stay: they cost
// little and the picture needs them. The game's windows and letters are drawn over it at the full size in both.
DioramaLook diorama_look = {DIORAMA_FULL, DIORAMA_BLUR_FULL, DIORAMA_STANDARD};

static bool size_targets(int w, int h) {
  if (g.scene_w == w && g.scene_h == h) return true;
  bool ok = target_make(&g.scene, w, h, true, 0);
  for (int i = 0; i < 2; i++) ok = ok && target_make(&g.half[i], (w + 1) / 2, (h + 1) / 2, true, 0) && target_make(&g.quarter[i], (w + 3) / 4, (h + 3) / 4, true, 0);
  {
    static int bits = -1;   // (DWM_GLARE_BITS=10: tests)
    if (bits < 0) bits = getenv("DWM_GLARE_BITS") ? atoi(getenv("DWM_GLARE_BITS")) : 16;
    ok = ok && ((bits == 16 && target_make(&g.shine, (w + 3) / 4, (h + 3) / 4, false, 2)) || target_make(&g.shine, (w + 3) / 4, (h + 3) / 4, false, 1));
    while (glGetError() != GL_NO_ERROR_) {}   // (a GL that won't have half floats here may say so)
  }
  if (!g.msaa_fbo) { glGenFramebuffers(1, &g.msaa_fbo); glGenRenderbuffers(1, &g.msaa_color); glGenRenderbuffers(1, &g.msaa_depth); }
  glBindRenderbuffer(GL_RENDERBUFFER_, g.msaa_color);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER_, g.samples, probe_float() ? 0x881A : GL_RGBA8_, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER_, g.msaa_depth);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER_, g.samples, GL_DEPTH_COMPONENT24_, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER_, 0);
  glBindFramebuffer(GL_FRAMEBUFFER_, g.msaa_fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_RENDERBUFFER_, g.msaa_color);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER_, GL_DEPTH_ATTACHMENT_, GL_RENDERBUFFER_, g.msaa_depth);
  ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER_) == GL_FRAMEBUFFER_COMPLETE_;
  ok = ok && target_make(&g.refl, (w + 1) / 2, (h + 1) / 2, false, 0);
  if (ok) {
    if (!g.refl_depth) glGenRenderbuffers(1, &g.refl_depth);
    glBindRenderbuffer(GL_RENDERBUFFER_, g.refl_depth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER_, 0, GL_DEPTH_COMPONENT24_, g.refl.w, g.refl.h);
    glBindRenderbuffer(GL_RENDERBUFFER_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER_, g.refl.fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER_, GL_DEPTH_ATTACHMENT_, GL_RENDERBUFFER_, g.refl_depth);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER_) == GL_FRAMEBUFFER_COMPLETE_;
  }
  if (!ok) { fprintf(stderr, "diorama: frame buffers incomplete at %dx%d\n", w, h); return false; }
  g.scene_w = w, g.scene_h = h;
  return true;
}

// --- the terrain mesh -----------------------------------------------------------------------------

enum { BASE = -20, N_UP = 0, N_PX = 1, N_NX = 2, N_PZ = 3, N_NZ = 4, N_UPF = 5, N_FAR = 6, N_UNDER = 7, N_CAVE = 7 /* on an oblique map */, CHUNK = 16,
       N_SKY = N_UP | 3 << 11, N_MOAT = N_UP | 2 << 11 };   // N_UPF: a top that is a face's step; N_FAR: a backdrop's (DioramaScene.step 2); N_SKY: the patterned sky round a room; N_MOAT: an oblique map's sheet of ground (step 7)

typedef struct { int16_t x, y, z, n, cx, cz; } Vert;   // cx, cz: its chunk's centre (the crumble)
_Static_assert(sizeof(Vert) == VERT_SIZE, "the vertex layout init_objects declares");
static int q_cx, q_cz, q_up;   // q_up: how high the floor under what comes next is (DioramaScene.upper), carried in cx
enum { UP_UNIT = 800 };        // (crumble_glsl's chunk_up; over DIORAMA_MAX_W, and 40 of them fit)
static Vert *verts;
static uint32_t *idx;
static size_t nverts, nidx, cap_verts, cap_idx;

static void quad(int x0, int y0, int z0, int x1, int y1, int z1, int x2, int y2, int z2, int x3, int y3, int z3, int n) {
  if (nverts + 4 > cap_verts) {
    size_t c = cap_verts ? cap_verts * 2 : 65536;
    Vert *nv = SDL_realloc(verts, c * sizeof *verts);
    if (!nv) return;
    verts = nv, cap_verts = c;
  }
  if (nidx + 6 > cap_idx) {
    size_t c = cap_idx ? cap_idx * 2 : 98304;
    uint32_t *ni = SDL_realloc(idx, c * sizeof *idx);
    if (!ni) return;
    idx = ni, cap_idx = c;
  }
  uint32_t b = (uint32_t)nverts;
  int16_t cx = (int16_t)(q_cx + q_up * UP_UNIT), cz = (int16_t)q_cz;
  verts[nverts++] = (Vert){(int16_t)x0, (int16_t)y0, (int16_t)z0, (int16_t)n, cx, cz};
  verts[nverts++] = (Vert){(int16_t)x1, (int16_t)y1, (int16_t)z1, (int16_t)n, cx, cz};
  verts[nverts++] = (Vert){(int16_t)x2, (int16_t)y2, (int16_t)z2, (int16_t)n, cx, cz};
  verts[nverts++] = (Vert){(int16_t)x3, (int16_t)y3, (int16_t)z3, (int16_t)n, cx, cz};
  const uint32_t k[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
  memcpy(idx + nidx, k, sizeof k);
  nidx += 6;
}

// how deep the mesh's walls go where there is nothing: BASE, or on an oblique map below its lowest
// point (the trunk's bark hangs far below its lowest platform)
static int base_h = BASE, deep_h = BASE;

static int hat(const DioramaScene *v, int x, int z) {
  if (v->oblique && z >= v->h && x >= 0 && x < v->w) return deep_h;   // the trunk on below the picture
  if (x < 0 || z < 0 || x >= v->w || z >= v->h) return base_h;
  int h = v->height[z * v->w + x];
  return h == DIORAMA_VOID ? base_h : h;
}

// how deep a wall over open sky goes on an oblique map: to the lowest thing standing or hanging in
// its cell (no beam into the sky), on down below the picture where that is the trunk's bottom row
static int sky_floor(const DioramaScene *v, int x, int z, bool side) {
  if (x < 0 || x >= v->w || z < 0 || z >= v->h) return base_h;
  if (side && v->lobed && v->side_low[z * v->w + x]) return v->side_low[z * v->w + x];
  // (a face hangs from its ledge's front edge, the cell before or after the wall: either)
  int u = DIORAMA_UNDER_NONE;
  for (int d = -1; d <= 1; d++) {
    if (z + d < 0 || z + d >= v->h) continue;
    int w = v->under[(z + d) * v->w + x];
    if (w < u) u = w;
  }
  if (u == DIORAMA_UNDER_DEEP) return deep_h;
  // (an island in the sky: nothing hangs there, so no thread of leaves down to the base; round 19)
  if (u == DIORAMA_UNDER_NONE) return v->leaf_x >= 0 ? -1 : base_h;
  return u - 1 > base_h ? u - 1 : base_h;
}

// how high the floor of the cell is (DioramaScene.upper)
static int floor_up(const DioramaScene *v, int x, int z) { return v->upper && x >= 0 && z >= 0 && x < v->w && z < v->h ? v->lift[z * v->w + x] : 0; }

static bool solid_at(const DioramaScene *v, int x, int z) {
  return x >= 0 && z >= 0 && x < v->w && z < v->h && v->height[z * v->w + x] != DIORAMA_VOID;
}

// the centre of the crumble chunk at map pixel (x, z)
static void chunk_of(int x, int z) {
  q_cx = (x >= 0 ? x / CHUNK : -1) * CHUNK + CHUNK / 2;
  q_cz = (z >= 0 ? z / CHUNK : -1) * CHUNK + CHUNK / 2;
}

// whether the face along the plane z at x is a furniture front (DioramaScene.front)
static bool front_edge(const DioramaScene *v, int x, int z) {
  for (int f = 0; f < v->fronts; f++)
    if (v->front[f].z == z && x >= v->front[f].x0 && x < v->front[f].x1) return true;
  return false;
}

// whether the face along the plane z at x is standing furniture's front (DioramaScene.stand): 0 not,
// 1 furniture, 1 + its height for a picture set into a wall
static int stand_edge(const DioramaScene *v, int x, int z) {
  for (int f = 0; f < v->stands; f++)
    if (v->stand[f].z == z && x >= v->stand[f].x0 && x < v->stand[f].x1) return 1 + v->stand[f].inset;
  return 0;
}

// what the side at the plane x + 1 in row z shows (DioramaScene.side), a and b the heights either side
static int side_code(const DioramaScene *v, int x, int z, int a, int b) {
  if (v->side_pats == 0 || v->oblique) return 0;
  int lo = a < b ? a : b, hi = a < b ? b : a, d = a < b, hx = a < b ? x + 1 : x;
  if (hi - (lo < 0 ? 0 : lo) < 4 || hx < 0 || hx >= v->w) return 0;
  return v->side[d][(z / 8) * (v->w / 8) + hx / 8] << 3;
}

// a hedge over its trunks (DioramaScene.hang): its underside at (x, z), 0 solid to the ground
static int hang_at(const DioramaScene *v, int x, int z) {
  return v->hangs && x >= 0 && z >= 0 && x < v->w && z < v->h ? v->hang[z * v->w + x] : 0;
}

// where a face goes down to: what is beside it, h, or its underside where that is higher
static int over(int h, int under) { return under && under > h ? under : h; }

// the open ground under it, and the dark where it is solid behind
static void build_hang(const DioramaScene *v, bool split) {
  int W = v->w, H = v->h, ground = N_UNDER | 64 << 3 | 1 << 11;
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W;) {
      if (!hang_at(v, x, z)) { x++; continue; }
      int x1 = x + 1, xl = (x / CHUNK + 1) * CHUNK;
      while (x1 < W && x1 < xl && hang_at(v, x1, z)) x1++;
      chunk_of(x, z);
      // (a pixel over on every side, the same picture: between faces that meet along part of an edge
      // dark specks showed through)
      int l = x > 0 ? x - 1 : x, r = x1 < W ? x1 + 1 : x1, b = z > 0 ? z - 1 : z, f = z + 1 < H ? z + 2 : z + 1;
      quad(l, 0, b, l, 0, f, r, 0, f, r, 0, b, ground);
      x = x1;
    }
#define CORE(X, Z) ((X) >= 0 && (Z) >= 0 && (X) < W && (Z) < H && !v->hang[(Z) * W + (X)] && v->height[(Z) * W + (X)] != DIORAMA_VOID && v->height[(Z) * W + (X)] > 4)
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int u = hang_at(v, x, z);
      if (!u) continue;
      chunk_of(x, z);
      if (CORE(x, z - 1)) quad(x, 0, z, x + 1, 0, z, x + 1, u, z, x, u, z, N_UNDER);
      if (CORE(x - 1, z)) quad(x, 0, z, x, u, z, x, u, z + 1, x, 0, z + 1, N_UNDER);
      if (CORE(x + 1, z)) quad(x + 1, 0, z, x + 1, u, z, x + 1, u, z + 1, x + 1, 0, z + 1, N_UNDER);
      if (CORE(x, z + 1)) quad(x, 0, z + 1, x + 1, 0, z + 1, x + 1, u, z + 1, x, u, z + 1, N_UNDER);
    }
#undef CORE
  // (the cards are gone as the field crumbles: the trunks fall with their piece, a face for each of
  // their pixels)
  for (int k = 0; split && k < v->cards; k++)
    for (int r = v->card[k].z - v->card[k].h, z = v->card[k].z; r < z; r++)
      for (int x = v->card[k].x0; x < v->card[k].x1; x++)
        if (hang_at(v, x & ~15 | 8, z - 1) && v->foliage_rgba[r * W + x] >> 24)
          chunk_of(x, z - 1), quad(x, z - 1 - r, z, x + 1, z - 1 - r, z, x + 1, z - r, z, x, z - r, z, N_PZ | (v->card[k].h + 64) << 3 | 2 << 11);
}

// how deep a chunk is closed at the cell (x, z) where the ground went on: an island's chunks as thick as any
// other map's, not down to its cliffs' feet (02 and 04 crumbled into tall green slabs; 12-22, round 20)
// (4e's: under its ledges, 20 thick; under what stands on them, to the ledge; whole where the pillar goes on
// down. To the base, beams stood under the ledge the moment the field split; 12-22, round 20)
static bool chunk_lows, chunk_rock;
// (whether the pillar goes on down below the picture in this column: v->trunk counts the cave's as well)
static bool rock_deep(const DioramaScene *v, int x) { return v->trunk[x] && v->rgba[(v->h - 1) * v->w + x] >> 24 != DIORAMA_MAT_OPEN; }
static int chunk_floor(const DioramaScene *v, int x, int z) {
  if (chunk_rock && solid_at(v, x, z)) return rock_deep(v, x) ? base_h : (v->height[z * v->w + x] < 0 ? v->height[z * v->w + x] : 0) + BASE;
  int h = chunk_lows && solid_at(v, x, z) ? v->height[z * v->w + x] + BASE : base_h;
  return h > base_h ? h : base_h;
}
// (and its cliffs over the sky no deeper than they can be seen, the fronts 48 more: they fell as beams)
static int cliff_floor(const DioramaScene *v, int y, int x, int z, int more) { int lo = chunk_floor(v, x, z) - more; return y > lo ? y : lo; }

// The plane as faces: tops merged into rectangles of one height, sides where heights step. split:
// nothing crosses a chunk's edge and every chunk is closed down to BASE, so each can fall alone
// (the crumble). Returns the indices, uploaded to vbo and vao's index buffer.
static int build_mesh(const DioramaScene *v, bool split, GLuint_ vao, GLuint_ vbo) {
  static uint8_t done[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int W = v->w, H = v->h, C = split ? CHUNK : 1 << 20;
  nverts = nidx = 0;
  memset(done, 0, (size_t)W * H);
  base_h = BASE;
  if (v->oblique)
    for (int i = 0; i < W * H; i++) {
      if (v->height[i] != DIORAMA_VOID && v->step[i] != 2 && v->height[i] - 8 < base_h) base_h = v->height[i] - 8;
    }
  if (v->oblique && v->low - 1 < base_h) base_h = v->low - 1;   // bark hanging below the lowest ledge
  chunk_lows = split && v->oblique && v->leaf_x >= 0, chunk_rock = split && v->oblique && v->wall_rows;
  deep_h = v->oblique ? base_h - 160 : base_h;   // the picture's bottom edge: the trunk goes on (terrain_fs repeats its bottom)
  // tops: rectangles of one height
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x, h = v->height[i];
      if (done[i] || h == DIORAMA_VOID) continue;
      int xl = split ? (x / C + 1) * C : W, zl = split ? (z / C + 1) * C : H;
      if (xl > W) xl = W;
      if (zl > H) zl = H;
      int x1 = x + 1;
      int stp = v->oblique ? v->step[i] : 0, up = floor_up(v, x, z);
      while (x1 < xl && !done[z * W + x1] && v->height[z * W + x1] == h && (!v->oblique || v->step[z * W + x1] == stp) && floor_up(v, x1, z) == up) x1++;
      int z1 = z + 1;
      for (;; z1++) {
        if (z1 >= zl) break;
        bool row = true;
        for (int k = x; k < x1 && row; k++) row = !done[z1 * W + k] && v->height[z1 * W + k] == h && (!v->oblique || v->step[z1 * W + k] == stp) && floor_up(v, k, z1) == up;
        if (!row) break;
      }
      for (int zz = z; zz < z1; zz++) memset(&done[zz * W + x], 1, (size_t)(x1 - x));
      chunk_of(x, z);
      // a backdrop goes on past the map's side (the forest below fills the view to its edge) and in
      // under the trunk beside it (no slit of sky where the two meet; the trunk is in front anyway):
      // terrain_fs repeats its own pixels there
      if (stp == 2) {
        int fx0 = x > 0 && v->step[i - 1] != 2 ? x - 48 : x, fx1 = x1 >= W ? W + 512 : x1;
        quad(fx0, h, z, fx0, h, z1, fx1, h, z1, fx1, h, z, N_FAR);
        continue;
      }
      if (v->oblique && z + 1 == v->back_wall) continue;   // (a back wall is a picture: no top)
      // (a moat under what the picture draws over it, DioramaScene.moat: the sheet's own block)
      q_up = up;
      quad(x, h, z, x, h, z1, x1, h, z1, x1, h, z, stp == 7 ? N_MOAT : stp ? N_UPF : N_UP);
      q_up = 0;
    }
  // the picture's top rows of a moat lie behind the grid: its far edge straight
  for (int x = 0; v->oblique && v->moat && x < W; x += C) {
    int x1 = x + C < W ? x + C : W;
    chunk_of(x, 0), quad(x, -v->moat, -v->moat, x, -v->moat, 0, x1, -v->moat, 0, x1, -v->moat, -v->moat, N_UP);
  }
  // (one floor tile over and over goes on out of sight: 5e was a white sheet lying in the dark, round 23)
  if (v->endless && !split) {
    enum { FAR_OUT = 1600 };
    chunk_of(0, 0);
    quad(-FAR_OUT, 0, -FAR_OUT, -FAR_OUT, 0, 0, W + FAR_OUT, 0, 0, W + FAR_OUT, 0, -FAR_OUT, N_UP);
    quad(-FAR_OUT, 0, H, -FAR_OUT, 0, H + FAR_OUT, W + FAR_OUT, 0, H + FAR_OUT, W + FAR_OUT, 0, H, N_UP);
    quad(-FAR_OUT, 0, 0, -FAR_OUT, 0, H, 0, 0, H, 0, 0, 0, N_UP);
    quad(W, 0, 0, W, 0, H, W + FAR_OUT, 0, H, W + FAR_OUT, 0, 0, N_UP);
  }
  // a room's open sky goes on round it, just under its own cells (DioramaScene.sky_x: a pattern, else none)
  bool open_sky = false;
  for (int i = 0; i < W * H && v->room && !split && !open_sky; i++) open_sky = v->height[i] == -48;
  // (one that changes down the picture lies at the room's level, over its own cells, so each row of it shows
  // where the game draws it: 3e's sunset was a patch far below, plain red behind the wall; 12-22, round 20)
  // (terrain_fs draws the one the map's sky is)
  if (open_sky) chunk_of(0, 0), quad(-640, -1, -640, -640, -1, H, W + 640, -1, H, W + 640, -1, -640, N_SKY);
  if (open_sky) chunk_of(0, 0), quad(-640, -49, -640, -640, -49, H + 640, W + 640, -49, H + 640, W + 640, -49, -640, N_SKY);
  // a sea round the map (DioramaScene.sea): the water's level again, out past the view on every side
  // (as the field crumbles too, and under it: the pieces sink into it; it was black all round at once)
  if (v->sea) {
    enum { FAR_OUT = 1600 };
    const int h = (int)WATER_LEVEL - split;
    chunk_of(0, 0);
    quad(-FAR_OUT, h, -FAR_OUT, -FAR_OUT, h, 0, W + FAR_OUT, h, 0, W + FAR_OUT, h, -FAR_OUT, N_SKY);
    quad(-FAR_OUT, h, H, -FAR_OUT, h, H + FAR_OUT, W + FAR_OUT, h, H + FAR_OUT, W + FAR_OUT, h, H, N_SKY);
    quad(-FAR_OUT, h, 0, -FAR_OUT, h, H, 0, h, H, 0, h, 0, N_SKY);
    quad(W, h, 0, W, h, H, W + FAR_OUT, h, H, W + FAR_OUT, h, 0, N_SKY);
    if (split) quad(0, h, 0, 0, h, H, W, h, H, W, h, 0, N_SKY);
  }
  // a moat's sheet all round the map (DioramaScene.round), as the sea; and what stands higher at the map's sides and
  // front (44's bridge, 4b's path) goes on out over it
  if (v->oblique && v->moat && v->round) {
    enum { FAR_OUT = 1600 };
    const int h = -v->moat - split, back = split ? 0 : -v->moat;
    chunk_of(0, 0);
    quad(-FAR_OUT, h, -FAR_OUT, -FAR_OUT, h, back, W + FAR_OUT, h, back, W + FAR_OUT, h, -FAR_OUT, N_SKY);
    quad(-FAR_OUT, h, H, -FAR_OUT, h, H + FAR_OUT, W + FAR_OUT, h, H + FAR_OUT, W + FAR_OUT, h, H, N_SKY);
    quad(-FAR_OUT, h, back, -FAR_OUT, h, H, 0, h, H, 0, h, back, N_SKY);
    quad(W, h, back, W, h, H, W + FAR_OUT, h, H, W + FAR_OUT, h, back, N_SKY);
    if (split) quad(0, h, 0, 0, h, H, W, h, H, W, h, 0, N_SKY);
#define UP(X, Z) (v->height[(Z) * W + (X)] != DIORAMA_VOID ? v->height[(Z) * W + (X)] : -v->moat)
    // (in pieces while the field crumbles: 8 chunks out, past the picture's edge; chunk_up takes a centre from -144 to 655)
    const int pieces = split ? 8 : 1, piece = split ? CHUNK : FAR_OUT;
    for (int k = 0; k < 2 * pieces; k++)
      for (int z = 0, side = k % 2, x = side ? W - 1 : 0, a = side ? W + k / 2 * piece : -(k / 2 + 1) * piece, b = a + piece; z < H; z++) {
        int t = UP(x, z), z0 = z, u;
        while (z + 1 < H && UP(x, z + 1) == t && !(split && (z + 1) % CHUNK == 0)) z++;
        if (t <= -v->moat) continue;
        chunk_of(0, z0);
        if (split) q_cx = a + CHUNK / 2;
        quad(a, t, z0, a, t, z + 1, b, t, z + 1, b, t, z0, N_UP);
        u = z + 1 < H ? UP(x, z + 1) : -v->moat;
        if (u < t) quad(a, u, z + 1, b, u, z + 1, b, t, z + 1, a, t, z + 1, N_PZ | (t + 64) << 3);
      }
    for (int k = 0; k < pieces; k++)
     for (int x = 0, z0 = H + k * piece, z1 = z0 + piece; x < W; x++) {
      int t = UP(x, H - 1), x0 = x;
      while (x + 1 < W && UP(x + 1, H - 1) == t && !(split && (x + 1) % CHUNK == 0)) x++;
      if (t <= -v->moat) continue;
      chunk_of(x0, z0);
      quad(x0, t, z0, x0, t, z1, x + 1, t, z1, x + 1, t, z0, N_UP);
      for (int s = 0; s < 2; s++) {
        int e = s ? x + 1 : x0, u = s ? x + 1 < W ? UP(x + 1, H - 1) : -v->moat : x0 > 0 ? UP(x0 - 1, H - 1) : -v->moat;
        if (u < t) quad(e, u, z0, e, t, z0, e, t, z1, e, u, z1, s ? N_PX : N_NX);
      }
    }
#undef UP
  }
  // a backdrop has no sides, and the things beside it none towards it: the void for the rest
  static int16_t far_h[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int16_t *hgt = (int16_t *)v->height;
  bool any_far = false;
  if (v->oblique)
    for (int i = 0; i < W * H; i++)
      if (v->step[i] == 2) far_h[i] = hgt[i], hgt[i] = DIORAMA_VOID, any_far = true;
  if (getenv("DWM_OBL_TRACE")) {
    int nf = 0, x0 = 9999, x1 = -1, z0 = 9999, z1 = -1, h0 = 9999, h1 = -9999;
    for (int i = 0; i < W * H; i++)
      if (v->step[i] == 2) {
        int x = i % W, z = i / W;
        nf++, x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, z0 = z < z0 ? z : z0, z1 = z > z1 ? z : z1;
        h0 = far_h[i] < h0 ? far_h[i] : h0, h1 = far_h[i] > h1 ? far_h[i] : h1;
      }
    fprintf(stderr, "backdrop cells %d x %d-%d z %d-%d h %d-%d\n", nf, x0, x1, z0, z1, h0, h1);
  }
  // sides facing +x / -x at the plane x + 1, merged down z
  for (int x = -1; x < W; x++)
    for (int z = 0; z < H;) {
      int a = hat(v, x, z), b = hat(v, x + 1, z);
      // (floors of two heights meet: from the lower one's up, as if both were on the lower floor)
      int fa = floor_up(v, x, z), fb = floor_up(v, x + 1, z), up = fa == fb ? fa : 0;
      a += fa - up, b += fb - up;
      bool sa = solid_at(v, x, z), sb = solid_at(v, x + 1, z), edge = split && (x + 1) % C == 0;
      bool pa = sa && (edge || a > b), pb = sb && (edge || b > a);
      // (a sheet of an island's leaves has no sides: they hung beside it as threads)
      if (v->leaf_x >= 0 && ((pa && v->step[z * W + x] == 5) || (pb && v->step[z * W + x + 1] == 5))) { z++; continue; }
      if (!pa && !pb) { z++; continue; }
      if (v->oblique && v->moat && !edge && !(sa && sb) && (sa ? a : b) == -v->moat) { z++; continue; }   // (a moat's outer edge: a sheet, no sides)
      if (v->bare && !edge && !(sa && sb)) { z++; continue; }   // (08's carpet: a floor, not a block)
      int zl = split ? (z / C + 1) * C : H;
      if (zl > H) zl = H;
      int z1 = z + 1;
      // (what the wall's side shows, DioramaScene.side: above the direction's 3 bits)
      int sp = side_code(v, x, z, a, b);
      int ua = hang_at(v, x, z), ub = hang_at(v, x + 1, z);
      while (z1 < zl && hang_at(v, x, z1) == ua && hang_at(v, x + 1, z1) == ub && side_code(v, x, z1, a, b) == sp && floor_up(v, x, z1) == fa && floor_up(v, x + 1, z1) == fb && hat(v, x, z1) + fa - up == a && hat(v, x + 1, z1) + fb - up == b && solid_at(v, x, z1) == sa && solid_at(v, x + 1, z1) == sb &&
             (!v->oblique || (sky_floor(v, x, z1, true) == sky_floor(v, x, z, true) && sky_floor(v, x + 1, z1, true) == sky_floor(v, x + 1, z, true))))
        z1++;
      // an oblique map's side over open sky goes on down with the fronts (the trunk below the picture)
      bool ta = v->oblique && !sb, tb = v->oblique && !sa;
      // (a side of the trunk's columns goes on down with the fronts, so the trunk is solid below)
      int lpa = !ta ? chunk_floor(v, x, z) : v->trunk[x] ? deep_h : sky_floor(v, x, z, true);
      int lpb = !tb ? chunk_floor(v, x + 1, z) : x + 1 < W && v->trunk[x + 1] ? deep_h : sky_floor(v, x + 1, z, true);
      if (chunk_rock && sa && ta && !rock_deep(v, x)) lpa = chunk_floor(v, x, z);
      if (chunk_rock && sb && tb && !rock_deep(v, x + 1)) lpb = chunk_floor(v, x + 1, z);
      if (chunk_lows && ta) lpa = cliff_floor(v, lpa, x, z, 0);
      if (chunk_lows && tb) lpb = cliff_floor(v, lpb, x + 1, z, 0);
      int na = ta ? lpa : over(b, ua), nb = tb ? lpb : over(a, ub);
      if (chunk_lows) na = cliff_floor(v, na, x, z, 0), nb = cliff_floor(v, nb, x + 1, z, 0);
      q_up = up;
      if (edge) {
        // (a hedge over its trunks: its leaves down to its underside, the ground under it from there down;
        // closed all the way, green blocks stood where the trunks are as the field crumbled)
        if (pa && ua) chunk_of(x, z), quad(x + 1, lpa, z, x + 1, 0, z, x + 1, 0, z1, x + 1, lpa, z1, N_PX), lpa = ua;
        if (pb && ub) chunk_of(x + 1, z), quad(x + 1, lpb, z, x + 1, 0, z, x + 1, 0, z1, x + 1, lpb, z1, N_NX), lpb = ub;
        if (pa) chunk_of(x, z), quad(x + 1, lpa, z, x + 1, a, z, x + 1, a, z1, x + 1, lpa, z1, N_PX | (a > b ? sp : 0));
        if (pb) chunk_of(x + 1, z), quad(x + 1, lpb, z, x + 1, b, z, x + 1, b, z1, x + 1, lpb, z1, N_NX | (b > a ? sp : 0));
      } else if (pa) chunk_of(x, z), quad(x + 1, na, z, x + 1, a, z, x + 1, a, z1, x + 1, na, z1, N_PX | (a > b ? sp : 0));
      else chunk_of(x + 1, z), quad(x + 1, nb, z, x + 1, b, z, x + 1, b, z1, x + 1, nb, z1, N_NX | (b > a ? sp : 0));
      z = z1, q_up = 0;
    }
  // sides facing +z / -z at the plane z + 1, merged along x
  const size_t z_sides = nidx / 6;   // (the first quad of these)
  for (int z = -1; z < H; z++)
    for (int x = 0; x < W;) {
      int a = hat(v, x, z), b = hat(v, x, z + 1);
      int fa = floor_up(v, x, z), fb = floor_up(v, x, z + 1), up = fa == fb ? fa : 0;   // (as above)
      a += fa - up, b += fb - up;
      bool sa = solid_at(v, x, z), sb = solid_at(v, x, z + 1), edge = split && (z + 1) % C == 0;
      bool pa = sa && (edge || a > b), pb = sb && (edge || b > a);
      if (!pa && !pb) { x++; continue; }
      // (its end hung down as a dark flap at the picture's bottom; round 19)
      if (v->bare && !(sa && sb) && (!edge || z + 1 >= H)) { x++; continue; }
      if (v->oblique && v->moat && !edge && !(sa && sb) && (sa ? a : b) == -v->moat) { x++; continue; }
      int xl = split ? (x / C + 1) * C : W;
      if (xl > W) xl = W;
      int x1 = x + 1;
      bool fr = front_edge(v, x, z + 1);
      // (a room's wall, upright_walls: drawn as standing furniture, its rows over the foot)
      // (step 4: its rows kept 16 further up, where the floor behind it is: a card at its foot has its
      // own picture where the front's would be, 23's pillars)
      int uw = !v->oblique && z >= 0 && v->step[z * W + x] >= 3 ? v->step[z * W + x] : 0;
      int st = stand_edge(v, x, z + 1);
      int ua = hang_at(v, x, z), ub = hang_at(v, x, z + 1);
      while (x1 < xl && hang_at(v, x1, z) == ua && hang_at(v, x1, z + 1) == ub && floor_up(v, x1, z) == fa && floor_up(v, x1, z + 1) == fb && hat(v, x1, z) + fa - up == a && hat(v, x1, z + 1) + fb - up == b && solid_at(v, x1, z) == sa && solid_at(v, x1, z + 1) == sb &&
             front_edge(v, x1, z + 1) == fr && (!v->oblique && z >= 0 && v->step[z * W + x1] >= 3 ? v->step[z * W + x1] : 0) == uw && stand_edge(v, x1, z + 1) == st && sky_floor(v, x1, z, false) == sky_floor(v, x, z, false) &&
             v->trunk[x1] == v->trunk[x])
        x1++;
      // bits 11-12: 1 a furniture front, 2 standing furniture, 3 a picture set into a wall (its
      // height in bits 13-14); all of it fits Vert's int16_t
      int fk = st > 1 ? 3 : st == 1 || uw ? 2 : fr ? 1 : 0;
      int facade = N_PZ | (a + 64) << 3 | fk << 11 | (st > 1 ? ((st - 1) / 8 - 1) << 13 : st != 1 && uw >= 4 ? (uw - 3) << 13 : 0);
      q_up = up;
      if (edge) {
        // an oblique map's front over open sky goes on down (the trunk below the picture: terrain_fs
        // repeats the column's bottom and keeps only bark there)
        int lo = !v->oblique ? base_h : z + 1 >= H && v->trunk[x] ? deep_h : z + 1 >= H || !sb ? sky_floor(v, x, z, false) : chunk_floor(v, x, z);
        if (chunk_lows) lo = cliff_floor(v, lo, x, z, 48);
        if (pa && ua) chunk_of(x, z), quad(x, lo, z + 1, x1, lo, z + 1, x1, 0, z + 1, x, 0, z + 1, N_PZ | 64 << 3), lo = ua;
        if (pa) chunk_of(x, z), quad(x, lo, z + 1, x1, lo, z + 1, x1, a, z + 1, x, a, z + 1, facade);
        if (pb) chunk_of(x, z + 1), quad(x, b, z + 1, x1, b, z + 1, x1, chunk_floor(v, x, z + 1), z + 1, x, chunk_floor(v, x, z + 1), z + 1, N_NZ);
      } else if (pa) {
        int bb = v->oblique && !sb ? sky_floor(v, x, z, false) : b;
        // (a back wall goes on down behind the ledges in front of it, 4e's cave under its ledge)
        if (b != base_h) bb = over(bb, ua);   // (a hedge over its trunks: down to its underside)
        if (v->oblique && z + 1 == v->back_wall && v->under[z * W + x] == DIORAMA_UNDER_DEEP) bb = deep_h;
        if (chunk_lows) bb = cliff_floor(v, bb, x, z, 48);
        chunk_of(x, z), quad(x, bb, z + 1, x1, bb, z + 1, x1, a, z + 1, x, a, z + 1, facade);   // its top for the facade
      }
      else {
        int aa = over(a, ub);
        if (chunk_lows) aa = cliff_floor(v, aa, x, z + 1, 0);
        chunk_of(x, z + 1), quad(x, aa, z + 1, x1, aa, z + 1, x1, b, z + 1, x, b, z + 1, N_NZ);
      }
      x = x1, q_up = 0;
    }
  if (v->oblique && v->wall_rows) {
    int zc = v->back_wall - 1;
    chunk_of(0, 0), quad(-512, deep_h - 200, zc, W + 512, deep_h - 200, zc, W + 512, 512, zc, -512, 512, zc, N_CAVE);
  }
  if (v->hangs) build_hang(v, split);
  if (any_far)
    for (int i = 0; i < W * H; i++)
      if (v->step[i] == 2) hgt[i] = far_h[i];
  // the whole plane's quads a second time, those in front first (12-24), for a room. A GPU that tests the depth
  // before it shades a pixel (it can for a shader with no `discard`: a room's kind of terrain_fs) then shades
  // fewer pixels that end up hidden; in the first order the floor behind every wall is drawn and then the wall
  // over it. The second order: the fronts towards the camera from the nearest row back, the sides, the tops from
  // the picture's bottom up; that is the first order backwards, without the faces turned away (N_NZ), which come
  // last in their own order (they are behind their own block: drawn first they would all be shaded).
  // The picture is the same, also where two faces are at one depth to the last bit (along an edge they share):
  // there the one earlier in the first order shows. So the backwards part is drawn with the depth test "less or
  // equal" (the later of two equals stays: the earlier in the first order) and the rest after it with "less".
  // (Backwards with "less", 362 of 584 test pictures had a few pixels of the other face along such edges. And
  // that is why the sides can't come after the tops, which would be better still: a side must lose to a top
  // and win over a front where they are equal.)
  size_t total = nidx;
  if (!split) {
    g.front_first = 0;
    if (cap_idx < 2 * nidx) {
      uint32_t *ni = SDL_realloc(idx, 2 * nidx * sizeof *idx);
      if (ni) idx = ni, cap_idx = 2 * nidx;
    }
    if (cap_idx >= 2 * nidx) {
      size_t quads = nidx / 6, n = nidx;
#define AWAY(Q) (q >= z_sides && (verts[idx[(Q) * 6]].n & 7) != N_PZ)
      for (size_t q = quads; q-- > 0;)
        if (!AWAY(q)) memcpy(idx + n, idx + q * 6, 6 * sizeof *idx), n += 6;
      g.front_first = (int)(n - nidx);
      for (size_t q = 0; q < quads; q++)
        if (AWAY(q)) memcpy(idx + n, idx + q * 6, 6 * sizeof *idx), n += 6;
#undef AWAY
      total = 2 * nidx;
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER_, vbo);
  glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(nverts * sizeof *verts), verts, GL_STATIC_DRAW_);
  glBindVertexArray(vao);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER_, (GLsizeiptr_)(total * sizeof *idx), idx, GL_STATIC_DRAW_);
  glBindVertexArray(0);
  return (int)nidx;
}

// each water pixel's distance to the shore (pixels, at most 15), for the water's look
static void build_shore(const DioramaScene *v) {
  static uint8_t d[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static uint32_t px[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int W = v->w, H = v->h;
  for (int i = 0; i < W * H; i++) d[i] = (v->rgba[i] >> 24) == DIORAMA_MAT_WATER ? 15 : 0;
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x;
      if (!d[i]) continue;
      if (x > 0 && d[i - 1] + 1 < d[i]) d[i] = (uint8_t)(d[i - 1] + 1);
      if (z > 0 && d[i - W] + 1 < d[i]) d[i] = (uint8_t)(d[i - W] + 1);
    }
  for (int z = H - 1; z >= 0; z--)
    for (int x = W - 1; x >= 0; x--) {
      int i = z * W + x;
      if (!d[i]) continue;
      if (x < W - 1 && d[i + 1] + 1 < d[i]) d[i] = (uint8_t)(d[i + 1] + 1);
      if (z < H - 1 && d[i + W] + 1 < d[i]) d[i] = (uint8_t)(d[i + W] + 1);
    }
  for (int i = 0; i < W * H; i++) px[i] = (uint32_t)d[i] * 16;
  // g: the shade between a hedge's trees (DioramaScene.dusk); b: the seams between its crowns, a block wide
  // each, deeper than the drawing's dark line and soft to its sides (round 20)
  for (int i = 0; i < W * H && v->hangs; i++) {
    int x = i % W, s = x % 16 < 8 ? x % 16 : 15 - x % 16, m = x % 16 < 8 ? x - x % 16 - 1 : x - x % 16 + 16;
    bool leaf = v->rgba[i] >> 24 == DIORAMA_MAT_LEAVES && m >= 0 && m < W && v->rgba[i - x + m] >> 24 == DIORAMA_MAT_LEAVES;
    px[i] |= (uint32_t)v->dusk[i] << 8 | (uint32_t)(leaf && s < 2 ? 200 - s * 110 : 0) << 16;
  }
  // (a room's cream floor: how warm its shade is; round 21)
  for (int i = 0; i < W * H && (v->room || v->sea) && !v->moat && !v->hangs; i++) px[i] |= (uint32_t)v->dusk[i] << 8;
  glBindTexture(GL_TEXTURE_2D_, g.shore_tex);
  glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, W, H, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, px);
  tex_params(GL_LINEAR_);
}

// --- drawing --------------------------------------------------------------------------------------

bool diorama_gl_ready(void) {
  if (loaded) return usable;
  loaded = true;
  if (!SDL_GL_GetCurrentContext()) { fprintf(stderr, "diorama: no GL context\n"); return false; }
  glGetString = (PFN_GetString)SDL_GL_GetProcAddress("glGetString");
  const char *ver = glGetString ? (const char *)glGetString(GL_VERSION_) : NULL;
  if (!ver) return false;
  es = !strncmp(ver, "OpenGL ES", 9);
  const char *num = ver;
  while (*num && (*num < '0' || *num > '9')) num++;
  int major = 0, minor = 0;
  sscanf(num, "%d.%d", &major, &minor);
  fprintf(stderr, "diorama: %s (%s)\n", ver, glGetString(GL_RENDERER_) ? (const char *)glGetString(GL_RENDERER_) : "?");
  if (es ? major < 3 : (major < 3 || (major == 3 && minor < 3))) { fprintf(stderr, "diorama: needs GL 3.3 or GLES 3.0\n"); return false; }
  if (!load_gl()) return false;
  glDepthRangef = (void(VGL_API *)(GLfloat_, GLfloat_))SDL_GL_GetProcAddress("glDepthRangef");
  glDepthRange = (void(VGL_API *)(double, double))SDL_GL_GetProcAddress("glDepthRange");
  if (es ? !glDepthRangef : !glDepthRange) { fprintf(stderr, "diorama: no glDepthRange\n"); return false; }
  glInvalidateFramebuffer = (void(VGL_API *)(GLenum_, GLsizei_, const GLenum_ *))SDL_GL_GetProcAddress("glInvalidateFramebuffer");
  // keep SDL's bindings while the objects are made
  GLint_ fb = 0, vao = 0, vbo = 0, tex = 0, rb = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &fb);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING_, &vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING_, &vbo);
  glGetIntegerv(GL_TEXTURE_BINDING_2D_, &tex);
  glGetIntegerv(GL_RENDERBUFFER_BINDING_, &rb);
  usable = init_objects();
  glBindFramebuffer(GL_FRAMEBUFFER_, (GLuint_)fb);
  glBindVertexArray((GLuint_)vao);
  glBindBuffer(GL_ARRAY_BUFFER_, (GLuint_)vbo);
  glBindTexture(GL_TEXTURE_2D_, (GLuint_)tex);
  glBindRenderbuffer(GL_RENDERBUFFER_, (GLuint_)rb);
  while (glGetError() != GL_NO_ERROR_) {}
  if (!usable) fprintf(stderr, "diorama: could not set up; Diorama stays off\n");
  return usable;
}

static void uniform_mat(GLuint_ p, const char *name, Mat m) { glUniformMatrix4fv(glGetUniformLocation(p, name), 1, 0, m.m); }

static void post_pass(GLuint_ prog, const Target *dst, GLuint_ src) {
  glBindFramebuffer(GL_FRAMEBUFFER_, dst->fbo);
  unwanted(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_);   // (drawn over whole)
  glViewport(0, 0, dst->w, dst->h);
  glUseProgram(prog);
  glActiveTexture(GL_TEXTURE0_);
  glBindTexture(GL_TEXTURE_2D_, src);
  glUniform1i(glGetUniformLocation(prog, "u_src"), 0);
  glDrawArrays(GL_TRIANGLES_, 0, 3);
}

typedef struct {
  GLint_ fb_draw, fb_read, vao, vbo, prog, active, tex[4], viewport[4], unpack, unpack_row, rb;
  bool blend, scissor, depth, cull, offset;
} SavedState;

static void save_state(SavedState *s) {
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &s->fb_draw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &s->fb_read);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING_, &s->vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING_, &s->vbo);
  glGetIntegerv(GL_CURRENT_PROGRAM_, &s->prog);
  glGetIntegerv(GL_ACTIVE_TEXTURE_, &s->active);
  glGetIntegerv(GL_RENDERBUFFER_BINDING_, &s->rb);
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0_ + (GLenum_)i);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_, &s->tex[i]);
  }
  glGetIntegerv(GL_VIEWPORT_, s->viewport);
  glGetIntegerv(GL_UNPACK_ALIGNMENT_, &s->unpack);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH_, &s->unpack_row);
  s->blend = glIsEnabled(GL_BLEND_);
  s->scissor = glIsEnabled(GL_SCISSOR_TEST_);
  s->depth = glIsEnabled(GL_DEPTH_TEST_);
  s->cull = glIsEnabled(GL_CULL_FACE_);
  s->offset = glIsEnabled(GL_POLYGON_OFFSET_FILL_);
}

static void set_enabled(GLenum_ cap, bool on) { if (on) glEnable(cap); else glDisable(cap); }

static void restore_state(const SavedState *s) {
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER_, (GLuint_)s->fb_draw);
  glBindFramebuffer(GL_READ_FRAMEBUFFER_, (GLuint_)s->fb_read);
  glBindVertexArray((GLuint_)s->vao);
  glBindBuffer(GL_ARRAY_BUFFER_, (GLuint_)s->vbo);
  glUseProgram((GLuint_)s->prog);
  glBindRenderbuffer(GL_RENDERBUFFER_, (GLuint_)s->rb);
  for (int i = 3; i >= 0; i--) {
    glActiveTexture(GL_TEXTURE0_ + (GLenum_)i);
    glBindTexture(GL_TEXTURE_2D_, (GLuint_)s->tex[i]);
  }
  glActiveTexture((GLenum_)s->active);
  glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
  glPixelStorei(GL_UNPACK_ALIGNMENT_, s->unpack);
  glPixelStorei(GL_UNPACK_ROW_LENGTH_, s->unpack_row);
  set_enabled(GL_BLEND_, s->blend);
  set_enabled(GL_SCISSOR_TEST_, s->scissor);
  set_enabled(GL_DEPTH_TEST_, s->depth);
  set_enabled(GL_CULL_FACE_, s->cull);
  set_enabled(GL_POLYGON_OFFSET_FILL_, s->offset);
  glDepthMask(1);
  glColorMask(1, 1, 1, 1);
}

// The camera: tilted down over the middle of the play area, far enough back that about as much of
// the room shows across as the game's own picture.
enum { CAM_PITCH_DEG = 56, CAM_FOV_DEG = 24, BATTLE_PITCH_DEG = 44 };
#define TALL_FOV_DEG 10.0f   // a map seen whole with a building on it (fit_props): its walls nearly upright at the picture's edges
#define BATTLE_SPAN 0.72f
#define CRUMBLE_REACH 220.0f   // the crumble: how far from its centre the first chunks fall     // a battle's view, against the field's

static Mat last_vp;
static bool have_vp;

bool diorama_gl_project(float x, float y, float z, float *u, float *v) {
  if (!have_vp) return false;
  const float *m = last_vp.m;
  float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13];
  float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
  if (cw <= 0) return false;
  *u = 0.5f + 0.5f * cx / cw;
  *v = 0.5f - 0.5f * cy / cw;
  return true;
}

// How much further off (back, times) and down the map (down, pixels) the camera goes for a map's
// buildings (props over 40 pixels high) to be whole in the picture; false when it has none.
static bool fit_props(const DioramaScene *v, float x, float z, float pitch, float fov, float aspect, float dist, float *back, float *down) {
  static uint32_t version;
  static float key[4], best_k, best_d;
  static bool have, tall;
  const float now[4] = {x, z, dist, aspect};
  // (a battle takes the props in its way: the field's fit holds through it)
  if (!have || (version != v->props_version && v->battle <= 0) || memcmp(key, now, sizeof key)) {
    have = true, version = v->props_version, tall = false, best_k = 1, best_d = 0;
    memcpy(key, now, sizeof key);
    int n;
    // (a post that nobody stands on is no building: 49's columns, up into the dark; 12-22, round 20)
#define POST(k) (!diorama_prop_stood_on(v->prop[k].id) && v->prop[k].w <= 32)
    for (int k = 0; k < v->props && !tall; k++) {
      if (POST(k)) continue;
      const DioramaPropVert *m = diorama_prop_mesh(v->prop[k].id, &n);
      for (int i = 0; i < n && !tall; i++) tall = m[i].y > (diorama_prop_stood_on(v->prop[k].id) ? 56 : 40);   // (a throne's crest: 1b; round 23)
    }
    bool ok = !tall;
    for (int s = 0; s <= 20 && !ok; s++)
      for (int d = 0; d <= 8 && !ok; d++) {
        float kk = 1 + s * 0.02f, dd = d * 2.0f;
        Vec target = {x, 0, z + dd}, eye = vadd(target, (Vec){0, sinf(pitch) * dist * kk, cosf(pitch) * dist * kk});
        Mat vp = mmul(perspective(fov, aspect, dist * kk * 0.35f, dist * kk * 3), look_at(eye, target, (Vec){0, 1, 0}));
        ok = true;
        for (int q = 0; q < v->props && ok; q++) {
          if (POST(q)) continue;
          const DioramaPropVert *m = diorama_prop_mesh(v->prop[q].id, &n);
          for (int i = 0; i < n && ok; i++) {
            float px = v->prop[q].x + m[i].x, py = m[i].y, pz = v->prop[q].z + m[i].z;
            float cw = vp.m[3] * px + vp.m[7] * py + vp.m[11] * pz + vp.m[15];
            float cx = (vp.m[0] * px + vp.m[4] * py + vp.m[8] * pz + vp.m[12]) / cw, cy = (vp.m[1] * px + vp.m[5] * py + vp.m[9] * pz + vp.m[13]) / cw;
            ok = fabsf(cx) < 0.97f && fabsf(cy) < 0.97f;
          }
        }
        if (ok) best_k = kk, best_d = dd;
      }
    if (!ok) best_k = 1.4f, best_d = 8;
  }
#undef POST
  *back = best_k, *down = best_d;
  return tall;
}

// Diorama's camera at its battle (v->focus, as the battle's 3D picture frames it) as a matrix, without
// drawing: HD Enhanced stages its flat battle by it. up: the camera's up (cards face it).
void diorama_battle_camera(const DioramaScene *v, int w, int h, float vp[16], float up[3]) {
  float aspect = (float)w / h, fov = CAM_FOV_DEG * 3.14159265f / 180, pitch = BATTLE_PITCH_DEG * 3.14159265f / 180;
  float span = 124.0f * aspect;
  if (span < 150) span = 150;
  span *= BATTLE_SPAN;
  float dist_ = span * 0.5f / (tanf(fov / 2) * aspect);
  Vec target = {v->focus_x, 9, v->focus_z - 2 + 9};
  Vec eye = vadd(target, (Vec){0, sinf(pitch) * dist_, cosf(pitch) * dist_});
  Mat m = mmul(perspective(fov, aspect, dist_ * 0.35f, dist_ * 3.0f), look_at(eye, target, (Vec){0, 1, 0}));
  memcpy(vp, m.m, sizeof m.m);
  up[0] = 0, up[1] = cosf(pitch), up[2] = -sinf(pitch);
}

// The dirt mounds as domes: per mound a grid of its block's 17 x 17 pixel corners, each as high as
// the average of the pixels round it, and two triangles over each pixel of the mound. In the
// order of the mounds (back to front: they write no depth). Returns the indices.
static int build_mounds(const DioramaScene *v) {
  int n = v->mounds;
  float *mv = SDL_malloc(sizeof(float) * 9 * 289 * (size_t)(n ? n : 1));
  uint32_t *mi = SDL_malloc(sizeof(uint32_t) * 6 * 256 * (size_t)(n ? n : 1));
  int ni = 0;
  if (!mv || !mi) {
    SDL_free(mv), SDL_free(mi);
    return 0;
  }
  for (int m = 0; m < n; m++) {
    int bx = v->mound_at[m].x, bz = v->mound_at[m].z;
    const uint8_t *mh = v->mound_h[m];
    float base = v->height[bz * v->w + bx];
    float hc[17][17];
    for (int cz = 0; cz <= 16; cz++)
      for (int cx = 0; cx <= 16; cx++) {
        float s = 0;
        for (int k = 0; k < 4; k++) {
          int px = cx - 1 + (k & 1), pz = cz - 1 + (k >> 1);
          if (px >= 0 && px < 16 && pz >= 0 && pz < 16) s += mh[pz * 16 + px];
        }
        hc[cz][cx] = s / (4 * 16.0f);
      }
    uint32_t b = (uint32_t)m * 289;
    for (int cz = 0; cz <= 16; cz++)
      for (int cx = 0; cx <= 16; cx++) {
        float dx = hc[cz][cx < 16 ? cx + 1 : 16] - hc[cz][cx > 0 ? cx - 1 : 0];
        float dz = hc[cz < 16 ? cz + 1 : 16][cx] - hc[cz > 0 ? cz - 1 : 0][cx];
        float nx = -dx * 0.5f, ny = 1, nz = -dz * 0.5f, l = sqrtf(nx * nx + ny * ny + nz * nz);
        float *o = &mv[(b + (uint32_t)(cz * 17 + cx)) * 9];
        o[0] = (float)(bx + cx), o[1] = base + hc[cz][cx], o[2] = (float)(bz + cz), o[3] = hc[cz][cx];
        o[4] = bx + 8.0f, o[5] = bz + 8.0f;
        o[6] = nx / l, o[7] = ny / l, o[8] = nz / l;
      }
    for (int pz = 0; pz < 16; pz++)
      for (int px = 0; px < 16; px++) {
        if (!mh[pz * 16 + px]) continue;
        uint32_t a = b + (uint32_t)(pz * 17 + px), c = a + 17;
        const uint32_t k[6] = {a, c, c + 1, a, c + 1, a + 1};
        memcpy(mi + ni, k, sizeof k);
        ni += 6;
      }
  }
  glBindVertexArray(g.vao_mound);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_mound);
  glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(sizeof(float) * 9 * 289 * (size_t)n), mv, GL_STATIC_DRAW_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER_, g.ibo_mound);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER_, (GLsizeiptr_)(sizeof(uint32_t) * (size_t)ni), mi, GL_STATIC_DRAW_);
  glBindVertexArray(0);
  SDL_free(mv), SDL_free(mi);
  return ni;
}

// A gate floor's columns and peaks (DioramaScene.heap, 12-23, round 23): how many vertices each has, and those
enum { DRUM_SIDES = 6, DRUM_BANDS = 5, PEAK_FACES = 6 };
static int heap_verts(const DioramaScene *v, int k) {
  if (v->heap[k].form == DIORAMA_HEAP_PEAK) return (v->heap[k].inner ? PEAK_FACES : PEAK_FACES - 2) * 3;
  return DRUM_SIDES * 2 * 3 + DRUM_SIDES * 6 * (v->heap[k].inner ? 1 : DRUM_BANDS);
}
static float *heap_tri(float *o, const float p[3][3], const float uv[3][2], const float n[3]) {
  for (int i = 0; i < 3; i++, o += PROP_VERT) {
    // (prop_vs takes half a pixel off along the normal: put back, the pictures' edges are whole pixels)
    const float f[PROP_VERT] = {p[i][0], p[i][1], p[i][2], uv[i][0] + n[0] * 0.5f, uv[i][1] + n[2] * 0.5f, n[0], n[1], n[2], 0, 0, DIORAMA_PROP_ROCK / 255.0f, (float)q_cx, (float)q_cz};
    memcpy(o, f, sizeof f);
  }
  return o;
}
static float *heap_quad(float *o, float p[4][3], float uv[4][2], float nx, float ny, float nz) {
  float l = sqrtf(nx * nx + ny * ny + nz * nz);
  const float n[3] = {nx / l, ny / l, nz / l};
  static const int t[2][3] = {{0, 1, 2}, {0, 2, 3}};
  for (int i = 0; i < 2; i++) {
    float q[3][3], w[3][2];
    for (int c = 0; c < 3; c++) memcpy(q[c], p[t[i][c]], sizeof q[c]), memcpy(w[c], uv[t[i][c]], sizeof w[c]);
    o = heap_tri(o, q, w, n);
  }
  return o;
}
static float *build_heap(const DioramaScene *v, int k, float *o) {
  float x0 = v->heap[k].x, z0 = v->heap[k].z;
  chunk_of(v->heap[k].x + 8, v->heap[k].z + 8);
  if (v->heap[k].form == DIORAMA_HEAP_PEAK) {
    // (the user's choice, 12-23, "6B": steep spikes; one broad mountain a block was tried in their place)
    // two peaks a block, the one drawn in front and the one behind its shoulder: each two faces that meet
    // in a ridge coming down towards the front, the picture's rows up them. Where each is drawn, by the
    // block's tile number: its top (x, row) and its foot (x to x)
    static const struct { uint8_t kind; float p[2][4]; } shape[] = {
      {0x00, {{4.5f, 1.5f, 0.5f, 10}, {10.5f, 3.5f, 3, 16}}}, {0x02, {{3.5f, 3.5f, 0, 9}, {10.5f, 0.5f, 3, 16}}},
      {0x04, {{11, 3.5f, 6, 14.5f}, {5, 3.5f, 0, 11}}}, {0x0c, {{5.5f, 1.5f, 0.5f, 10}, {10.5f, 0, 4, 16}}},
      {0x06, {{4.5f, 3.5f, 0, 9}, {10.5f, 1.5f, 3, 16}}}, {0x0a, {{2, 0, -2, 8}, {10.5f, 1.5f, 3, 15.5f}}},
      {0x20, {{4.5f, 3.5f, 0.5f, 9}, {10.5f, 3.5f, 3, 15.5f}}}, {0x24, {{5.5f, 3.5f, 0, 10}, {11, 1.5f, 3, 16}}},
      {0x2c, {{2, 0.5f, -2, 9}, {10.5f, 0.5f, 3, 15.5f}}}, {0x08, {{5, 0.5f, -0.5f, 10}, {10, 3.5f, 3, 16}}}};
    int f = 0, last = (int)(sizeof shape / sizeof shape[0]) - 1;
    while (f < last && shape[f].kind != v->heap[k].kind) f++;
    float tx = v->heap[k].tx, tz = v->heap[k].tz;
    for (int q = 0; q < (v->heap[k].inner ? 3 : 2); q++) {
      // (the third the front one's picture again, lower, in the gap to the next block)
      const float *s = shape[f].p[q ? 1 : 0], aside = q == 2 ? 6.5f : 0;
      // (no two alike: a little higher or lower, forward or back)
      int hash = (v->heap[k].x / 16 * 37 + v->heap[k].z / 16 * 101 + q * 53) % 97;
      float high = 17.5f - s[1] * 0.6f + v->heap[k].tall * 3.0f + (v->heap[k].tall ? hash % 5 - 1.5f : 0);
      if (q == 2) high *= 0.78f;
      float zf = z0 + (q == 1 ? 15.5f : q ? 12.5f : 10.5f), zb = zf - 2.5f, xr = s[0] + 0.8f;
      const float foot[3][2] = {{s[2] - 1.2f, zb}, {xr, zf}, {s[3] + 1, zb}};
      for (int e = 0; e < 2; e++) {
        float p[3][3] = {{x0 + aside + foot[e][0], 0, foot[e][1]}, {x0 + aside + foot[e + 1][0], 0, foot[e + 1][1]}, {x0 + aside + s[0], high, zb - 4}};
        // (the picture inside its block: the foot of one at the edge goes a little past it)
#define IN(X) (tx + ((X) < 0.02f ? 0.02f : (X) > 15.98f ? 15.98f : (X)))
        float uv[3][2] = {{IN(foot[e][0]), tz + 15.98f}, {IN(foot[e + 1][0]), tz + 15.98f}, {IN(s[0]), tz + s[1]}};
#undef IN
        o = heap_tri(o, p, uv, e ? (const float[3]){0.72f, 0.35f, 0.6f} : (const float[3]){-0.72f, 0.35f, 0.6f});
      }
    }
    return o;
  }
  // a column: its top a disc with the picture's oval over it, then bands from the top down, each its own
  // rows of the picture, as wide as the picture has them (the half of it nobody sees left out)
  enum { TALL = 20 };
  static const struct { float y, r; int row; bool face; } ring[DRUM_BANDS + 2] = {
    {TALL, 7.6f, 11, false}, {15, 7.6f, 16, false}, {15, 5.9f, 0, true}, {8, 5.9f, 7, true}, {7, 7.4f, 8, true}, {3, 7.7f, 12, true}, {0, 7.4f, 16, true}};
  float cx = x0 + 8, cz = z0 + 8, up = v->heap[k].tall ? 0.5f : 1;   // (tall: the half one)
  for (int s = 0; s < DRUM_SIDES * 2; s++) {
    float a = s * 3.14159265f / DRUM_SIDES, b = (s + 1) * 3.14159265f / DRUM_SIDES, r = ring[0].r;
    float p[3][3] = {{cx, TALL * up, cz}, {cx + r * sinf(a), TALL * up, cz + r * cosf(a)}, {cx + r * sinf(b), TALL * up, cz + r * cosf(b)}}, uv[3][2];
    for (int i = 0; i < 3; i++) uv[i][0] = v->heap[k].tx + 8 + (p[i][0] - cx) * 0.95f, uv[i][1] = v->heap[k].tz + 5.5f + (p[i][2] - cz) * 0.66f;
    o = heap_tri(o, p, uv, (const float[3]){0, 1, 0});
  }
  for (int g = 0, left = v->heap[k].inner ? 1 : DRUM_BANDS; left > 0; g++) {
    if (ring[g].face != ring[g + 1].face) continue;
    left--;
    float ux = ring[g].face ? v->heap[k].fx : v->heap[k].tx, uz = ring[g].face ? v->heap[k].fz : v->heap[k].tz;
    for (int s = 0; s < DRUM_SIDES; s++) {
      float a = (s - DRUM_SIDES / 2.0f) * 0.68f, b = a + 0.68f, m = (a + b) / 2;
      float rt = ring[g].r, rb = ring[g + 1].r, yt = ring[g].y * up, yb = ring[g + 1].y * up;
      float p[4][3] = {{cx + rb * sinf(a), yb, cz + rb * cosf(a)}, {cx + rb * sinf(b), yb, cz + rb * cosf(b)}, {cx + rt * sinf(b), yt, cz + rt * cosf(b)}, {cx + rt * sinf(a), yt, cz + rt * cosf(a)}};
      float uv[4][2];
      for (int i = 0; i < 4; i++) uv[i][0] = ux + 8 + (p[i][0] - cx) * 0.98f, uv[i][1] = uz + (i < 2 ? ring[g + 1].row - 0.01f : ring[g].row + 0.01f);
      o = heap_quad(o, p, uv, sinf(m), rt < rb ? 0.4f : 0, cosf(m));
    }
  }
  return o;
}

// The props' meshes where they stand (DioramaScene.prop), into vbo_prop: position, the picture's
// pixel (map pixels; -1 none), normal, colour, the crumble chunk. Returns the vertices.
static int build_props(const DioramaScene *v) {
  static float *pv;
  static size_t cap;
  size_t need = 0;
  for (int k = 0; k < v->props; k++) {
    int n;
    diorama_prop_mesh(v->prop[k].id, &n);
    need += (size_t)n;
  }
  need += (size_t)v->lboxes * 30;
  for (int k = 0; k < v->heaps; k++) need += (size_t)heap_verts(v, k);
  if (need * PROP_VERT > cap) {
    float *np = SDL_realloc(pv, need * PROP_VERT * sizeof *pv);
    if (!np) return 0;
    pv = np, cap = need * PROP_VERT;
  }
  float *o = pv;
  for (int k = 0; k < v->props; k++) {
    int n;
    const DioramaPropVert *m = diorama_prop_mesh(v->prop[k].id, &n);
    float x0 = v->prop[k].x, z0 = v->prop[k].z;
    chunk_of(v->prop[k].x + v->prop[k].w / 2, v->prop[k].z + v->prop[k].h / 2);
    int up = floor_up(v, v->prop[k].x + v->prop[k].w / 2, v->prop[k].z + v->prop[k].h - 1);
    bool pieces = v->prop[k].w > 128;   // (a whole screen, the arenas': it breaks up as the ground does, a face at a time; round 23)
    for (int i = 0; i < n; i++, o += PROP_VERT) {
      const DioramaPropVert *p = &m[i];
      if (pieces && i % 6 == 0 && i + 6 <= n) chunk_of((int)(x0 + (p[0].x + p[2].x) / 2), (int)(z0 + (p[0].z + p[2].z) / 2));
      bool tex = p->u >= 0;
      uint32_t rgb = p->rgb & DIORAMA_CHEST_COLOUR ? v->chest_rgb[p->rgb & 15] : p->rgb;
      const float f[PROP_VERT] = {x0 + p->x, p->y, z0 + p->z, tex ? x0 + p->u : p->rgb & DIORAMA_CHEST_COLOUR ? -2 : -1, tex ? z0 + p->v : -1, p->nx, p->ny, p->nz,
                                  ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f,
                                  (float)(q_cx + up * UP_UNIT), (float)q_cz};
      memcpy(o, f, sizeof f);
    }
  }
  for (int k = 0; k < v->heaps; k++) o = build_heap(v, k, o);
  // an oblique map's ladders (DioramaScene.lbox): each rail and rung a box out of the face, its front
  // and sides in its picture's colour, lit as a prop
  for (int b = 0; b < v->lboxes; b++) {
    // rails stand 3 out of the bark; a rung is a slim bar between them, off the bark (seen from
    // above, the bark shows between the rungs)
    bool rung = DIORAMA_LBOX_RUNG(&v->lbox[b]);
    float P = v->lbox[b].p, X0 = v->lbox[b].x0, X1 = v->lbox[b].x1 + 1.0f;
    float Y0 = P - v->lbox[b].r1 - 1, Y1 = P - v->lbox[b].r0, Z0 = P - 0.5f, Z1 = P + 3.5f;
    if (rung) Y0 = Y1 - 1.0f, Z0 = P + 1.4f, Z1 = P + 2.4f;   // (slim: the bark shows between them from above)
    else X0 -= 0.35f, X1 += 0.35f;   // (rails a little wider than their pixel, so they read as rails)
    uint32_t c = v->lbox[b].rgb;
    float cr = ((c >> 16) & 255) / 255.0f, cg = ((c >> 8) & 255) / 255.0f, cb = (c & 255) / 255.0f;
    chunk_of((int)X0, (int)P);
    // five faces (none at the back), each two triangles: corners and normal
    const float F[5][4][3] = {
      {{X0, Y0, Z1}, {X1, Y0, Z1}, {X1, Y1, Z1}, {X0, Y1, Z1}},   // front
      {{X0, Y1, Z1}, {X1, Y1, Z1}, {X1, Y1, Z0}, {X0, Y1, Z0}},   // top
      {{X0, Y0, Z0}, {X1, Y0, Z0}, {X1, Y0, Z1}, {X0, Y0, Z1}},   // bottom
      {{X0, Y0, Z0}, {X0, Y0, Z1}, {X0, Y1, Z1}, {X0, Y1, Z0}},   // left
      {{X1, Y0, Z1}, {X1, Y0, Z0}, {X1, Y1, Z0}, {X1, Y1, Z1}},   // right
    };
    const float N[5][3] = {{0, 0, 1}, {0, 1, 0}, {0, -1, 0}, {-1, 0, 0}, {1, 0, 0}};
    const float shade[5] = {1.0f, 1.08f, 0.6f, 0.85f, 0.85f};
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int f = 0; f < 5; f++)
      for (int q = 0; q < 6; q++, o += PROP_VERT) {
        const float *k = F[f][order[q]];
        const float fv[PROP_VERT] = {k[0], k[1], k[2], -1, -1, N[f][0], N[f][1], N[f][2],
                                     fminf(cr * shade[f], 1), fminf(cg * shade[f], 1), fminf(cb * shade[f], 1), (float)q_cx, (float)q_cz};
        memcpy(o, fv, sizeof fv);
      }
  }
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_prop);
  glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(need * PROP_VERT * sizeof *pv), pv, GL_STATIC_DRAW_);
  return (int)need;
}

// a floor's chests (DioramaScene.chest), into vbo_chest; returns the vertices
static int build_chests(const DioramaScene *v) {
  enum { MOST = 8 * 3000 };
  static float pv[MOST * PROP_VERT];
  int out = 0;
  for (int k = 0; k < v->chests; k++) {
    int n;
    const DioramaPropVert *m = diorama_prop_mesh(diorama_chest_prop(v->chest[k].open), &n);
    if (out + n > MOST) break;
    chunk_of(v->chest[k].x + 8, v->chest[k].z + 8);
    for (int i = 0; i < n; i++, out++) {
      uint32_t rgb = v->chest_rgb[m[i].rgb & 15];
      const float f[PROP_VERT] = {v->chest[k].x + m[i].x, m[i].y, v->chest[k].z + m[i].z, -2, -1, m[i].nx, m[i].ny, m[i].nz,
                                  ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, (float)q_cx, (float)q_cz};
      memcpy(pv + out * PROP_VERT, f, sizeof f);
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_chest);
  glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)((size_t)out * PROP_VERT * sizeof *pv), pv, GL_STATIC_DRAW_);
  return out;
}

static bool any_water(const DioramaScene *v) {
  int n = v->w * v->h;
  for (int i = 0; i < n; i++)
    if (v->rgba[i] >> 24 == DIORAMA_MAT_WATER) return true;
  return false;
}

// tests (app.c --flicker): what the buffers before the composite hold: the bloom's sum, and with
// DWM_PROBE_FLOAT=1 (the scene in half floats, target_make) how many pixels are past white or no number
DioramaProbe diorama_gl_probe;
static void probe(int w, int h) {
  static float *px;
  static int cap;
  if (cap < w * h) px = SDL_realloc(px, sizeof(float) * 4 * (size_t)w * h), cap = w * h;
  diorama_gl_probe.bloom = 0, diorama_gl_probe.over = diorama_gl_probe.nan = 0;
  if (!px) return;
  glBindFramebuffer(GL_FRAMEBUFFER_, g.quarter[0].fbo);
  glReadPixels(0, 0, g.quarter[0].w, g.quarter[0].h, GL_RGBA_, GL_FLOAT_, px);
  for (int i = 0; i < g.quarter[0].w * g.quarter[0].h; i++) diorama_gl_probe.bloom += px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2];
  if (!probe_float()) return;
  glBindFramebuffer(GL_FRAMEBUFFER_, g.scene.fbo);
  glReadPixels(0, 0, w, h, GL_RGBA_, GL_FLOAT_, px);
  for (int i = 0; i < w * h; i++) {
    const float *q = px + i * 4;
    if (!isfinite(q[0] + q[1] + q[2])) diorama_gl_probe.nan++;
    else if (q[0] > 1.001f || q[1] > 1.001f || q[2] > 1.001f || q[0] < -0.001f || q[1] < -0.001f || q[2] < -0.001f) diorama_gl_probe.over++;
  }
}

// the far scenery (DioramaScene.far_rgba), over the whole picture: a map row where the ground's row is at the
// view's middle, the same scale across and down
static void draw_far(const DioramaScene *v, Mat vp, float fx, float fz) {
#define NDC(a, X, Z) ((vp.m[a] * (X) + vp.m[8 + (a)] * (Z) + vp.m[12 + (a)]) / (vp.m[3] * (X) + vp.m[11] * (Z) + vp.m[15]))
  float across = 1 / (NDC(0, fx + 1, fz) - NDC(0, fx, fz)), down = 1 / (NDC(1, fx, fz) - NDC(1, fx, fz + 1));
  float at_x = fx - NDC(0, fx, fz) * across, at_z = fz + NDC(1, fx, fz) * down;
#undef NDC
  glActiveTexture(GL_TEXTURE0_);
  glBindTexture(GL_TEXTURE_2D_, g.far_tex);
  if (g.far_version != v->far_version) {
    glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, v->far_w, v->far_h, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, v->far_rgba);
    tex_params(GL_NEAREST_);
    g.far_version = v->far_version;
  }
  static const float q[36] = {-1, -1, 0, 0, 0, 0, 1, -1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, -1, -1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, -1, 1, 0, 0, 0, 0};
  glUseProgram(g.far);
  glUniform1i(glGetUniformLocation(g.far, "u_far"), 0);
  glUniform4f(glGetUniformLocation(g.far, "u_at"), at_x, at_z, across, down);
  glUniform4f(glGetUniformLocation(g.far, "u_strip"), (float)v->far_w, (float)v->far_h, (float)v->far_top, (float)v->far_loop);
  glBindVertexArray(g.vao_cloud);
  glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_cloud);
  glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)sizeof q, q, GL_STREAM_DRAW_);
  glDisable(GL_DEPTH_TEST_);
  glDepthMask(0);
  glColorMask(1, 1, 1, 0);   // (alpha is the depth: it stays the furthest, out of focus)
  glDrawArrays(GL_TRIANGLES_, 0, 6);
  glColorMask(1, 1, 1, 1);
  glDepthMask(1);
  glEnable(GL_DEPTH_TEST_);
}

// --- the battle's effects (battle_fx.h) --------------------------------------------------------------
// Their triangles over the scene, with its depth; their lights and the darker stage go into every
// shader's finish() (u_fx*), which needs the point in the world a pixel shows: the camera's inverse.
static bool minv(const float *m, float *o) {
  float inv[16];
#define A(i) m[i]
  inv[0] = A(5) * A(10) * A(15) - A(5) * A(11) * A(14) - A(9) * A(6) * A(15) + A(9) * A(7) * A(14) + A(13) * A(6) * A(11) -
           A(13) * A(7) * A(10);
  inv[4] = -A(4) * A(10) * A(15) + A(4) * A(11) * A(14) + A(8) * A(6) * A(15) - A(8) * A(7) * A(14) - A(12) * A(6) * A(11) +
           A(12) * A(7) * A(10);
  inv[8] = A(4) * A(9) * A(15) - A(4) * A(11) * A(13) - A(8) * A(5) * A(15) + A(8) * A(7) * A(13) + A(12) * A(5) * A(11) -
           A(12) * A(7) * A(9);
  inv[12] = -A(4) * A(9) * A(14) + A(4) * A(10) * A(13) + A(8) * A(5) * A(14) - A(8) * A(6) * A(13) - A(12) * A(5) * A(10) +
            A(12) * A(6) * A(9);
  inv[1] = -A(1) * A(10) * A(15) + A(1) * A(11) * A(14) + A(9) * A(2) * A(15) - A(9) * A(3) * A(14) - A(13) * A(2) * A(11) +
           A(13) * A(3) * A(10);
  inv[5] = A(0) * A(10) * A(15) - A(0) * A(11) * A(14) - A(8) * A(2) * A(15) + A(8) * A(3) * A(14) + A(12) * A(2) * A(11) -
           A(12) * A(3) * A(10);
  inv[9] = -A(0) * A(9) * A(15) + A(0) * A(11) * A(13) + A(8) * A(1) * A(15) - A(8) * A(3) * A(13) - A(12) * A(1) * A(11) +
           A(12) * A(3) * A(9);
  inv[13] = A(0) * A(9) * A(14) - A(0) * A(10) * A(13) - A(8) * A(1) * A(14) + A(8) * A(2) * A(13) + A(12) * A(1) * A(10) -
            A(12) * A(2) * A(9);
  inv[2] = A(1) * A(6) * A(15) - A(1) * A(7) * A(14) - A(5) * A(2) * A(15) + A(5) * A(3) * A(14) + A(13) * A(2) * A(7) -
           A(13) * A(3) * A(6);
  inv[6] = -A(0) * A(6) * A(15) + A(0) * A(7) * A(14) + A(4) * A(2) * A(15) - A(4) * A(3) * A(14) - A(12) * A(2) * A(7) +
           A(12) * A(3) * A(6);
  inv[10] = A(0) * A(5) * A(15) - A(0) * A(7) * A(13) - A(4) * A(1) * A(15) + A(4) * A(3) * A(13) + A(12) * A(1) * A(7) -
            A(12) * A(3) * A(5);
  inv[14] = -A(0) * A(5) * A(14) + A(0) * A(6) * A(13) + A(4) * A(1) * A(14) - A(4) * A(2) * A(13) - A(12) * A(1) * A(6) +
            A(12) * A(2) * A(5);
  inv[3] = -A(1) * A(6) * A(11) + A(1) * A(7) * A(10) + A(5) * A(2) * A(11) - A(5) * A(3) * A(10) - A(9) * A(2) * A(7) +
           A(9) * A(3) * A(6);
  inv[7] = A(0) * A(6) * A(11) - A(0) * A(7) * A(10) - A(4) * A(2) * A(11) + A(4) * A(3) * A(10) + A(8) * A(2) * A(7) -
           A(8) * A(3) * A(6);
  inv[11] = -A(0) * A(5) * A(11) + A(0) * A(7) * A(9) + A(4) * A(1) * A(11) - A(4) * A(3) * A(9) - A(8) * A(1) * A(7) +
            A(8) * A(3) * A(5);
  inv[15] = A(0) * A(5) * A(10) - A(0) * A(6) * A(9) - A(4) * A(1) * A(10) + A(4) * A(2) * A(9) + A(8) * A(1) * A(6) -
            A(8) * A(2) * A(5);
#undef A
  float d = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
  if (d == 0) return false;
  for (int i = 0; i < 16; i++) o[i] = inv[i] / d;
  return true;
}
static void fx_uniforms(GLuint_ p, Mat vp, int w, int h) {
  Mat i;
  minv(vp.m, i.m);
  uniform_mat(p, "u_fxinv", i);
  glUniform2f(glGetUniformLocation(p, "u_fxres"), w, h);
  glUniform1f(glGetUniformLocation(p, "u_fxdim"), battle_fx.dim);
  glUniform4fv(glGetUniformLocation(p, "u_fxp"), 4, battle_fx.lp[0]);
  glUniform4fv(glGetUniformLocation(p, "u_fxc"), 4, battle_fx.lc[0]);
}
static void fx_draw(const DioramaScene *v, Mat vp, Vec eye, Vec up, float focus) {
  const GLuint_ pr = g.fx, vao = g.fx_vao, vbo = g.fx_vbo, tex = g.fx_tex;   // (made in init_objects)
  if (!battle_fx.n[0] && !battle_fx.n[1]) return;
  glUseProgram(pr);
  uniform_mat(pr, "u_vp", vp);
  glUniform3f(glGetUniformLocation(pr, "u_eye"), eye.x, eye.y, eye.z);
  // where the battlers are drawn over the scenery in their way (DioramaSprite.depth_z), what is done to them is as well:
  // else each of them hid the flames and numbers in front of it
  float front = 0;
  for (int b = 0; b < 8; b++)
    if (v->card_sprite[b] >= 0) front = fmaxf(front, v->sprite[v->card_sprite[b]].depth_z);
  glUniform1f(glGetUniformLocation(pr, "u_front"), front);
  glUniform1i(glGetUniformLocation(pr, "u_t"), 0);
  glActiveTexture(GL_TEXTURE0_);
  glBindTexture(GL_TEXTURE_2D_, tex);
  {
    int rows = battle_fx.cy + battle_fx.rowh + 1;
    if (rows > BATTLE_FX_H) rows = BATTLE_FX_H;
    glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, BATTLE_FX_W, rows, GL_RGBA_, GL_UNSIGNED_BYTE_, battle_fx.px);
  }
  tex_params(GL_NEAREST_);
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER_, vbo);
  glEnable(GL_BLEND_);
  glDepthMask(0);
  glEnable(GL_DEPTH_TEST_);
  glDepthFunc(GL_LEQUAL_);
  glColorMask(1, 1, 1, 0);
  int da = glGetUniformLocation(pr, "u_da");
  glUniform1f(da, -1);
  for (int k = 0; k < 2; k++) {
    if (!battle_fx.n[k]) continue;
    glBlendFunc(k ? 1 : GL_SRC_ALPHA_, k ? 1 : GL_ONE_MINUS_SRC_ALPHA_);
    glBufferData(GL_ARRAY_BUFFER_, battle_fx.n[k] * sizeof(BattleFxVertex), battle_fx.v[k], GL_STREAM_DRAW_);
    glDrawArrays(GL_TRIANGLES_, 0, battle_fx.n[k]);
    if (!k) {
      glDisable(GL_BLEND_);
      glColorMask(0, 0, 0, 1);
      glUniform1f(da, focus);
      glDrawArrays(GL_TRIANGLES_, 0, battle_fx.n[0]);
      glUniform1f(da, -1);
      glColorMask(1, 1, 1, 0);
      glEnable(GL_BLEND_);
    }
  } // in focus, whatever is behind
  glColorMask(1, 1, 1, 1);
  glDisable(GL_BLEND_);
  glDepthMask(1);
  glDepthFunc(GL_LESS_);
}

// An island's sky and its bank of cloud (maps 02 and 04), behind everything: drawn after the ground and the
// props, only where they left the picture empty (their depth is still the far plane's; every fragment here is
// given that depth, glDepthRange 1 to 1, and passes only there), and before anything see-through or without
// depth. The same picture as drawing them first, to the last sample of a multisampled edge; but bank_fs (five
// noise calls, twenty sines a pixel) no longer runs under the meadow: on the Thor it and the sky took 9.9 of
// a 14 ms frame on the farm, three quarters of it for pixels the ground then covered (12-24).
static void draw_island_sky(const DioramaScene *v, Mat vp, float fx, int w, int h) {
  glDepthFunc(GL_LEQUAL_);
  glDepthMask(0);
  if (es) glDepthRangef(1, 1);
  else glDepthRange(1, 1);
  // the sky: a band of the screen in the colour the air has at the picture row that would
  // lie there, so a gap in its leaves (04's farm) shows the same sky as beside it (12-22, round 19)
  // (one triangle that reads its band's colour; it was a scissored clear a band, 270 a frame)
  {
    enum { BAND = 4, BANDS_MAX = 1024 };
    static uint8_t row[BANDS_MAX][4], sent[BANDS_MAX][4];
    static int sent_n;
    int bands = (h + BAND - 1) / BAND;
    if (bands > BANDS_MAX) bands = BANDS_MAX;
    float z = -256;
    for (int y = h - h % BAND; y >= 0; y -= BAND) {
      // (z: where the ground at the view's middle column crosses this band, going down the screen)
      for (; z < (float)v->h + 256; z += 1) {
        float cy = vp.m[1] * fx + vp.m[9] * z + vp.m[13], cw = vp.m[3] * fx + vp.m[11] * z + vp.m[15];
        if (cw > 0.01f && (cy / cw * 0.5f + 0.5f) * (float)h <= (float)y + BAND * 0.5f) break;
      }
      float r = z / 8 - 0.5f, last = (float)(v->h / 8 - 1);
      r = r < 0 ? 0 : r > last ? last : r;
      int r0 = (int)r, r1 = r0 + 1 > (int)last ? r0 : r0 + 1;
      float t = r - (float)r0;
      if (y / BAND >= bands) continue;
      // (to 8 bits, the nearest: what GL asks of a clear's colour. A desktop GL's clear was found up to 0.06 of a
      // step off that, so 1 band in 30 is 1 of 255 lighter in one channel than its clears made it there)
      for (int k = 0; k < 3; k++) {
        float c = v->sky_row[r0][k] * (1 - t) + v->sky_row[r1][k] * t;
        row[y / BAND][k] = (uint8_t)((double)fminf(fmaxf(c, 0), 1) * 255.0 + 0.5);
      }
      row[y / BAND][3] = 255;
    }
    glActiveTexture(GL_TEXTURE0_);
    glBindTexture(GL_TEXTURE_2D_, g.sky_tex);
    if (sent_n != bands) {
      glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, 1, bands, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, row);
      tex_params(GL_NEAREST_);
      sent_n = bands, memcpy(sent, row, sizeof row[0] * (size_t)bands);
    } else if (memcmp(sent, row, sizeof row[0] * (size_t)bands)) {
      glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, 1, bands, GL_RGBA_, GL_UNSIGNED_BYTE_, row);
      memcpy(sent, row, sizeof row[0] * (size_t)bands);
    }
    glUseProgram(g.sky);
    glUniform1i(glGetUniformLocation(g.sky, "u_rows"), 0);
    glBindVertexArray(g.vao_empty);
    glDrawArrays(GL_TRIANGLES_, 0, 3);
  }
  if (g.bank) {
    glActiveTexture(GL_TEXTURE0_);
    glBindTexture(GL_TEXTURE_2D_, g.bank_tex);
    if (g.bank_version != v->bank_version) {
      static uint8_t up[DIORAMA_MAX_W * DIORAMA_MAX_H * 4];
      for (int i = 0; i < v->w * v->h; i++) memset(up + i * 4, v->bank[i], 4);
      glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, v->w, v->h, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, up);
      tex_params(GL_LINEAR_);
      g.bank_version = v->bank_version;
    }
    const float bx0 = -512, bx1 = (float)v->w + 512, bz0 = -64, bz1 = (float)v->h + 384;
    const float q[6][2] = {{bx0, bz0}, {bx1, bz0}, {bx1, bz1}, {bx0, bz0}, {bx1, bz1}, {bx0, bz1}};
    float bv[36];
    for (int k = 0; k < 6; k++) bv[k * 6] = bv[k * 6 + 3] = q[k][0], bv[k * 6 + 2] = bv[k * 6 + 4] = q[k][1], bv[k * 6 + 1] = bv[k * 6 + 5] = 0;
    glUseProgram(g.bank);
    uniform_mat(g.bank, "u_vp", vp);
    glUniform1i(glGetUniformLocation(g.bank, "u_bank"), 0);
    glUniform1f(glGetUniformLocation(g.bank, "u_time"), v->time);
    glUniform2f(glGetUniformLocation(g.bank, "u_size"), (float)v->w, (float)v->h);
    glUniform3f(glGetUniformLocation(g.bank, "u_tone"), v->bank_rgb[0], v->bank_rgb[1], v->bank_rgb[2]);
    glBindVertexArray(g.vao_cloud);
    glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_cloud);
    glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)sizeof bv, bv, GL_STREAM_DRAW_);
    glEnable(GL_BLEND_);
    glBlendFunc(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_);
    glColorMask(1, 1, 1, 0);
    glDrawArrays(GL_TRIANGLES_, 0, 6);
    glColorMask(1, 1, 1, 1);
    glDisable(GL_BLEND_);
  }
  if (es) glDepthRangef(0, 1);
  else glDepthRange(0, 1);
  glDepthMask(1);
  glDepthFunc(GL_LESS_);
}

bool diorama_gl_draw(const DioramaScene *v, int x, int y, int w, int h, int fb_h) {
  if (!usable || w < 16 || h < 16 || v->w <= 0 || v->h <= 0) return false;
  SavedState saved;
  save_state(&saved);
  glDisable(GL_SCISSOR_TEST_);
  glDisable(GL_BLEND_);
  glPixelStorei(GL_UNPACK_ALIGNMENT_, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH_, 0);
  const bool light_detail = diorama_look.detail == DIORAMA_LIGHT;
  const int out_w = w, out_h = h;                     // (w, h: the 3D picture's own size from here on)
  if (light_detail) w = (w * 3 + 3) / 4, h = (h * 3 + 3) / 4;
  bool ok = size_targets(w, h);
  int nf = 0, nbush = 0, nwet = 0, cast0 = 0, cast1 = 0;   // the foliage cards: bushes, then the small things stood up (DioramaScene.card)
  if (ok) {
    // this frame's pictures: the plane's colours, the sprites
    glActiveTexture(GL_TEXTURE0_);
    glBindTexture(GL_TEXTURE_2D_, g.world_tex);
    if (g.world_w != v->w || g.world_h != v->h) {
      glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, v->w, v->h, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, v->rgba);
      tex_params(GL_NEAREST_);
      g.world_w = v->w, g.world_h = v->h;
      g.heights_version = v->heights_version - 1;
      g.colours_version = v->colours_version;
      g.has_water = any_water(v);
      plane_colours_facts(v);
    } else if (g.colours_version != v->colours_version) {
      glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, v->w, v->h, GL_RGBA_, GL_UNSIGNED_BYTE_, v->rgba);
      g.colours_version = v->colours_version;
      g.has_water = any_water(v);
      plane_colours_facts(v);
    }
    glBindTexture(GL_TEXTURE_2D_, g.atlas_tex);
    {
      // (the sprites' pixels, 256 KB: sent when they changed, not every picture (12-24). Counted over 400
      // pictures: 47 to 86 times, standing, walking and in a battle)
      static uint32_t sent[DIORAMA_ATLAS_W * DIORAMA_ATLAS_H];
      if (!g.atlas_sent || memcmp(sent, v->atlas, sizeof sent)) {
        glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, DIORAMA_ATLAS_W, DIORAMA_ATLAS_H, GL_RGBA_, GL_UNSIGNED_BYTE_, v->atlas);
        memcpy(sent, v->atlas, sizeof sent), g.atlas_sent = true;
      }
    }
    // the plane's meshes (whole, and split for the crumble) and the shore: after the heights
    // change, what this frame shows is built now and the rest one a frame after, so a battle
    // starting (the field split to crumble, the battle's ground whole and split to rise) is never
    // all built in one frame (a hitch on a slow device)
    bool crumbling = v->crumble > 0;
    if (g.heights_version != v->heights_version || !g.mesh_ok) {
      g.whole_ok = g.split_ok = g.shore_ok = false;
      g.heights_version = v->heights_version;
      plane_heights_facts(v);
      if (!g.mesh_ok) build_shore(v), g.shore_ok = true;   // the first: all of it
      g.mesh_ok = true;
    }
    bool built = false;
    if (crumbling && !g.split_ok) {
      g.split_indices = build_mesh(v, true, g.vao_split, g.vbo_split);
      g.split_ok = built = true;
    }
    if (!crumbling && !g.whole_ok) {
      g.indices = build_mesh(v, false, g.vao_terrain, g.vbo_terrain);
      g.whole_ok = built = true;
    }
    if (!built) {
      if (!g.whole_ok) g.indices = build_mesh(v, false, g.vao_terrain, g.vbo_terrain), g.whole_ok = true;
      else if (!g.shore_ok) build_shore(v), g.shore_ok = true;
      else if (!g.split_ok) g.split_indices = build_mesh(v, true, g.vao_split, g.vbo_split), g.split_ok = true;
    }
    if (!g.mounds_ok || g.mounds_version != v->mounds_version) {
      g.mound_indices = build_mounds(v);
      g.mounds_version = v->mounds_version;
      g.mounds_ok = true;
    }
    if (!g.props_ok || g.props_version != v->props_version) {
      g.prop_verts = build_props(v);
      g.props_version = v->props_version;
      g.props_ok = true;
    }
    if (!g.chests_ok || g.chest_version != v->chest_version) {
      g.chest_verts = build_chests(v);
      g.chest_version = v->chest_version;
      g.chests_ok = true;
    }
    kinds_poll(false);
    int kind = terrain_kind(v);
    GLuint_ terrain_one = kind >= 0 && g.kind[kind].state == 2 ? g.kind[kind].prog : g.terrain;   // (the map's own, once it is ready)
    if (shader_trace()) {
      static GLuint_ last;
      if (last != terrain_one)
        fprintf(stderr, "diorama: terrain drawn by: %s%s (oblique %d room %d water %d deep %d backdrop %d sides %d hedge %d moat %d sea %d sky %d warm %d plain %d lobed %d cave %d flag %d)\n",
                terrain_one != g.terrain ? TERRAIN_KINDS[kind].name : "the whole shader", kind >= 0 && terrain_one == g.terrain ? ", its kind isn't ready" : "",
                v->oblique ? v->leaf_x >= 0 ? 2 : 1 : 0, v->room, g.wet, g.deep, g.far_cells, v->side_pats > 0, v->hangs, v->moat != 0, v->sea, v->sky_x >= 0 || v->sky_h > 0, v->warm, v->plain, v->lobed,
                v->wall_rows != 0, v->mark_on);
      last = terrain_one;
    }
    GLuint_ plane_vao = crumbling ? g.vao_split : g.vao_terrain;
    int plane_indices = crumbling ? g.split_indices : g.indices;
    // sprite cards: foot (x, z), offset (dx, dy), uv
    static float sv[DIORAMA_SPRITES_MAX * 6 * SPRITE_FLOATS];
    int ns = 0;
    for (int i = 0; i < v->sprites; i++) {
      const DioramaSprite *s = &v->sprite[i];
      if (s->alpha <= 0.01f) continue;
      float x0 = s->x, z = s->flat > 0 ? s->z : s->z + 0.5f, b = s->lift, t = s->lift + s->h, fl = s->flash, al = s->alpha, nr = s->depth_z;
      float lx = s->leaf_x >= 0 ? s->leaf_x + 1 : 0, lz = s->leaf_x >= 0 ? s->leaf_z + 1 : 0, lh = s->leaf_h, lr = s->leaf_row;
      float rz = s->refl_dz > 0 ? s->refl_dz - 0.5f : -1;   // the card's z is half a pixel into its row; -1 none
      if (s->refl_dz > 0 && rz <= 0) rz = 0.01f;
      float fz = s->flat, ry = s->rise, bh = s->behind ? 8 : 0;
      const float pu = 0.5f / DIORAMA_ATLAS_W, pv = 0.5f / DIORAMA_ATLAS_H;
      const float cell[4] = {fminf(s->u0, s->u1) + pu, fminf(s->v0, s->v1) + pv, fmaxf(s->u0, s->u1) - pu, fmaxf(s->v0, s->v1) - pv};
      float c[4][SPRITE_FLOATS] = {{x0, z, 0, b, s->u0, s->v1, fl, al, nr, lx, lz, lh, lr, rz, fz, ry, bh}, {x0, z, s->w, b, s->u1, s->v1, fl, al, nr, lx, lz, lh, lr, rz, fz, ry, bh},
                                   {x0, z, s->w, t, s->u1, s->v0, fl, al, nr, lx, lz, lh, lr, rz, fz, ry, bh}, {x0, z, 0, t, s->u0, s->v0, fl, al, nr, lx, lz, lh, lr, rz, fz, ry, bh}};
      const int order[6] = {0, 1, 2, 0, 2, 3};
      for (int k = 0; k < 4; k++) memcpy(&c[k][SPRITE_FLOATS - 4], cell, sizeof cell);
      for (int k = 0; k < 6; k++) memcpy(&sv[(ns * 6 + k) * SPRITE_FLOATS], c[order[k]], sizeof c[0]);
      ns++;
    }
    glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_sprite);
    glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(ns * 6 * SPRITE_FLOATS * sizeof(float)), sv, GL_STREAM_DRAW_);
    // the bushes, standing: their pictures, then a card each that sways in the wind and shakes
    // where the player walks through it (gone while the world crumbles)
    glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
    if (g.foliage_w != v->w || g.foliage_h != v->h) {
      glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, v->w, v->h, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, v->foliage_rgba);
      tex_params(GL_NEAREST_);
      g.foliage_w = v->w, g.foliage_h = v->h;
      g.foliage_version = v->foliage_version;
    } else if (g.foliage_version != v->foliage_version) {
      glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, v->w, v->h, GL_RGBA_, GL_UNSIGNED_BYTE_, v->foliage_rgba);
      g.foliage_version = v->foliage_version;
    }
    static float fv[DIORAMA_FOLIAGE_MAX * 6 * 10];
    nf = 0;
    float f_alpha = v->crumble > 0 ? 1 - v->crumble * 4 : 1;
    // a bush shakes as the player walks through it and settles when they stop
    static float rustle, last_x, last_z;
    bool moving = fabsf(v->player_x - last_x) + fabsf(v->player_z - last_z) > 0.05f &&
                  fabsf(v->player_x - last_x) + fabsf(v->player_z - last_z) < 8;
    rustle = moving ? fminf(rustle + 0.25f, 1) : rustle * 0.9f;
    last_x = v->player_x, last_z = v->player_z;
    for (int i = 0; i < v->foliage && f_alpha > 0.01f; i++) {
      float x0 = v->foliage_at[i].x, z0 = v->foliage_at[i].z, z = z0 + 13.5f, t = v->time;
      float sway = 0.7f * sinf(t * 1.7f + x0 * 0.21f + z0 * 0.13f);
      float dx = v->player_x - (x0 + 8), dz = v->player_z - (z0 + 10), d = sqrtf(dx * dx + dz * dz);
      if (d < 12) sway += 1.6f * rustle * (1 - d / 12) * sinf(t * 15 + x0);
      float u0 = x0 / v->w, u1 = (x0 + 16) / v->w, v0 = z0 / v->h, v1 = (z0 + 16) / v->h;
      float c[4][10] = {{x0, z, 0, 0, u0, v1, 0, f_alpha, 0, 0}, {x0, z, 16, 0, u1, v1, 0, f_alpha, 0, 0},
                       {x0, z, 16 + sway, 16, u1, v0, 0, f_alpha, 0, 0}, {x0, z, sway, 16, u0, v0, 0, f_alpha, 0, 0}};
      const int order[6] = {0, 1, 2, 0, 2, 3};
      for (int k = 0; k < 6; k++) memcpy(&fv[(nf * 6 + k) * 10], c[order[k]], sizeof c[0]);
      nf++;
    }
    // the small things stood up (DioramaScene.card), after the bushes: they face the camera as the
    // figures do, standing a little behind their foot, and write depth (a figure behind one is hidden)
    nbush = nf;
    // (in an order that serves two passes: those at the water's edge first, only they are mirrored in it
    // (26's and 29's flames, a swirl or two tiles of floor off, lay in the pools as red ghosts), and those
    // that cast a shadow together: wet without, wet with, dry with, dry without; 12-22, round 20)
    nwet = cast0 = cast1 = nf;
    for (int q = 0; q < 4 * v->cards && f_alpha > 0.01f && nf < DIORAMA_FOLIAGE_MAX; q++) {
      int i = q % v->cards, part = q / v->cards, mid = (v->card[i].x0 + v->card[i].x1) / 2;
      if (i == 0 && part == 1) cast0 = cast1 = nf;
      bool wet = !v->room, casts = !v->card[i].no_shadow;
      for (int r = v->card[i].z; r < v->card[i].z + 10 && r < v->h && !wet; r++) wet = v->rgba[r * v->w + mid] >> 24 == DIORAMA_MAT_WATER;
      if (part != (wet ? casts : casts ? 2 : 3)) continue;
      float x0 = v->card[i].x0, cw = v->card[i].x1 - v->card[i].x0, zf = v->card[i].z, ch = v->card[i].h, z = zf - 2 - v->card[i].back;
      float u0 = x0 / v->w, u1 = (x0 + cw) / v->w, v0 = (zf - ch) / v->h, v1 = zf / v->h, r = v->card[i].rise + floor_up(v, (int)x0, (int)zf - 1);
      float deep = 0;
      bool open = casts && v->room && cw >= ch;
      for (int y = (int)zf - 32; y < (int)zf && open; y++) open = y >= 0 && v->height[y * v->w + (int)x0 + (int)cw / 2] < 16;
      if (open) {
        // (a table with a round edge or on thin legs casts from as far back as its picture takes to reach its
        // full width, so from under it: cast from its front foot the shadow lay clear of the edge and it
        // seemed to hover, 1b, 10, 0d; not one close to a wall: lit as far back as that, 1c's
        // coffins were half in its shadow; 12-22, round 20)
        int most = 0, wide[64] = {0}, rows = (int)ch < 64 ? (int)ch : 64;
        for (int y = 0; y < rows; y++) {
          for (int cx = 0; cx < (int)cw; cx++) wide[y] += v->foliage_rgba[((int)zf - 1 - y) * v->w + (int)x0 + cx] >> 24 != 0;
          if (wide[y] > most) most = wide[y];
        }
        int clear = 0;   // (and the rows under it that hold nothing: 1b's stools)
        while (clear < rows && !wide[clear]) clear++;
        int full = clear;
        while (full < rows && wide[full] * 20 < most * 17) full++;
        if (full * 2 <= rows && full > 1) deep = clear + fminf((float)(full - clear), (float)rows / 4);
      }
      // (a pillar with rows left out: two pieces, the part over them moved down)
      float gap = v->card[i].cut_n, y1 = gap > 0 ? ch - v->card[i].cut_y - gap : 0;
      for (int half = gap > 0 ? 0 : 1; half < 2 && nf < DIORAMA_FOLIAGE_MAX; half++) {
        float yb = half ? y1 : 0, yt = half ? ch - gap : y1, vb = half ? v1 - (y1 > 0 ? y1 + gap : 0) / v->h : v1, vt = half ? v0 : v1 - y1 / v->h;
        float c[4][10] = {{x0, z, 0, yb, u0, vb, 0, f_alpha, r, deep}, {x0, z, cw, yb, u1, vb, 0, f_alpha, r, deep},
                         {x0, z, cw, yt, u1, vt, 0, f_alpha, r, deep}, {x0, z, 0, yt, u0, vt, 0, f_alpha, r, deep}};
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int k = 0; k < 6; k++) memcpy(&fv[(nf * 6 + k) * 10], c[order[k]], sizeof c[0]);
        nf++;
      }
      if (wet) nwet = nf;
      if (casts) cast1 = nf;
    }
    glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_foliage);
    glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(nf * 6 * 10 * sizeof(float)), fv, GL_STREAM_DRAW_);

    // camera: about a screen and a third of the map across, a screen and a bit deep, kept over
    // the map where the map is bigger than the view
    float bt = fminf(fmaxf(v->battle, 0), 1);
    bt = bt * bt * (3 - 2 * bt);
    float aspect = (float)out_w / out_h, fov = (v->oblique && v->battle <= 0 ? 16 : CAM_FOV_DEG) * 3.14159265f / 180;   // an oblique map's tall trunk: a longer lens, so it stands upright to the picture's edges
    float pitch = (CAM_PITCH_DEG + (BATTLE_PITCH_DEG - CAM_PITCH_DEG) * bt) * 3.14159265f / 180;
    // test views (DWM_DIORAMA_VIEW=PITCH,YAW[,ZOOM]: degrees down, degrees round from the front, how
    // much more ground; e.g. 0,90 from the side, 89,0 from above): no blur, no clouds, every pixel
    // where the levels put it, so a step in a cliff can't hide
    static int view_set = -1;
    static float view_pitch, view_yaw, view_zoom = 1;
    if (view_set < 0) {
      const char *e = getenv("DWM_DIORAMA_VIEW");
      view_set = e && sscanf(e, "%f,%f,%f", &view_pitch, &view_yaw, &view_zoom) >= 2;
      if (view_zoom <= 0) view_zoom = 1;
    }
    if (view_set) pitch = view_pitch * 3.14159265f / 180;
    float span = 124.0f * aspect;
    if (span < 150) span = 150;
    // the player's Camera distance: how much more of the map across; it goes to a battle's one distance as the camera does
    // (the battle is staged, its boxes and sight lines laid out, for that one: from nearer the boxes came over the
    // monsters), Near steps back while a scene is played (the people at the screen's edge are in it), and none of it
    // goes into a test view
    float away = view_set ? 1 : diorama_look.distance == DIORAMA_NEAR ? 0.8f + 0.2f * v->staged : diorama_look.distance == DIORAMA_FAR ? 1.3f : 1;
    span *= 1 - (1 - BATTLE_SPAN) * bt;
    span *= away + (1 - away) * bt;
    float depth = span / aspect / sinf(pitch);       // the ground the picture's height covers, roughly
    float fx = v->focus_x, fz = v->focus_z;
    {
      // the field's view keeps to the map; on the way into a battle and out of it less and less (it went by where the
      // player stood until the battle's camera was all gone, then jumped: seen after every match in 5d and 52, round 23)
      // (Near steps back for a scene: from where it keeps at Near to where it keeps at Standard, evenly. Worked out for
      // each step on its way, the picture jumped where a map began to be seen whole: 3d, 12-30)
      bool near_ = !view_set && diorama_look.distance == DIORAMA_NEAR;
      float kx = fx, kz = fz;
      for (int k = 0; k < (near_ && v->staged > 0 ? 2 : 1); k++) {
        float s0 = fmaxf(124.0f * aspect, 150) * (near_ ? k ? 1 : 0.8f : away), d0 = view_set ? depth : s0 / aspect / sinf(CAM_PITCH_DEG * 3.14159265f / 180);
        float x = v->w > s0 ? fminf(fmaxf(fx, s0 * 0.5f), v->w - s0 * 0.5f) : v->w * 0.5f;
        float z = v->h > d0 ? fminf(fmaxf(fz, d0 * 0.5f - 8), v->h - d0 * 0.5f + 12) : v->h * 0.5f;
        kx = k ? kx + (x - kx) * v->staged : x, kz = k ? kz + (z - kz) * v->staged : z;
      }
      if (v->battle <= 0) fx = kx, fz = kz;
      else fx = kx + (fx - kx) * bt, fz = kz + (fz - kz) * bt;
    }
    fz -= v->head * (1 - bt);
    float dist_ = span * 0.5f / (tanf(fov / 2) * aspect);
    // a building on a map seen whole (3f's church, 72 high at its bottom corner): through a longer lens
    // from further back (at the field's own 24 degrees its front leaned 20 degrees to the side), and as
    // far off as it takes to have all of it in the picture. Worked out for the field's view, so it
    // holds still while a battle's camera (24 degrees) takes over; 12-22, round 19
    bool tall = false;
    float span0 = fmaxf(124.0f * aspect, 150), pitch0 = CAM_PITCH_DEG * 3.14159265f / 180;
    if (!view_set && !v->oblique && v->w <= span0 && v->h <= span0 / aspect / sinf(pitch0)) {
      float back = 1, down = 0, lens = TALL_FOV_DEG * 3.14159265f / 180;
      // (08's hollow: its roots may touch the picture's edges and its carpet runs out at the bottom; as
      // big as the field's own view has it. At 24 degrees the roots at the sides splayed out)
      // (the arenas, 52 and 5d: their back row's heads and the steps in front; 45's palace has columns behind its
      // floor: a little further off and up, all of them in the picture; 12-23)
      if (v->bare) tall = true, back = v->sky_rows || (v->props && v->prop[0].w > 128) ? 1.0f : 0.9f, down = v->sky_rows ? -7 : 2;
      else tall = fit_props(v, v->w * 0.5f, v->h * 0.5f - 2, pitch0, lens, aspect, span0 * 0.5f / (tanf(lens / 2) * aspect), &back, &down);
      if (tall) {
        fov = lens + (fov - lens) * bt;
        dist_ = span * 0.5f / (tanf(fov / 2) * aspect) * (1 + (back - 1) * (1 - bt)), fz += down * (1 - bt);
        // (with a message up the picture goes up, who talks over its window: diorama.h talk)
        fz += 17 * v->talk * v->talk * (3 - 2 * v->talk) * (1 - bt);
      }
    }
    // (a shaft up out of a room, 18's well: the longer lens too, or it opened out towards its top)
    if (v->shaft && !view_set) fov = TALL_FOV_DEG * 3.14159265f / 180 + (fov - TALL_FOV_DEG * 3.14159265f / 180) * bt, dist_ = span * 0.5f / (tanf(fov / 2) * aspect);
    float fy = v->battle <= 0 ? (float)diorama_lift_at(v, fx, fz) : v->battle_y;   // an oblique map: the ledge's height
    // (a room's upper floor: as high as where it looks, or as the battle)
    float fl = v->upper ? diorama_floor_view(v, fz) * (1 - bt) + diorama_floor_at(v, v->player_x, v->player_z) * bt : 0;
    Vec target = {fx, fy + fl + 9 * bt, fz + fy - 2 + 9 * bt};   // in a battle: the party up the picture, room under it for its boxes
    if (v->battle > 0) {   // an effect: nearer, towards it, shaken
      dist_ *= 1 - (1 - battle_fx.zoom) * bt;
      target.x += battle_fx.sx + (battle_fx.tx - fx) * battle_fx.pan, target.y += battle_fx.sy, target.z += (battle_fx.tz - fz) * battle_fx.pan;
    }
    if (view_set) dist_ *= view_zoom;
    Vec eye = vadd(target, (Vec){0, sinf(pitch) * dist_, cosf(pitch) * dist_});
    if (view_set) {
      float yaw = view_yaw * 3.14159265f / 180;
      eye = vadd(target, (Vec){sinf(yaw) * cosf(pitch) * dist_, sinf(pitch) * dist_, cosf(yaw) * cosf(pitch) * dist_});
    }
    Vec up_cam = {0, cosf(pitch), -sinf(pitch)};
    float n = dist_ * (view_set ? 0.05f : 0.35f), f = dist_ * 3.0f;
    Mat view = look_at(eye, target, (Vec){0, 1, 0});
    Mat vp = mmul(perspective(fov, aspect, n, f), view);
    last_vp = vp;
    have_vp = true;
    // the sun: high in the upper left, a little beyond the scene, so shadows fall towards the
    // camera and to the right, and the glare comes in from the top left
    Vec L = vnorm((Vec){-0.55f, 0.9f, -0.5f});
    // an oblique map (the great tree): its cliffs face the camera, so the sun is in front of them
    // (else every ledge lies in the shadow of the trunk above it)
    // and on the right, so the trunk's tall left edge throws its shadow off the map, not over the decks
    if (v->oblique && v->leaf_x < 0) L = vnorm((Vec){0.45f, 0.9f, 0.35f});
    // the shadow map covers the ground around the view (sharper than the whole map)
    float rx = span * 0.75f + 24, rz = depth * 0.75f + 24;
    // The box keeps one size (not cut at the map's edges) and the light looks at a fixed point, so
    // moving the camera only slides the box; below it slides in whole shadow-map texels. A box that
    // followed the camera smoothly (or shrank at an edge) sampled the shadows on a new grid each
    // frame the player walked: their edges shimmered (the flicker the user saw in Diorama, 12-20).
    float x0 = fx - rx, x1 = fx + rx, z0 = fz - rz, z1 = fz + rz;
    // (an oblique map's ground at a height y lies y further on: the box goes with the view's height)
    float ylo = (float)BASE, yhi = 32.0f;
    if (v->shaft) z0 += fy, z1 += fy;
    if (v->upper) yhi += v->upper;
    if (v->oblique) z0 += fy, z1 += fy, ylo = fy - 200, yhi = fy + 200;
    Vec centre = {0, 0, 0};
    Mat lview = look_at(vadd(centre, vscale(L, 600)), centre, (Vec){0, 0, -1});
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (int k = 0; k < 8; k++) {
      Vec p = transform(lview, (Vec){(k & 1) ? x1 : x0, (k & 2) ? yhi : ylo, (k & 4) ? z1 + (v->oblique ? 200 : 0) : z0 - (v->oblique ? 200 : 0)});
      float pc[3] = {p.x, p.y, p.z};
      for (int a = 0; a < 3; a++) { lo[a] = fminf(lo[a], pc[a]); hi[a] = fmaxf(hi[a], pc[a]); }
    }
    for (int a = 0; a < 2; a++) {
      float extent = ceilf((hi[a] - lo[a]) / 64.0f) * 64.0f, texel = extent / SHADOW_SIZE;
      lo[a] = floorf(lo[a] / texel) * texel;
      hi[a] = lo[a] + extent;
    }
    Mat light = mmul(ortho(lo[0], hi[0], lo[1], hi[1], -hi[2] - 1, -lo[2] + 1), lview);

    // 1. the shadow map
    time_pass(T_SHADOW);
    glBindFramebuffer(GL_FRAMEBUFFER_, g.shadow_fbo);
    glViewport(0, 0, SHADOW_SIZE, SHADOW_SIZE);
    glEnable(GL_DEPTH_TEST_);
    glDepthFunc(GL_LESS_);
    glDepthMask(1);
    glDisable(GL_CULL_FACE_);
    glClear(GL_DEPTH_BUFFER_BIT_);
    glEnable(GL_POLYGON_OFFSET_FILL_);
    glPolygonOffset(1.5f, 3.0f);
    glUseProgram(g.depth_terrain);
    uniform_mat(g.depth_terrain, "u_light", light);
    glUniform1i(glGetUniformLocation(g.depth_terrain, "u_oblique"), v->oblique);
    glUniform1f(glGetUniformLocation(g.depth_terrain, "u_cap"), v->shaft ? 18.0f : 1e6f);
    glUniform1i(glGetUniformLocation(g.depth_terrain, "u_world"), 0);
    glUniform2f(glGetUniformLocation(g.depth_terrain, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
    glUniform4f(glGetUniformLocation(g.depth_terrain, "u_crumble"), crumbling ? v->crumble : 0, v->crumble_x, v->crumble_z, CRUMBLE_REACH);
    glBindVertexArray(plane_vao);
    glDrawElements(GL_TRIANGLES_, plane_indices, GL_UNSIGNED_INT_, NULL);
    if (g.mound_indices) {
      glBindVertexArray(g.vao_mound);
      glDrawElements(GL_TRIANGLES_, g.mound_indices, GL_UNSIGNED_INT_, NULL);
    }
    if (g.prop_verts || g.chest_verts) {
      GLuint_ dp = g.depth_prop;
      glUseProgram(dp);
      uniform_mat(dp, "u_vp", light);
      uniform_mat(dp, "u_light", light);
      uniform_mat(dp, "u_view", lview);
      glUniform1f(glGetUniformLocation(dp, "u_mirror"), 0);
      glUniform2f(glGetUniformLocation(dp, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
      glUniform4f(glGetUniformLocation(dp, "u_crumble"), crumbling ? v->crumble : 0, v->crumble_x, v->crumble_z, CRUMBLE_REACH);
      glUniform1i(glGetUniformLocation(dp, "u_facade"), 3);
      glActiveTexture(GL_TEXTURE0_ + 3);
      glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
      glActiveTexture(GL_TEXTURE0_);
      glBindVertexArray(g.vao_prop);
      if (g.prop_verts) glDrawArrays(GL_TRIANGLES_, 0, g.prop_verts);
      glBindVertexArray(g.vao_chest);
      if (g.chest_verts) glDrawArrays(GL_TRIANGLES_, 0, g.chest_verts);
    }
    glUseProgram(g.depth_sprite);
    uniform_mat(g.depth_sprite, "u_vp", light);
    uniform_mat(g.depth_sprite, "u_light", light);
    uniform_mat(g.depth_sprite, "u_view", lview);
    glUniform3f(glGetUniformLocation(g.depth_sprite, "u_up"), up_cam.x, up_cam.y, up_cam.z);
    glUniform1i(glGetUniformLocation(g.depth_sprite, "u_upright"), 1);
    glUniform1i(glGetUniformLocation(g.depth_sprite, "u_atlas"), 0);
    glActiveTexture(GL_TEXTURE0_);
    glBindTexture(GL_TEXTURE_2D_, g.atlas_tex);
    glBindVertexArray(g.vao_sprite);
    glDrawArrays(GL_TRIANGLES_, 0, ns * 6);
    glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
    glBindVertexArray(g.vao_foliage);
    // (a room's props cast from a pixel and a half lower, so a shadow starts under the feet: the light's
    // bias and a table's thin legs left lit floor between, and 10's table seemed to float; 12-22 round 20)
    glUniform1f(glGetUniformLocation(g.depth_sprite, "u_sink"), v->room ? 1.5f : 0.0f);
    glDrawArrays(GL_TRIANGLES_, 0, nbush * 6);
    if (cast1 > cast0) glDrawArrays(GL_TRIANGLES_, cast0 * 6, (cast1 - cast0) * 6);
    glUniform1f(glGetUniformLocation(g.depth_sprite, "u_sink"), 0);
    glDisable(GL_POLYGON_OFFSET_FILL_);

    // 2. the scene, multisampled; first, where there is water, the world mirrored under it
    float haze[3] = {0.82f, 0.86f, 0.95f}, amb[3], sun[3];
    if (v->dark) {
      haze[0] = 0.10f, haze[1] = 0.09f, haze[2] = 0.12f;
      amb[0] = 0.66f, amb[1] = 0.64f, amb[2] = 0.70f;
      sun[0] = 0.42f, sun[1] = 0.36f, sun[2] = 0.28f;
    } else {
      // a cool sky fill and a warm sun, stronger than the Oracles look: the shadows are the show
      amb[0] = 0.44f, amb[1] = 0.47f, amb[2] = 0.58f;
      sun[0] = 0.66f, sun[1] = 0.57f, sun[2] = 0.42f;
      // a cliff map (the great tree) is mostly wood in the shade of its own trunk: a warm fill
      // there, so shaded planks stay wood instead of turning grey
      if (v->oblique && v->leaf_x < 0) amb[0] = 0.56f, amb[1] = 0.52f, amb[2] = 0.48f;
    }
    float shadow_texel = 1.0f / SHADOW_SIZE;
    // linear depth of the player's feet, for the focus
    float py = v->battle > 0 && v->battle_y > 0 ? v->battle_y : (float)diorama_lift_at(v, v->player_x, v->player_z);
    Vec player_view = transform(view, (Vec){v->player_x, py + diorama_floor_at(v, v->player_x, v->player_z), (v->battle > 0 ? v->player_z : v->sharp_z) + py});
    float focus = (-player_view.z - n) / (f - n);
    // eased, so the focus glides (into a scroll it moves from Link to the picture's middle);
    // after a stretch of flat frames it starts where it is
    static float eased;
    static uint64_t last_ms;
    uint64_t now_ms = (uint64_t)((double)v->time * 1000);   // (v->time: the clock a test run paces, app.c now_ns)
    eased = now_ms - last_ms > 250 ? focus : eased + (focus - eased) * 0.12f;
    last_ms = now_ms;
    focus = eased;
    bool reflect = g.has_water && v->crumble <= 0 && !light_detail;
    for (int mirror = reflect ? 1 : 0; mirror >= 0; mirror--) {
    time_pass(mirror ? T_MIRROR : T_SCENE);
    if (mirror) {
      glBindFramebuffer(GL_FRAMEBUFFER_, g.refl.fbo);
      glViewport(0, 0, g.refl.w, g.refl.h);
      glClearColor(0, 0, 0, 0);
    } else {
      glBindFramebuffer(GL_FRAMEBUFFER_, g.msaa_fbo);
      glViewport(0, 0, w, h);
      if (v->has_sky) glClearColor(v->sky[0], v->sky[1], v->sky[2], 1.0f);
      else glClearColor(v->dark ? 0.03f : 0.06f, v->dark ? 0.03f : 0.06f, v->dark ? 0.04f : 0.09f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT_ | GL_DEPTH_BUFFER_BIT_);
    if (!mirror && v->far_w && g.far) draw_far(v, vp, fx, fz);
    for (int pass = 0; pass < 2; pass++) {
      GLuint_ p = pass ? g.sprite : mirror ? g.terrain : terrain_one;
      glUseProgram(p);
      glUniform1f(glGetUniformLocation(p, "u_mirror"), (float)mirror);
      glUniform1f(glGetUniformLocation(p, "u_water_y"), WATER_Y);
      glUniform1f(glGetUniformLocation(p, "u_water_level"), WATER_LEVEL);
      uniform_mat(p, "u_vp", vp);
      fx_uniforms(p, vp, w, h);
      uniform_mat(p, "u_view", view);
      uniform_mat(p, "u_light", light);
      glUniform3f(glGetUniformLocation(p, "u_L"), L.x, L.y, L.z);
      glUniform3f(glGetUniformLocation(p, "u_eye"), eye.x, eye.y, eye.z);
      glUniform3f(glGetUniformLocation(p, "u_sun"), sun[0], sun[1], sun[2]);
      glUniform3f(glGetUniformLocation(p, "u_amb"), amb[0], amb[1], amb[2]);
      glUniform3f(glGetUniformLocation(p, "u_haze"), haze[0], haze[1], haze[2]);
      glUniform2f(glGetUniformLocation(p, "u_depth"), n, f);
      glUniform2f(glGetUniformLocation(p, "u_fog"), dist_ * 1.15f, dist_ * 2.4f);
      glUniform1f(glGetUniformLocation(p, "u_shadow_texel"), shadow_texel);
      glUniform1i(glGetUniformLocation(p, "u_shadow"), 1);
      glActiveTexture(GL_TEXTURE0_ + 1);
      glBindTexture(GL_TEXTURE_2D_, g.shadow_tex);
      glActiveTexture(GL_TEXTURE0_);
      if (!pass) {
        glUniform2f(glGetUniformLocation(p, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
        glUniform1f(glGetUniformLocation(p, "u_time"), v->time);
        if (v->mark_on)
          glUniform4f(glGetUniformLocation(p, "u_mark"), (float)v->mark_x, (float)v->mark_z, (float)v->mark_x + 16, (float)v->mark_z + 16);
        else glUniform4f(glGetUniformLocation(p, "u_mark"), 0, 0, -1, -1);
        glUniform1i(glGetUniformLocation(p, "u_world"), 0);
        glUniform1i(glGetUniformLocation(p, "u_oblique"), v->oblique ? v->leaf_x >= 0 ? 2 : 1 : 0);
        glUniform2f(glGetUniformLocation(p, "u_leaf"), (float)v->leaf_x, (float)v->leaf_z);
        glUniform1f(glGetUniformLocation(p, "u_deep_rows"), v->wall_rows ? 48.0f : v->far_w ? 15.98f : 16.0f);
        glUniform1f(glGetUniformLocation(p, "u_sunk"), v->sunk);
        glUniform2f(glGetUniformLocation(p, "u_sky_at"), v->sky_x, v->sky_z);
        glUniform1f(glGetUniformLocation(p, "u_sky_h"), v->sky_h);
        glUniform1f(glGetUniformLocation(p, "u_red"), v->room || v->sea ? v->red_floor : 0);
        glUniform3f(glGetUniformLocation(p, "u_sky"), v->sky[0], v->sky[1], v->sky[2]);
        glUniform4f(glGetUniformLocation(p, "u_sea"), v->sea_rgb[0], v->sea_rgb[1], v->sea_rgb[2], v->sea ? crumbling ? 2 : 1 : 0);
        glUniform1f(glGetUniformLocation(p, "u_round"), v->round && v->moat);
        if (v->round && v->moat)
          for (int k = 0; k < 25; k++) {
            char name[16];
            snprintf(name, sizeof name, k < 24 ? "u_lava[%d]" : "u_spike", k);
            glUniform2f((glGetUniformLocation)(p, name), k < 24 ? v->lava[k][0] : v->spike[0], k < 24 ? v->lava[k][1] : v->spike[1]);   // (not uniform_at: `name` is one address for 25 names)
          }
        glUniform1i(glGetUniformLocation(p, "u_room"), v->room);
        glUniform1f(glGetUniformLocation(p, "u_plain"), v->plain);
        glUniform1f(glGetUniformLocation(p, "u_lobed"), v->lobed && !crumbling), glUniform1f(glGetUniformLocation(p, "u_warm"), v->warm), glUniform1f(glGetUniformLocation(p, "u_shaft"), v->shaft ? v->shaft + 16.0f : 0);
        glUniform2f(glGetUniformLocation(p, "u_under"), v->hangs || v->moat ? (float)v->hang_x : -1, (float)v->hang_z);
        if (v->side_pats > 0) {
          float sp[DIORAMA_SIDE_PATS][4];
          for (int k = 0; k < v->side_pats; k++) {
            sp[k][0] = v->side_pat[k].x, sp[k][1] = v->side_pat[k].z, sp[k][2] = v->side_pat[k].w;
            sp[k][3] = v->side_pat[k].facade ? -v->side_pat[k].h : v->side_pat[k].h;
          }
          glUniform4fv(glGetUniformLocation(p, "u_side"), v->side_pats, sp[0]);
        }
        {
          // an oblique map's bark swatch: the widest run of columns whose last 16 rows are all plain
          // bark, for the trunk below the picture where a column's own rows are planks or a sign
          int bx = 0, bw = 0;
          if (v->oblique && v->h >= 16)
            for (int x = 0, run = 0; x <= v->w; x++) {
              bool ok = x < v->w;
              for (int r = v->h - 16; ok && r < v->h; r++) ok = v->rgba[r * v->w + x] >> 24 == DIORAMA_MAT_PLAIN;
              if (ok) run++;
              else { if (run > bw) bw = run, bx = x - run; run = 0; }
            }
          if (bw > 64) bw = 64;
          glUniform2f(glGetUniformLocation(p, "u_bark"), (float)bx, (float)bw);
        }
        glUniform1i(glGetUniformLocation(p, "u_shore"), 2);
        glUniform1i(glGetUniformLocation(p, "u_facade"), 3);
        glActiveTexture(GL_TEXTURE0_ + 3);
        glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
        // the reflection (not while drawing it: another texture there then)
        glUniform1i(glGetUniformLocation(p, "u_reflect"), 4);
        glUniform2f(glGetUniformLocation(p, "u_inv_screen"), 1.0f / w, 1.0f / h);
        // (a room's pools mirror less: 26's braziers and 28's pillars stood again in the water as
      // red patches and wobbly second pillars, round 13)
      glUniform1f(glGetUniformLocation(p, "u_has_reflect"), reflect && !mirror ? (v->room ? 0.3f : 1.0f) : 0.0f);
        glActiveTexture(GL_TEXTURE0_ + 4);
        glBindTexture(GL_TEXTURE_2D_, mirror || !reflect ? g.shore_tex : g.refl.tex);
        glUniform4f(glGetUniformLocation(p, "u_crumble"), crumbling ? v->crumble : 0, v->crumble_x, v->crumble_z, CRUMBLE_REACH);
        glActiveTexture(GL_TEXTURE0_ + 2);
        glBindTexture(GL_TEXTURE_2D_, g.shore_tex);
        glActiveTexture(GL_TEXTURE0_);
        glBindTexture(GL_TEXTURE_2D_, g.world_tex);
        glBindVertexArray(plane_vao);
        // (a room's own shader, which has no `discard`: what is in front first, see build_mesh. Counted on a PC
        // whose GPU tests the depth first, a room's terrain shaded 4 to 18% fewer pixels that way (03: 1.20 of the
        // picture's pixels to 0.99; 00: 1.18 to 0.98); a gate floor's low walls gained 3% and open floors and water
        // lost as much (the sides drawn before the tops that hide them), so floors keep the first order)
        bool front_first = !mirror && !crumbling && g.front_first > 0 && p != g.terrain && (kind == K_ROOM || kind == K_ROOM_WET);
        if (front_first) {
          glDepthFunc(GL_LEQUAL_);
          glDrawElements(GL_TRIANGLES_, g.front_first, GL_UNSIGNED_INT_, (const void *)((size_t)plane_indices * sizeof(uint32_t)));
          glDepthFunc(GL_LESS_);
          if (plane_indices > g.front_first) glDrawElements(GL_TRIANGLES_, plane_indices - g.front_first, GL_UNSIGNED_INT_, (const void *)((size_t)(plane_indices + g.front_first) * sizeof(uint32_t)));
        } else glDrawElements(GL_TRIANGLES_, plane_indices, GL_UNSIGNED_INT_, NULL);
        // the props (furniture modelled in 3D) on the ground
        if (g.prop_verts || g.chest_verts) {
          GLuint_ pp = g.prop;
          glUseProgram(pp);
          glUniform1f(glGetUniformLocation(pp, "u_mirror"), (float)mirror);
          glUniform1f(glGetUniformLocation(pp, "u_water_y"), WATER_Y);
          uniform_mat(pp, "u_vp", vp);
          fx_uniforms(pp, vp, w, h);
          uniform_mat(pp, "u_view", view);
          uniform_mat(pp, "u_light", light);
          glUniform3f(glGetUniformLocation(pp, "u_L"), L.x, L.y, L.z);
          glUniform3f(glGetUniformLocation(pp, "u_sun"), sun[0], sun[1], sun[2]);
          glUniform3f(glGetUniformLocation(pp, "u_amb"), amb[0], amb[1], amb[2]);
          glUniform3f(glGetUniformLocation(pp, "u_haze"), haze[0], haze[1], haze[2]);
          glUniform3f(glGetUniformLocation(pp, "u_deep"), v->bank_rgb[0], v->bank_rgb[1], v->bank_rgb[2]);
          glUniform3f(glGetUniformLocation(pp, "u_behind"), v->has_sky ? v->sky[0] : v->dark ? 0.03f : 0.06f, v->has_sky ? v->sky[1] : v->dark ? 0.03f : 0.06f, v->has_sky ? v->sky[2] : v->dark ? 0.04f : 0.09f);
          glUniform2f(glGetUniformLocation(pp, "u_depth"), n, f);
          glUniform2f(glGetUniformLocation(pp, "u_fog"), dist_ * 1.15f, dist_ * 2.4f);
          glUniform1f(glGetUniformLocation(pp, "u_shadow_texel"), shadow_texel);
          glUniform1i(glGetUniformLocation(pp, "u_shadow"), 1);
          glUniform1f(glGetUniformLocation(pp, "u_warm"), v->warm);
          glUniform1i(glGetUniformLocation(pp, "u_facade"), 3);
          glUniform1i(glGetUniformLocation(pp, "u_ground"), 0);
          glUniform2f(glGetUniformLocation(pp, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
          glUniform4f(glGetUniformLocation(pp, "u_crumble"), crumbling ? v->crumble : 0, v->crumble_x, v->crumble_z, CRUMBLE_REACH);
          glBindVertexArray(g.vao_prop);
          if (g.prop_verts) glDrawArrays(GL_TRIANGLES_, 0, g.prop_verts);
          if (g.chest_verts) {
            glUniform1f(glGetUniformLocation(pp, "u_near_by"), mirror ? 0.0f : 20.0f);   // (mirrored: where it stands, as the figures)
            glUniform3f(glGetUniformLocation(pp, "u_eye"), eye.x, eye.y, eye.z);
            glBindVertexArray(g.vao_chest);
            glDrawArrays(GL_TRIANGLES_, 0, g.chest_verts);
            glUniform1f(glGetUniformLocation(pp, "u_near_by"), 0);
          }
        }
        if (!mirror && v->sky_rows) draw_island_sky(v, vp, fx, w, h);
        // the dirt mounds over the ground, back to front, writing no depth: a figure walks
        // through one (its feet in the earth: leaf_at), and none hides a figure behind it
        if (g.mound_indices) {
          GLuint_ mp = g.mound;
          glUseProgram(mp);
          glUniform1f(glGetUniformLocation(mp, "u_mirror"), (float)mirror);
          glUniform1f(glGetUniformLocation(mp, "u_water_y"), WATER_Y);
          uniform_mat(mp, "u_vp", vp);
          fx_uniforms(mp, vp, w, h);
          uniform_mat(mp, "u_view", view);
          uniform_mat(mp, "u_light", light);
          glUniform3f(glGetUniformLocation(mp, "u_L"), L.x, L.y, L.z);
          glUniform3f(glGetUniformLocation(mp, "u_sun"), sun[0], sun[1], sun[2]);
          glUniform3f(glGetUniformLocation(mp, "u_amb"), amb[0], amb[1], amb[2]);
          glUniform3f(glGetUniformLocation(mp, "u_haze"), haze[0], haze[1], haze[2]);
          glUniform2f(glGetUniformLocation(mp, "u_depth"), n, f);
          glUniform2f(glGetUniformLocation(mp, "u_fog"), dist_ * 1.15f, dist_ * 2.4f);
          glUniform1f(glGetUniformLocation(mp, "u_shadow_texel"), shadow_texel);
          glUniform1i(glGetUniformLocation(mp, "u_shadow"), 1);
          glUniform1i(glGetUniformLocation(mp, "u_world"), 0);
          glUniform2f(glGetUniformLocation(mp, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
          glUniform4f(glGetUniformLocation(mp, "u_crumble"), crumbling ? v->crumble : 0, v->crumble_x, v->crumble_z, CRUMBLE_REACH);
          if (!mirror) glEnable(GL_CULL_FACE_);
          glEnable(GL_POLYGON_OFFSET_FILL_);
          glPolygonOffset(-1.0f, -2.0f);
          glDepthMask(mirror ? 1 : 0);
          glBindVertexArray(g.vao_mound);
          glDrawElements(GL_TRIANGLES_, g.mound_indices, GL_UNSIGNED_INT_, NULL);
          glDepthMask(1);
          glDisable(GL_POLYGON_OFFSET_FILL_);
          glDisable(GL_CULL_FACE_);
        }
      } else {
        glUniform3f(glGetUniformLocation(p, "u_up"), up_cam.x, up_cam.y, up_cam.z);
        glUniform1i(glGetUniformLocation(p, "u_upright"), 0);
        glUniform1i(glGetUniformLocation(p, "u_atlas"), 0);
        glUniform1i(glGetUniformLocation(p, "u_facade"), 3);
        glUniform2f(glGetUniformLocation(p, "u_inv_size"), 1.0f / v->w, 1.0f / v->h);
        glUniform1f(glGetUniformLocation(p, "u_time"), v->time);
        glUniform1f(glGetUniformLocation(p, "u_rustle"), rustle);
        glUniform2f(glGetUniformLocation(p, "u_player"), v->player_x, v->player_z);
        glUniform1f(glGetUniformLocation(p, "u_near_by"), v->oblique ? 400.0f : 20.0f);
        glActiveTexture(GL_TEXTURE0_ + 3);
        glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
        glActiveTexture(GL_TEXTURE0_);
        glBindTexture(GL_TEXTURE_2D_, g.atlas_tex);
        glBindVertexArray(g.vao_sprite);
        if (!mirror && getenv("DWM_FIG_SEEN")) figures_seen(ns);
        // first what a wall hides, faintly, as in the game a character behind scenery is never
        // lost; tested against the scenery only (no sprite drawn yet), so a follower behind
        // another figure is not shown through it (the depth in alpha is left alone)
        glUniform1f(glGetUniformLocation(p, "u_least"), 0.67f);
        glUniform1i(glGetUniformLocation(p, "u_ghost"), 1);
        if (!mirror) {
        glDepthFunc(GL_GREATER_);
        glDepthMask(0);
        glEnable(GL_BLEND_);
        glBlendFunc(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_);
        glColorMask(1, 1, 1, 0);
        glDrawArrays(GL_TRIANGLES_, 0, ns * 6);
        glColorMask(1, 1, 1, 1);
        glDisable(GL_BLEND_);
        glDepthMask(1);
        glDepthFunc(GL_LESS_);
        }
        glUniform1i(glGetUniformLocation(p, "u_ghost"), 0);
        // the bushes, after the ghosts, back to front, writing no depth: the figures go over them
        // (one standing in a bush has its legs in the leaves: leaf_at)
        glUniform1f(glGetUniformLocation(p, "u_least"), 0);
        glBindTexture(GL_TEXTURE_2D_, g.foliage_tex);
        glBindVertexArray(g.vao_foliage);
        glDepthMask(mirror ? 1 : 0);
        glDrawArrays(GL_TRIANGLES_, 0, nbush * 6);
        glDepthMask(1);
        // (a room's things keep nearly half of the sun in a wall's shadow: one of 1c's four gold crosses was grey; round 23)
        glUniform1f(glGetUniformLocation(p, "u_least"), v->room ? 0.45f : 0);
        // (04's beanstalk, taller than any other card: not as near as the figures are taken, whoever climbs it
        // was as near as can be, no nearer than it, and hidden; 12-23, round 23)
        bool tall = false;
        for (int k = 0; k < v->cards; k++) tall |= v->card[k].h > 64;
        if (tall) glUniform1f(glGetUniformLocation(p, "u_near_by"), 40.0f);
        if ((mirror ? nwet : nf) > nbush) glDrawArrays(GL_TRIANGLES_, nbush * 6, ((mirror ? nwet : nf) - nbush) * 6);
        if (tall) glUniform1f(glGetUniformLocation(p, "u_near_by"), v->oblique ? 400.0f : 12.0f);
        glUniform1f(glGetUniformLocation(p, "u_least"), 0.67f);
        glBindTexture(GL_TEXTURE_2D_, g.atlas_tex);
        glBindVertexArray(g.vao_sprite);
        glDrawArrays(GL_TRIANGLES_, 0, ns * 6);
      }
    }
    if (mirror) unwanted(GL_FRAMEBUFFER_, GL_DEPTH_ATTACHMENT_);   // (the mirrored world's depth: only its picture is read)
    }
    // the clouds: puffs drifting across each cloud's rows, a plane in front of all the picture
    // has there (as the game draws them over the bark and the sky), blended, writing no depth
    // (an island's are the bank behind it)
    if (v->clouds > 0 && !v->sky_rows && g.cloud && !getenv("DWM_DIORAMA_VIEW")) {
      enum { PUFFS = 2 };
      static float cv[64 * PUFFS * 6 * 6];
      int nc = 0;
      for (int k = 0; k < v->clouds; k++) {
        float x0 = v->cloud[k].x0, z0 = v->cloud[k].z0, x1 = v->cloud[k].x1, z1 = v->cloud[k].z1;
        float row = (z0 + z1) * 0.5f, cw = fminf((x1 - x0) * 0.9f + 8, 72), ch = fminf((z1 - z0) * 1.1f + 6, 30);
        // they drift only through the open sky of their rows (never over the trunk, a sign or a deck)
        int rz = (int)row, xa = (int)x0, xb = (int)x1;
        if (rz >= 0 && rz < v->h) {
          while (xa > 0 && v->rgba[rz * v->w + xa - 1] >> 24 == DIORAMA_MAT_SKY) xa--;
          while (xb < v->w && v->rgba[rz * v->w + xb] >> 24 == DIORAMA_MAT_SKY) xb++;
        }
        if (cw > (float)(xb - xa)) cw = (float)(xb - xa);
        if (cw < 8) continue;
        float span_x = (float)(xb - xa) - cw;
        if (span_x < 1) span_x = 1;
        for (int j = 0; j < PUFFS; j++) {
          float seed = (float)(k * 7 + j * 3) * 0.37f, speed = 3.0f + 2.5f * (float)((k * 5 + j * 11) % 7) / 7.0f;
          // to and fro across the sky's width, its edge never past the sky's
          float tt = fmodf((x0 + x1) * 0.5f + j * span_x / PUFFS + v->time * speed, span_x * 2);
          if (tt < 0) tt += span_x * 2;
          float cx = (float)xa + cw * 0.5f + (tt < span_x ? tt : span_x * 2 - tt);
          float sc = 0.75f + 0.25f * (float)((k + j * 5) % 4) / 3.0f, hw = cw * sc * 0.5f, hh = ch * sc * 0.5f;
          float dy = (float)((j * 13 + k) % 5 - 2) * 1.5f;
          // close in front of what the picture has at its rows where it is (the trunk's face, a
          // ledge's edge), eased over its width; its picture row kept (z - y)
          // just in front of the face (the least far forward of what is at its rows), so a ledge or a
          // figure in front of the cliff hides it
          float front = 1e9f;
          for (float x = cx - hw; x <= cx + hw; x += 4) front = fminf(front, row + diorama_lift_at(v, x, row));
          front += 3;
          if (v->leaf_x >= 0) front = row - 64;   // an island's clouds: far below it
          Vec c = {cx, front - row + dy, front};
          Vec r = {hw, 0, 0}, u = vscale(up_cam, hh);
          Vec p[4] = {vsub(vsub(c, r), u), vsub(vadd(c, r), u), vadd(vadd(c, r), u), vadd(vsub(c, r), u)};
          const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
          const int order[6] = {0, 1, 2, 0, 2, 3};
          for (int q = 0; q < 6; q++) {
            float *o = &cv[(nc * 6 + q) * 6];
            o[0] = p[order[q]].x, o[1] = p[order[q]].y, o[2] = p[order[q]].z;
            o[3] = uv[order[q]][0], o[4] = uv[order[q]][1], o[5] = seed;
          }
          nc++;
        }
      }
      glUseProgram(g.cloud);
      uniform_mat(g.cloud, "u_vp", vp);
      glUniform1f(glGetUniformLocation(g.cloud, "u_time"), v->time);
      {
        float py = v->battle > 0 && v->battle_y > 0 ? v->battle_y : (float)diorama_lift_at(v, v->player_x, v->player_z);
        Vec pw = {v->player_x, py + 10, v->player_z + py}, pc = transform(vp, pw);
        float cw_ = vp.m[3] * pw.x + vp.m[7] * pw.y + vp.m[11] * pw.z + vp.m[15];
        if (fabsf(cw_) < 1e-4f) cw_ = 1e-4f;
        glUniform3f(glGetUniformLocation(g.cloud, "u_player_ndc"), pc.x / cw_, pc.y / cw_, (float)w / h);
      }
      glUniform3f(glGetUniformLocation(g.cloud, "u_sun"), sun[0], sun[1], sun[2]);
      glUniform3f(glGetUniformLocation(g.cloud, "u_amb"), amb[0], amb[1], amb[2]);
      glBindVertexArray(g.vao_cloud);
      glBindBuffer(GL_ARRAY_BUFFER_, g.vbo_cloud);
      glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(nc * 6 * 6 * sizeof(float)), cv, GL_STREAM_DRAW_);
      glDepthMask(0);
      glEnable(GL_BLEND_);
      glBlendFunc(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_);
      glColorMask(1, 1, 1, 0);   // (alpha holds the depth, for the focus)
      glDrawArrays(GL_TRIANGLES_, 0, nc * 6);
      glColorMask(1, 1, 1, 1);
      glDisable(GL_BLEND_);
      glDepthMask(1);
    }
    if (v->battle > 0) fx_draw(v, vp, eye, up_cam, focus);
    glBindVertexArray(g.vao_empty);
    glDisable(GL_DEPTH_TEST_);
    time_pass(T_RESOLVE);
    // (the scene's depth is done with before its samples are put together: said while the scene is still the
    // buffer drawn to, so no tile's depth is copied out; its colour samples after they are)
    unwanted(GL_FRAMEBUFFER_, GL_DEPTH_ATTACHMENT_);
    glBindFramebuffer(GL_READ_FRAMEBUFFER_, g.msaa_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER_, g.scene.fbo);
    unwanted(GL_DRAW_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT_, GL_NEAREST_);
    unwanted(GL_READ_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_);

    time_pass(T_BLUR);
    // 3. a blurred copy at half size (the depth of field), a brighter-parts one at a quarter (bloom)
    glUseProgram(g.down);
    glUniform1f(glGetUniformLocation(g.down, "u_threshold"), 0.0f);
    glUniform2f(glGetUniformLocation(g.down, "u_texel"), 1.0f / w, 1.0f / h);
    post_pass(g.down, &g.half[0], g.scene.tex);
    const bool sharp = diorama_look.blur == DIORAMA_BLUR_OFF;
    for (int it = 0; it < 2 && !sharp; it++) {
      glUseProgram(g.blur);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 1.0f / g.half[0].w, 0);
      post_pass(g.blur, &g.half[1], g.half[0].tex);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 0, 1.0f / g.half[0].h);
      post_pass(g.blur, &g.half[0], g.half[1].tex);
    }
    time_pass(T_BLOOM);
    glUseProgram(g.down);
    glUniform2f(glGetUniformLocation(g.down, "u_texel"), 1.0f / g.half[0].w, 1.0f / g.half[0].h);
    if (sharp) {
      // no blurred copy: what the bloom is made from is blurred as much at the bloom's own size, a quarter of
      // the work (made from the sharp picture, bright dots came through and the whole picture was lighter)
      post_pass(g.down, &g.quarter[1], g.half[0].tex);
      glUseProgram(g.blur);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 0.707f / g.quarter[0].w, 0);
      post_pass(g.blur, &g.quarter[0], g.quarter[1].tex);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 0, 0.707f / g.quarter[0].h);
      post_pass(g.blur, &g.quarter[1], g.quarter[0].tex);
      glUseProgram(g.down);
      glUniform2f(glGetUniformLocation(g.down, "u_texel"), 0, 0);
    }
    glUniform1f(glGetUniformLocation(g.down, "u_threshold"), 0.82f);
    post_pass(g.down, &g.quarter[0], sharp ? g.quarter[1].tex : g.half[0].tex);
    for (int it = 0; it < 2; it++) {
      glUseProgram(g.blur);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 1.5f / g.quarter[0].w, 0);
      post_pass(g.blur, &g.quarter[1], g.quarter[0].tex);
      glUniform2f(glGetUniformLocation(g.blur, "u_step"), 0, 1.5f / g.quarter[0].h);
      post_pass(g.blur, &g.quarter[0], g.quarter[1].tex);
    }

    // the sun's place on the picture: a point far along the light from the middle of the view
    float sun_u, sun_v;
    {
      Mat pv = vp;
      Vec far_ = vadd(target, vscale(L, 2000));
      float cx = pv.m[0] * far_.x + pv.m[4] * far_.y + pv.m[8] * far_.z + pv.m[12];
      float cy = pv.m[1] * far_.x + pv.m[5] * far_.y + pv.m[9] * far_.z + pv.m[13];
      float cw = pv.m[3] * far_.x + pv.m[7] * far_.y + pv.m[11] * far_.z + pv.m[15];
      float sx = 0.5f + 0.5f * cx / cw, sy = 0.5f + 0.5f * cy / cw;
      // keep it near the picture so the shafts stay short and the haze reaches in
      sx = fminf(fmaxf(sx, -0.35f), 1.35f), sy = fminf(fmaxf(sy, -0.35f), 1.35f);
      sun_u = sx, sun_v = sy;
    }
    // the glare off the bloom: its shafts towards the sun and its ghosts, at the bloom's size
    time_pass(T_GLARE);
    glUseProgram(g.glare);
    glUniform2f(glGetUniformLocation(g.glare, "u_sun_uv"), sun_u, sun_v);
    if (!light_detail) post_pass(g.glare, &g.shine, g.quarter[0].tex);
    else {                                            // (none: a black picture to add)
      glBindFramebuffer(GL_FRAMEBUFFER_, g.shine.fbo);
      glViewport(0, 0, g.shine.w, g.shine.h);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT_);
    }

    if (diorama_gl_probe.on) probe(w, h);

    time_pass(T_TOGETHER);
    // 4. together, into the game's rectangle
    glBindFramebuffer(GL_FRAMEBUFFER_, (GLuint_)saved.fb_draw);
    glViewport(x, fb_h - y - out_h, out_w, out_h);
    glUseProgram(g.composite);
    glUniform1i(glGetUniformLocation(g.composite, "u_scene"), 0);
    glUniform1i(glGetUniformLocation(g.composite, "u_blur"), 1);
    glUniform1i(glGetUniformLocation(g.composite, "u_bloom"), 2);
    glUniform1i(glGetUniformLocation(g.composite, "u_glare_tex"), 3);
    glUniform1f(glGetUniformLocation(g.composite, "u_focus"), focus);
    // (Soft: half as much of the blurred copy)
    glUniform1f(glGetUniformLocation(g.composite, "u_most"), diorama_look.blur == DIORAMA_BLUR_FULL ? 1.0f : diorama_look.blur == DIORAMA_BLUR_SOFT ? 0.5f : 0.0f);
    glUniform1f(glGetUniformLocation(g.composite, "u_focus_range"), getenv("DWM_DIORAMA_VIEW") ? 100.0f : (v->oblique || tall) && v->battle <= 0 ? 0.3f : 0.11f + 0.12f * bt);   // both lines of a battle sharp; an oblique map's tall trunk sharp, its backdrop not; a building too
    glUniform1f(glGetUniformLocation(g.composite, "u_bloom_amount"), v->endless ? 0.14f : (v->dark ? 0.5f : 0.4f) * (v->glow > 0 ? v->glow : 1) *
                (v->oblique && (v->moat || v->far_w) ? 0.45f : 1));   // (4a, 4b, 44: one pale platform in the dark, washed out to white; round 23)
    glUniform2f(glGetUniformLocation(g.composite, "u_sun_uv"), sun_u, sun_v);
    glUniform1f(glGetUniformLocation(g.composite, "u_aspect"), aspect);
    glUniform1f(glGetUniformLocation(g.composite, "u_glare"), v->endless ? 0.3f : (v->dark ? 0.15f : 1.0f) * (v->glow > 0 ? v->glow : 1));
    glUniform1f(glGetUniformLocation(g.composite, "u_fade"), v->fade);
    glUniform1f(glGetUniformLocation(g.composite, "u_void"), !v->has_sky);
    glUniform4fv(glGetUniformLocation(g.composite, "u_warp"), 32, v->warp_off);
    glUniform1i(glGetUniformLocation(g.composite, "u_warp_mode"), v->warp_lines);
    glUniform1f(glGetUniformLocation(g.composite, "u_wipe"), v->warp_wipe);
    glUniform3f(glGetUniformLocation(g.composite, "u_blank"), v->blank[0], v->blank[1], v->blank[2]);
    glActiveTexture(GL_TEXTURE0_);
    glBindTexture(GL_TEXTURE_2D_, g.scene.tex);
    glActiveTexture(GL_TEXTURE0_ + 1);
    glBindTexture(GL_TEXTURE_2D_, g.half[0].tex);
    glActiveTexture(GL_TEXTURE0_ + 2);
    glBindTexture(GL_TEXTURE_2D_, g.quarter[0].tex);
    glActiveTexture(GL_TEXTURE0_ + 3);
    glBindTexture(GL_TEXTURE_2D_, g.shine.tex);
    glDrawArrays(GL_TRIANGLES_, 0, 3);
    time_pass(-1);
  }
  GLenum_ err = glGetError();
  restore_state(&saved);
  if (err != GL_NO_ERROR_) {
    static int reported;
    if (reported++ < 5) fprintf(stderr, "diorama: GL error 0x%x\n", err);
  }
  return ok;
}

void diorama_gl_shutdown(void) {
  if (!usable) return;
  GLuint_ progs[] = {g.terrain, g.sprite, g.depth_terrain, g.depth_sprite, g.down, g.blur, g.composite, g.glare, g.mound, g.prop, g.depth_prop, g.cloud, g.bank, g.far, g.sky,
                     g.kind[0].prog, g.kind[1].prog, g.kind[2].prog, g.kind[3].prog, g.kind[4].prog, g.kind[5].prog};
  for (size_t i = 0; i < sizeof progs / sizeof *progs; i++) glDeleteProgram(progs[i]);
  for (int k = 0; k < KINDS; k++)
    if (g.kind[k].fs) glDeleteShader(g.kind[k].fs);
  if (g.kind_vs) glDeleteShader(g.kind_vs);
  GLuint_ vaos[] = {g.vao_terrain, g.vao_sprite, g.vao_empty}, bufs[] = {g.vbo_terrain, g.ibo_terrain, g.vbo_sprite};
  glDeleteVertexArrays(3, vaos);
  glDeleteBuffers(3, bufs);
  GLuint_ rtex = g.refl.tex, rfbo = g.refl.fbo, rrb = g.refl_depth;
  glDeleteTextures(1, &rtex);
  glDeleteFramebuffers(1, &rfbo);
  glDeleteRenderbuffers(1, &rrb);
  GLuint_ mvao = g.vao_mound, mbufs[] = {g.vbo_mound, g.ibo_mound};
  glDeleteVertexArrays(1, &mvao);
  glDeleteBuffers(2, mbufs);
  GLuint_ cvao = g.vao_chest, cvbo = g.vbo_chest;
  glDeleteVertexArrays(1, &cvao);
  glDeleteBuffers(1, &cvbo);
  GLuint_ pvao = g.vao_prop, pvbo = g.vbo_prop;
  glDeleteVertexArrays(1, &pvao);
  glDeleteBuffers(1, &pvbo);
  glDeleteProgram(g.fx);
  glDeleteVertexArrays(1, &g.fx_vao);
  glDeleteBuffers(1, &g.fx_vbo);
  glDeleteTextures(1, &g.fx_tex);
  GLuint_ texs[] = {g.world_tex, g.atlas_tex, g.shadow_tex, g.scene.tex, g.half[0].tex, g.half[1].tex, g.quarter[0].tex, g.quarter[1].tex, g.shine.tex};
  glDeleteTextures(9, texs);
  GLuint_ fbos[] = {g.shadow_fbo, g.msaa_fbo, g.scene.fbo, g.half[0].fbo, g.half[1].fbo, g.quarter[0].fbo, g.quarter[1].fbo, g.shine.fbo};
  glDeleteFramebuffers(8, fbos);
  GLuint_ rbs[] = {g.msaa_color, g.msaa_depth};
  glDeleteRenderbuffers(2, rbs);
  memset(&g, 0, sizeof g);
  memset(uniform_slot, 0, sizeof uniform_slot);
  SDL_free(verts);
  SDL_free(idx);
  verts = NULL, idx = NULL;
  cap_verts = cap_idx = 0;
  usable = false;
}
