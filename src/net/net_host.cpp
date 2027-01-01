// The one who hosts: runs the whole world for both, and tells the guest what it looks like.
#include "net/net.h"
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

#include "client/gamemode/gamemode.h"
#include "client/player/player_state.h"
#include "client/renderer/item_hand.h"
#include "platform/audio/sound.h"
#include "platform/input.h"
#include "net/link.h"
#include "net/net_menu.h"
#include "net/net_wire.h"
#include "world/entity/entity_types.h"
#include "world/entity/local_player.h"
#include "world/entity/monster/creeper.h"
#include "world/entity/primed_tnt.h"
#include "world/inventory/inventory.h"
#include "world/item/crafting/crafting_menu.h"
#include "world/level/chunk/chunk_cache.h"
#include "world/level/level.h"
#include "world/level/storage/chunk_storage.h"
#include "world/level/storage/level_storage.h"
#include "world/level/tile/entity/tile_entity.h"
#include "world/level/world.h"

extern World g_world;
extern Level g_level;
extern int g_difficulty, g_autoJump;

struct Input {
    float x, y, z, yaw, pitch;
    unsigned int held;
    unsigned char lx, ly, uses, breaks, selected, flags, ack;
};
struct Known { int id; unsigned int look; unsigned char gen; bool used, seen; };
struct Given { int cx, cz; bool rough; };

static struct Host {
    unsigned int session;
    Input in;
    bool heard;
    unsigned short seq;
    unsigned char uses, breaks, owedUses, owedBreaks;
    unsigned char teleport;
    float atX, atY, atZ;
    Entity* riding;
    bool slept;
    int swings;
    unsigned int bagLook, boxLook, effectLook;
    bool boxOpen;
    int turn, ticks;
} H;
static Known s_known[THINGS];
static std::vector<Given> s_given, s_wanted;
static std::vector<int> s_edits;            // x, y, z after one another
struct Plate { int x, y, z; unsigned int look; };
static std::vector<Plate> s_plates;         // signs and heads the guest knows
static W s_sounds;
static int s_soundN;
static NetMenu s_box;
static bool s_serving = false;

bool netServing() { return s_serving; }
bool netNotHere() {
    if (!s_serving) return false;
    netTell("Only the one who hosts can use this");
    return true;
}
void netSoundOwn(const char* name, float volume, float pitch) {
    const bool was = s_serving;
    s_serving = false;
    soundPlay(name, volume, pitch);
    s_serving = was;
}
unsigned int netSeated() { return H.session; }

static LocalPlayer* guest() { return g_level.players[1]; }
struct ForGuest {
    ForGuest() { s_serving = true; g_level.setCurrentPlayer(1); }
    ~ForGuest() { g_level.setCurrentPlayer(0); s_serving = false; }
};

static void blockWritten(int x, int y, int z) {
    for (const Given& g : s_given)
        if (g.cx == x >> 4 && g.cz == z >> 4) {
            const size_t n = s_edits.size();
            for (size_t i = n; i >= 3 && i + 24 > n; i -= 3) if (s_edits[i - 3] == x && s_edits[i - 2] == y && s_edits[i - 1] == z) return;
            s_edits.push_back(x); s_edits.push_back(y); s_edits.push_back(z);
            return;
        }
}

void netHost(const char* world, int mode) {
    linkWifiStart();
    memset(&g_linkMine, 0, sizeof g_linkMine);
    snprintf(g_linkMine.world, sizeof g_linkMine.world, "%s", world);
    snprintf(g_linkMine.host, sizeof g_linkMine.host, "%s", linkOwnName());
    g_linkMine.mode = (unsigned char)mode;
    linkRole(ROLE_HOST);
}

// ---- coming and going

void netSeat() {
    LocalPlayer* host = g_level.players[0];
    LocalPlayer* p;
    { Entity::HeapAllocScope heap; p = new LocalPlayer(&g_level); }
    memset(&H, 0, sizeof H);
    H.session = linkSession();
    memset(s_known, 0, sizeof s_known);
    s_given.clear(); s_wanted.clear(); s_edits.clear(); s_plates.clear();
    s_sounds.b.clear(); s_soundN = 0;
    g_level.seatPlayer(1, p);
    {
        ForGuest now;
        p->health = p->getMaxHealth();
        p->inventory->reinit(host->inventory->isCreative());
        Player::enableAllPlayerPrivileges(p->m_uiGamePrivileges, true);
        const LevelStorage::GuestLoad was = LevelStorage::guestLoad(p);
        const bool dead = p->health <= 0;
        if (dead) { p->health = p->getMaxHealth(); p->foodData = FoodData(); p->onFire = 0; }
        worldSetTwoWay(&g_world, true, host->x, host->z);
        if (was == LevelStorage::GUEST_HERE && !dead) worldGetChunk(&g_world, (int)floorf(p->x) >> 4, (int)floorf(p->z) >> 4);
        else { p->x = host->x; p->y = host->y; p->z = host->z; p->yRot = host->yRot; }
        p->setPos(p->x, p->y, p->z);
        p->xo = p->xOld = p->x; p->yo = p->yOld = p->y; p->zo = p->zOld = p->z;
        p->xd = p->yd = p->zd = 0.0f;
        p->fallDistance = 0.0f;
        p->yBodyRot = p->yBodyRotO = p->yHeadRot = p->yHeadRotO = p->yRot;
        p->sneaking = p->flying = false;
        s_box.bag();
    }
    H.atX = p->x; H.atY = p->y; H.atZ = p->z;
    H.in.x = p->x; H.in.y = p->y; H.in.z = p->z; H.in.yaw = p->yRot; H.in.lx = H.in.ly = 128;
    H.teleport = 1;
    H.bagLook = H.boxLook = H.effectLook = 1;
    g_onBlockWritten = blockWritten;

    W w;
    w.f(p->x); w.f(p->y); w.f(p->z); w.f(p->yRot); w.f(p->xRot);
    w.u8(g_gameMode->isCreative()); w.u8(g_difficulty & 3);
    const long long seed = worldSeed();
    w.u32((unsigned int)seed); w.u32((unsigned int)(seed >> 32));
    w.u32(g_world.time); w.u32(g_world.dayTime);
    w.text(linkOwnName());
    w.u8(worldLoadRadius(&g_world)); w.u8(LevelStorage::getActiveWorldType());
    linkSend(S_WELCOME, w.b);
}

void netUnseat() {
    LocalPlayer* p = guest();
    if (!p) return;
    g_onBlockWritten = 0;
    {
        ForGuest now;
        s_box.close(p);
        if (p->rider)  { p->rider->riding = 0; p->rider = 0; }
        if (p->riding) { p->riding->rider = 0; p->riding = 0; }
        p->stopUsingItem();
        p->stopSleepInBed(true, true);
    }
    LevelStorage::guestKeep(p);
    for (size_t i = 0; i < g_level.entities.size(); i++) {
        Entity* e = g_level.entities[i];
        if (e && !e->removed && e->isMob() && ((Mob*)e)->getTarget() == (Entity*)p) ((Mob*)e)->setTarget(0);
    }
    g_level.seatPlayer(1, 0);
    g_level.forgetPlayerState();
    delete p;
    worldSetTwoWay(&g_world, false, g_level.players[0]->x, g_level.players[0]->z);
    H.session = 0;
    std::vector<Given>().swap(s_given);
    s_wanted.clear(); s_edits.clear(); s_plates.clear();
    char b[48];
    sprintf(b, "%s left the game", g_netOther[0] ? g_netOther : "Your friend");
    g_netOther[0] = 0;
    netUiToast(b);
}

// ---- what the game says while it works for the guest

void netTell(const char* msg) { W w; w.text(msg); linkSend(S_TELL, w.b); }

void netOpenBox(Container* c, FurnaceTileEntity* f, bool table) {
    LocalPlayer* p = guest();
    s_box.close(p);
    H.boxOpen = false;
    W w;
    if (table) { s_box.bag(); w.u8(2); w.u8(0); w.text(""); }
    else {
        s_box.open(c, f);
        H.boxOpen = true; H.boxLook = 1;
        w.u8(f ? 1 : 0); w.u8(s_box.invAt); w.text(s_box.name.c_str());
    }
    linkSend(S_OPEN, w.b);
}

static void shutBox() {
    if (!H.boxOpen) return;
    H.boxOpen = false;
    s_box.bag();
    linkSend(S_SHUT, 0, 0);
}
void netBoxGone(Container* c) { if (c && c == s_box.box) { s_box.box = 0; s_box.furnace = 0; shutBox(); } }

void netSoundHere(const char* name, float volume, float pitch) {
    if (!linkAlive() || s_soundN >= 12) return;
    s_soundN++;
    s_sounds.text(name); s_sounds.u8(volume > 1.0f ? 255 : (int)(volume * 255.0f)); s_sounds.u8(pitch > 4.0f ? 255 : (int)(pitch * 63.0f));
}
// The guest's console makes the noise of its own steps.
void netSoundAt(float x, float y, float z, const char* name, float volume, float pitch) {
    const LocalPlayer* p = guest();
    if (!strncmp(name, "step.", 5) && fabsf(x - p->x) < 1.2f && fabsf(z - p->z) < 1.2f && fabsf(y - p->y) < 2.5f) return;
    netSoundHere(name, volume, pitch);
}

// ---- what the guest asks for

void netFromGuest(int type, const unsigned char* data, int len) {
    R r(data, len);
    LocalPlayer* p = guest();
    if (!p) return;
    if (type == C_NAME) {
        r.text(g_netOther, sizeof g_netOther);
        char b[48];
        sprintf(b, "%s joined the game", g_netOther[0] ? g_netOther : "A friend");
        netUiToast(b);
        return;
    }
    if (type == C_WANT) {
        const int cx = (int)r.u32(), cz = (int)r.u32();
        for (const Given& g : s_wanted) if (g.cx == cx && g.cz == cz) return;
        if (!r.bad && s_wanted.size() < 16) s_wanted.push_back({ cx, cz, false });
        return;
    }
    ForGuest now;
    if (type == C_RESPAWN) {
        if (p->health > 0) return;
        netUiRespawn(p);
        H.teleport++;
        H.atX = p->x; H.atY = p->y; H.atZ = p->z;
        return;
    }
    if (p->health <= 0) return;
    Inventory* inv = p->inventory;
    H.bagLook++;    // whatever comes of it, the guest hears how its bag looks now
    H.boxLook++;
    switch (type) {
        case C_CLICK: {
            const int slot = r.u8(), how = r.u8();
            if (!r.bad && (H.boxOpen || !s_box.box)) s_box.click(p, slot, how & 1, how & 2);
            break;
        }
        case C_TOSS: s_box.toss(p); break;
        case C_CLOSE: s_box.close(p); s_box.bag(); H.boxOpen = false; break;
        case C_CRAFT: {
            const int i = r.u16();
            lceRecheck(*inv);
            if (i < (int)lceRecipes().size() && lceRecipes()[i].canMake) {
                ItemInstance drop[2];
                int n = 0;
                if (lceCraft(i, *inv, drop, &n, &g_level, p)) for (int k = 0; k < n; k++) p->drop(new ItemInstance(drop[k]));
            }
            lceRecheck(*g_level.players[0]->inventory);
            break;
        }
        case C_CREATIVE: {
            const int hot = r.u8();
            ItemInstance it = r.item();
            if (r.bad || hot > 8 || it.isNull() || !g_gameMode->isCreative()) break;
            if (it.count > it.getMaxStackSize()) it.count = (short)it.getMaxStackSize();
            inv->setItem(inv->getLinkedSlot(hot), &it);
            break;
        }
        case C_CLEAR: { const int hot = r.u8(); if (!r.bad && hot < 9 && g_gameMode->isCreative()) inv->setItem(inv->getLinkedSlot(hot), 0); break; }
        case C_DROP: playerDropSelected(r.u8() == 1); break;
    }
}

void netLooseFromGuest(int type, const unsigned char* data, int len) {
    if (type != L_INPUT || !guest()) return;
    R r(data, len);
    const unsigned short seq = r.u16();
    Input i;
    i.x = r.f(); i.y = r.f(); i.z = r.f(); i.yaw = turnBack(r.u16()); i.pitch = turnBack(r.u16());
    i.held = r.u32(); i.lx = r.u8(); i.ly = r.u8(); i.uses = r.u8(); i.breaks = r.u8(); i.selected = r.u8(); i.flags = r.u8(); i.ack = r.u8();
    if (r.bad || i.selected > 8 || (H.heard && (short)(seq - H.seq) <= 0)) return;
    if (H.heard) {
        H.owedUses = std::min(3, H.owedUses + (unsigned char)(i.uses - H.uses));
        H.owedBreaks = std::min(3, H.owedBreaks + (unsigned char)(i.breaks - H.breaks));
    }
    H.uses = i.uses; H.breaks = i.breaks;
    H.in = i; H.seq = seq; H.heard = true;
}

// ---- playing the guest's part

static void guestLooks(LocalPlayer* p) {
    p->yRot = near180(H.in.yaw, p->yRot);
    p->xRot = H.in.pitch > 89.0f ? 89.0f : H.in.pitch < -89.0f ? -89.0f : H.in.pitch;
    if (p->inventory->selected != H.in.selected) { if (p->isUsingItem()) p->stopUsingItem(); p->inventory->selected = H.in.selected; }
}

void netHostInput() {
    LocalPlayer* p = guest();
    if (!p || !H.heard || p->health <= 0) return;
    ForGuest now;
    guestLooks(p);
    unsigned int pressed = 0;
    const unsigned int held = H.in.held & (BTN_LTRIGGER | BTN_RTRIGGER);
    if (H.owedUses)   { H.owedUses--;   pressed |= BTN_LTRIGGER; }
    if (H.owedBreaks) { H.owedBreaks--; pressed |= BTN_RTRIGGER; }
    gameModeHandleInput(pressed, held | pressed);
}

void netHostTick() {
    LocalPlayer* p = guest();
    if (!p) return;
    ForGuest now;
    // Something else moved the guest: a bed, a pearl, a boat left behind.
    const bool moved = fabsf(p->x - H.atX) + fabsf(p->y - H.atY) + fabsf(p->z - H.atZ) > 0.3f;
    if (!p->riding && (moved || H.riding || H.slept != p->sleeping)) H.teleport++;
    guestLooks(p);
    const bool alive = p->health > 0;
    unsigned int btn = alive ? H.in.held & BTN_START : 0;
    p->flying = g_gameMode->isCreative() && (H.in.flags & F_FLY);
    if (p->flying || p->riding) btn |= H.in.held & BTN_DOWN;
    if (p->sleeping && btn & BTN_START) p->stopSleepInBed(true, true);
    const bool sprint = H.in.flags & F_SPRINT;
    if (p->isSprinting() != sprint) p->setSprinting(sprint);
    p->yHeadRotO = near180(p->yHeadRot, p->yRot); p->yHeadRot = p->yRot;
    p->tickCount++;
    const int jump = g_autoJump;
    g_autoJump = 0;
    if (g_level.canTickAt(p->x, p->z)) p->aiStep(btn, alive ? H.in.lx : 128, alive ? H.in.ly : 128, 128, 128);
    g_autoJump = jump;
    p->sneaking = !p->flying && (H.in.flags & F_SNEAK);
    if (alive && !p->riding && !p->sleeping && H.heard && H.in.ack == H.teleport) {
        const float dx = H.in.x - p->x, dy = H.in.y - p->y, dz = H.in.z - p->z;
        p->ySlideOffset = 0.0f;
        if (dx * dx + dy * dy + dz * dz < 400.0f) p->setPos(H.in.x, H.in.y, H.in.z);
        else H.teleport++;
    }
    p->oAttackAnim = g_oAttackAnim; p->attackAnim = g_attackAnim;
    if (g_useItemDelay > 0) g_useItemDelay--;
    H.atX = p->x; H.atY = p->y; H.atZ = p->z;
    H.riding = p->riding; H.slept = p->sleeping;
    if (H.boxOpen && (!s_box.box || !s_box.box->stillValid(p))) { s_box.close(p); shutBox(); }
}

// ---- mobs, drops, boats

static void writeTag(CompoundTag* t, Bytes& out) { MemWriter m; NbtIo::write(t, &m); out.swap(m.buf); }

// What a thing looks like, leaving out what changes all the time.
static unsigned int lookOf(Entity* e, Bytes* whole) {
    CompoundTag t;
    if (!e->save(&t)) { t.deleteChildren(); return 0; }
    if (whole) writeTag(&t, *whole);
    static const char* const passing[] = { "Pos", "Motion", "Rotation", "Fire", "Air", "Health", "HurtTime", "DeathTime", "AttackTime",
                                           "FallDistance", "OnGround", "InLove", "Anger", "Fuse" };
    const bool young = t.contains("Age", Tag::TAG_Int) && t.getInt("Age") < 0;
    for (const char* k : passing) if (t.contains(k)) t.putInt(k, 0);
    if (t.contains("Age")) t.putInt("Age", young);
    Bytes b;
    writeTag(&t, b);
    t.deleteChildren();
    unsigned int h = 2166136261u;
    for (unsigned char c : b) h = mixIn(h, (unsigned int)c);
    return h ? h : 1;
}

static void sendSpawn(int slot, Entity* e) {
    Known& k = s_known[slot];
    Bytes tag;
    k.look = lookOf(e, &tag);
    if (tag.empty() || tag.size() > 8000) return;
    W w;
    w.u8(slot); w.u8(k.gen);
    w.b.insert(w.b.end(), tag.begin(), tag.end());
    linkSend(S_SPAWN, w.b);
}

static void sendThings() {
    const LocalPlayer* p = guest();
    for (Known& k : s_known) k.seen = false;
    const int bx = (int)floorf(p->x), by = (int)floorf(p->y), bz = (int)floorf(p->z);
    W w;
    int spawned = 0;
    auto head = [&]() { w.b.clear(); w.u32(bx); w.u32(by); w.u32(bz); };
    auto sixtyfourths = [](float v) { return (int)floorf(v * 64.0f + 0.5f); };
    head();
    for (size_t i = 0; i < g_level.entities.size(); i++) {
        Entity* e = g_level.entities[i];
        if (!e || e->removed || !e->getEntityTypeId()) continue;
        const int type = e->getEntityTypeId();
        const float dx = e->x - bx, dy = e->y - by, dz = e->z - bz;
        const float far = e->isItemEntity() || type == EntityTypes::IdExperienceOrb ? 24.0f : 52.0f;
        if (dx * dx + dz * dz > far * far || fabsf(dy) > 400.0f) continue;
        int slot = -1, empty = -1;
        for (int k = 0; k < THINGS; k++) {
            if (s_known[k].used) { if (s_known[k].id == e->entityId) { slot = k; break; } }
            else if (empty < 0) empty = k;
        }
        if (slot < 0) {
            if (empty < 0 || spawned >= 4 || linkBacklog() > 40000) continue;
            slot = empty;
            s_known[slot].used = true; s_known[slot].id = e->entityId; s_known[slot].gen++;
            sendSpawn(slot, e);
            spawned++;
        }
        s_known[slot].seen = true;
        if (e->isHangingEntity()) continue;
        Mob* m = e->isMob() ? (Mob*)e : 0;
        w.u8(slot); w.u8(s_known[slot].gen);
        w.u16(sixtyfourths(dx)); w.u16(sixtyfourths(dy)); w.u16(sixtyfourths(dz));
        w.u8(angle(e->yRot) >> 8); w.u8(angle(e->xRot) >> 8); w.u8(angle(m ? m->yHeadRot : e->yRot) >> 8);
        w.u8((m && m->hurtTime > 0 ? 1 : 0) | (m && m->health <= 0 ? 2 : 0) | (e->isOnFire() ? 4 : 0));
        w.u8(type == EntityTypes::IdCreeper ? (int)(((Creeper*)e)->getSwelling(1.0f) * 28.0f) : type == EntityTypes::IdPrimedTnt ? ((PrimedTnt*)e)->life : 0);
        if (w.b.size() > 1200) { linkSendLoose(L_WHERE, w.b); head(); }
    }
    if (w.b.size() > 12) linkSendLoose(L_WHERE, w.b);
    w.b.clear();
    for (int k = 0; k < THINGS; k++) if (s_known[k].used && !s_known[k].seen) { s_known[k].used = false; w.u8(k); w.u8(s_known[k].gen); }
    if (!w.b.empty()) linkSend(S_GONE, w.b);
    // One of them each time: has it been shorn, tamed, has it grown?
    for (int n = 0; n < THINGS; n++) {
        H.turn = (H.turn + 1) % THINGS;
        if (!s_known[H.turn].used) continue;
        if (Entity* e = g_level.getEntity(s_known[H.turn].id)) {
            const unsigned int look = lookOf(e, 0);
            if (look && look != s_known[H.turn].look) sendSpawn(H.turn, e);
        }
        break;
    }
}

// ---- how the two are doing

static void sendState() {
    LocalPlayer* p = guest();
    LocalPlayer* h = g_level.players[0];
    W w;
    w.u32(g_world.time); w.u32(g_world.dayTime);
    w.u8((int)(g_world.rainLevel * 255.0f)); w.u8((int)(g_world.thunderLevel * 255.0f)); w.u8(g_world.lightningBoltTime);
    w.u8((g_gameMode->isCreative() ? 1 : 0) | (p->riding ? 2 : 0) | (p->sleeping ? 4 : 0) | (p->isUsingItem() ? 8 : 0) | (p->onFire > 0 ? 16 : 0));
    w.u8(g_difficulty & 3);
    w.u16(p->health); w.u8(p->foodData.getFoodLevel()); w.u16(p->airSupply); w.u16(p->experienceLevel); w.u8((int)(p->experienceProgress * 255.0f));
    const MiningState& m = miningOfOther();
    w.u8(m.active ? 1 + (int)(std::min(m.progress, 0.99f) * 250.0f) : 0);
    w.u8(H.teleport);
    w.f(p->x); w.f(p->y); w.f(p->z);

    w.f(h->x); w.f(h->y); w.f(h->z); w.u16(angle(h->yRot)); w.u16(angle(h->xRot));
    w.u8((h->isSneaking() ? 1 : 0) | (h->health <= 0 ? 2 : 0) | (h->onFire > 0 ? 4 : 0) | (h->hurtTime > 0 ? 8 : 0));
    static int was;
    if (g_swinging && (!was || g_swingTime < was - 1)) H.swings++;
    was = g_swinging ? g_swingTime + 2 : 0;
    w.u8(H.swings);
    const ItemInstance* it = h->inventory->getSelected();
    const bool none = !it || it->isNull();
    w.u16(none ? 0 : it->id); w.u16(none ? 0 : it->data);
    for (int i = 0; i < 4; i++) { const ItemInstance* a = h->getArmor(i); w.u16(a ? a->id : 0); }
    w.u8(worldLoadRadius(&g_world));
    linkSendLoose(L_STATE, w.b);
}

static void sendBag() {
    LocalPlayer* p = guest();
    Inventory* inv = p->inventory;
    const int n = inv->getContainerSize();
    unsigned int look = 7;
    for (int i = 0; i < n; i++) look = mixIn(look, inv->getItem(i));
    for (int i = 0; i < 9; i++) look = mixIn(look, (unsigned int)inv->getLinkedSlot(i));
    for (int i = 0; i < 4; i++) look = mixIn(look, p->getArmor(i));
    if (look != H.bagLook) {
        H.bagLook = look;
        W w;
        w.u8(n);
        for (int i = 0; i < n; i++) w.item(inv->getItem(i));
        for (int i = 0; i < 9; i++) w.u8(inv->getLinkedSlot(i));
        for (int i = 0; i < 4; i++) w.item(p->getArmor(i));
        linkSend(S_BAG, w.b);
    }
    // What is on the finger, and the box in front.
    look = mixIn(9u, &s_box.menu.carried);
    const int k = s_box.furnace ? 3 : s_box.box ? s_box.invAt : 0;
    for (int i = 0; i < k; i++) look = mixIn(look, s_box.box->getItem(i));
    if (FurnaceTileEntity* f = s_box.furnace) look = mixIn(mixIn(look, (unsigned int)f->tickCount / 8), (unsigned int)(f->litTime / 16 + (f->isLit() ? 1000 : 0)));
    if (look != H.boxLook) {
        H.boxLook = look;
        W w;
        w.item(&s_box.menu.carried);
        w.u8(k);
        for (int i = 0; i < k; i++) w.item(s_box.box->getItem(i));
        if (FurnaceTileEntity* f = s_box.furnace) { w.u16(f->tickCount); w.u16(f->litTime); w.u16(f->litDuration); }
        linkSend(S_BOX, w.b);
    }
    look = 11;
    for (auto& e : p->activeEffects) look = mixIn(mixIn(mixIn(look, (unsigned int)e.first), (unsigned int)e.second.amplifier), (unsigned int)e.second.duration / 400);
    if (look != H.effectLook) {
        H.effectLook = look;
        W w;
        w.u8(p->activeEffects.size());
        for (auto& e : p->activeEffects) { w.u8(e.first); w.u8(e.second.amplifier); w.u32(e.second.duration); }
        linkSend(S_EFFECTS, w.b);
    }
}

// What is written on signs and whose head that is: not in the blocks.
static void sendPlates() {
    int left = 6;
    for (size_t i = 0; i < g_level.tileEntities.size() && left; i++) {
        TileEntity* e = g_level.tileEntities[i];
        if (!e || e->isRemoved() || (e->type != TE_SIGN && e->type != TE_SKULL)) continue;
        bool given = false;
        for (const Given& g : s_given) given |= g.cx == e->x >> 4 && g.cz == e->z >> 4;
        if (!given) continue;
        CompoundTag t;
        Bytes b;
        if (e->save(&t)) writeTag(&t, b);
        t.deleteChildren();
        if (b.empty() || b.size() > 2000) continue;
        unsigned int h = 2166136261u;
        for (unsigned char c : b) h = mixIn(h, (unsigned int)c);
        Plate* known = 0;
        for (Plate& k : s_plates) if (k.x == e->x && k.y == e->y && k.z == e->z) known = &k;
        if (known && known->look == h) continue;
        if (!known) { s_plates.push_back({ e->x, e->y, e->z, 0 }); known = &s_plates.back(); }
        known->look = h;
        W w;
        w.u32(e->x); w.u8(e->y); w.u32(e->z);
        w.b.insert(w.b.end(), b.begin(), b.end());
        linkSend(S_PLATE, w.b);
        left--;
    }
}

void netHostAfterTick() {
    LocalPlayer* p = guest();
    if (!p || !linkAlive()) return;
    H.ticks++;
    if (p->hurtMarked) {
        p->hurtMarked = false;
        W w;
        w.f(p->xd); w.f(p->yd); w.f(p->zd);
        linkSend(S_PUSH, w.b);
    }
    sendState();
    if (H.ticks & 1) sendThings(); else sendBag();
    if (H.ticks % 20 == 0) sendPlates();
    if (s_soundN) { linkSendLoose(L_SOUNDS, s_sounds.b); s_sounds.b.clear(); s_soundN = 0; }
}

// ---- the land

// Trees reach into the chunks around: until all four that can write here are finished it may still change.
static bool finished(int cx, int cz) {
    for (int k = 0; k < 4; k++) {
        const int x = cx - (k & 1), z = cz - (k >> 1);
        const LevelChunk* c = worldSlot(&g_world, x, z);
        if (!c->isAt(x, z) || worldSlotBusy(c) || !c->terrainPopulated) return false;
    }
    return true;
}

static bool giveChunk(int cx, int cz) {
    const LevelChunk* c = worldSlot(&g_world, cx, cz);
    if (!c->isAt(cx, cz) || worldSlotBusy(c)) return false;
    Bytes packed;
    chunkPack(&g_world, cx, cz, packed);
    if (packed.empty()) return false;
    W w;
    w.b.reserve(packed.size() + 8);
    w.u32(cx); w.u32(cz);
    w.b.insert(w.b.end(), packed.begin(), packed.end());
    linkSend(S_CHUNK, w.b);
    for (size_t i = 0; i < s_plates.size(); ) if (s_plates[i].x >> 4 == cx && s_plates[i].z >> 4 == cz) s_plates.erase(s_plates.begin() + i); else i++;
    const bool rough = !finished(cx, cz);
    for (Given& g : s_given) if (g.cx == cx && g.cz == cz) { g.rough = rough; return true; }
    s_given.push_back({ cx, cz, rough });
    return true;
}

void netSendLand() {
    const LocalPlayer* p = guest();
    // The changes first: a chunk that goes out below already has them.
    while (!s_edits.empty()) {
        W w;
        const size_t n = std::min<size_t>(s_edits.size() / 3, 400);
        const int bx = s_edits[0], bz = s_edits[2];
        w.u32(bx); w.u32(bz);
        for (size_t i = 0; i < n; i++) {
            const int x = s_edits[i * 3], y = s_edits[i * 3 + 1], z = s_edits[i * 3 + 2];
            if (!worldReady(&g_world, x, z)) continue;
            w.u16(x - bx); w.u8(y); w.u16(z - bz);
            w.u8(worldBlock(&g_world, x, y, z)); w.u8(worldData(&g_world, x, y, z));
        }
        linkSend(S_BLOCKS, w.b);
        s_edits.erase(s_edits.begin(), s_edits.begin() + n * 3);
    }
    for (size_t i = 0; i < s_given.size(); ) if (netApart(s_given[i].cx, s_given[i].cz, p) > 7) s_given.erase(s_given.begin() + i); else i++;
    if (linkBacklog() > 14000) return;
    for (size_t i = 0; i < s_wanted.size(); ) {
        const Given g = s_wanted[i];
        const bool stale = netApart(g.cx, g.cz, p) > worldLoadRadius(&g_world);
        if (!stale && !giveChunk(g.cx, g.cz)) { i++; continue; }
        s_wanted.erase(s_wanted.begin() + i);
        if (!stale) return;
    }
    for (const Given& g : s_given) if (g.rough && finished(g.cx, g.cz)) { const int cx = g.cx, cz = g.cz; giveChunk(cx, cz); return; }
}
