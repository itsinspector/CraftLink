// CraftLink on the Nintendo DSi: from the title on the lower screen to the world on the upper one.
#include "platform/nds/nds_game.h"
#include <dirent.h>
#include <errno.h>
#include <fat.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include "client/gamemode/gamemode.h"
#include "client/player/player.h"
#include "client/player/player_state.h"
#include "client/renderer/item_hand.h"
#include "client/renderer/item_model.h"
#include "platform/audio/sound.h"
#include "platform/input.h"
#include "platform/path.h"
#include "platform/sys.h"
#include "platform/time.h"
#include "render/render_manager.h"
#include "render/nds/chunk_mesh_nds.h"
#include "util/mth.h"
#include "world/entity/entity.h"
#include "world/entity/local_player.h"
#include "world/inventory/inventory.h"
#include "world/item/item.h"
#include "world/level/dimension.h"
#include "world/level/chunk/chunk_cache.h"
#include "world/level/game_options.h"
#include "world/level/level.h"
#include "world/level/levelgen/biome_colours.h"
#include "world/level/levelgen/gen_biome_source.h"
#include "world/level/storage/chunk_entities.h"
#include "world/level/storage/level_storage.h"
#include "world/level/storage/worldlist.h"
#include "world/level/tile/tile.h"
#include "world/level/weather.h"
#include "world/level/world.h"

extern World g_world;
extern Level g_level;
extern bool  g_worldBuilt;
extern int   g_difficulty;
extern float g_viewDist, g_viewDistEff;

unsigned long long g_timeBootUs = 0;
float g_gameSeconds = 0.0f;
bool  g_gameFrozen = true;
int   g_ndsFps = 0;
int   g_lowMemHeap = 1, g_lowMemPsp = 1;

// One dimension and one player, so nobody hops anywhere.
bool g_dimHopRespawn = false;
int  g_dimOf[MAX_LOCAL_PLAYERS];
LocalPlayer* dimHopper() { return g_level.player; }
void chunkMeshHeapProbe() {}
bool chunkMeshHeapLow() { return sysFreeMem() < 700 * 1024; }
int g_cloudTicks = 0;
void playerChangeDimension(int) { ndsUiToast("Only the Overworld for now"); }

// ---- where worlds are kept

static bool s_sd = false;
static char s_root[40] = "", s_dir[56] = "";
static std::vector<NdsWorld> s_worlds;
static NdsWorld s_now;                      // the world being played
bool ndsSavingWorks() { return s_sd; }
int  ndsWorldCount() { return (int)s_worlds.size(); }
const NdsWorld& ndsWorld(int i) { return s_worlds[i]; }

static void dirOf(int number) { siprintf(s_dir, "%s/world%d", s_root, number); }

// What the game's own save does not keep: the kind of land and the difficulty.
static void writeKind(const NdsWorld& w) {
    char path[80];
    siprintf(path, "%s/world%d/dsi.txt", s_root, w.number);
    if (FILE* f = fopen(path, "w")) { fiprintf(f, "%d %d\n", w.type, w.difficulty); fclose(f); }
}

static void findWorlds() {
    s_worlds.clear();
    DIR* d = s_sd ? opendir(s_root) : 0;
    if (!d) return;
    std::vector<int> numbers;
    while (dirent* e = readdir(d)) {
        int n = 0;
        char more;
        if (!strncasecmp(e->d_name, "world", 5) && siscanf(e->d_name + 5, "%d%c", &n, &more) == 1 && n > 0 && n < 10000) numbers.push_back(n);
    }
    closedir(d);
    for (int n : numbers) {
        dirOf(n);
        if (!LevelStorage::hasSave(s_dir)) continue;
        NdsWorld w = {};
        w.number = n;
        w.difficulty = 2;
        if (!LevelStorage::readInfo(s_dir, w.name, sizeof w.name, &w.mode, 0)) continue;
        if (!w.name[0] || !strcmp(w.name, "World")) siprintf(w.name, "World %d", n);
        char path[80];
        siprintf(path, "%s/dsi.txt", s_dir);
        if (FILE* f = fopen(path, "r")) {
            if (fiscanf(f, "%d %d", &w.type, &w.difficulty) != 2) { w.type = 0; w.difficulty = 2; }
            fclose(f);
        }
        struct stat st;
        siprintf(path, "%s/level.dat", s_dir);
        if (stat(path, &st) == 0) {
            w.played = st.st_mtime;
            const time_t t = st.st_mtime;
            const tm* c = localtime(&t);
            if (c && c->tm_year > 100) siprintf(w.date, "%02d/%02d/%02d", c->tm_mday, c->tm_mon + 1, c->tm_year % 100);
        }
        s_worlds.push_back(w);
    }
    std::sort(s_worlds.begin(), s_worlds.end(), [](const NdsWorld& a, const NdsWorld& b) {
        return a.played != b.played ? a.played > b.played : a.number > b.number;
    });
}

// ---- the pictures of the worlds, a few at a time

enum { THUMBS = 4 };
static struct { int number; bool there; unsigned int used; u16* px; } s_thumb[THUMBS];
static unsigned int s_thumbClock;
static void forgetThumbs() { for (auto& t : s_thumb) { free(t.px); t = {}; } }

const u16* ndsWorldThumb(int i) {
    const int n = s_worlds[i].number;
    int old = 0;
    for (int k = 0; k < THUMBS; k++) {
        if (s_thumb[k].number == n) { s_thumb[k].used = ++s_thumbClock; return s_thumb[k].there ? s_thumb[k].px : 0; }
        if (s_thumb[k].used < s_thumb[old].used) old = k;
    }
    auto& t = s_thumb[old];
    if (!t.px) t.px = (u16*)memalign(32, THUMB_W * THUMB_H * 2);
    if (!t.px) return 0;
    t.number = n; t.used = ++s_thumbClock;
    char path[80];
    siprintf(path, "%s/world%d/thumb.bin", s_root, n);
    FILE* f = fopen(path, "rb");
    t.there = f && fread(t.px, THUMB_W * 2, THUMB_H, f) == THUMB_H;
    if (f) fclose(f);
    return t.there ? t.px : 0;
}

static void grabThumb() {
    u16* px = (u16*)memalign(32, THUMB_W * THUMB_H * 2);
    if (!px) return;
    ndsViewGrab(px);
    char path[80];
    siprintf(path, "%s/thumb.bin", s_dir);
    if (FILE* f = fopen(path, "wb")) { fwrite(px, THUMB_W * 2, THUMB_H, f); fclose(f); }
    free(px);
}

// One entry at a time, looking again after each: nothing is skipped while the folder shrinks.
static bool removeTree(const char* dir) {
    for (;;) {
        DIR* d = opendir(dir);
        if (!d) return false;
        char child[200] = "";
        while (dirent* e = readdir(d))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { sniprintf(child, sizeof child, "%s/%s", dir, e->d_name); break; }
        closedir(d);
        if (!child[0]) return rmdir(dir) == 0;
        struct stat st;
        if (stat(child, &st) != 0) return false;
        if (S_ISDIR(st.st_mode) ? !removeTree(child) : unlink(child) != 0) return false;
    }
}

bool ndsDeleteWorld(int i) {
    if (!s_sd || i < 0 || i >= (int)s_worlds.size()) return false;
    dirOf(s_worlds[i].number);
    const bool ok = removeTree(s_dir);
    forgetThumbs();
    findWorlds();
    return ok;
}

// ---- options

extern int g_autoJump;
void ndsSaveOptions() {
    char path[64];
    siprintf(path, "%s/options.txt", s_root);
    if (!s_sd) return;
    if (FILE* f = fopen(path, "w")) {
        fiprintf(f, "%d %d %d %d %d\n", g_ndsViewChunks, (int)(g_ndsSense * 100.0f + 0.5f), g_autoJump, g_ndsVolume, g_ndsScheme);
        fclose(f);
    }
}
static void loadOptions() {
    char path[64];
    siprintf(path, "%s/options.txt", s_root);
    FILE* f = s_sd ? fopen(path, "r") : 0;
    if (!f) return;
    int far, sense, jump, volume, scheme = 0;
    if (fiscanf(f, "%d %d %d %d %d", &far, &sense, &jump, &volume, &scheme) >= 4) {
        g_ndsViewChunks = far < 1 ? 1 : far > 3 ? 3 : far;
        g_ndsSense = (sense < 50 ? 50 : sense > 200 ? 200 : sense) / 100.0f;
        g_autoJump = jump != 0;
        g_ndsScheme = scheme < 0 || scheme >= SCHEMES ? 0 : scheme;
        g_ndsVolume = volume < 0 ? 0 : volume > 10 ? 10 : volume;
    }
    fclose(f);
}

static void findCard() {
    s_sd = fatInitDefault();
    if (!s_sd) return;
    char cwd[32] = "";
    getcwd(cwd, sizeof cwd);
    char* colon = strchr(cwd, ':');
    if (colon && colon - cwd < 12) colon[1] = 0; else strcpy(cwd, "sd:");
    ndsSetRoot(cwd);
    cwd[12] = 0;
    // Worlds made before the change of name stay where they are.
    struct stat st;
    siprintf(s_root, "%s/oldgencraft", cwd);
    if (stat(s_root, &st) != 0) siprintf(s_root, "%s/craftlink", cwd);
    mkdir(s_root, 0777);
    s_sd = stat(s_root, &st) == 0;
    loadOptions();
    findWorlds();
}

// ---- starting a world: another thread makes it while the bar moves

static volatile int s_making = 0;     // 1 while it runs, 2 when done, 3 when it failed
static bool s_loaded, s_wantLoad;
static long long s_seed;
static SysThread s_maker = -1;

static void spawnAt(LocalPlayer* p, float eyeY) {
    p->y = eyeY;
    p->ySlideOffset = 0.0f;
    p->setPos(p->x, p->y, p->z);
    p->xd = p->yd = p->zd = 0.0f;
    p->onGround = true;
    p->flying = false;
    p->fallDistance = 0.0f;
    p->onFire = 0;
    p->xo = p->xOld = p->x; p->yo = p->yOld = p->y; p->zo = p->zOld = p->z;
    p->yRotO = p->yRot; p->xRotO = p->xRot;
}

// A world that starts far out at sea is no fun: look for a seed with land around the start.
static long long landSeed() {
    static int around[32 * 32];             // raw biomes are 4 blocks wide
#if defined(NDS_FAKE_TWL)
    gen::Random pick(4242);                 // the same world at every try
#else
    gen::Random pick((long long)sysTimeUs64());
#endif
    long long seed = 0;
    for (int tries = 0; tries < 40; tries++) {
        seed = pick.nextLong();
        gen::BiomeSource src(seed);
        src.getRawBiomeBlock(around, -16, -16, 32, 32);
        int wet = 0;
        for (int b : around) wet += b == LCE_BIOME_OCEAN || b == LCE_BIOME_FROZEN_OCEAN || b == LCE_BIOME_RIVER;
        if (wet < 32 * 32 / 5) break;
    }
    return seed;
}

static int makeWorld(unsigned int, void*) {
    bool ok;
    if (s_wantLoad) {
        int mode = 0;
        ok = LevelStorage::load(&g_world, s_dir, &s_seed, &mode);
        g_ndsNew.mode = mode;
        s_loaded = ok;
    } else {
        s_seed = g_ndsNew.seed[0] ? worldSeedFromString(g_ndsNew.seed) : landSeed();
        LevelStorage::setActiveWorld(s_sd ? s_dir : "", s_seed, g_ndsNew.mode, s_now.name, g_ndsNew.type);
        ok = worldInitTerrain(&g_world, s_seed, g_ndsNew.type);
        if (ok) {
            int x, z, feet;
            worldFindSpawn(&g_world, &x, &z, &feet);
            g_level.player->setPos(x + 0.5f, feet + PLAYER_EYE, z + 0.5f);
            g_level.setSpawnPos(x, feet + 1, z);
            if (s_sd) LevelStorage::save(&g_world, s_dir, s_seed, g_ndsNew.mode, s_now.name, true);
        }
    }
    s_making = ok ? 2 : 3;
    return 0;
}

static void startWorld(bool load) {
    forgetThumbs();
    ndsUiShow(NS_LOADING);
    ndsUiProgress(0, load ? "Loading world" : "Creating world");
    s_wantLoad = load;
    s_loaded = false;
    if (!load) s_seed = 0;
    g_difficulty = g_ndsNew.difficulty;
    dimensionApply(DIM_OVERWORLD);
    LevelStorage::setActiveWorld(s_sd ? s_dir : "", s_seed, g_ndsNew.mode, s_now.name, g_ndsNew.type);
    gameOptionsActivate(HOST_OPTIONS_DEFAULT | (s_sd ? 0 : HOST_DISABLE_SAVING), GAME_RULES_DEFAULT, 0);
    {
        Entity::HeapAllocScope heap;
        g_level.seatPlayer(0, new LocalPlayer(&g_level));
    }
    g_level.player->x = g_level.player->z = 0.0f;
    g_level.player->yRot = g_level.player->xRot = 0.0f;
    g_level.player->health = g_level.player->getMaxHealth();
    g_terrainProgress = 0;
    s_making = 1;
    s_maker = sysThreadCreate("world", makeWorld, 0, 0x18000, 0);
    if (s_maker >= 0) sysThreadStart(s_maker, 0, 0);
    else s_making = 3;
}

void ndsPlayWorld(int i) {
    s_now = s_worlds[i];
    g_ndsNew.mode = s_now.mode; g_ndsNew.type = s_now.type; g_ndsNew.difficulty = s_now.difficulty;
    dirOf(s_now.number);
    startWorld(true);
}

void ndsCreateWorld() {
    s_now = {};
    strcpy(s_now.name, g_ndsNew.name[0] ? g_ndsNew.name : "New World");
    s_now.mode = g_ndsNew.mode; s_now.type = g_ndsNew.type; s_now.difficulty = g_ndsNew.difficulty;
    if (s_sd) {
        // A folder that did not exist until now, so that no other world is ever written over.
        int n = 1;
        for (;; n++) {
            dirOf(n);
            if (mkdir(s_dir, 0777) == 0) break;
            if (errno != EEXIST || n > 9000) { ndsUiToast("Can't write to the SD card"); return; }
        }
        s_now.number = n;
        writeKind(s_now);
    }
    startWorld(false);
}

static float s_passed, s_alpha;
static unsigned int s_last;

static void dropWorld() {
    if (!netGuest()) netStop();
    g_worldBuilt = false;
    worldFree(&g_world);
    g_level.removeAllEntities();
    g_level.removeAllTileEntities();
    g_level.savedDataStorage.clear();
    g_level.hasStronghold = g_level.hasStrongholdEndPortal = false;
    for (int i = MAX_LOCAL_PLAYERS - 1; i >= 0; i--) if (LocalPlayer* p = g_level.players[i]) { g_level.seatPlayer(i, 0); delete p; }
    gameModeShutdown();
    soundStopWorld();
    findWorlds();
    g_mining.active = false; g_mining.progress = 0.0f;
}

static void enterWorld() {
    sysThreadWaitEnd(s_maker);
    sysThreadDelete(s_maker);
    s_maker = -1;
    const bool ok = s_making == 2;
    s_making = 0;
    if (!ok) {
        dropWorld();
        ndsUiShow(s_wantLoad ? NS_WORLDS : NS_TITLE);
        ndsUiToast(s_wantLoad ? "Can't read this world" : "Not enough memory");
        return;
    }
    worldGenWorkerStart(&g_world);
    g_worldBuilt = true;
    LocalPlayer* p = g_level.player;
    if (s_loaded && LevelStorage::loadedValidPlayerPos()) spawnAt(p, p->y);
    else {
        int x, z, feet;
        worldFindSpawn(&g_world, &x, &z, &feet);
        g_level.setSpawnPos(x, feet + 1, z);
        p->x = x + 0.5f; p->z = z + 0.5f;
        spawnAt(p, feet + PLAYER_EYE);
        if (!g_level.getCubes(p, p->bb).empty()) p->resetPos(true);
    }
    gameModeInit(g_ndsNew.mode);
    Player::enableAllPlayerPrivileges(p->m_uiGamePrivileges, true);
    p->setPlayerGamePrivilege(Player::ePlayerGamePrivilege_HOST, 1);
    if (s_loaded) LevelStorage::applyLoadedHotbar();
    itemHandSnapEquip();
    ndsViewReset();
    s_passed = s_alpha = 0.0f;
    s_last = sysTimeUs();
    g_gameFrozen = false;
    ndsUiShow(NS_GAME);
}

// ---- in another console's world

bool ndsEnterAsGuest() {
    forgetThumbs();
    s_now = {};
    dimensionApply(DIM_OVERWORLD);
    LevelStorage::setActiveWorld("", 0, g_ndsNew.mode, "", 0);
    gameOptionsActivate(HOST_OPTIONS_DEFAULT | HOST_DISABLE_SAVING, GAME_RULES_DEFAULT, 0);
    if (!worldAllocArrays(&g_world)) return false;
    g_world.lightReady = true;
    {
        Entity::HeapAllocScope heap;
        g_level.seatPlayer(0, new LocalPlayer(&g_level));
    }
    LocalPlayer* p = g_level.player;
    p->health = p->getMaxHealth();
    g_worldBuilt = true;
    gameModeInit(g_ndsNew.mode);
    Player::enableAllPlayerPrivileges(p->m_uiGamePrivileges, true);
    itemHandSnapEquip();
    ndsViewReset();
    s_passed = s_alpha = 0.0f;
    s_last = sysTimeUs();
    g_gameFrozen = false;
    return true;
}

void ndsLeaveAsGuest(const char* why) {
    if (g_worldBuilt) dropWorld();
    ndsUiShow(NS_TITLE);
    if (why[0]) ndsUiToast(why);
}

void ndsOpenToFriends() { netHost(s_now.name, g_gameMode->isCreative() ? 1 : 0); }

// ---- saving and leaving

static void nextFrame() {
    swiWaitForVBlank();
    if (g_worldBuilt) ndsViewVblank(); else glClearColor(12, 19, 27, 31);
    ndsGfxVblank();
    ndsUiPresent();
}

static bool save(const char* what) {
    if (!s_sd) return false;
    grabThumb();
    ndsUiShow(NS_LOADING);
    ndsUiProgress(50, what);
    NdsInput in;
    ndsUiFrame(0, 0, &in);
    ndsUiPresent();
    if (s_now.difficulty != (g_difficulty & 3)) { s_now.difficulty = g_difficulty & 3; writeKind(s_now); }
    return LevelStorage::save(&g_world, s_dir, LevelStorage::getActiveSeed(), g_gameMode->isCreative() ? 1 : 0, s_now.name, false);
}

void ndsSaveWorld() {
    const bool ok = save("Saving world");
    ndsUiShow(NS_PAUSE);
    ndsUiToast(ok ? "World saved" : s_sd ? "Saving failed" : "No SD card: can't save");
    s_last = sysTimeUs();
}

void ndsQuitWorld() {
    const bool guest = netGuest();
    netStop();
    if (guest) return;
    const bool ok = !s_sd || save("Saving world");
    dropWorld();
    ndsUiShow(NS_TITLE);
    if (!ok) ndsUiToast("Saving failed");
}

void ndsRespawn(LocalPlayer* p) {
    p->health = p->getMaxHealth();
    p->foodData = FoodData();
    if (!gameRule(RULE_KEEP_INVENTORY)) {
        p->experienceLevel = p->totalExperience = 0;
        p->experienceProgress = 0.0f;
        p->score = 0;
    }
    p->setSprinting(false);
    p->deathTime = p->hurtTime = p->invulnerableTime = 0;
    p->onFire = 0;
    p->removeAllEffects();
    g_level.validateSpawn();
    const bool bed = p->hasRespawnPosition();
    p->x = (bed ? p->respawnX : g_level.spawnX) + 0.5f;
    p->z = (bed ? p->respawnZ : g_level.spawnZ) + 0.5f;
    spawnAt(p, (bed ? p->respawnY : g_level.spawnY) + 1.0f);
    p->resetPos(true);
    if (p == g_level.players[0]) ndsUiShow(NS_GAME);
}

// ---- a moment of the game

#if defined(NDS_FAKE_TWL)
static unsigned int s_ms[8];
#define TIMED(i, what) do { const unsigned int t_ = sysTimeUs(); what; s_ms[i] += sysTimeUs() - t_; } while (0)
#else
#define TIMED(i, what) do { what; } while (0)
#endif

// Rain is only heard: a soft patter, duller under a roof.
static void tickRain(const LocalPlayer* p) {
    static int wait = 0;
    if (weatherRainLevel(&g_world, 1.0f) < 0.2f || --wait > 0) return;
    wait = 4 + rand() % 5;
    const int x = (int)floorf(p->x) + rand() % 9 - 4, z = (int)floorf(p->z) + rand() % 9 - 4;
    if (!weatherBiomeRains(&g_world, x, z) || weatherBiomeTemperature(&g_world, x, z) < 0.2f) return;
    const int top = worldTopRainBlock(&g_world, x, z);
    const bool roof = worldTopRainBlock(&g_world, (int)floorf(p->x), (int)floorf(p->z)) > p->y + 1.0f;
    g_level.playSound(x + 0.5f, top, z + 0.5f, "ambient.weather.rain", roof ? 0.1f : 0.2f, roof ? 0.5f : 1.0f);
}

static void tick(unsigned int btn, int keys) {
    LocalPlayer* p = g_level.player;
    unsigned char lx = 128, ly = 128;
    keys = ndsWalkKeys(keys);
    if (g_ndsScreen == NS_GAME) {
        if (keys & KEY_LEFT) lx = 0;
        if (keys & KEY_RIGHT) lx = 255;
        if (keys & KEY_UP) ly = 0;
        if (keys & KEY_DOWN) ly = 255;
    }
    if (netGuest()) {
        TIMED(0, netGuestTick(btn, lx, ly));
        g_level.tickCaveMood();
        tickRain(p);
        g_cloudTicks++;
        return;
    }
    TIMED(0, if (g_level.canTickAt(p->x, p->z)) p->aiStep((int)btn, lx, ly, 128, 128));
    netHostTick();
    g_world.simTick = true;
    TIMED(1, worldTick(&g_world));
    TIMED(2, g_level.tickEntities());
    g_level.tickVillages();
    g_level.tickTileEntities();
    g_world.simTick = false;
    g_level.tickCaveMood();
    tickRain(p);
    g_cloudTicks++;
    if (g_useItemDelay > 0) g_useItemDelay--;
    netHostAfterTick();
}

static void play(const NdsInput& in, int keys) {
    LocalPlayer* p = g_level.player;
    const unsigned int now = sysTimeUs();
    float dt = (now - s_last) / 1000000.0f;
    s_last = now;
    if (dt > 0.25f) dt = 0.25f;

    // With someone else in it the world does not stop.
    const bool guest = netGuest(), paused = g_ndsScreen == NS_PAUSE && !guest && !netHasGuest();
    if (!paused) {
        g_gameSeconds += dt;
        if (in.lookX || in.lookY) p->turn(in.lookX * 3.5f, in.lookY * 3.5f);
        if (guest) netGuestInput(in.pressed, in.held);
        else if (g_ndsScreen == NS_GAME) gameModeHandleInput(in.pressed, in.held);
        netHostInput();
        s_passed += dt * 20.0f;
        // A press shorter than a tick still counts.
        static unsigned int owed;
        owed |= in.held;
        int n = (int)s_passed;
        s_passed -= n;
        if (n > 3) n = 3;
        for (int i = 0; i < n; i++) { tick(owed, keys); owed = in.held; }
        s_alpha = s_passed;
        if (p->health <= 0 && g_ndsScreen != NS_DEAD) ndsUiShow(NS_DEAD);
        if (guest && p->health > 0 && g_ndsScreen == NS_DEAD) ndsUiShow(NS_GAME);
        if (guest && g_ndsScreen == NS_LOADING) {
            const int pc = netGuestReady();
            ndsUiProgress(pc, "Receiving world");
            if (pc >= 80) ndsUiShow(NS_GAME);
        }
    }

    g_viewDist = g_viewDistEff = g_ndsViewChunks * 16.0f;
    if (guest) TIMED(3, netGuestStream());
    else {
        const LocalPlayer* o = g_level.players[1];
        const float other[2] = { o ? o->x : 0.0f, o ? o->z : 0.0f };
        TIMED(3, worldStream(&g_world, p->x, p->z, 4, o ? other : 0));
    }
    g_world.simTick = true;
    TIMED(4, worldUpdateLights(&g_world));
    g_world.simTick = false;
    static int heldBack = 0;
    const bool settling = !g_world.lightQueue.empty() && heldBack < 12;
    heldBack = settling ? heldBack + 1 : 0;
    worldDrainPlayerEdits(&g_world, settling ? 0 : 4);
    lightCompactStep(&g_world);
    if (!settling) TIMED(5, ndsMeshSome(12000));
    TIMED(6, ndsDrawFrame(s_alpha));
}

// A block of grass turning behind the menus.
static void drawTitleScene() {
    static int turn = 0;
    turn += s_making ? 500 : 90;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspectivef32(6371, 5461, 82, 32 << 12);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glScalef32(1024, 1024, 1024);
    ndsEntitiesBegin();
    static const short blocks[5] = { BLOCK_GRASS, BLOCK_PLANKS, BLOCK_STONE, BLOCK_LOG, BLOCK_ORE_DIAMOND };
    static ItemModelRenderer m;
    for (int i = 0; i < 5; i++) {
        g_renderer.MatrixPush();
        g_renderer.MatrixTranslate((i - 2) * 1.45f, sinf(turn / 1900.0f + i) * 0.18f - 0.1f, -4.6f);
        g_renderer.MatrixRotateX(0.5f);
        glRotateYi(turn + i * 2500);
        g_renderer.MatrixTranslate(-0.5f, -150.5f, -0.5f);
        if (m.buildShared(blocks[i], 0, 0xFFFFFFFFu)) m.drawShared(true);
        g_renderer.MatrixPop();
    }
    GFX_FLUSH = GL_WBUFFERING;
}

// ---- start

static void crosshair(bool on) {
    oamSet(&oamMain, 0, 120, 88, 0, 0, SpriteSize_16x16, SpriteColorFormat_16Color, oamGetGfxPtr(&oamMain, 0), -1, false, !on, false, false, false);
    oamUpdate(&oamMain);
}

[[maybe_unused]] static void needDsi() {
    consoleDemoInit();
    iprintf("\n\n  CraftLink\n\n  DSi mode is needed: the real\n  world does not fit in the\n  Nintendo DS's 4 MB.\n\n"
            "  In TWiLight Menu++: press Y\n  on the game and choose\n  \"DSi mode\".\n\n  Free memory: %u KB", sysMaxFreeMem() / 1024);
    for (;;) swiWaitForVBlank();
}

static int game(void*) {
    defaultExceptionHandler();
#if !defined(NDS_FAKE_TWL)
    if (!isDSiMode() || sysMaxFreeMem() < 6u << 20) needDsi();
    setCpuClock(true);
#endif
    lcdMainOnTop();
    videoSetMode(MODE_0_3D | DISPLAY_SPR_ACTIVE | DISPLAY_SPR_1D);
    vramSetBankF(VRAM_F_MAIN_SPRITE_0x06400000);
    oamInit(&oamMain, SpriteMapping_1D_32, false);
    {
        u16* g = oamAllocateGfx(&oamMain, SpriteSize_16x16, SpriteColorFormat_16Color);
        unsigned char px[16][16] = {};
        for (int i = 3; i < 13; i++) { px[7][i] = px[8][i] = px[i][7] = px[i][8] = 1; }
        for (int i = 3; i < 13; i++) for (int k : { 6, 9 }) { if (!px[k][i]) px[k][i] = 2; if (!px[i][k]) px[i][k] = 2; }
        for (int i = 0; i < 64; i++) {
            const int tx = i / 16 & 1, ty = i / 32, y = (i & 15) >> 1, x = (i & 1) * 4;
            const unsigned char* r = &px[ty * 8 + y][tx * 8 + x];
            g[i] = (u16)(r[0] | r[1] << 4 | r[2] << 8 | r[3] << 12);
        }
        SPRITE_PALETTE[1] = RGB15(29, 30, 30);
        SPRITE_PALETTE[2] = RGB15(5, 6, 7);
    }
    ndsUiInit();
    ndsUiShow(NS_LOADING);
    ndsUiProgress(5, "Starting");
    NdsInput in;
    ndsUiFrame(0, 0, &in);
    ndsUiPresent();

    glInit();
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_ANTIALIAS);
    glEnable(GL_BLEND);
    glEnable(GL_FOG);
    glFogShift(10);
    for (int i = 0; i < 32; i++) glFogDensity(i, i * 4 > 127 ? 127 : i * 4);
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);
    ndsGfxInit();

    Item::initItems();
    Tile::staticCtor();
    ndsMeshInit();
    g_windowBits = 4;       // room for two windows, when a friend is in
    Entity::initPool(true);
    chunkEntitiesInstall();
    ndsUiProgress(60, "Looking for the SD card");
    ndsUiFrame(0, 0, &in);
    ndsUiPresent();
    findCard();
    const bool sounds = ndsSoundInit(s_root);
    ndsUiShow(NS_TITLE);
    if (!sounds) ndsUiToast("Sounds not found");

    unsigned int second = sysTimeUs();
    int frames = 0;
    for (;;) {
        scanKeys();
        const int down = keysDown(), held = keysHeld();
#if defined(NDS_FAKE_TWL)
        void ndsTestKeys(int down, int held);
        ndsTestKeys(down, held);
#endif
        if (s_making) {
            const int pc = g_terrainProgress;
            ndsUiProgress(pc > 99 ? 99 : pc, s_wantLoad ? "Loading world" : s_making == 1 && pc >= 99 ? "Saving world" : "Creating world");
        }
        netReceive();
        ndsUiFrame(down, held, &in);
        if (s_making > 1) enterWorld();
        if (g_worldBuilt) play(in, held);
        else {
            // While a world is made the blocks turn slowly: the processor has better to do.
            static int every;
            if (!s_making || ++every % 10 == 0) drawTitleScene();
        }
        netSend();
        nextFrame();
        crosshair(g_worldBuilt && g_ndsScreen == NS_GAME);
        frames++;
        if (sysTimeUs() - second >= 1000000) {
            g_ndsFps = frames; frames = 0; second += 1000000;
#if defined(NDS_FAKE_TWL)
            char b[120];
            static int turn;
            static unsigned int s_cap[512] __attribute__((aligned(32)));
            static int s_peak;
            if (!turn) {
                soundPreparePcm(1, 0, 64, soundTimerFromHz(16384), SoundMode_Repeat, SoundFmt_Pcm16, s_cap, 0, 512);
                soundPrepareCap(0, SoundCapDst_ChBNormal, SoundCapSrc_LeftMixer, true, SoundCapFmt_Pcm16, s_cap, 512);
                soundStart(1u << 16 | 2);
            }
            DC_InvalidateRange(s_cap, sizeof s_cap);
            s_peak = 0;
            for (int i = 0; i < 1024; i++) { const int v = abs(((short*)s_cap)[i]); if (v > s_peak) s_peak = v; }
            if (++turn % 3 == 2) siprintf(b, "snd%d peak%d act%x %uk", g_ndsSoundsPlayed, s_peak, soundGetActiveChannels(), sysFreeMem() / 1024);
            else if (turn & 1)
                siprintf(b, "%d p%d s%d m%u %uk e%d f%u", g_ndsFps, g_ndsPolys, g_ndsSections, g_ndsMeshBytes / 1024, sysFreeMem() / 1024,
                         (int)g_level.entities.size(), g_ndsMeshFails);
            else
                siprintf(b, "a%u w%u e%u s%u l%u m%u d%u", s_ms[0] / 1000, s_ms[1] / 1000, s_ms[2] / 1000, s_ms[3] / 1000, s_ms[4] / 1000,
                         s_ms[5] / 1000, s_ms[6] / 1000);
            memset(s_ms, 0, sizeof s_ms);
            if (held & KEY_R) ndsUiToast(b);
#endif
        }
    }
    return 0;
}

int main() {
    // The game's calls go deep and the processor's own fast stack is small.
    static Thread t;
    enum { STACK = 128 * 1024 };
    void* stack = memalign(32, STACK);
    threadPrepare(&t, game, 0, (char*)stack + STACK, MAIN_THREAD_PRIO);
    threadAttachLocalStorage(&t, 0);
    threadStart(&t);
    threadJoin(&t);
    return 0;
}
