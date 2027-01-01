// The upper screen: what to mesh, what to draw, and the light it is drawn in.
#include "platform/nds/nds_game.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "client/gamemode/gamemode.h"
#include "client/renderer/entity/humanoid_renderer.h"
#include "client/renderer/entity/entity_render_dispatcher.h"
#include "client/renderer/entity/mob_model.h"
#include "client/renderer/item_hand.h"
#include "client/renderer/item_model.h"
#include "client/renderer/level/cave_cull.h"
#include "client/renderer/render.h"
#include "platform/sys.h"
#include "render/nds/chunk_mesh_nds.h"
#include "render/render_manager.h"
#include "world/entity/local_player.h"
#include "world/inventory/inventory.h"
#include "world/level/level.h"
#include "world/level/tile/tile.h"
#include "world/level/weather.h"
#include "world/level/world.h"

extern World g_world;
extern Level g_level;

NdsView g_ndsView;
int g_ndsViewChunks = 2, g_ndsPolys = 0, g_ndsSections = 0;

float g_relBaseX, g_relBaseY, g_relBaseZ;
float g_camX, g_camY, g_camZ, g_camYawNow, g_camPitchNow, g_nearZPlane = 0.08f, g_worldFov = 70.0f;
float g_skyDarkenF = 0.0f;
int   g_thirdPerson = 0;

static const float RAD = 3.14159265f / 180.0f;
static inline int fix(float v) { return (int)(v * 4096.0f + (v < 0 ? -0.5f : 0.5f)); }

// ---- light

static void skyTerm(float out[3]) {
    const float lo = g_brightRamp[0], top = g_brightRamp[15];
    float lvl = 15.0f - g_skyDarkenF;
    if (lvl < 0.0f) lvl = 0.0f;
    const int l0 = (int)lvl, l1 = l0 < 15 ? l0 + 1 : 15;
    const float ramp = g_brightRamp[l0] + (g_brightRamp[l1] - g_brightRamp[l0]) * (lvl - l0);
    const float dim = g_world.lightningBoltTime > 0 ? 1.0f : top > lo ? (ramp - lo) / (top - lo) : 1.0f;
    const float day = 0.15f + 0.85f * dim;   // the DSi's screen is dark: more moonlight than elsewhere
    const float k = (1.0f - g_skyDarkenF / 11.0f) * 0.65f + 0.35f, m = 1.0f / (0.886f * k + 0.114f);
    const float rg = day * k * m, b = day * m;
    out[0] = out[1] = rg > 1.0f ? 1.0f : rg;
    out[2] = b > 1.0f ? 1.0f : b;
}

unsigned int lightKeyRGB(int key, float floorMin) {
    if (key == LIGHT_KEY_LIT) return g_brightColor[15];
    if (g_nightVision) return 0xFFFFFFFFu;
    static float sky[3];
    static float of = -1.0f;
    static int flash = -1;
    if (of != g_skyDarkenF || flash != g_world.lightningBoltTime) { of = g_skyDarkenF; flash = g_world.lightningBoltTime; skyTerm(sky); }
    const float lo = g_brightRamp[0], s = g_brightRamp[key >> 4] - lo, bl = g_blockRamp[key & 15] - lo;
    unsigned int c = 0xFF000000u;
    for (int i = 0; i < 3; i++) {
        float v = lo + s * sky[i] + bl;
        v = v < floorMin ? floorMin : v > 1.0f ? 1.0f : v;
        c |= (unsigned int)(v * 255.0f + 0.5f) << (8 * i);
    }
    return c;
}

static inline int c31(float v) { const int i = (int)(v * 31.0f + 0.5f); return i < 0 ? 0 : i > 31 ? 31 : i; }

// With the vector matrix at identity: a normal's x counts for the sky, its z for lamps and lava.
static void terrainLights() {
    float s[3];
    skyTerm(s);
    if (g_nightVision) s[0] = s[1] = s[2] = 1.0f;
    GFX_LIGHT_VECTOR = 0u << 30 | 0x200;
    GFX_LIGHT_COLOR  = 0u << 30 | RGB15(c31(s[0]), c31(s[1]), c31(s[2]));
    GFX_LIGHT_VECTOR = 1u << 30 | 0x200u << 20;
    GFX_LIGHT_COLOR  = 1u << 30 | RGB15(31, 29, 24);
    const int lo = g_nightVision ? 20 : 3;
    GFX_SPECULAR_EMISSION = (unsigned int)RGB15(lo, lo, lo) << 16;
}

// ---- sky

static unsigned int s_sky = 0xFFFFD8C0u;
static float s_dayAngle;

static void skyColours(float a) {
    s_dayAngle = worldTimeOfDay(g_world.dayTime, a) * 2.0f * 3.14159265f;
    float f = cosf(s_dayAngle) * 2.0f + 0.5f;
    f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
    float c[3] = { 192 * (f * 0.94f + 0.06f), 216 * (f * 0.94f + 0.06f), 255 * (f * 0.91f + 0.09f) };
    // The glow of sunrise and sunset.
    const float low = cosf(s_dayAngle);
    if (low > -0.4f && low < 0.4f) {
        const float w = (1.0f - fabsf(low) / 0.4f) * 0.45f;
        c[0] += (232 - c[0]) * w; c[1] += (138 - c[1]) * w; c[2] += (84 - c[2]) * w;
    }
    const float rain = weatherRainLevel(&g_world, a);
    if (rain > 0.0f) {
        const float grey = (c[0] * 0.3f + c[1] * 0.59f + c[2] * 0.11f) * 0.6f;
        for (float& v : c) v = (v + (grey - v) * rain * 0.75f) * (1.0f - rain * 0.4f);
    }
    s_sky = 0xFF000000u | (int)c[2] << 16 | (int)c[1] << 8 | (int)c[0];
}

// Our own sun and moon: plain squares far out, and a few stars.
static void drawSky(int farBlocks) {
    const int at = farBlocks * 4096 / 4 * 9 / 10;
    GFX_TEX_FORMAT = 0;
    glPushMatrix();
    glRotateYi(-8192);
    glRotateXi((int)(s_dayAngle * (32768.0f / 6.2831853f)));
    glScalef32(at, at, at);
    const float day = cosf(s_dayAngle);
    auto disc = [&](int y, int r, int color, int alpha) {
        GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_CULL_NONE | POLY_ID(61);
        GFX_BEGIN = GL_QUADS;
        GFX_COLOR = color;
        glVertex3v16(-r, y, -r); glVertex3v16(r, y, -r); glVertex3v16(r, y, r); glVertex3v16(-r, y, r);
    };
    if (day > -0.3f) { disc(4000, 560, RGB15(31, 27, 14), 31); disc(3990, 420, RGB15(31, 31, 24), 31); }
    if (day < 0.3f) {
        disc(-4000, 330, RGB15(24, 25, 29), 31);
        if (day < -0.1f) {
            GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(61);
            GFX_BEGIN = GL_QUADS;
            GFX_COLOR = RGB15(22, 23, 27);
            unsigned int r = 77;
            for (int i = 0; i < 24; i++) {
                r = r * 1103515245u + 12345u; const int x = (int)(r >> 16 & 4095) * 2 - 4096;
                r = r * 1103515245u + 12345u; const int z = (int)(r >> 16 & 4095) * 2 - 4096;
                const int y = -2900;
                glVertex3v16(x, y, z); glVertex3v16(x + 22, y, z); glVertex3v16(x + 22, y, z + 22); glVertex3v16(x, y, z + 22);
            }
        }
    }
    glPopMatrix(1);
}

// ---- what is in sight

static int s_rot[3][3];                            // the view's axes, 4.12
static int s_order[(2 * CAVE_R + 1) * (2 * CAVE_R + 1)], s_orderN, s_orderR = -1;
static unsigned char s_seen[CAVE_W][CAVE_W];
static int s_eyeX, s_eyeY, s_eyeZ;                 // in 1/16 blocks
static int s_ccx, s_ccz;

static void makeOrder(int r) {
    if (s_orderR == r) return;
    s_orderR = r; s_orderN = 0;
    for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) s_order[s_orderN++] = (dx + CAVE_R) << 8 | (dz + CAVE_R);
    for (int i = 1; i < s_orderN; i++)
        for (int j = i; j > 0; j--) {
            auto far = [](int k) { const int x = (k >> 8) - CAVE_R, z = (k & 255) - CAVE_R; return x * x + z * z; };
            if (far(s_order[j - 1]) <= far(s_order[j])) break;
            const int t = s_order[j]; s_order[j] = s_order[j - 1]; s_order[j - 1] = t;
        }
}

// A ball in 1/16 blocks from the eye against the sides of the picture (70 by 86 degrees).
static bool ballInView(int x, int y, int z, int r) {
    const int vz = -((s_rot[2][0] * x + s_rot[2][1] * y + s_rot[2][2] * z) >> 12);
    if (vz < -r) return false;
    int vx = (s_rot[0][0] * x + s_rot[0][1] * y + s_rot[0][2] * z) >> 12;
    int vy = (s_rot[1][0] * x + s_rot[1][1] * y + s_rot[1][2] * z) >> 12;
    if (vx < 0) vx = -vx;
    if (vy < 0) vy = -vy;
    return ((vx * 2994 - vz * 2795) >> 12) < r && ((vy * 3355 - vz * 2349) >> 12) < r;
}

static inline bool sectionInView(int cx, int si, int cz) {
    return ballInView(cx * 256 + 128 - s_eyeX, si * 256 + 128 - s_eyeY, cz * 256 + 128 - s_eyeZ, 222);
}

bool boxInFrustum(float x0, float y0, float z0, float x1, float y1, float z1) {
    const float dx = x1 - x0, dy = y1 - y0, dz = z1 - z0;
    return ballInView((int)((x0 + x1) * 8.0f) - s_eyeX, (int)((y0 + y1) * 8.0f) - s_eyeY, (int)((z0 + z1) * 8.0f) - s_eyeZ,
                      (int)((dx + dy + dz) * 6.0f));
}
bool worldColumnDrawn(const World* w, float x, float z) {
    const int dx = ((int)floorf(x) >> 4) - s_ccx, dz = ((int)floorf(z) >> 4) - s_ccz;
    return dx >= -g_ndsViewChunks && dx <= g_ndsViewChunks && dz >= -g_ndsViewChunks && dz <= g_ndsViewChunks &&
           worldChunkReady(w, s_ccx + dx, s_ccz + dz);
}

void ndsViewReset() {
    memset(s_seen, 255, sizeof s_seen);
    g_ndsMeshFails = 0;
}

static void findView(float a) {
    LocalPlayer* p = g_level.player;
    NdsView& v = g_ndsView;
    // xo, not xOld: the player never moves that one, and the view would jump back to the start.
    v.x = p->xo + (p->x - p->xo) * a;
    v.y = p->yo + (p->y - p->yo) * a;
    v.z = p->zo + (p->z - p->zo) * a;
    if (p->isSneaking()) v.y -= 0.12f;
    v.yaw = p->yRot; v.pitch = p->xRot;
    v.fx = fix(v.x); v.fy = fix(v.y); v.fz = fix(v.z);
    g_camX = g_relBaseX = v.x; g_camY = g_relBaseY = v.y; g_camZ = g_relBaseZ = v.z;
    g_camYawNow = v.yaw; g_camPitchNow = v.pitch;
    s_eyeX = v.fx >> 8; s_eyeY = v.fy >> 8; s_eyeZ = v.fz >> 8;
    s_ccx = v.fx >> 16; s_ccz = v.fz >> 16;
    const float cy = cosf(v.yaw * RAD), sy = sinf(v.yaw * RAD), cp = cosf(v.pitch * RAD), sp = sinf(v.pitch * RAD);
    const float m[3][3] = { { -cy, 0, -sy }, { sy * sp, cp, -cy * sp }, { cp * sy, -sp, -cp * cy } };
    for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) s_rot[i][k] = fix(m[i][k]);

    makeOrder(g_ndsViewChunks);
    int sy0 = v.fy >> 16;
    sy0 = sy0 < 0 ? 0 : sy0 > 7 ? 7 : sy0;
    caveWalk(s_seen, g_ndsViewChunks, sy0, [](int dx, int dz, int sec) -> const unsigned char* {
        const int cx = s_ccx + dx, cz = s_ccz + dz;
        if (!worldChunkReady(&g_world, cx, cz)) return 0;
        return ndsSection(worldSlotIndex(&g_world, cx, cz), sec)->sees;
    });
}

// ---- meshing, nearest first and what is on screen before the rest

int ndsMeshSome(unsigned int budgetUs) {
    const unsigned int t0 = sysTimeUs();
    int sy0 = g_ndsView.fy >> 16;
    sy0 = sy0 < 0 ? 0 : sy0 > 7 ? 7 : sy0;
    makeOrder(g_ndsViewChunks);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s_orderN; i++) {
            const int ix = s_order[i] >> 8, iz = s_order[i] & 255, cx = s_ccx + ix - CAVE_R, cz = s_ccz + iz - CAVE_R;
            if (!s_seen[ix][iz] || !worldChunkSettled(&g_world, cx, cz)) continue;
            const int slot = worldSlotIndex(&g_world, cx, cz);
            ChunkMesh* c = &g_world.chunks[slot];
            int meshable = -1;
            for (int k = 0; k < 2 * N_SECTIONS; k++) {
                const int si = sy0 + (k & 1 ? -(k + 1) / 2 : k / 2);
                if (si < 0 || si >= N_SECTIONS || !c->sec[si].dirty || !(s_seen[ix][iz] >> si & 1)) continue;
                if (!pass && !sectionInView(cx, si, cz)) continue;
                if (meshable < 0) meshable = !worldSlotBusy(&g_world.slots[slot]) && worldChunkMeshable(&g_world, cx, cz);
                if (!meshable) break;
                if (sysTimeUs() - t0 >= budgetUs) return 1;
                c->sec[si].dirty = false;
                ndsMeshBuild(&g_world, cx, si, cz, ndsSection(slot, si));
            }
        }
    return 0;
}

// ---- the block aimed at

static void lineBox(const float b[6], float ox, float oy, float oz) {
    const float g = 0.004f;
    int p[2][3] = { { fix((b[0] + ox - g) * 0.25f), fix((b[1] + oy - g) * 0.25f), fix((b[2] + oz - g) * 0.25f) },
                    { fix((b[3] + ox + g) * 0.25f), fix((b[4] + oy + g) * 0.25f), fix((b[5] + oz + g) * 0.25f) } };
    GFX_TEX_FORMAT = 0;
    GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(3);
    GFX_BEGIN = GL_TRIANGLES;
    GFX_COLOR = RGB15(2, 2, 3);
    auto v = [&](int c) { glVertex3v16(p[c & 1][0], p[c >> 1 & 1][1], p[c >> 2 & 1][2]); };
    for (int axis = 0; axis < 3; axis++)
        for (int c = 0; c < 8; c++)
            if (!(c >> axis & 1)) { v(c); v(c | 1 << axis); v(c | 1 << axis); }
}

static void crackBox(const float b[6], float ox, float oy, float oz, int stage) {
    const float g = 0.008f;
    const int lo[3] = { fix((b[0] + ox - g) * 0.25f), fix((b[1] + oy - g) * 0.25f), fix((b[2] + oz - g) * 0.25f) };
    const int hi[3] = { fix((b[3] + ox + g) * 0.25f), fix((b[4] + oy + g) * 0.25f), fix((b[5] + oz + g) * 0.25f) };
    GFX_TEX_FORMAT = ndsTileTex(240 + stage);
    GFX_PAL_FORMAT = ndsTilePal(240 + stage);
    GFX_POLY_FORMAT = POLY_ALPHA(22) | POLY_CULL_BACK | POLY_ID(4);
    GFX_COLOR = RGB15(31, 31, 31);
    GFX_BEGIN = GL_QUADS;
    for (int f = 0; f < 6; f++) {
        const int n = f >> 1, a = (n + 1) % 3, c = (n + 2) % 3;
        for (int k = 0; k < 4; k++) {
            const int corner = f & 1 ? k : 3 - k;
            const bool pa = corner == 1 || corner == 2, pc = corner >= 2;
            int p[3];
            p[n] = f & 1 ? hi[n] : lo[n]; p[a] = pa ? hi[a] : lo[a]; p[c] = pc ? hi[c] : lo[c];
            GFX_TEX_COORD = TEXTURE_PACK(pa ? 256 : 0, pc ? 256 : 0);
            glVertex3v16(p[0], p[1], p[2]);
        }
    }
}

static void drawAim() {
    LocalPlayer* p = g_level.player;
    const BlockHit h = worldPick(&g_world, p->x, p->y, p->z, p->yRot, p->xRot, 5.0f);
    if (!h.hit) return;
    float boxes[TILE_MAX_BOXES][6];
    const int n = worldSelectionBoxes(&g_world, h.x, h.y, h.z, boxes);
    for (int i = 0; i < n; i++) {
        const float ox = -g_relBaseX, oy = -g_relBaseY, oz = -g_relBaseZ;
        lineBox(boxes[i], ox, oy, oz);
        if (g_mining.active && g_mining.x == h.x && g_mining.y == h.y && g_mining.z == h.z && g_mining.progress > 0.0f) {
            int st = (int)(g_mining.progress * 10.0f);
            crackBox(boxes[i], ox, oy, oz, st > 9 ? 9 : st);
        }
    }
}

// ---- the hand, in front of everything

static void drawHand(float a) {
    LocalPlayer* p = g_level.player;
    const float atk = g_oAttackAnim + (g_attackAnim - g_oAttackAnim) * (g_attackAnim < g_oAttackAnim ? 0.0f : a);
    const float sw = sinf(atk * 3.14159265f), sq = sinf(sqrtf(atk) * 3.14159265f);
    static float walkO, walk;
    const float w = p->walkDistO + (p->walkDist - p->walkDistO) * a, moved = fabsf(w - walkO);
    walkO = w;
    walk += ((moved > 0.0005f ? 1.0f : 0.0f) - walk) * 0.15f;
    const float bx = sinf(w * 3.14159265f) * 0.03f * walk, by = fabsf(cosf(w * 3.14159265f)) * 0.03f * walk;

    const unsigned int light = lightColorAt(&g_world, (int)floorf(p->x), (int)floorf(p->y), (int)floorf(p->z));
    const ItemInstance* it = p->inventory->getSelected();
    Renderer& r = g_renderer;
    r.MatrixPush();
    // Small and close, so that it never sinks into a wall.
    r.MatrixScale(0.25f, 0.25f, 0.25f);
    r.MatrixTranslate(0.56f - sq * 0.3f + bx, -0.56f + sinf(sqrtf(atk) * 6.2831853f) * 0.15f - by, -0.85f - sw * 0.2f);
    static ItemModelRenderer model;
    if (it && !it->isNull() && model.buildShared(it->id, it->data, light, it->customColor)) {
        const bool eat = p->isUsingItem();
        r.MatrixRotateY(((model.isFlat() ? 12.0f : 42.0f) - sq * 20.0f) * RAD);
        r.MatrixRotateX((-sq * 60.0f + (eat ? 20.0f * sinf((p->tickCount + a) * 1.2f) : 0.0f)) * RAD);
        r.MatrixScale(0.5f, 0.5f, 0.5f);
        if (model.isFlat()) { r.MatrixTranslate(-0.5f, -0.35f, 0.0f); r.StateSetFaceCull(false); }
        else                r.MatrixTranslate(-0.5f, -150.4f, -0.5f);
        model.drawShared(true);
    } else {
        static MobVertex arm[36];
        static bool built = false;
        if (!built) { mobBuildBox(arm, -2, -9, -2, 2, 3, 2, 0, 0, 4, 12, 4, false, 0.0f); built = true; }
        r.MatrixRotateX((-62.0f - sq * 50.0f) * RAD);
        r.MatrixRotateZ(18.0f * RAD);
        r.MatrixScale(1 / 16.0f, 1 / 16.0f, 1 / 16.0f);
        r.StateSetTextureEnable(false);
        r.StateSetLightingEnable(true);
        r.StateSetColour(mulColor(light, 0xFF7C9CC8u) | 0xFF000000u);
        r.DrawVertices(Renderer::PRIMITIVE_TYPE_TRIANGLE_LIST, 36, arm, MOB_FMT);
        r.StateSetLightingEnable(false);
        r.StateSetTextureEnable(true);
    }
    r.MatrixPop();
}

// ---- the picture

// The clear colour and the fog belong to the picture on show, so they change in the blank before it.
static unsigned int s_fog = 0xFFFFD8C0u;
static int s_fogFrom = 22;
void ndsViewVblank() {
    const int r = s_fog >> 3 & 31, g = s_fog >> 11 & 31, b = s_fog >> 19 & 31;
    glClearColor(r, g, b, 31);
    glFogColor(r, g, b, 31);
    glFogOffset(s_fogFrom * 2);    // blocks / 4 in 12.12, of which the fog sees the top fifteen bits
}

// The counters keep the last picture's totals until the DS has swapped to it. Read before that
// they say "full", and a whole picture would go out without its land.
static void waitForSwap() {
    const unsigned int t0 = sysTimeUs();
    while ((GFX_VERTEX_RAM_USAGE || GFX_STATUS & BIT(27)) && sysTimeUs() - t0 < 50000) {}
}

// Is there room for more? The geometry engine runs behind the processor: near the limit it has
// to catch up first, or the same view would end at another place each time.
static int s_polyMax = 1900;
static bool gfxRoom() {
    if (GFX_VERTEX_RAM_USAGE > 4200 || GFX_POLYGON_RAM_USAGE > s_polyMax - 500) {
        const unsigned int t0 = sysTimeUs();
        while (GFX_STATUS & BIT(27) && sysTimeUs() - t0 < 20000) {}
    }
    return GFX_VERTEX_RAM_USAGE < 5700 && GFX_POLYGON_RAM_USAGE < s_polyMax;
}

// The DS reports when it could not fill a line of pixels in time: then the far land is cut sooner.
static void watchLoad() {
    static int yaw, pitch, x, z;
    const int w = (int)g_ndsView.yaw, p = (int)g_ndsView.pitch, nx = s_eyeX >> 5, nz = s_eyeZ >> 5;
    if (GFX_CONTROL & BIT(12)) {
        GFX_CONTROL = GFX_CONTROL;      // writing the flag back clears it
        s_polyMax = s_polyMax > 1000 ? s_polyMax - s_polyMax / 12 : 900;
    } else if ((w != yaw || p != pitch || nx != x || nz != z) && s_polyMax < 1900) s_polyMax += 2;
    yaw = w; pitch = p; x = nx; z = nz;
}

// The DS copies the next picture into the lower screen's memory, which is lent for that one frame.
void ndsViewGrab(u16* out) {
    swiWaitForVBlank();
    vramSetBankC(VRAM_C_LCD);
    REG_DISPCAPCNT = DCAP_ENABLE | DCAP_MODE(DCAP_MODE_A) | DCAP_SRC_A(DCAP_SRC_A_3DONLY) | DCAP_SIZE(DCAP_SIZE_256x192) |
                     DCAP_OFFSET(0) | DCAP_BANK(DCAP_BANK_VRAM_C) | DCAP_A(16);
    for (int i = 0; i < 3 && REG_DISPCAPCNT & DCAP_ENABLE; i++) swiWaitForVBlank();
    const vu16* from = VRAM_C;
    for (int y = 0; y < THUMB_H; y++)
        for (int x = 0; x < THUMB_W; x++) {
            const int sx = x * 256 / THUMB_W, sy = y * 192 / THUMB_H;
            const unsigned int a = from[sy * 256 + sx], b = from[sy * 256 + sx + 1], c = from[sy * 256 + 256 + sx], d = from[sy * 256 + 257 + sx];
            int o = 0;
            for (int k = 0; k < 15; k += 5) o |= ((a >> k & 31) + (b >> k & 31) + (c >> k & 31) + (d >> k & 31)) >> 2 << k;
            out[y * THUMB_W + x] = (u16)(o | 0x8000);
        }
    vramSetBankC(VRAM_C_SUB_BG);
}

void ndsDrawFrame(float a) {
    findView(a);
    waitForSwap();
    watchLoad();
    skyColours(a);

    const int farBlocks = (g_ndsViewChunks + 1) * 24;
    int fogFrom = g_ndsViewChunks * 16 - 10;
    unsigned int fog = s_sky;
    const unsigned char in = worldBlock(&g_world, (int)floorf(g_ndsView.x), (int)floorf(g_ndsView.y), (int)floorf(g_ndsView.z));
    const bool under = isWaterId(in);
    if (under)           { fog = 0xFF703818u; fogFrom = 0; }
    else if (isLavaId(in)) { fog = 0xFF0850C0u; fogFrom = 0; }
    s_fog = fog; s_fogFrom = fogFrom;

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    // 70 degrees up and down, with the near side at 0.08 blocks.
    gluPerspectivef32(6371, 5461, 82, farBlocks << 10);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    terrainLights();

    auto load = [](int mode) {
        MATRIX_CONTROL = mode;
        if (mode == GL_MODELVIEW) MATRIX_IDENTITY = 0;
        for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) MATRIX_LOAD4x3 = s_rot[r][c];
        MATRIX_LOAD4x3 = 0; MATRIX_LOAD4x3 = 0; MATRIX_LOAD4x3 = 0;
    };

    // Hand and mobs first: when the DS runs out of polygons it is the far land that gives way.
    glLoadIdentity();
    glScalef32(1024, 1024, 1024);
    ndsEntitiesBegin();
    drawHand(a);
    load(GL_MODELVIEW);
    glScalef32(1024, 1024, 1024);
    ndsEntitiesBegin();
    EntityRenderDispatcher::getInstance()->renderAll(&g_level, a);
    if (LocalPlayer* o = g_level.players[1]) {
        static HumanoidRenderer look("data/images/skins/char.png");
        const float x = o->xo + (o->x - o->xo) * a, y = o->yo + (o->y - o->yo) * a, z = o->zo + (o->z - o->zo) * a;
        const float dx = x - g_ndsView.x, dy = y - g_ndsView.y, dz = z - g_ndsView.z, d = dx * dx + dz * dz;
        // Not while both stand in the same spot: one would look out from inside the other.
        if (d < 48.0f * 48.0f && (d > 0.3f || fabsf(dy) > 1.7f)) look.render(o, x, y, z, o->yRotO + (o->yRot - o->yRotO) * a, a);
    }

    // The terrain's lights were set looking along the axes, and only the positions turn now.
    glLoadIdentity();
    terrainLights();
    load(GL_POSITION);
    if (!under) drawSky(farBlocks);
    drawAim();

    g_ndsSections = 0;
    const int ey = g_ndsView.fy >> 16;
    const unsigned int opaque = POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1 | POLY_FOG | POLY_ID(0);
    bool room = true;
    for (int i = 0; i < s_orderN && room; i++) {
        const int ix = s_order[i] >> 8, iz = s_order[i] & 255, cx = s_ccx + ix - CAVE_R, cz = s_ccz + iz - CAVE_R;
        if (!s_seen[ix][iz] || !worldChunkReady(&g_world, cx, cz)) continue;
        const int slot = worldSlotIndex(&g_world, cx, cz);
        for (int k = 0; k < 2 * N_SECTIONS + 2; k++) {
            const int si = (ey < 0 ? 0 : ey > 7 ? 7 : ey) + (k & 1 ? -(k + 1) / 2 : k / 2);
            if (si < 0 || si >= N_SECTIONS || !(s_seen[ix][iz] >> si & 1)) continue;
            const NdsSection* s = ndsSection(slot, si);
            if (!s->words || !sectionInView(cx, si, cz)) continue;
            if (!(room = gfxRoom())) break;
            g_ndsSections++;
            const int x = cx * 65536 - g_ndsView.fx, y = si * 65536 - g_ndsView.fy, z = cz * 65536 - g_ndsView.fz;
            glPushMatrix();
            glTranslatef32(x >> 2, y >> 2, z >> 2);
            GFX_POLY_FORMAT = opaque;
            const bool shown[6] = { x + 65536 > 0, x < 0, y + 65536 > 0, y < 0, z + 65536 > 0, z < 0 };
            for (int f = 0; f < 6; f++) if (shown[f] && s->count[f]) ndsMeshDraw(s, f);
            if (s->count[NDS_LIST_SHAPES]) {
                GFX_POLY_FORMAT = opaque | POLY_CULL_NONE;
                ndsMeshDraw(s, NDS_LIST_SHAPES);
            }
            if (s->count[NDS_LIST_WATER]) {
                GFX_POLY_FORMAT = (opaque & ~POLY_ALPHA(31)) | POLY_ALPHA(21) | POLY_CULL_NONE | POLY_ID(8);
                ndsMeshDraw(s, NDS_LIST_WATER);
            }
            glPopMatrix(1);
        }
    }
    g_ndsPolys = GFX_POLYGON_RAM_USAGE;
    GFX_FLUSH = GL_WBUFFERING;
}
