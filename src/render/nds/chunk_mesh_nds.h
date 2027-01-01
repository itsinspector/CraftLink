#pragma once

struct World;
struct ChunkMesh;

// A 16x16x16 section as ready-made geometry command lists: the cube faces by direction
// (-X +X -Y +Y -Z +Z, as F_LEFT...), then the odd shapes, then water.
enum { NDS_LISTS = 8, NDS_LIST_SHAPES = 6, NDS_LIST_WATER = 7 };
struct NdsSection {
    unsigned int*  words;
    unsigned short start[NDS_LISTS], count[NDS_LISTS];
    unsigned char  sees[6];   // for a side one comes in by, the sides one can go out by
};

enum { NDS_MESH_UNIT = 16 };  // one block in VERTEX10 units: 16/64 = 0.25

extern unsigned int g_ndsMeshBytes, g_ndsMeshFails;

void ndsMeshInit();
NdsSection* ndsSection(int slot, int si);
bool ndsMeshBuild(const World* w, int cx, int si, int cz, NdsSection* out);
void ndsMeshDraw(const NdsSection* s, int list);
