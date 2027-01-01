// The guest: walks and looks around in its own copy of the world, says what its fingers do, and is
// told the rest. Also what both ends share: coming together and the messages that come in.
#include "net/net.h"
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <string>

#include "client/gamemode/gamemode.h"
#include "client/player/player_state.h"
#include "client/renderer/item_hand.h"
#include "platform/input.h"
#include "net/link.h"
#include "net/net_wire.h"
#include "platform/sys.h"
#include "world/Container.h"
#include "world/entity/entity_factory.h"
#include "world/entity/entity_types.h"
#include "world/entity/item_entity.h"
#include "world/entity/local_player.h"
#include "world/entity/monster/creeper.h"
#include "world/entity/primed_tnt.h"
#include "world/inventory/inventory.h"
#include "world/level/chunk/chunk_cache.h"
#include "world/level/level.h"
#include "world/level/storage/chunk_entities.h"
#include "world/level/storage/chunk_storage.h"
#include "world/level/storage/level_storage.h"
#include "world/level/tile/tile.h"
#include "world/level/tile/entity/furnace_tile_entity.h"
#include "world/level/world.h"

extern World g_world;
extern Level g_level;
extern bool g_worldBuilt;
extern int g_difficulty;
bool g_netSpawning = false;
char g_netOther[12] = "";

int netApart(int cx, int cz, const LocalPlayer* p) {
    const int dx = abs(cx - ((int)floorf(p->x) >> 4)), dz = abs(cz - ((int)floorf(p->z) >> 4));
    return dx > dz ? dx : dz;
}

// ---- what the guest knows

struct Mirror { Entity* e; unsigned char gen, flags, extra; signed char steps; float x, y, z, yaw, pitch, head; };
struct Want { int cx, cz; unsigned int at; };
static Mirror s_mirror[THINGS];
static std::vector<Want> s_asked;
static struct Guest {
    bool joining, inside, riding, sleeping, sendNow;
    unsigned int since, lastState, held;
    unsigned char radius, ack, uses, breaks, swings, lx, ly;
    unsigned short seq;
    float rideX, rideY, rideZ;
    Mirror host;
} G;

// The other console's chest or furnace, as far as this one has been told.
struct FarBox : Container {
    std::vector<ItemInstance> items;
    std::string title;
    FarBox(int n, const char* t) : Container(ContainerType::CONTAINER), items(n), title(t) {}
    ItemInstance* getItem(int i) { return i >= 0 && i < (int)items.size() ? &items[i] : 0; }
    void setItem(int i, ItemInstance* it) { if (i >= 0 && i < (int)items.size()) { if (it) items[i] = *it; else items[i].setNull(); } }
    ItemInstance removeItem(int, int) { return ItemInstance(); }
    std::string getName() const { return title; }
    int getContainerSize() const { return items.size(); }
    int getMaxStackSize() const { return 64; }
    bool stillValid(Player*) { return true; }
    void startOpen() {}
    void stopOpen() {}
};
struct FarFurnace : FurnaceTileEntity { bool stillValid(Player*) { return true; } };
static FarBox* s_far;
static FarFurnace* s_farFurnace;
static void forgetFar() { FarBox* b = s_far; FarFurnace* f = s_farFurnace; s_far = 0; s_farFurnace = 0; delete b; delete f; }

// ---- chests, signs and the like: blocks that are drawn as things on the 3DS

#if defined(PLATFORM_3DS)
static bool isThing(int id) {
    if (id <= 0 || !Tile::isEntityTile[id]) return false;
    switch (Tile::tiles[id]->getTileEntityType()) {
        case TE_CHEST: case TE_ENDER_CHEST: case TE_SIGN: case TE_SKULL: case TE_MOB_SPAWNER: case TE_ENCHANTMENT_TABLE: case TE_END_PORTAL: case TE_BEACON: return true;
    }
    return false;
}
static TileEntity* plantedAt(int x, int y, int z) { return g_level.getTileEntity(x, y, z); }
static void plant(int x, int y, int z, int id) { if (isThing(id) && worldReady(&g_world, x, z)) g_level.getTileEntity(x, y, z); }
static void unplant(int x, int y, int z, int id) {
    if (!worldReady(&g_world, x, z)) return;
    const int was = worldBlock(&g_world, x, y, z);
    if (was != id && Tile::isEntityTile[was]) g_level.removeTileEntity(x, y, z);
}
static void uprootChunk(World*, int cx, int cz) {
    std::vector<TileEntity*>& all = g_level.tileEntities;
    for (size_t i = 0; i < all.size(); ) {
        TileEntity* e = all[i];
        if (e && (e->x >> 4 != cx || e->z >> 4 != cz)) { i++; continue; }
        delete e;
        all[i] = all.back();
        all.pop_back();
    }
}
static void plantChunk(int cx, int cz) {
    if (!worldChunkReady(&g_world, cx, cz)) return;
    static unsigned char col[WORLD_H];
    for (int x = cx * 16; x < cx * 16 + 16; x++)
        for (int z = cz * 16; z < cz * 16 + 16; z++) {
            blockColumnGet(&g_world, x, z, col);
            for (int y = 0; y < WORLD_H; y++) if (isThing(col[y])) g_level.getTileEntity(x, y, z);
        }
}
// The other player's hand moves by the same clockwork as one's own.
struct AsHost { AsHost() { g_level.setCurrentPlayer(1); } ~AsHost() { g_level.setCurrentPlayer(0); } };
static void hostSwings() { AsHost now; playerSwing(); }
static void hostHand() { AsHost now; itemHandTick(); }
#else
static TileEntity* plantedAt(int, int, int) { return 0; }
static void plant(int, int, int, int) {}
static void unplant(int, int, int, int) {}
static void plantChunk(int, int) {}
static void hostSwings() {}
static void hostHand() {}
#endif

// ---- coming together

bool netGuest() { return g_worldRemote; }
bool netJoining() { return G.joining; }
bool netHasGuest() { return !g_worldRemote && g_level.playerCount > 1; }
bool netOpen() { return g_linkRole == ROLE_HOST; }
const char* netOther() { return g_netOther; }

const char* netStatus() {
    switch (linkWifi()) {
        case LINK_OFF: return "Wi-Fi off";
        case LINK_CONNECTING: return "Connecting to Wi-Fi...";
        case LINK_FAILED: return "Wi-Fi not available";
        default: return g_linkRole == ROLE_SEARCH ? "Looking for games nearby..." : netHasGuest() ? "Sharing this world" : "Waiting for a friend...";
    }
}

void netSearch() { linkWifiStart(); linkRole(ROLE_SEARCH); }
int netGames() { return g_linkGames.size(); }
const char* netGameName(int i, char* line) {
    const LinkGame& g = g_linkGames[i];
    sprintf(line, "%s%s%s", g.host, g.mode ? " - Creative" : " - Survival", g.full ? " (full)" : "");
    return g.world;
}
void netJoin(int i) {
    if (i < 0 || i >= (int)g_linkGames.size()) return;
    const LinkGame g = g_linkGames[i];
    snprintf(g_netOther, sizeof g_netOther, "%s", g.host);
    memset(&G, 0, sizeof G);
    linkJoin(g);
    G.joining = true;
    G.since = sysTimeUs();
    netUiJoining();
}

static void welcome(R& r) {
    const float x = r.f(), y = r.f(), z = r.f(), yaw = r.f(), pitch = r.f();
    const int mode = r.u8(), difficulty = r.u8();
    const unsigned int lo = r.u32(), hi = r.u32(), time = r.u32(), day = r.u32();
    r.text(g_netOther, sizeof g_netOther);
    G.radius = r.u8();
    const int type = r.u8();
    if (r.bad) { linkHangUp(); return; }
    memset(s_mirror, 0, sizeof s_mirror);
    s_asked.clear();
    g_worldRemote = true;
    g_chunkEntityHooks = ChunkEntityHooks();
#if defined(PLATFORM_3DS)
    g_chunkEntityHooks.drop = uprootChunk;
#endif
    g_difficulty = difficulty & 3;
    if (!netUiEnter(mode & 1)) { linkHangUp(); return; }
    LevelStorage::setActiveWorld("", 0, mode & 1, "", type);
    worldSetSeed((long long)((unsigned long long)hi << 32 | lo));
    g_world.time = time; g_world.dayTime = day;
    LocalPlayer* p = g_level.player;
    p->yRot = p->yRotO = yaw; p->xRot = p->xRotO = pitch;
    p->setPos(x, y, z);
    p->xo = p->xOld = x; p->yo = p->yOld = y; p->zo = p->zOld = z;
    LocalPlayer* h;
    { Entity::HeapAllocScope heap; h = new LocalPlayer(&g_level); }
    g_level.seatPlayer(1, h);
    h->health = 20;
    h->inventory->reinit(mode == 1);
    h->setPos(x, y, z);
    G.host.x = x; G.host.y = y; G.host.z = z;
    G.joining = false;
    G.inside = true;
    W w;
    w.text(linkOwnName());
    linkSend(C_NAME, w.b);
}

// ---- things that arrive for certain

static void dropMirror(Mirror& m) { if (m.e) g_level.removeEntityNow(m.e); m.e = 0; }

static void placeThing(R& r) {
    const int slot = r.u8(), gen = r.u8();
    if (r.bad || slot >= THINGS) return;
    Mirror& m = s_mirror[slot];
    MemReader mr(r.p, r.left());
    CompoundTag* t = NbtIo::read(&mr);
    if (!t) return;
    const int type = t->getInt("id");
    Entity* e = m.e;
    if (e && m.gen == gen && e->getEntityTypeId() == type) {
        // The same one, looking different.
        const float x = e->x, y = e->y, z = e->z, yr = e->yRot, xr = e->xRot;
        e->load(t);
        e->setPos(x, y, z);
        e->yRot = e->yRotO = yr; e->xRot = e->xRotO = xr;
    } else {
        dropMirror(m);
        g_netSpawning = true;
        if (type == EntityTypes::IdItemEntity ? Entity::freeDropSlots() > 2 : Entity::hasFreeSlot()) e = EntityFactory::loadEntity(t, &g_level);
        else e = 0;
        if (e) {
            g_level.entities.push_back(e);
            g_level.linkEntity(e);
            m.x = e->x; m.y = e->y; m.z = e->z; m.yaw = m.head = e->yRot; m.pitch = e->xRot; m.steps = 0; m.flags = m.extra = 0;
            e->xOld = e->xo = e->x; e->yOld = e->yo = e->y; e->zOld = e->zo = e->z;
            e->yRotO = e->yRot; e->xRotO = e->xRot;
            if (e->isMob()) { Mob* b = (Mob*)e; b->yBodyRot = b->yBodyRotO = b->yHeadRot = b->yHeadRotO = e->yRot; }
        }
        m.e = e;
        m.gen = gen;
        g_netSpawning = false;
    }
    t->deleteChildren();
    delete t;
}

static void readBag(R& r) {
    LocalPlayer* p = g_level.player;
    Inventory* inv = p->inventory;
    const int n = r.u8();
    for (int i = 0; i < n && !r.bad; i++) { ItemInstance it = r.item(); if (i < inv->getContainerSize()) inv->setItem(i, it.isNull() ? 0 : &it); }
    for (int i = 0; i < 9 && !r.bad; i++) { const int s = r.s8(); if (s < inv->getContainerSize()) inv->linkedSlots[i].inventorySlot = s; }
    for (int i = 0; i < 4 && !r.bad; i++) { const ItemInstance it = r.item(); p->setArmor(i, it.isNull() ? 0 : &it); }
    netUiBagChanged();
}

// -> false to leave the rest for the next frame: a chunk is a lot of work
static bool fromHost(int type, const unsigned char* data, int len) {
    R r(data, len);
    LocalPlayer* p = g_level.player;
    if (type == S_WELCOME) { if (G.joining) welcome(r); return false; }
    if (!G.inside || !p) return true;
    switch (type) {
        case S_CHUNK: {
            const int cx = (int)r.u32(), cz = (int)r.u32();
            if (r.bad) break;
            worldStreamRemote(&g_world, p->x, p->z, cx, cz, r.p, r.left());
            plantChunk(cx, cz);
            for (size_t i = 0; i < s_asked.size(); i++) if (s_asked[i].cx == cx && s_asked[i].cz == cz) { s_asked.erase(s_asked.begin() + i); break; }
            return false;
        }
        case S_BLOCKS: {
            const int bx = (int)r.u32(), bz = (int)r.u32();
            while (r.left() >= 7) {
                const int x = bx + r.s16(), y = r.u8(), z = bz + r.s16(), id = r.u8(), d = r.u8();
                unplant(x, y, z, id);
                worldWriteRemote(&g_world, x, y, z, (unsigned char)id, (unsigned char)(d & 15));
                plant(x, y, z, id);
            }
            break;
        }
        case S_SPAWN: placeThing(r); break;
        case S_GONE:
            while (r.left() >= 2) { const int slot = r.u8(), gen = r.u8(); if (slot < THINGS && s_mirror[slot].gen == gen) dropMirror(s_mirror[slot]); }
            break;
        case S_BAG: readBag(r); break;
        case S_BOX: {
            netUiCarried() = r.item();
            const int n = r.u8();
            for (int i = 0; i < n && !r.bad; i++) {
                ItemInstance it = r.item();
                if (s_farFurnace) { if (i < 3) s_farFurnace->items[i] = it; }
                else if (s_far) s_far->setItem(i, &it);
            }
            if (s_farFurnace && n == 3 && r.left() >= 6) { s_farFurnace->tickCount = r.u16(); s_farFurnace->litTime = r.u16(); s_farFurnace->litDuration = r.u16(); }
            netUiBoxChanged();
            break;
        }
        case S_OPEN: {
            const int kind = r.u8(), n = r.u8();
            char name[64];
            r.text(name, sizeof name);
            if (r.bad || n > 54) break;
            if (kind == 2) { netUiOpenBox(0, 0); break; }
            forgetFar();
            if (kind == 1) { s_farFurnace = new FarFurnace(); netUiOpenBox(s_farFurnace, s_farFurnace); }
            else { s_far = new FarBox(n, name); netUiOpenBox(s_far, 0); }
            break;
        }
        case S_SHUT: netUiShutBox(); break;
        case S_PLATE: {
            const int x = (int)r.u32(), y = r.u8(), z = (int)r.u32();
            TileEntity* e = r.bad || !worldReady(&g_world, x, z) ? 0 : plantedAt(x, y, z);
            if (!e || (e->type != TE_SIGN && e->type != TE_SKULL)) break;
            MemReader m(r.p, r.left());
            if (CompoundTag* t = NbtIo::read(&m)) { if (t->getInt("id") == e->type || !t->contains("id")) e->load(t); t->deleteChildren(); delete t; }
            break;
        }
        case S_EFFECTS: {
            p->activeEffects.clear();
            for (int n = r.u8(); n > 0 && !r.bad; n--) {
                const int id = r.u8(), amp = r.u8(), dur = (int)r.u32();
                if (!r.bad && MobEffect::get(id)) p->activeEffects[id] = MobEffectInstance(id, dur, amp);
            }
            break;
        }
        case S_PUSH: { const float x = r.f(), y = r.f(), z = r.f(); if (!r.bad) { p->xd = x; p->yd = y; p->zd = z; } break; }
        case S_TELL: { char b[80]; r.text(b, sizeof b); netUiToast(b); break; }
    }
    return true;
}

// ---- things of which only the newest counts

static void aim(Mirror& m, float x, float y, float z, float yaw, float pitch, float head) {
    m.x = x; m.y = y; m.z = z; m.yaw = yaw; m.pitch = pitch; m.head = head; m.steps = 3;
}

static void readState(R& r) {
    LocalPlayer* p = g_level.player;
    const unsigned int time = r.u32(), day = r.u32();
    const int rain = r.u8(), thunder = r.u8(), bolt = r.u8(), flags = r.u8(), difficulty = r.u8();
    const int health = r.s16(), food = r.u8(), air = r.s16(), level = r.u16(), xp = r.u8(), mining = r.u8(), tp = r.u8();
    const float x = r.f(), y = r.f(), z = r.f();
    const float hx = r.f(), hy = r.f(), hz = r.f(), hyaw = turnBack(r.u16()), hpitch = turnBack(r.u16());
    const int hf = r.u8(), swings = r.u8(), held = r.u16(), heldData = r.s16();
    int worn[4];
    for (int& a : worn) a = r.u16();
    const int radius = r.u8();
    if (r.bad || (G.lastState && (int)(time - G.lastState) < 0)) return;
    G.lastState = time;
    G.radius = radius;
    g_world.time = time; g_world.dayTime = day;
    g_world.oRainLevel = g_world.rainLevel = rain / 255.0f; g_world.oThunderLevel = g_world.thunderLevel = thunder / 255.0f;
    g_world.raining = rain > 0; g_world.thundering = thunder > 0;
    g_world.lightningBoltTime = bolt;
    g_difficulty = difficulty & 3;
    const bool creative = flags & 1;
    if (g_gameMode && g_gameMode->isCreative() != creative) { gameModeSwitch(creative); if (!creative) p->flying = false; }
    G.riding = flags & 2; G.sleeping = flags & 4;
    if (flags & 8) {
        const ItemInstance* it = p->inventory->getSelected();
        if (!p->isUsingItem() && it) p->item = *it;
        p->useItemDuration = 10000;     // it is the one who hosts who says when it is eaten
    } else p->item.setNull();
    p->onFire = flags & 16 ? 20 : 0;
    if (health < p->health) p->animateHurt();
    p->health = health;
    p->foodData.setFoodLevel(food);
    p->airSupply = air;
    p->experienceLevel = level; p->experienceProgress = xp / 255.0f;
    g_mining.active = mining > 0; g_mining.progress = mining ? (mining - 1) / 250.0f : 0.0f;
    G.rideX = x; G.rideY = y; G.rideZ = z;
    if (tp != G.ack) {
        G.ack = tp;
        p->setPos(x, y, z);
        p->ySlideOffset = 0.0f;
        p->xo = x; p->yo = y; p->zo = z;
        p->xd = p->yd = p->zd = 0.0f;
        p->fallDistance = 0.0f;
        G.sendNow = true;
    }

    LocalPlayer* h = g_level.players[1];
    aim(G.host, hx, hy, hz, hyaw, hpitch, hyaw);
    h->sneaking = hf & 1;
    if (hf & 8 && !(G.host.flags & 8)) h->animateHurt();
    if (!(hf & 2)) h->health = 20;
    G.host.flags = hf;
    if (swings != G.swings) { G.swings = swings; h->swing(); hostSwings(); }
    ItemInstance it((short)held, 1, (short)heldData);
    h->inventory->selected = 0;
    h->inventory->setItem(h->inventory->getLinkedSlot(0), held && it.getItem() ? &it : 0);
    for (int i = 0; i < 4; i++) { const ItemInstance a((short)worn[i], 1, 0); h->setArmor(i, worn[i] && a.getItem() ? &a : 0); }
}

static void looseFromHost(int type, const unsigned char* data, int len) {
    R r(data, len);
    if (!G.inside || !g_level.player) return;
    if (type == L_STATE) readState(r);
    else if (type == L_SOUNDS) {
        while (r.left() > 3) { char name[40]; r.text(name, sizeof name); const float v = r.u8() / 255.0f, pitch = r.u8() / 63.0f; if (!r.bad) netSoundOwn(name, v, pitch); }
    } else if (type == L_WHERE) {
        const int bx = (int)r.u32(), by = (int)r.u32(), bz = (int)r.u32();
        while (r.left() >= 13) {
            const int slot = r.u8(), gen = r.u8();
            const float x = bx + r.s16() / 64.0f, y = by + r.s16() / 64.0f, z = bz + r.s16() / 64.0f;
            const float yaw = turnBack(r.u8() << 8), pitch = turnBack(r.u8() << 8), head = turnBack(r.u8() << 8);
            const int flags = r.u8(), extra = r.u8();
            if (slot >= THINGS || !s_mirror[slot].e || s_mirror[slot].gen != gen) continue;
            Mirror& m = s_mirror[slot];
            aim(m, x, y, z, yaw, pitch, head);
            if (flags & 1 && !(m.flags & 1)) m.e->animateHurt();
            m.flags = flags; m.extra = extra;
        }
    }
}

// ---- a moment of the guest's game

// One step of the way towards where the host says it is.
static void follow(Entity* e, Mirror& m) {
    e->xOld = e->xo = e->x; e->yOld = e->yo = e->y; e->zOld = e->zo = e->z;
    e->yRotO = e->yRot; e->xRotO = e->xRot;
    e->tickCount++;
    Mob* b = e->isMob() ? (Mob*)e : 0;
    if (b) { b->yHeadRotO = b->yHeadRot; b->yBodyRotO = b->yBodyRot; }
    if (m.steps > 0) {
        const float k = 1.0f / m.steps--;
        const float dx = m.x - e->x, dy = m.y - e->y, dz = m.z - e->z;
        if (dx * dx + dy * dy + dz * dz > 64.0f) { e->setPos(m.x, m.y, m.z); e->xOld = e->xo = e->x; e->yOld = e->yo = e->y; e->zOld = e->zo = e->z; }
        else e->setPos(e->x + dx * k, e->y + dy * k, e->z + dz * k);
        e->yRot += (near180(m.yaw, e->yRot) - e->yRot) * k;
        e->xRot += (m.pitch - e->xRot) * k;
        if (b) b->yHeadRot += (near180(m.head, b->yHeadRot) - b->yHeadRot) * k;
    }
    e->onFire = m.flags & 4 ? 20 : 0;
    if (!b) return;
    if (b->hurtTime > 0) b->hurtTime--;
    if (m.flags & 2) { b->health = 0; if (b->deathTime < 20) b->deathTime++; } else b->deathTime = 0;
    const float dx = b->x - b->xo, dz = b->z - b->zo;
    float to = b->yBodyRot;
    if (dx * dx + dz * dz > 0.0025f) to = near180(atan2f(-dx, dz) * (180.0f / 3.14159265f), b->yBodyRot);
    b->yBodyRot += (to - b->yBodyRot) * 0.3f;
    float off = near180(b->yHeadRot, b->yBodyRot) - b->yBodyRot;
    off = off < -75.0f ? -75.0f : off > 75.0f ? 75.0f : off;
    b->yBodyRot = near180(b->yHeadRot - off, b->yBodyRotO);
    b->updateWalkAnim();
    b->updateAttackAnim();
}

static void sendInput() {
    const LocalPlayer* p = g_level.player;
    W w;
    w.u16(++G.seq);
    w.f(p->x); w.f(p->y); w.f(p->z); w.u16(angle(p->yRot)); w.u16(angle(p->xRot));
    w.u32(G.held); w.u8(G.lx); w.u8(G.ly); w.u8(G.uses); w.u8(G.breaks); w.u8(p->inventory->selected);
    w.u8((p->flying ? F_FLY : 0) | (p->sneaking ? F_SNEAK : 0) | (p->isSprinting() ? F_SPRINT : 0)); w.u8(G.ack);
    linkSendLoose(L_INPUT, w.b);
    G.sendNow = false;
}

void netGuestInput(unsigned int pressed, unsigned int held) {
    G.held = held;
    if (pressed & BTN_LTRIGGER) { G.uses++; G.sendNow = true; playerSwing(); }
    if (pressed & BTN_RTRIGGER) { G.breaks++; G.sendNow = true; }
    if (held & BTN_RTRIGGER) playerSwing();
}

void netGuestTick(unsigned int btn, unsigned char lx, unsigned char ly, unsigned char rx, unsigned char ry) {
    LocalPlayer* p = g_level.player;
    G.lx = lx; G.ly = ly;
    G.held = btn;
    if (g_mining.active) {
        const BlockHit h = worldPick(&g_world, p->x, p->y, p->z, p->yRot, p->xRot, 5.0f);
        g_mining.y = -1;
        if (h.hit) { g_mining.x = h.x; g_mining.y = h.y; g_mining.z = h.z; }
    }
    if (G.riding || G.sleeping || p->health <= 0) {
        p->xo = p->x; p->yo = p->y; p->zo = p->z;
        p->yRotO = p->yRot; p->xRotO = p->xRot;
        if (p->health > 0) p->setPos(p->x + (G.rideX - p->x) * 0.5f, p->y + (G.rideY - p->y) * 0.5f, p->z + (G.rideZ - p->z) * 0.5f);
        p->xd = p->yd = p->zd = 0.0f;
        itemHandTick();
    } else if (g_level.canTickAt(p->x, p->z)) p->aiStep(btn, lx, ly, rx, ry);
    for (Mirror& m : s_mirror) {
        if (!m.e || m.e->isHangingEntity()) continue;
        follow(m.e, m);
        const int type = m.e->getEntityTypeId();
        if (type == EntityTypes::IdItemEntity) ((ItemEntity*)m.e)->age++;
        else if (type == EntityTypes::IdCreeper) ((Creeper*)m.e)->showSwelling(m.extra);
        else if (type == EntityTypes::IdPrimedTnt) ((PrimedTnt*)m.e)->life = m.extra;
        g_level.relinkIfMoved(m.e);
    }
    follow(g_level.players[1], G.host);
    hostHand();
    // What this console's own copy of the rules made up in passing.
    for (size_t i = 0; i < g_level.entities.size(); ) {
        Entity* e = g_level.entities[i];
        if (!e->removed) { i++; continue; }
        for (Mirror& m : s_mirror) if (m.e == e) m.e = 0;
        g_level.removeEntityNow(e);
    }
    g_world.time++; g_world.dayTime++;
    worldUpdateSkyDarken(&g_world);
    sendInput();
}

void netGuestStream() {
    LocalPlayer* p = g_level.player;
    worldStreamRemote(&g_world, p->x, p->z, 0, 0, 0, 0);
    const unsigned int now = sysTimeUs();
    const int pcx = (int)floorf(p->x) >> 4, pcz = (int)floorf(p->z) >> 4, radius = std::min<int>(G.radius, worldLoadRadius(&g_world));
    for (size_t i = 0; i < s_asked.size(); )
        if (now - s_asked[i].at > 8000000 || netApart(s_asked[i].cx, s_asked[i].cz, p) > radius + 1) s_asked.erase(s_asked.begin() + i); else i++;
    while (s_asked.size() < 4) {
        int best = 1 << 30, bx = 0, bz = 0;
        for (int dz = -radius; dz <= radius; dz++)
            for (int dx = -radius; dx <= radius; dx++) {
                const int cx = pcx + dx, cz = pcz + dz, d = dx * dx + dz * dz;
                if (d >= best || !worldChunkInBounds(cx, cz) || worldChunkReady(&g_world, cx, cz)) continue;
                bool asked = false;
                for (const Want& w : s_asked) asked |= w.cx == cx && w.cz == cz;
                if (!asked) { best = d; bx = cx; bz = cz; }
            }
        if (best == 1 << 30) break;
        s_asked.push_back({ bx, bz, now });
        W w;
        w.u32(bx); w.u32(bz);
        linkSend(C_WANT, w.b);
    }
    if (G.sendNow) sendInput();
}

int netGuestReady() {
    const LocalPlayer* p = g_level.player;
    const int pcx = (int)floorf(p->x) >> 4, pcz = (int)floorf(p->z) >> 4;
    // From 80 on there is ground all around to walk on.
    int near = 0, far = 0;
    for (int dz = -2; dz <= 2; dz++)
        for (int dx = -2; dx <= 2; dx++)
            if (!worldChunkInBounds(pcx + dx, pcz + dz) || worldChunkReady(&g_world, pcx + dx, pcz + dz)) (abs(dx) < 2 && abs(dz) < 2 ? near : far)++;
    return near < 9 ? near * 79 / 9 : 80 + far * 20 / 16;
}
int netViewChunks() {
    if (!netGuest() && !netHasGuest()) return 0;
    const int own = worldLoadRadius(&g_world);
    return netGuest() && G.radius < own ? G.radius : own;
}

static void say(int type, const W& w = W()) { linkSend(type, w.b); }
void netClick(int slot, bool half, bool quick) { W w; w.u8(slot); w.u8((half ? 1 : 0) | (quick ? 2 : 0)); say(C_CLICK, w); }
void netToss() { say(C_TOSS); }
void netCloseBox() { say(C_CLOSE); }
void netCraft(int recipe) { W w; w.u16(recipe); say(C_CRAFT, w); }
void netCreative(int hot, const ItemInstance& it) { W w; w.u8(hot); w.item(&it); say(C_CREATIVE, w); }
void netClear(int hot) { W w; w.u8(hot); say(C_CLEAR, w); }
void netDrop(bool all) { sendInput(); W w; w.u8(all); say(C_DROP, w); }
void netRespawn() { say(C_RESPAWN); }

// ---- both ends, once a frame

static void leaveHost(const char* why) {
    G.inside = G.joining = false;
    linkRole(ROLE_NONE);
    netUiLeave(why);
    memset(s_mirror, 0, sizeof s_mirror);
    s_asked.clear();
    forgetFar();
    g_worldRemote = false;
    chunkEntitiesInstall();
    g_netOther[0] = 0;
}

void netStop() {
    if (G.inside || G.joining) { leaveHost(""); return; }
    if (netHasGuest()) netUnseat();
    linkRole(ROLE_NONE);
}

void netReceive() {
    g_linkLoose = g_linkRole == ROLE_HOST ? netLooseFromGuest : looseFromHost;
    g_linkMine.full = !netUiWelcomes();
    linkPump();
    if (netUiBusy() && !G.inside) return;
    int type, len;
    const unsigned char* data;
    if (g_linkRole == ROLE_HOST && g_worldBuilt) {
        if (netHasGuest() && linkSession() != netSeated()) netUnseat();
        if (!netHasGuest() && linkAlive()) netSeat();
        for (int i = 0; i < 32 && netHasGuest() && linkNext(&type, &data, &len); i++) netFromGuest(type, data, len);
    } else if (g_linkRole == ROLE_GUEST) {
        if (linkRefused()) { leaveHost("This game cannot be joined now"); return; }
        if (G.joining && !linkAlive() && sysTimeUs() - G.since > 10000000) { leaveHost("No answer"); return; }
        if (G.inside && !linkAlive()) { leaveHost("Connection closed"); return; }
        for (int i = 0; i < 64 && linkNext(&type, &data, &len); i++) if (!fromHost(type, data, len)) break;
    }
}

void netSend() {
    if (netHasGuest() && !netUiBusy()) netSendLand();
    linkFlush();
}
