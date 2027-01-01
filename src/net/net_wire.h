#pragma once
// What two consoles say to each other, and how it is written down.
#include <math.h>
#include <string.h>
#include <vector>

#include "nbt/nbt_io.h"
#include "world/item/item.h"
#include "world/item/item_instance.h"

typedef std::vector<unsigned char> Bytes;
enum ToGuest { S_WELCOME = 1, S_CHUNK, S_BLOCKS, S_SPAWN, S_GONE, S_BAG, S_BOX, S_OPEN, S_SHUT, S_EFFECTS, S_PUSH, S_TELL, S_PLATE };
enum ToHost  { C_NAME = 50, C_WANT, C_CLICK, C_TOSS, C_CLOSE, C_CRAFT, C_CREATIVE, C_CLEAR, C_DROP, C_RESPAWN };
enum Loose   { L_STATE = 100, L_WHERE, L_SOUNDS, L_INPUT };
enum { F_FLY = 1, F_SNEAK = 2, F_SPRINT = 4 };
enum { THINGS = 120 };                      // mobs, drops and the like the guest sees at once

struct W {
    Bytes b;
    void u8(int v) { b.push_back((unsigned char)v); }
    void u16(int v) { u8(v); u8(v >> 8); }
    void u32(unsigned int v) { u16(v); u16(v >> 16); }
    void f(float v) { unsigned int i; memcpy(&i, &v, 4); u32(i); }
    void text(const char* s) { int n = strlen(s); if (n > 120) n = 120; u8(n); b.insert(b.end(), s, s + n); }
    void item(const ItemInstance* it) {
        if (!it || it->isNull()) { u16(0); return; }
        u16(it->id); u8(it->count); u16(it->data);
        if (!it->hasTag()) { u16(0); return; }
        CompoundTag t;
        it->save(&t);
        MemWriter m;
        NbtIo::write(&t, &m);
        t.deleteChildren();
        u16(m.buf.size());
        b.insert(b.end(), m.buf.begin(), m.buf.end());
    }
};

struct R {
    const unsigned char* p; const unsigned char* end;
    bool bad = false;
    R(const unsigned char* d, int n) : p(d), end(d + n) {}
    int left() const { return end - p; }
    int u8() { if (p >= end) { bad = true; return 0; } return *p++; }
    int s8() { return (signed char)u8(); }
    int u16() { const int a = u8(); return a | u8() << 8; }
    int s16() { return (short)u16(); }
    unsigned int u32() { const unsigned int a = u16(); return a | (unsigned int)u16() << 16; }
    float f() { const unsigned int i = u32(); float v; memcpy(&v, &i, 4); if (!(v > -1e8f && v < 1e8f)) { bad = true; return 0.0f; } return v; }
    void text(char* out, int cap) { int n = u8(), k = 0; while (n-- > 0 && !bad) { const int c = u8(); if (k < cap - 1) out[k++] = (char)c; } out[k] = 0; }
    ItemInstance item() {
        ItemInstance it;
        it.setNull();
        const int id = u16();
        if (!id) return it;
        const int count = u8(), data = s16(), extra = u16();
        if (bad || extra > left()) { bad = true; return it; }
        if (extra) {
            MemReader m(p, extra);
            p += extra;
            if (CompoundTag* t = NbtIo::read(&m)) { it.load(t); t->deleteChildren(); delete t; }
        } else if (id < 32000) it = ItemInstance((short)id, (short)count, (short)data);
        if (!it.isNull() && !it.getItem()) it.setNull();
        return it;
    }
};

static inline unsigned int mixIn(unsigned int h, unsigned int v) { return (h ^ v) * 16777619u; }
static inline unsigned int mixIn(unsigned int h, const ItemInstance* it) {
    if (!it || it->isNull()) return mixIn(h, 0u);
    h = mixIn(mixIn(mixIn(h, (unsigned int)it->id), (unsigned int)it->count), (unsigned int)(unsigned short)it->data);
    for (int i = 0; i < it->enchCount; i++) h = mixIn(h, (unsigned int)(it->ench[i][0] << 8 | it->ench[i][1]));
    return mixIn(h, (unsigned int)(it->name[0] + it->repairCost));
}
static inline int angle(float a) { return (int)floorf(a * (65536.0f / 360.0f) + 0.5f) & 65535; }
static inline float turnBack(int a) { return (short)a * (360.0f / 65536.0f); }
static inline float near180(float a, float to) { return a - 360.0f * floorf((a - to) / 360.0f + 0.5f); }

// ---- between the two halves, net_host.cpp and net_guest.cpp

class LocalPlayer;
extern char g_netOther[12];
int  netApart(int cx, int cz, const LocalPlayer* p);   // in chunks
void netSeat();
void netUnseat();
unsigned int netSeated();                   // the session of the one sitting here
void netFromGuest(int type, const unsigned char* data, int len);
void netLooseFromGuest(int type, const unsigned char* data, int len);
void netSendLand();
