// Pictures in the DSi's texture memory, and the Renderer the mob and item models draw with.
#include "platform/nds/nds_game.h"
#include <malloc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "client/gui/hud.h"
#include "client/renderer/entity/entity_renderer.h"
#include "client/renderer/entity/item_renderer.h"
#include "client/renderer/entity/mob_model.h"
#include "client/renderer/entity/player_model.h"
#include "client/renderer/entity/tripod_camera_renderer.h"
#include "client/renderer/item_anim_icon.h"
#include "client/renderer/item_hand.h"
#include "client/renderer/item_model.h"
#include "client/renderer/minimap.h"
#include "gpu/item_icons.h"
#include "gpu/spawn_egg_colors.h"
#include "gpu/texture.h"
#include "nds_assets.h"
#include "render/render_manager.h"
#include "util/mth.h"
#include "world/entity/item_entity.h"
#include "world/item/item.h"
#include "world/level/level.h"
#include "world/level/levelgen/Random.h"
#include "world/level/tile/tile.h"
#include "world/level/world.h"

extern World g_world;

Renderer g_renderer;
Texture g_terrain, g_guiBlocks, g_xpOrbTex, g_particlesTex;
bool g_haveTerrain = true, g_haveGuiBlocks = true, g_haveXpOrb = false, g_haveParticles = false;
bool g_rodTipValid = false;
float g_rodTipEye[3];

// ---- texture memory: banks A, B and D, of which the last 64 KB are for item icons

enum { SKIN_COUNT = sizeof(kNdsSkins) / sizeof(kNdsSkins[0]), ICON_BASE = 320 * 1024, ICON_SLOTS = 64,
       TEX_PARAM = GL_TEXTURE_WRAP_S | GL_TEXTURE_WRAP_T | GL_TEXTURE_COLOR0_TRANSPARENT };
static int s_shadowSkin = -99;
static unsigned int s_skinTex[SKIN_COUNT], s_skinPal[SKIN_COUNT], s_iconPal, s_tilePal;
static struct { short x, y; unsigned char size; bool wanted; unsigned int used; } s_icon[ICON_SLOTS];
static unsigned int s_frame = 1;

static inline const void* asset(unsigned int off) { return g_ndsAssets + off; }

static unsigned int texParam(unsigned int addr, int w, int h, int type) {
    int s = 0, t = 0;
    while (8 << s < w) s++;
    while (8 << t < h) t++;
    return addr >> 3 | s << 20 | t << 23 | type << 26 | TEX_PARAM;
}

// A, B and D are not side by side to the processor.
static unsigned int vramAt(unsigned int at) { return at < 0x40000 ? 0x06800000 + at : 0x06860000 + at - 0x40000; }

static void putTex(unsigned int at, const void* from, unsigned int bytes) {
    const unsigned char* src = (const unsigned char*)from;
    while (bytes) {
        const unsigned int room = 0x20000 - (at & 0x1FFFF), n = bytes < room ? bytes : room;
        dmaCopyWords(3, src, (void*)vramAt(at), n);
        at += n; src += n; bytes -= n;
    }
}

void ndsGfxInit() {
    vramSetBankA(VRAM_A_LCD); vramSetBankB(VRAM_B_LCD); vramSetBankD(VRAM_D_LCD); vramSetBankE(VRAM_E_LCD);
    DC_FlushAll();
    putTex(0, asset(NA_TILES), 256 * 128);
    unsigned int at = 256 * 128, pal = 0;
    auto putPal = [&](const void* from, unsigned int bytes) {
        const unsigned int was = pal;
        dmaCopyWords(3, from, (unsigned char*)VRAM_E + pal, bytes);
        pal += (bytes + 15) & ~15u;
        return was >> 4;
    };
    s_tilePal = putPal(asset(NA_TILE_PAL), 256 * 32);
    s_iconPal = putPal(asset(NA_ICON_PAL), 512);
    for (int i = 0; i < SKIN_COUNT; i++) {
        const NdsSkin& k = kNdsSkins[i];
        const unsigned int bytes = k.w * k.h;
        if (at + bytes > ICON_BASE) continue;
        putTex(at, asset(k.pixels), bytes);
        s_skinTex[i] = texParam(at, k.w, k.h, GL_RGB256);
        if (!strcmp(kNdsSkins[i].name, "misc/shadow.png")) { s_shadowSkin = i; s_skinTex[i] &= ~(GL_TEXTURE_WRAP_S | GL_TEXTURE_WRAP_T); }
        s_skinPal[i] = putPal(asset(k.pal), 128);
        at += bytes;
    }
    vramSetBankA(VRAM_A_TEXTURE_SLOT0); vramSetBankB(VRAM_B_TEXTURE_SLOT1); vramSetBankD(VRAM_D_TEXTURE_SLOT2);
    vramSetBankE(VRAM_E_TEX_PALETTE);
    for (auto& i : s_icon) i.x = -1;
}

// The screen reads the textures while it shows the picture, so icons only go in between two of them.
void ndsGfxVblank() {
    s_frame++;
    bool any = false;
    for (auto& i : s_icon) any |= i.wanted;
    if (!any) return;
    // Late to the blank: the picture is already being read, so the icons wait for the next one.
    if (REG_VCOUNT < 192 || REG_VCOUNT > 200) return;
    vramSetBankD(VRAM_D_LCD);
    int left = 6;
    for (int n = 0; n < ICON_SLOTS && left && REG_VCOUNT >= 192 && REG_VCOUNT < 206; n++) {
        if (!s_icon[n].wanted) continue;
        const int size = s_icon[n].size;
        const unsigned char* src = (const unsigned char*)asset(NA_ICONS) + s_icon[n].y * 512 + s_icon[n].x;
        vu16* dst = (vu16*)vramAt(ICON_BASE + n * 1024);
        for (int y = 0; y < size; y++, src += 512)
            for (int x = 0; x < size; x += 2) *dst++ = (u16)(src[x] | src[x + 1] << 8);
        s_icon[n].wanted = false;
        left--;
    }
    vramSetBankD(VRAM_D_TEXTURE_SLOT2);
}

unsigned int ndsTileTex(int tile) { return texParam(tile * 128, 16, 16, GL_RGB16); }
unsigned int ndsTilePal(int tile) { return s_tilePal + tile * 2; }
void ndsTileMean(int tile, int rgb[3]) {
    const unsigned short c = ((const unsigned short*)asset(NA_TILE_MEAN))[tile];
    for (int i = 0; i < 3; i++) rgb[i] = (c >> i * 5 & 31) * 255 / 31;
}

bool ndsIconBind(int x, int y, int size) {
    int old = 0;
    for (int n = 0; n < ICON_SLOTS; n++) {
        auto& i = s_icon[n];
        if (i.x == x && i.y == y) {
            i.used = s_frame;
            if (i.wanted) return false;
            GFX_TEX_FORMAT = texParam(ICON_BASE + n * 1024, size, size, GL_RGB256);
            GFX_PAL_FORMAT = s_iconPal;
            return true;
        }
        if (i.used < s_icon[old].used) old = n;
    }
    auto& i = s_icon[old];
    if (i.used + 2 >= s_frame && i.x >= 0) return false;
    i.x = (short)x; i.y = (short)y; i.size = (unsigned char)size; i.wanted = true; i.used = s_frame;
    return false;
}

// ---- textures by name

static int s_bound = -1;
enum { BOUND_NONE = -1, BOUND_TERRAIN = -2, BOUND_ICONS = -3 };

bool textureLoad16(const char* path, Texture* out, int) {
    memset(out, 0, sizeof *out);
    const char* at = strstr(path, "images/");
    if (!at) return false;
    for (int i = 0; i < SKIN_COUNT; i++)
        if (!strcmp(kNdsSkins[i].name, at + 7)) {
            out->realW = out->texW = kNdsSkins[i].w;
            out->realH = out->texH = kNdsSkins[i].h;
            out->data = (void*)(size_t)(i + 1);
            return s_skinTex[i] != 0;
        }
    return false;
}
bool textureLoad4444(const char* path, Texture* out) { return textureLoad16(path, out, 0); }
bool textureLoad16Optional(const char* path, Texture* out, int psm) { return textureLoad16(path, out, psm); }
void textureFree(Texture* t) { memset(t, 0, sizeof *t); }
void textureBind(const Texture* t) {
    s_bound = t == &g_terrain ? BOUND_TERRAIN : t == &g_guiBlocks ? BOUND_ICONS : t && t->data ? (int)(size_t)t->data - 1 : BOUND_NONE;
}
void textureBindNoMip(const Texture* t) { textureBind(t); }

// ---- state

static unsigned int s_colour = 0xFFFFFFFFu, s_env;
static bool s_cull = true, s_ccw = true, s_blend, s_lit, s_textured = true;
static int  s_func;
static int  s_mode = Renderer::MATRIX_MODE_MODEL;
static bool s_flip[32];
static int  s_depth;

static inline int fix(float v) { return (int)(v * 4096.0f + (v < 0 ? -0.5f : 0.5f)); }

// The camera's matrix sits in slot 30 of the stack for as long as the entities are drawn.
void ndsEntitiesBegin() {
    glStoreMatrix(30);
    GFX_LIGHT_VECTOR = 2u << 30 | ((-83) & 1023) | ((-414) & 1023) << 10 | (290 & 1023) << 20;
    GFX_LIGHT_COLOR  = 2u << 30 | 0x7FFF;
    GFX_LIGHT_VECTOR = 3u << 30 | (83 & 1023) | ((-414) & 1023) << 10 | ((-290) & 1023) << 20;
    GFX_LIGHT_COLOR  = 3u << 30 | 0x7FFF;
    GFX_SPECULAR_EMISSION = 0;
    s_colour = 0xFFFFFFFFu; s_cull = s_ccw = s_textured = true; s_blend = s_lit = false; s_func = 0; s_depth = 0; s_flip[0] = false;
}

void Renderer::MatrixMode(eMatrixMode m) { s_mode = m; }
#define MODEL_ONLY if (s_mode != MATRIX_MODE_MODEL) return
void Renderer::MatrixSetIdentity() { MODEL_ONLY; glRestoreMatrix(30); s_flip[s_depth] = false; }
void Renderer::MatrixPush() { MODEL_ONLY; glPushMatrix(); if (s_depth < 31) { s_flip[s_depth + 1] = s_flip[s_depth]; s_depth++; } }
void Renderer::MatrixPop() { MODEL_ONLY; glPopMatrix(1); if (s_depth) s_depth--; }
void Renderer::MatrixTranslate(float x, float y, float z) { MODEL_ONLY; glTranslatef32(fix(x), fix(y), fix(z)); }
void Renderer::MatrixTranslateV(const RenderVec3* v) { MatrixTranslate(v->x, v->y, v->z); }
void Renderer::MatrixScale(float x, float y, float z) {
    MODEL_ONLY;
    if (x < 0 || y < 0 || z < 0) {
        // The scale command leaves the normals alone: a mirror has to be a real matrix.
        const int sx = x < 0 ? -4096 : 4096, sy = y < 0 ? -4096 : 4096, sz = z < 0 ? -4096 : 4096;
        MATRIX_MULT3x3 = sx; MATRIX_MULT3x3 = 0;  MATRIX_MULT3x3 = 0;
        MATRIX_MULT3x3 = 0;  MATRIX_MULT3x3 = sy; MATRIX_MULT3x3 = 0;
        MATRIX_MULT3x3 = 0;  MATRIX_MULT3x3 = 0;  MATRIX_MULT3x3 = sz;
        s_flip[s_depth] ^= (x < 0) ^ (y < 0) ^ (z < 0);
    }
    glScalef32(fix(fabsf(x)), fix(fabsf(y)), fix(fabsf(z)));
}
void Renderer::MatrixScaleV(const RenderVec3* v) { MatrixScale(v->x, v->y, v->z); }
static inline int turn(float rad) { return (int)(rad * (32768.0f / 6.2831853f)); }
void Renderer::MatrixRotateX(float r) { MODEL_ONLY; glRotateXi(turn(r)); }
void Renderer::MatrixRotateY(float r) { MODEL_ONLY; glRotateYi(turn(r)); }
void Renderer::MatrixRotateZ(float r) { MODEL_ONLY; glRotateZi(turn(r)); }
void Renderer::MatrixGet(float* m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1.0f; }
void Renderer::MatrixMult(const float* m) {
    MODEL_ONLY;
    for (int c = 0; c < 4; c++) for (int r = 0; r < 3; r++) MATRIX_MULT4x3 = fix(m[c * 4 + r]);
}
void Renderer::MatrixLoad(const float* m) { MatrixSetIdentity(); MatrixMult(m); }

void Renderer::StateSetColour(unsigned int c) { s_colour = c; }
void Renderer::StateSetFaceCull(bool on) { s_cull = on; }
void Renderer::StateSetFrontFaceCCW(bool on) { s_ccw = on; }
void Renderer::StateSetTextureEnable(bool on) { s_textured = on; }
void Renderer::StateSetBlendEnable(bool on) { s_blend = on; }
void Renderer::StateSetLightingEnable(bool on) { s_lit = on; }
void Renderer::StateSetTextureFunc(eTexFunc f, bool) { s_func = f; }
void Renderer::StateSetTextureEnvColour(unsigned int c) { s_env = c; }
void Renderer::StateSetBlendFunc(eBlendFactor, eBlendFactor, unsigned int, unsigned int) {}
void Renderer::StateSetAlphaTestEnable(bool) {}
void Renderer::StateSetAlphaFunc(eCompare, int, int) {}
void Renderer::StateSetDepthWrite(bool) {}
void Renderer::StateSetDepthFunc(eCompare) {}
void Renderer::StateSetDepthBias(int) {}
void Renderer::StateSetTextureWrap(bool) {}
void Renderer::StateSetTextureOffset(float, float) {}
void Renderer::StateSetLightEnable(int, bool) {}
void Renderer::StateSetLightDirection(int, const RenderVec3*) {}
void Renderer::StateSetLightColour(int, unsigned int) {}
void Renderer::StateSetLightAmbientColour(unsigned int) {}
void Renderer::StateSetLightMaterialFromVertex() {}

// ---- memory for one frame

static unsigned char s_frameMem[48 * 1024] __attribute__((aligned(16)));
static int s_frameUsed;
static unsigned int s_frameUsedFor;
void* Renderer::FrameAlloc(int bytes) {
    if (s_frameUsedFor != s_frame) { s_frameUsedFor = s_frame; s_frameUsed = 0; }
    bytes = (bytes + 15) & ~15;
    if (s_frameUsed + bytes > (int)sizeof s_frameMem) return 0;
    void* p = s_frameMem + s_frameUsed;
    s_frameUsed += bytes;
    return p;
}
void* Renderer::FrameCopy(const void* src, int bytes) { void* p = FrameAlloc(bytes); if (p) memcpy(p, src, bytes); return p; }
unsigned int Renderer::FrameId() { return s_frame; }
void Renderer::DeferFree(void* p) { free(p); }

// ---- drawing

static inline int rgb15(unsigned int c) { return (c >> 3 & 31) | (c >> 11 & 31) << 5 | (c >> 19 & 31) << 10; }
static inline int scaled15(unsigned int c, int k) {
    return ((c & 255) * k >> 11) | ((c >> 8 & 255) * k >> 11) << 5 | ((c >> 16 & 255) * k >> 11) << 10;
}

static bool setPoly(unsigned int colour, bool lit) {
    const int alpha = s_blend || s_bound == s_shadowSkin ? (int)(colour >> 27) : 31;
    if (!alpha) return false;
    unsigned int f = POLY_ALPHA(alpha) | POLY_ID(alpha < 31 ? 40 : 1) | POLY_FOG;
    if (lit) f |= POLY_FORMAT_LIGHT2 | POLY_FORMAT_LIGHT3;
    if (!s_cull && !lit) f |= POLY_CULL_NONE;
    else f |= (s_ccw != s_flip[s_depth]) ? POLY_CULL_BACK : POLY_CULL_FRONT;
    if (s_func == Renderer::TEXFUNC_ADD) f |= 1 << 14;   // drawn again over itself
    GFX_POLY_FORMAT = f;
    return true;
}

void ndsSendList(const unsigned int* words, int count) {
    while ((DMA_CR(0) | DMA_CR(1) | DMA_CR(2) | DMA_CR(3)) & DMA_BUSY) {}
    DMA_SRC(0) = (u32)words;
    DMA_DEST(0) = (u32)&GFX_FIFO;
    DMA_CR(0) = DMA_FIFO | count;
    while (DMA_CR(0) & DMA_BUSY) {}
}

// A box of a model never changes: six quads with normals, ready to send.
enum { BOX_LISTS = 512, BOX_WORDS = 6 * 17 };
struct alignas(32) BoxList { const MobVertex* at; float first[5], last[5]; short w, h; alignas(32) unsigned int words[BOX_WORDS]; };
static BoxList* s_boxes;

static const BoxList* boxList(const MobVertex* v, int w, int h) {
    if (!s_boxes) {
        s_boxes = (BoxList*)memalign(32, sizeof(BoxList) * BOX_LISTS);
        if (!s_boxes) return 0;
        memset((void*)s_boxes, 0, sizeof(BoxList) * BOX_LISTS);
    }
    BoxList& b = s_boxes[((unsigned int)(size_t)v / 4 * 2654435761u) >> 23];
    const float first[5] = { v[0].x, v[0].y, v[0].z, v[0].u, v[0].v }, last[5] = { v[32].x, v[32].y, v[32].z, v[32].u, v[32].v };
    if (b.at == v && b.w == w && b.h == h && !memcmp(b.first, first, sizeof first) && !memcmp(b.last, last, sizeof last)) return &b;
    b.at = v; b.w = (short)w; b.h = (short)h;
    memcpy(b.first, first, sizeof first); memcpy(b.last, last, sizeof last);
    unsigned int* p = b.words;
    for (int f = 0; f < 6; f++, v += 6) {
        // Which way round the corners go, seen from where the normal points.
        const float ax = v[1].x - v[0].x, ay = v[1].y - v[0].y, az = v[1].z - v[0].z;
        const float bx = v[2].x - v[0].x, by = v[2].y - v[0].y, bz = v[2].z - v[0].z;
        const float around = (ay * bz - az * by) * v[0].nx + (az * bx - ax * bz) * v[0].ny + (ax * by - ay * bx) * v[0].nz;
        static const unsigned char fwd[4] = { 0, 1, 2, 4 }, rev[4] = { 0, 4, 2, 1 };
        const unsigned char* o = around < 0 ? rev : fwd;
        unsigned int tex[4], xy[4], z[4];
        for (int k = 0; k < 4; k++) {
            const MobVertex& c = v[o[k]];
            tex[k] = TEXTURE_PACK((int)(c.u * w * 16.0f + 0.5f), (int)(c.v * h * 16.0f + 0.5f));
            xy[k] = VERTEX_PACK((int)(c.x * 512.0f), (int)(c.y * 512.0f));
            z[k] = (int)(c.z * 512.0f) & 0xFFFF;
        }
        const int nx = v[0].nx * 4, ny = v[0].ny * 4, nz = v[0].nz * 4;
        *p++ = FIFO_COMMAND_PACK(FIFO_NORMAL, FIFO_TEX_COORD, FIFO_VERTEX16, FIFO_TEX_COORD);
        *p++ = (nx & 1023) | (ny & 1023) << 10 | (nz & 1023) << 20;
        *p++ = tex[0]; *p++ = xy[0]; *p++ = z[0]; *p++ = tex[1];
        *p++ = FIFO_COMMAND_PACK(FIFO_VERTEX16, FIFO_TEX_COORD, FIFO_VERTEX16, FIFO_TEX_COORD);
        *p++ = xy[1]; *p++ = z[1]; *p++ = tex[2]; *p++ = xy[2]; *p++ = z[2]; *p++ = tex[3];
        *p++ = FIFO_COMMAND_PACK(FIFO_VERTEX16, FIFO_NOP, FIFO_NOP, FIFO_NOP);
        *p++ = xy[3]; *p++ = z[3];
    }
    while (p < b.words + BOX_WORDS) *p++ = 0;
    DC_FlushRange(b.words, sizeof b.words);
    return &b;
}

struct UvMap { float ou, ov, su, sv; };
static bool bindForQuad(float mu, float mv, UvMap* m) {
    if (s_bound >= 0) return true;
    if (s_bound == BOUND_TERRAIN) {
        const int col = (int)(mu * 16.0f) & 15, row = (int)(mv * 16.0f) & 15;
        GFX_TEX_FORMAT = ndsTileTex(row * 16 + col);
        GFX_PAL_FORMAT = ndsTilePal(row * 16 + col);
        *m = { col / 16.0f, row / 16.0f, 256.0f * 16.0f, 256.0f * 16.0f };
        return true;
    }
    const int col = (int)(mu * 32.0f) & 31, row = (int)(mv * 32.0f) & 31;
    *m = { col / 32.0f, row / 32.0f, 512.0f * 16.0f, 512.0f * 16.0f };
    return ndsIconBind(col * 16, row * 16, 16);
}

static void drawVerts(int prim, int count, const unsigned char* data, unsigned int fmt, unsigned int mul) {
    const bool hasUv = (fmt & 3) == 3, hasCol = (fmt & 28) == 28, hasN = (fmt & 96) == 32;
    const int colAt = hasUv ? 8 : 0, nAt = colAt + (hasCol ? 4 : 0), posAt = nAt + (hasN ? 4 : 0), stride = posAt + 12;
    const bool textured = hasUv && s_textured && s_bound != BOUND_NONE && s_func != Renderer::TEXFUNC_ADD;
    const unsigned int base = s_func == Renderer::TEXFUNC_BLEND ? s_env | 0xFF000000u : s_colour;

    auto pos = [&](int i) { return (const float*)(data + i * stride + posAt); };
    auto uv  = [&](int i) { return (const float*)(data + i * stride); };
    auto col = [&](int i) {
        const unsigned int c = hasCol ? *(const unsigned int*)(data + i * stride + colAt) : base;
        return mul == 0xFFFFFFFFu ? c : mulColor(c, mul);
    };

    if (prim == Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST && count == 36 && hasN && !hasCol && hasUv && (s_bound >= 0 || !textured)) {
        const BoxList* b = boxList((const MobVertex*)data, s_bound >= 0 ? kNdsSkins[s_bound].w : 64, s_bound >= 0 ? kNdsSkins[s_bound].h : 32);
        if (!b || !setPoly(base, s_lit)) return;
        GFX_TEX_FORMAT = textured ? s_skinTex[s_bound] : 0;
        if (textured) GFX_PAL_FORMAT = s_skinPal[s_bound];
        glPushMatrix();
        glScalef32(8 << 12, 8 << 12, 8 << 12);
        GFX_BEGIN = GL_QUADS;
        // Without a light a normal would still give black: unlit boxes glow in their own colour.
        if (s_lit) { GFX_DIFFUSE_AMBIENT = scaled15(base, 154) | scaled15(base, 51) << 16; GFX_SPECULAR_EMISSION = 0; }
        else       { GFX_DIFFUSE_AMBIENT = 0; GFX_SPECULAR_EMISSION = (unsigned int)rgb15(base) << 16; }
        ndsSendList(b->words, BOX_WORDS);
        glPopMatrix(1);
        return;
    }

    // Anything else, corner by corner around its first one, as a DS coordinate only reaches 8.
    const float* o = pos(0);
    float reach = 0.0f;
    for (int i = 1; i < count; i++) for (int k = 0; k < 3; k++) { const float d = fabsf(pos(i)[k] - o[k]); if (d > reach) reach = d; }
    int sh = 0;
    while (reach > 7.9f && sh < 6) { reach *= 0.5f; sh++; }
    const float unit = 4096.0f / (1 << sh);
    glPushMatrix();
    glTranslatef32(fix(o[0]), fix(o[1]), fix(o[2]));
    if (sh) glScalef32(4096 << sh, 4096 << sh, 4096 << sh);

    UvMap m = { 0, 0, 0, 0 };
    if (!textured) GFX_TEX_FORMAT = 0;
    else if (s_bound >= 0) {
        GFX_TEX_FORMAT = s_skinTex[s_bound];
        GFX_PAL_FORMAT = s_skinPal[s_bound];
        m.su = kNdsSkins[s_bound].w * 16.0f; m.sv = kNdsSkins[s_bound].h * 16.0f;
    }
    auto put = [&](int i) {
        const float* p = pos(i);
        GFX_COLOR = rgb15(col(i));
        if (textured) GFX_TEX_COORD = TEXTURE_PACK((int)((uv(i)[0] - m.ou) * m.su + 0.5f), (int)((uv(i)[1] - m.ov) * m.sv + 0.5f));
        GFX_VERTEX16 = VERTEX_PACK((int)((p[0] - o[0]) * unit), (int)((p[1] - o[1]) * unit));
        GFX_VERTEX16 = (int)((p[2] - o[2]) * unit) & 0xFFFF;
    };
    auto shape = [&](int a, int b, int c, int d) {
        if (!setPoly(col(a), false)) return;
        if (textured && !bindForQuad((uv(a)[0] + uv(c)[0]) * 0.5f, (uv(a)[1] + uv(c)[1]) * 0.5f, &m)) return;
        GFX_BEGIN = d >= 0 ? GL_QUADS : GL_TRIANGLES;
        put(a); put(b); put(c);
        if (d >= 0) put(d);
    };
    auto same = [&](int a, int b) { return !memcmp(pos(a), pos(b), 12); };
    switch (prim) {
        case Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST:
            for (int i = 0; i + 3 <= count; ) {
                if (i + 6 <= count && same(i + 2, i + 3) && same(i, i + 5)) { shape(i, i + 1, i + 2, i + 4); i += 6; }
                else if (i + 6 <= count && same(i, i + 3) && same(i + 2, i + 4)) { shape(i, i + 1, i + 2, i + 5); i += 6; }
                else { shape(i, i + 1, i + 2, -1); i += 3; }
            }
            break;
        case Renderer::PRIMITIVE_TYPE_TRIANGLE_STRIP:
            for (int i = 0; i + 3 <= count; i++) { if (i & 1) shape(i + 1, i, i + 2, -1); else shape(i, i + 1, i + 2, -1); }
            break;
        case Renderer::PRIMITIVE_TYPE_TRIANGLE_FAN:
            for (int i = 1; i + 2 <= count; i++) shape(0, i, i + 1, -1);
            break;
        case Renderer::PRIMITIVE_TYPE_LINE_LIST:
            for (int i = 0; i + 2 <= count; i += 2) shape(i, i + 1, i + 1, -1);
            break;
        case Renderer::PRIMITIVE_TYPE_LINE_STRIP:
            for (int i = 0; i + 2 <= count; i++) shape(i, i + 1, i + 1, -1);
            break;
        default: break;
    }
    glPopMatrix(1);
}

void Renderer::DrawVertices(ePrimitiveType prim, int count, const void* data, eVertexType t) {
    if (count > 1) drawVerts(prim, count, (const unsigned char*)data, t, 0xFFFFFFFFu);
}
void Renderer::DrawVerticesNoKick(ePrimitiveType prim, int count, const void* data, eVertexType t) { DrawVertices(prim, count, data, t); }

void meshDrawLit(const ChunkVertex* v, int n, bool) {
    g_renderer.DrawVertices(Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST, n, v, Renderer::VERTEX_TYPE_PCT);
}
void nearPatchSplitParams(float* minEdge, float* safePerEdge) { *minEdge = 0.0f; *safePerEdge = -1.5f; }

// ---- items

bool itemIsFlat2D(short id) { return id >= 256 || id <= 0 || !tileCanRenderAsBlock(Tile::tiles[id]->shape); }
int  itemAnimFrame(short, const Player*) { return 0; }
const Texture* itemHandMapBg(void) { return 0; }
float handFov() { return 70.0f; }
Minimap::Minimap(bool) {}
Minimap::~Minimap() {}
void Minimap::render(Player*, MapItemSavedData*, int, unsigned int) {}
void mobDrawWornGear(ItemInstance* const*, const float* const*, unsigned int, float, float, bool) {}
void TripodCameraRenderer::render(Entity*, float, float, float, float, float) {}

const Texture* itemFlatIconUV(short id, short data, float* u0, float* v0, float* u1, float* v1, unsigned int* tint) {
    if (tint) *tint = 0xFFFFFFFFu;
    int x, y, size;
    unsigned int c;
    if (ndsItemIcon(id, data, &x, &y, &size, &c) && size == 16) {
        if (tint) *tint = c;
        *u0 = x / 512.0f; *v0 = y / 512.0f; *u1 = (x + 16) / 512.0f; *v1 = (y + 16) / 512.0f;
        return &g_guiBlocks;
    }
    if (id >= 256) return 0;
    int col, row;
    tileForBlock((unsigned char)id, (unsigned char)data, F_LEFT, &col, &row, &c);
    if (tint) *tint = c;
    *u0 = col / 16.0f; *v0 = row / 16.0f; *u1 = (col + 1) / 16.0f; *v1 = (row + 1) / 16.0f;
    return &g_terrain;
}

void ItemModelRenderer::drawMesh(ChunkVertex* m, int n, unsigned int brCol, const Texture* tex, bool) {
    textureBind(tex);
    drawVerts(Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST, n, (const unsigned char*)m, Renderer::VERTEX_TYPE_PCT, brCol);
}

void ItemModelRenderer::applyFlatPreTransform() {
    g_renderer.MatrixTranslate(0.0f, -0.3f, 0.0f);
    g_renderer.MatrixScale(1.5f, 1.5f, 1.5f);
    g_renderer.MatrixRotateY(50.0f * 3.14159265f / 180.0f);
    g_renderer.MatrixRotateZ(335.0f * 3.14159265f / 180.0f);
    g_renderer.MatrixTranslate(-15.0f / 16.0f, -1.0f / 16.0f, 0.0f);
}

bool ItemModelRenderer::build(short id, short data, int stage, int color, bool) {
    m_id = id; m_data = data; m_color = color;
    m_flat = stage != AS_BLOCK && itemIsFlat2D(id);
    return id > 0 && (id >= 256 || Tile::tiles[id]);
}
bool ItemModelRenderer::buildShared(short id, short data, unsigned int brCol, int color, bool foil) {
    m_fallbackCol = brCol;
    return build(id, data, -1, color, foil);
}
void ItemModelRenderer::drawShared(bool noMip) { draw(m_fallbackCol, noMip); }

void ItemModelRenderer::draw(unsigned int light, bool, bool, const float*) {
    if (m_flat) {
        float u0, v0, u1, v1;
        unsigned int tint;
        const Texture* tex = itemFlatIconUV(m_id, m_data, &u0, &v0, &u1, &v1, &tint);
        if (!tex) return;
        ItemLayers l;
        const int n = itemLayers(m_id, m_data, &l, m_color) ? 2 : 1;
        const bool cull = s_cull;
        s_cull = false;
        textureBind(tex);
        for (int k = 0; k < n; k++) {
            if (n == 2) {
                float x, y;
                flatIconCell(l.icon[k], &x, &y);
                u0 = x / 512.0f; v0 = y / 512.0f; u1 = (x + 16) / 512.0f; v1 = (y + 16) / 512.0f;
                tint = l.abgr[k];
            }
            const unsigned int c = mulColor(light, tint) | 0xFF000000u;
            const float z = -0.03f + k * 0.01f;
            // The sheet's items lean the other way from the model's x.
            const ChunkVertex q[6] = { { u1, v1, c, 0, 0, z }, { u0, v1, c, 1, 0, z }, { u0, v0, c, 1, 1, z },
                                       { u0, v0, c, 1, 1, z }, { u1, v0, c, 0, 1, z }, { u1, v1, c, 0, 0, z } };
            drawVerts(Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST, 6, (const unsigned char*)q, Renderer::VERTEX_TYPE_PCT, 0xFFFFFFFFu);
        }
        s_cull = cull;
        return;
    }
    // A block, at the height of 150 the callers allow for.
    ChunkVertex q[36];
    static const float shade[6] = { 0.62f, 0.62f, 0.5f, 1.0f, 0.8f, 0.8f };
    for (int f = 0; f < 6; f++) {
        int col, row;
        unsigned int tint;
        tileForBlock((unsigned char)m_id, (unsigned char)m_data, f, &col, &row, &tint);
        const int g = (int)(shade[f] * 255.0f);
        const unsigned int c = mulColor(mulColor(light, tint), 0xFF000000u | g << 16 | g << 8 | g) | 0xFF000000u;
        const int n = f >> 1, a = (n + 1) % 3, b = (n + 2) % 3;
        const bool pos = f & 1;
        ChunkVertex v[4];
        for (int k = 0; k < 4; k++) {
            const int corner = pos ? k : 3 - k;
            int p[3];
            p[n] = pos; p[a] = corner == 1 || corner == 2; p[b] = corner >= 2;
            const int s = n == 0 ? p[2] : p[0], r = n == 1 ? p[2] : 1 - p[1];
            v[k] = { (col + s) / 16.0f, (row + r) / 16.0f, c, (float)p[0], 150.0f + p[1], (float)p[2] };
        }
        ChunkVertex* o = &q[f * 6];
        o[0] = v[0]; o[1] = v[1]; o[2] = v[2]; o[3] = v[2]; o[4] = v[3]; o[5] = v[0];
    }
    textureBind(&g_terrain);
    drawVerts(Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST, 36, (const unsigned char*)q, Renderer::VERTEX_TYPE_PCT, 0xFFFFFFFFu);
}

void ItemRenderer::render(Entity* entity, float x, float y, float z, float, float a) {
    ItemEntity* ie = (ItemEntity*)entity;
    const ItemInstance& it = ie->item;
    if (it.isNull()) return;
    const float age = ie->age + a, bob = sinf(age / 10.0f + ie->bobOffs) * 0.1f + 0.1f;
    const unsigned int light = lightColorAt(&g_world, Mth::floor(x), Mth::floor(y), Mth::floor(z));
    static ItemModelRenderer model;
    if (!model.buildShared(it.id, it.data, light, it.customColor)) return;
    const int n = it.count > 5 ? 3 : it.count > 1 ? 2 : 1;
    g_renderer.MatrixMode(Renderer::MATRIX_MODE_MODEL);
    g_renderer.MatrixPush();
    g_renderer.MatrixSetIdentity();
    g_renderer.MatrixTranslate(x - g_relBaseX, y + bob - g_relBaseY, z - g_relBaseZ);
    if (model.isFlat()) { g_renderer.MatrixRotateY(atan2f(g_relBaseX - x, g_relBaseZ - z)); g_renderer.MatrixScale(0.5f, 0.5f, 0.5f); }
    else                { g_renderer.MatrixRotateY(age / 20.0f + ie->bobOffs);              g_renderer.MatrixScale(0.25f, 0.25f, 0.25f); }
    Random rnd(187);
    for (int i = 0; i < n; i++) {
        g_renderer.MatrixPush();
        if (i) {
            const float ox = rnd.nextFloat() * 0.8f - 0.4f, oy = rnd.nextFloat() * 0.6f - 0.3f, oz = rnd.nextFloat() * 0.8f - 0.4f;
            g_renderer.MatrixTranslate(ox, oy, oz);
        }
        if (model.isFlat()) g_renderer.MatrixTranslate(-0.5f, -0.25f, 0.0f);
        else                g_renderer.MatrixTranslate(-0.5f, -150.5f, -0.5f);
        model.drawShared(true);
        g_renderer.MatrixPop();
    }
    g_renderer.MatrixPop();
}
