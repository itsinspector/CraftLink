#pragma once
#include <nds.h>
#undef SCREEN_WIDTH
#undef SCREEN_HEIGHT
#include "net/net.h"
// What the parts of the Nintendo DSi build share with each other.

struct Texture;
struct World;
struct ItemInstance;
class Container;
class FurnaceTileEntity;

unsigned long long ndsTicks();
void ndsSetRoot(const char* root);

// ---- pictures (gfx_nds.cpp)

extern const unsigned char g_ndsAssets[];
void ndsGfxInit();
void ndsGfxVblank();
void ndsEntitiesBegin();
void ndsSendList(const unsigned int* words, int count);
unsigned int ndsTileTex(int tile);          // GFX_TEX_FORMAT of a 16x16 block tile
unsigned int ndsTilePal(int tile);          // GFX_PAL_FORMAT of the same
void ndsTileMean(int tile, int rgb[3]);
bool ndsIconBind(int x, int y, int size);   // A square of the icon sheet; false when VRAM is full
bool ndsItemIcon(short id, short data, int* x, int* y, int* size, unsigned int* tint);
const char* ndsItemName(const ItemInstance& it);

// ---- the view (view_nds.cpp)

struct NdsView {
    float x, y, z, yaw, pitch;   // the eye, in blocks and degrees
    int   fx, fy, fz;            // the eye in 20.12
};
extern NdsView g_ndsView;
extern int g_ndsViewChunks;
extern int g_ndsPolys, g_ndsSections;
void ndsViewReset();
int  ndsMeshSome(unsigned int budgetUs);    // -> sections still missing
void ndsDrawFrame(float alpha);
void ndsViewGrab(u16* out);                 // the picture on show, THUMB_W by THUMB_H
void ndsViewVblank();                       // right after the blank starts

// ---- the lower screen (ui_nds.cpp)

enum NdsScreen { NS_TITLE, NS_NEW, NS_LOADING, NS_GAME, NS_PAUSE, NS_INVENTORY, NS_CREATIVE, NS_CRAFT, NS_CONTAINER, NS_DEAD,
                 NS_WORLDS, NS_DELETE, NS_KEYS, NS_OPTIONS, NS_JOIN };
extern NdsScreen g_ndsScreen;
struct NdsInput { unsigned int pressed, held; float lookX, lookY; };
void ndsUiInit();
void ndsUiShow(NdsScreen s);
void ndsUiFrame(int keysDown, int keysHeld, NdsInput* in);
void ndsUiPresent();                        // sends the finished picture to the lower screen
void ndsUiDirty();
void ndsUiProgress(int percent, const char* what);
void ndsUiToast(const char* msg);
void ndsUiOpenContainer(Container* c, FurnaceTileEntity* furnace);
bool ndsUiCoversGame();

// ---- the game (main_nds.cpp)

struct NdsNewWorld { int mode, type, difficulty; char name[28], seed[28]; };
extern NdsNewWorld g_ndsNew;
extern float g_ndsSense;
enum { SCHEMES = 3 };
extern int g_ndsScheme;                     // which buttons do what
int ndsWalkKeys(int held);                  // the walking buttons of the scheme, as if they were the arrows
struct NdsWorld { int number, mode, type, difficulty; char name[28], date[12]; long long played; };
enum { THUMB_W = 112, THUMB_H = 84 };
int  ndsWorldCount();                       // the one played last comes first
const NdsWorld& ndsWorld(int i);
const u16* ndsWorldThumb(int i);            // null when it has no picture yet
void ndsPlayWorld(int i);
bool ndsDeleteWorld(int i);
void ndsCreateWorld();
void ndsSaveOptions();
void ndsSaveWorld();
void ndsQuitWorld();
void ndsRespawn(class LocalPlayer* p);
bool ndsEnterAsGuest();                     // a world to be filled by the one who hosts
void ndsLeaveAsGuest(const char* why);
void ndsOpenToFriends();
bool ndsSavingWorks();
extern int g_ndsFps;

// ---- sound (sound_nds.cpp)

bool ndsSoundInit(const char* folder);
extern int g_ndsVolume, g_ndsSoundsPlayed;
