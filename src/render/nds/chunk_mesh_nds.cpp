#include <nds.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include "platform/nds/nds_game.h"
#include "render/nds/chunk_mesh_nds.h"
#include "world/level/levelgen/biome_colours.h"
#include "world/level/tile/tile.h"
#include "world/level/world.h"

int emitRedstone(const World*, int, int, int, unsigned char, unsigned char, ChunkVertex*, int, unsigned int);

extern World g_world;
unsigned int g_ndsMeshBytes = 0, g_ndsMeshFails = 0;
int g_fancyGraphics = 0;
bool g_meshEditBuild = false;

enum { MAX_QUADS = 2048, QUAD_WORDS = 12, MAX_GROUPS = 400 };
enum Kind : unsigned char { K_NONE, K_CUBE, K_HOLED, K_LIQUID, K_SHAPE, K_CROSS, K_BOX };

static NdsSection* s_sections;
static unsigned char s_kind[256];
static bool          s_solid[256];          // hides the face of whatever touches it
static unsigned int  s_normal[7][256];      // by face (6 = unshaded) and light key

// A quad waiting to be written: quads are grouped by texture and colour, as a change costs commands.
struct Quad { unsigned int group; unsigned short next; unsigned char normal, face; unsigned int uv[4], pos[4]; };
static Quad* s_quads;
static int   s_quadN;
static unsigned int*  s_build;
static ChunkVertex*   s_shape;
enum { SHAPE_VERTS = 2048, BUILD_WORDS = MAX_QUADS * QUAD_WORDS + NDS_LISTS * 8 + MAX_GROUPS * 5 };

static unsigned char s_ids[18][18][18];     // x, z, y with a border of one block
static unsigned char s_dat[18][18][18];

NdsSection* ndsSection(int slot, int si) { return &s_sections[slot * N_SECTIONS + si]; }

static inline unsigned int packNormal(int x, int y, int z) { return (x & 1023) | (y & 1023) << 10 | (z & 1023) << 20; }

void ndsMeshInit() {
    s_sections = (NdsSection*)calloc(WORLD_CHUNKS_X * WORLD_CHUNKS_Z * N_SECTIONS, sizeof(NdsSection));
    for (int i = 0; i < 256; i++) {
        const Tile* t = Tile::tiles[i];
        Kind k = K_BOX;
        switch (t ? t->shape : SHAPE_AIR) {
            case SHAPE_AIR: case SHAPE_INVISIBLE: case SHAPE_SIGN: case SHAPE_SKULL: k = K_NONE; break;
            case SHAPE_CUBE: k = isGlass(i) || i == BLOCK_MOB_SPAWNER || i == BLOCK_ICE ? K_HOLED : K_CUBE; break;
            case SHAPE_LIQUID: k = K_LIQUID; break;
            case SHAPE_CROSS: case SHAPE_REEDS: k = K_CROSS; break;
            case SHAPE_CHEST: case SHAPE_CACTUS: case SHAPE_TOPSNOW: case SHAPE_PORTAL: k = K_BOX; break;
            default: k = K_SHAPE; break;
        }
        s_kind[i] = k;
        s_solid[i] = k == K_CUBE;
    }
    // The sky's light goes in the x of a normal and the blocks' in its z; two of the DS's own
    // lights turn them back into a colour, so nightfall costs nothing (see ndsViewLights).
    static const float shade[7] = { 0.62f, 0.62f, 0.5f, 1.0f, 0.8f, 0.8f, 0.92f };
    for (int f = 0; f < 7; f++)
        for (int k = 0; k < 256; k++) {
            const float v = 1.0f - (k >> 4) / 15.0f, b = 1.0f - (k & 15) / 15.0f;
            const int sky = (int)((1.0f - v) / (v * 3.0f + 1.0f) * shade[f] * 511.0f);
            const int blk = (int)((1.0f - b) / (b * 3.0f + 1.0f) * shade[f] * 511.0f);
            s_normal[f][k] = packNormal(sky, 0, blk);
        }
    s_quads = (Quad*)malloc(sizeof(Quad) * MAX_QUADS);
    s_build = (unsigned int*)malloc(BUILD_WORDS * 4);
    s_shape = (ChunkVertex*)malloc(sizeof(ChunkVertex) * SHAPE_VERTS);
}

static inline unsigned int groupKey(int tile, int rgb15) { return (unsigned int)tile << 16 | rgb15; }
static inline int toRgb15(unsigned int abgr) { return (abgr >> 3 & 31) | (abgr >> 11 & 31) << 5 | (abgr >> 19 & 31) << 10; }
static inline unsigned int vtx(int x, int y, int z) { return x | y << 10 | z << 20; }

static Quad* newQuad(unsigned int group, int normal, int face) {
    if (s_quadN >= MAX_QUADS) { g_ndsMeshFails++; return 0; }
    Quad* q = &s_quads[s_quadN++];
    q->group = group; q->normal = (unsigned char)normal; q->face = (unsigned char)face;
    return q;
}

// The tile and colour of a face, remembered per block and data value within a section.
struct FaceTex { unsigned short key; unsigned char tile; bool tinted; unsigned short rgb; };
static FaceTex s_faceTex[256][6];
static const World* s_w;
static int s_ox, s_oy, s_oz;

static const FaceTex& faceTex(unsigned char id, unsigned char data, int f) {
    FaceTex& t = s_faceTex[id][f];
    const unsigned short key = (unsigned short)(0x100 | data);
    if (t.key == key) return t;
    int col = 0, row = 0;
    unsigned int tint = 0xFFFFFFFFu;
    tileForBlock(id, data, f, &col, &row, &tint);
    if (id == BLOCK_GRASS || isLeaf(id) || isWaterId(id) || id == BLOCK_TALLGRASS) tint = biomeTint(s_w, id, data, f, s_ox + 8, s_oz + 8, tint);
    t.key = key;
    t.tile = (unsigned char)(row * 16 + col);
    if (isLeaf(id) && t.tile == 52) t.tile = 53;
    t.rgb = (unsigned short)toRgb15(tint);
    return t;
}

// ---- cubes

static void cubes() {
    static const int stride[3] = { 18 * 18, 1, 18 };  // x, y, z in s_ids
    const unsigned char* base = &s_ids[1][1][1];
    const unsigned char* dats = &s_dat[1][1][1];
    static unsigned int mask[256];

    for (int f = 0; f < 6; f++) {
        const int n = f >> 1, a = (n + 1) % 3, b = (n + 2) % 3;
        const bool pos = f & 1;
        const int step = pos ? stride[n] : -stride[n];
        for (int i = 0; i < 16; i++) {
            bool any = false;
            unsigned int* m = mask;
            for (int v = 0; v < 16; v++) {
                int off = i * stride[n] + v * stride[b];
                for (int u = 0; u < 16; u++, off += stride[a]) {
                    const unsigned char id = base[off], nb = base[off + step];
                    const unsigned char k = s_kind[id];
                    unsigned int q = 0;
                    if ((k == K_CUBE || k == K_HOLED) && !s_solid[nb] && !(k == K_HOLED && nb == id)) {
                        int c[3];
                        c[n] = i + (pos ? 1 : -1); c[a] = u; c[b] = v;
                        int key = lightKeyAtId(s_w, nb, s_ox + c[0], s_oy + c[1], s_oz + c[2]);
                        const int emit = lightEmit(id);
                        if ((key & 15) < emit) key = (key & 0xF0) | emit;
                        const FaceTex& t = faceTex(id, dats[off], f);
                        q = (unsigned int)t.tile << 23 | (unsigned int)t.rgb << 8 | key;
                        q |= 0x80000000u * 0;
                        any = true;
                        // Zero means no face: black in the dark on tile 0 is the one clash.
                        if (!q) q = 1;
                    }
                    *m++ = q;
                }
            }
            if (!any) continue;
            for (int v = 0; v < 16; v++)
                for (int u = 0; u < 16; u++) {
                    const unsigned int t = mask[v * 16 + u];
                    if (!t) continue;
                    int du = 1, dv = 1;
                    while (u + du < 16 && mask[v * 16 + u + du] == t) du++;
                    for (; v + dv < 16; dv++) {
                        int k = 0;
                        while (k < du && mask[(v + dv) * 16 + u + k] == t) k++;
                        if (k < du) break;
                    }
                    for (int k = 0; k < dv; k++) memset(&mask[(v + k) * 16 + u], 0, du * 4);
                    Quad* q = newQuad(groupKey(t >> 23, t >> 8 & 0x7FFF), t & 255, f);
                    if (!q) return;
                    for (int k = 0; k < 4; k++) {
                        const int corner = pos ? k : 3 - k;
                        int p[3];
                        p[n] = i + pos;
                        p[a] = corner == 1 || corner == 2 ? u + du : u;
                        p[b] = corner >= 2 ? v + dv : v;
                        const int s = n == 0 ? p[2] : p[0], r = n == 1 ? p[2] : 16 - p[1];
                        q->uv[k] = TEXTURE_PACK(s << 8, r << 8);
                        q->pos[k] = vtx(p[0] * 16, p[1] * 16, p[2] * 16);
                    }
                    u += du - 1;
                }
        }
    }
}

// ---- a box in 1/16 blocks, inside one block

static void box(int x, int y, int z, const int lo[3], const int hi[3], unsigned char id, unsigned char data, int key, int skip) {
    for (int f = 0; f < 6; f++) {
        if (skip >> f & 1) continue;
        const int n = f >> 1, a = (n + 1) % 3, b = (n + 2) % 3;
        const bool pos = f & 1;
        const FaceTex& t = faceTex(id, data, f);
        Quad* q = newQuad(groupKey(t.tile, t.rgb), key, f);
        if (!q) return;
        for (int k = 0; k < 4; k++) {
            const int corner = pos ? k : 3 - k;
            int p[3];
            p[n] = pos ? hi[n] : lo[n];
            p[a] = corner == 1 || corner == 2 ? hi[a] : lo[a];
            p[b] = corner >= 2 ? hi[b] : lo[b];
            const int s = n == 0 ? p[2] : p[0], r = n == 1 ? p[2] : 16 - p[1];
            q->uv[k] = TEXTURE_PACK(s << 4, r << 4);
            q->pos[k] = vtx(x * 16 + p[0], y * 16 + p[1], z * 16 + p[2]);
        }
    }
}

static inline int clamp16(int v) { return v < 0 ? 0 : v > 16 ? 16 : v; }

static void tileBox(int x, int y, int z, unsigned char id, unsigned char data, int key) {
    BlockAABB bb[TILE_MAX_BOXES];
    int lo[3] = { 0, 0, 0 }, hi[3] = { 16, 16, 16 };
    if (id == BLOCK_TOPSNOW) hi[1] = 2;
    else if (Tile::tiles[id]->getAABB(s_w, s_ox + x, s_oy + y, s_oz + z, bb) > 0) {
        lo[0] = clamp16((int)((bb[0].x0 - (s_ox + x)) * 16 + 0.5f)); hi[0] = clamp16((int)((bb[0].x1 - (s_ox + x)) * 16 + 0.5f));
        lo[1] = clamp16((int)((bb[0].y0 - (s_oy + y)) * 16 + 0.5f)); hi[1] = clamp16((int)((bb[0].y1 - (s_oy + y)) * 16 + 0.5f));
        lo[2] = clamp16((int)((bb[0].z0 - (s_oz + z)) * 16 + 0.5f)); hi[2] = clamp16((int)((bb[0].z1 - (s_oz + z)) * 16 + 0.5f));
    }
    if (hi[0] <= lo[0] || hi[1] <= lo[1] || hi[2] <= lo[2]) return;
    box(x, y, z, lo, hi, id, data, key, lo[1] == 0 && s_solid[s_ids[x + 1][z + 1][y]] ? 1 << F_DOWN : 0);
}

static void cross(int x, int y, int z, unsigned char id, unsigned char data, int key) {
    const FaceTex& t = faceTex(id, data, F_BACK);
    const int X = x * 16, Y = y * 16, Z = z * 16;
    for (int i = 0; i < 2; i++) {
        Quad* q = newQuad(groupKey(t.tile, t.rgb), key, 6);
        if (!q) return;
        const int z0 = i ? 14 : 2, z1 = i ? 2 : 14;
        q->uv[0] = TEXTURE_PACK(0, 256);   q->pos[0] = vtx(X + 2, Y, Z + z0);
        q->uv[1] = TEXTURE_PACK(256, 256); q->pos[1] = vtx(X + 14, Y, Z + z1);
        q->uv[2] = TEXTURE_PACK(256, 0);   q->pos[2] = vtx(X + 14, Y + 15, Z + z1);
        q->uv[3] = TEXTURE_PACK(0, 0);     q->pos[3] = vtx(X + 2, Y + 15, Z + z0);
    }
}

// The game's own shapes come as triangles in floats over the 16x16 atlas.
static void shape(int x, int y, int z, unsigned char id, unsigned char data, int key) {
    const int gx = s_ox + x, gy = s_oy + y, gz = s_oz + z;
    int n;
    if (isDynRedstone(id)) n = emitRedstone(s_w, gx, gy, gz, id, data, s_shape, 0, 0xFFFFFFFFu);
    else if (Tile::tiles[id]->shape == SHAPE_WHEAT) n = emitCropRows(s_shape, 0, gx, gy, gz, id, data, 0xFFFFFFFFu, false);
    else n = meshBlockShape(s_w, gx, gy, gz, s_shape);
    if (n < 0) { tileBox(x, y, z, id, data, key); return; }
    for (int i = 0; i + 6 <= n; i += 6) {
        const ChunkVertex* v = &s_shape[i];
        static const unsigned char corner[4] = { 0, 1, 2, 4 };
        const float mu = (v[0].u + v[2].u) * 8.0f, mv = (v[0].v + v[2].v) * 8.0f;
        const int col = (int)mu & 15, row = (int)mv & 15;
        Quad* q = newQuad(groupKey(row * 16 + col, toRgb15(v[0].color)), key, 6);
        if (!q) return;
        for (int k = 0; k < 4; k++) {
            const ChunkVertex& c = v[corner[k]];
            int s = (int)((c.u * 16.0f - col) * 256.0f + 0.5f), r = (int)((c.v * 16.0f - row) * 256.0f + 0.5f);
            s = s < 0 ? 0 : s > 256 ? 256 : s;
            r = r < 0 ? 0 : r > 256 ? 256 : r;
            int p[3] = { (int)((c.x - s_ox) * 16.0f + 32.5f) - 32, (int)((c.y - s_oy) * 16.0f + 32.5f) - 32, (int)((c.z - s_oz) * 16.0f + 32.5f) - 32 };
            q->uv[k] = TEXTURE_PACK(s, r);
            q->pos[k] = (p[0] & 1023) | (p[1] & 1023) << 10 | (p[2] & 1023) << 20;
        }
    }
}

// ---- water and lava

static inline int liquidTop(const unsigned char* id, const unsigned char* data) {
    if (sameLiquid(id[1], id[0])) return 16;
    const int d = *data;
    return d == 0 || d >= 8 ? 14 : 16 - (d + 1) * 16 / 9 > 1 ? 16 - (d + 1) * 16 / 9 : 1;
}

static void liquids(bool lava) {
    for (int y = 0; y < 16; y++) {
        static unsigned char top[256];
        static unsigned char keys[256];
        bool any = false;
        for (int z = 0; z < 16; z++)
            for (int x = 0; x < 16; x++) {
                const unsigned char* c = &s_ids[x + 1][z + 1][y + 1];
                top[z * 16 + x] = 0;
                if (s_kind[*c] != K_LIQUID || isLavaId(*c) != lava) continue;
                const int h = liquidTop(c, &s_dat[x + 1][z + 1][y + 1]);
                int key = lava ? 0xFF : lightKeyAtNoProp(s_w, s_ox + x, s_oy + y + 1, s_oz + z);
                if (key == 0) key = lightKeyAtNoProp(s_w, s_ox + x, s_oy + y, s_oz + z);
                keys[z * 16 + x] = (unsigned char)key;
                if (!sameLiquid(c[1], *c) && !(h == 16 && s_solid[c[1]])) { top[z * 16 + x] = (unsigned char)h; any = true; }
                int skip = 1 << F_TOP;
                if (sameLiquid(c[-1], *c) || s_solid[c[-1]]) skip |= 1 << F_DOWN;
                static const int side[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
                static const unsigned char face[4] = { F_LEFT, F_RIGHT, F_BACK, F_FORWARD };
                for (int k = 0; k < 4; k++) {
                    const unsigned char nb = s_ids[x + 1 + side[k][0]][z + 1 + side[k][1]][y + 1];
                    if (sameLiquid(nb, *c) || s_solid[nb]) skip |= 1 << face[k];
                }
                if (skip != 63) {
                    const int lo[3] = { 0, 0, 0 }, hi[3] = { 16, h, 16 };
                    box(x, y, z, lo, hi, *c, 0, key, skip);
                }
            }
        if (!any) continue;
        const FaceTex& t = faceTex(lava ? BLOCK_CALM_LAVA : BLOCK_CALM_WATER, 0, F_TOP);
        for (int z = 0; z < 16; z++)
            for (int x = 0; x < 16; x++) {
                const int i = z * 16 + x, h = top[i];
                if (!h) continue;
                int dx = 1, dz = 1;
                while (x + dx < 16 && top[i + dx] == h && keys[i + dx] == keys[i]) dx++;
                for (; z + dz < 16; dz++) {
                    int k = 0;
                    while (k < dx && top[i + dz * 16 + k] == h && keys[i + dz * 16 + k] == keys[i]) k++;
                    if (k < dx) break;
                }
                for (int k = 0; k < dz; k++) memset(&top[i + k * 16], 0, dx);
                Quad* q = newQuad(groupKey(t.tile, t.rgb), keys[i], F_TOP);
                if (!q) return;
                const int X[4] = { x, x, x + dx, x + dx }, Z[4] = { z, z + dz, z + dz, z };
                for (int k = 0; k < 4; k++) {
                    q->uv[k] = TEXTURE_PACK(X[k] << 8, Z[k] << 8);
                    q->pos[k] = vtx(X[k] * 16, y * 16 + h, Z[k] * 16);
                }
                x += dx - 1;
            }
    }
}

// ---- which sides of the section see each other through its open blocks

static void findSight(unsigned char sees[6]) {
    static unsigned char seen[4096];
    static unsigned short stack[4096];
    memset(sees, 0, 6);
    int open = 0;
    for (int x = 0; x < 16; x++)
        for (int z = 0; z < 16; z++) {
            const unsigned char* c = &s_ids[x + 1][z + 1][1];
            for (int y = 0; y < 16; y++) {
                const bool shut = s_solid[c[y]];
                seen[x << 8 | z << 4 | y] = shut;
                open += !shut;
            }
        }
    if (open > 4096 - 256) { memset(sees, 63, 6); return; }
    for (int i = 0; i < 4096 && open > 0; i++) {
        // Only what touches a side matters.
        const int ix = i >> 8, iz = i >> 4 & 15, iy = i & 15;
        if (seen[i] || (ix && ix != 15 && iz && iz != 15 && iy && iy != 15)) continue;
        int n = 0, sides = 0;
        stack[n++] = (unsigned short)i;
        seen[i] = 1;
        while (n) {
            const int c = stack[--n], x = c >> 8, z = c >> 4 & 15, y = c & 15;
            open--;
            if (x == 0) sides |= 1; else if (!seen[c - 256]) { seen[c - 256] = 1; stack[n++] = (unsigned short)(c - 256); }
            if (x == 15) sides |= 2; else if (!seen[c + 256]) { seen[c + 256] = 1; stack[n++] = (unsigned short)(c + 256); }
            if (y == 0) sides |= 4; else if (!seen[c - 1]) { seen[c - 1] = 1; stack[n++] = (unsigned short)(c - 1); }
            if (y == 15) sides |= 8; else if (!seen[c + 1]) { seen[c + 1] = 1; stack[n++] = (unsigned short)(c + 1); }
            if (z == 0) sides |= 16; else if (!seen[c - 16]) { seen[c - 16] = 1; stack[n++] = (unsigned short)(c - 16); }
            if (z == 15) sides |= 32; else if (!seen[c + 16]) { seen[c + 16] = 1; stack[n++] = (unsigned short)(c + 16); }
        }
        for (int f = 0; f < 6; f++) if (sides >> f & 1) sees[f] |= sides;
    }
}

// ---- writing the lists

static unsigned int* writeQuads(unsigned int* p, int from, int face) {
    static struct { unsigned int key; short head; } groups[MAX_GROUPS];
    int groupN = 0;
    for (int i = from; i < s_quadN; i++) {
        Quad& q = s_quads[i];
        if (face >= 0 && q.face != face) continue;
        int g = groupN - 1;
        while (g >= 0 && groups[g].key != q.group) g--;
        if (g < 0) {
            if (groupN == MAX_GROUPS) continue;
            g = groupN++;
            groups[g].key = q.group; groups[g].head = -1;
        }
        q.next = (unsigned short)groups[g].head;
        groups[g].head = (short)i;
    }
    for (int g = 0; g < groupN; g++) {
        const int tile = groups[g].key >> 16;
        *p++ = FIFO_COMMAND_PACK(FIFO_TEX_FORMAT, FIFO_PAL_FORMAT, FIFO_DIFFUSE_AMBIENT, FIFO_BEGIN);
        *p++ = ndsTileTex(tile);
        *p++ = ndsTilePal(tile);
        *p++ = groups[g].key & 0x7FFF;
        *p++ = GL_QUADS;
        for (int i = groups[g].head; i != -1 && i != 0xFFFF; i = (short)s_quads[i].next) {
            const Quad& q = s_quads[i];
            *p++ = FIFO_COMMAND_PACK(FIFO_NORMAL, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_TEX_COORD);
            *p++ = s_normal[q.face][q.normal];
            *p++ = q.uv[0]; *p++ = q.pos[0]; *p++ = q.uv[1];
            *p++ = FIFO_COMMAND_PACK(FIFO_VERTEX10, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_TEX_COORD);
            *p++ = q.pos[1]; *p++ = q.uv[2]; *p++ = q.pos[2]; *p++ = q.uv[3];
            *p++ = FIFO_COMMAND_PACK(FIFO_VERTEX10, FIFO_NOP, FIFO_NOP, FIFO_NOP);
            *p++ = q.pos[3];
        }
    }
    return p;
}

static void freeSection(NdsSection* s) {
    if (s->words) { g_ndsMeshBytes -= malloc_usable_size(s->words); free(s->words); }
    memset(s, 0, sizeof *s);
    memset(s->sees, 63, 6);
}

bool ndsMeshBuild(const World* w, int cx, int si, int cz, NdsSection* out) {
    freeSection(out);
    s_w = w; s_ox = cx * 16; s_oy = si * 16; s_oz = cz * 16;

    unsigned char uniform = 0;
    const bool flat = blockSectionUniform(w, s_ox, s_oy, s_oz, &uniform);
    if (flat && uniform == BLOCK_AIR) return true;

    bool open = false;
    for (int x = 0; x < 18; x++)
        for (int z = 0; z < 18; z++) {
            unsigned char* col = s_ids[x][z];
            blockSpanGet(w, s_ox + x - 1, s_oy - 1, s_oz + z - 1, 18, col);
            if (si == 0) col[0] = BLOCK_BEDROCK;
            for (int y = 0; y < 18 && !open; y++) open = !s_solid[col[y]];
        }
    if (!open) { memset(out->sees, 0, 6); return true; }
    findSight(out->sees);

    bool liquid = false, shapes = false;
    memset(s_dat, 0, sizeof s_dat);
    for (int x = 1; x < 17; x++)
        for (int z = 1; z < 17; z++) {
            const int gx = s_ox + x - 1, gz = s_oz + z - 1;
            const unsigned char* page = w->dataCol[worldColumn(w, gx, gz)];
            const unsigned char* id = &s_ids[x][z][1];
            for (int y = 0; y < 16; y++) {
                if (page) { const int gy = s_oy + y; s_dat[x][z][y + 1] = gy & 1 ? page[gy >> 1] >> 4 : page[gy >> 1] & 15; }
                const unsigned char k = s_kind[id[y]];
                liquid |= k == K_LIQUID;
                shapes |= k >= K_SHAPE;
            }
        }
    for (int i = 0; i < 256; i++) for (int f = 0; f < 6; f++) s_faceTex[i][f].key = 0;

    s_quadN = 0;
    cubes();
    const int shapesAt = s_quadN;
    if (shapes)
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++) {
                    const unsigned char id = s_ids[x + 1][z + 1][y + 1], k = s_kind[id];
                    if (k < K_SHAPE) continue;
                    const unsigned char data = s_dat[x + 1][z + 1][y + 1];
                    int key = lightKeyAtId(w, id, s_ox + x, s_oy + y, s_oz + z);
                    if ((key & 15) < lightEmit(id)) key = (key & 0xF0) | lightEmit(id);
                    if (k == K_CROSS) cross(x, y, z, id, data, key);
                    else if (k == K_BOX) tileBox(x, y, z, id, data, key);
                    else shape(x, y, z, id, data, key);
                }
    if (liquid) liquids(true);
    const int waterAt = s_quadN;
    if (liquid) liquids(false);
    const int end = s_quadN;

    unsigned int* p = s_build;
    for (int l = 0; l < NDS_LISTS; l++) {
        out->start[l] = (unsigned short)(p - s_build);
        if (l < 6)                      { s_quadN = shapesAt; p = writeQuads(p, 0, l); }
        else if (l == NDS_LIST_SHAPES)  { s_quadN = waterAt;  p = writeQuads(p, shapesAt, -1); }
        else                            { s_quadN = end;      p = writeQuads(p, waterAt, -1); }
        out->count[l] = (unsigned short)(p - s_build - out->start[l]);
    }

    const size_t bytes = (size_t)(p - s_build) * 4;
    if (!bytes) return true;
    // Whole cache lines: the lists are read by DMA.
    out->words = (unsigned int*)memalign(32, (bytes + 31) & ~31u);
    if (!out->words) { g_ndsMeshFails++; memset(out->count, 0, sizeof out->count); return false; }
    g_ndsMeshBytes += malloc_usable_size(out->words);
    memcpy(out->words, s_build, bytes);
    DC_FlushRange(out->words, bytes);
    return true;
}

void ndsMeshDraw(const NdsSection* s, int list) {
    while ((DMA_CR(0) | DMA_CR(1) | DMA_CR(2) | DMA_CR(3)) & DMA_BUSY) {}
    DMA_SRC(0) = (u32)(s->words + s->start[list]);
    DMA_DEST(0) = (u32)&GFX_FIFO;
    DMA_CR(0) = DMA_FIFO | s->count[list];
    while (DMA_CR(0) & DMA_BUSY) {}
}

// ---- what the world asks of a chunk's mesh

void chunkFreeMesh(ChunkMesh* c) {
    const int slot = (int)(c - g_world.chunks);
    for (int si = 0; si < N_SECTIONS; si++) { freeSection(ndsSection(slot, si)); c->sec[si].dirty = false; }
}
void chunkMeshSwapped(int a, int b) {
    for (int si = 0; si < N_SECTIONS; si++) { const NdsSection t = *ndsSection(a, si); *ndsSection(a, si) = *ndsSection(b, si); *ndsSection(b, si) = t; }
}
void chunkInitLazy(ChunkMesh* c, int ox, int oz) {
    chunkFreeMesh(c);
    c->ox = ox; c->oz = oz;
    for (int si = 0; si < N_SECTIONS; si++) c->sec[si].dirty = true;
}
void chunkBuildMesh(ChunkMesh* c, const World*, int ox, int oz) { chunkInitLazy(c, ox, oz); }
void chunkBuildSection(ChunkMesh* c, const World* w, int si) {
    c->sec[si].dirty = false;
    ndsMeshBuild(w, c->ox >> 4, si, c->oz >> 4, ndsSection((int)(c - g_world.chunks), si));
}
void chunkMeshWorkerStart() {}
void chunkMeshWorkerStop() {}
bool chunkMeshAsyncPins(int, int) { return false; }
unsigned chunkMeshPoolWant() { return 0; }
