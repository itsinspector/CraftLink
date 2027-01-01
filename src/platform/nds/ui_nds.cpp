// The lower screen: nearly everything is done here with a finger, the arrows only walk.
#include "platform/nds/nds_game.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "client/gamemode/gamemode.h"
#include "nds_assets.h"
#include "platform/audio/sound.h"
#include "platform/input.h"
#include "net/net_menu.h"
#include "platform/sys.h"
#include "world/entity/local_player.h"
#include "world/inventory/inventory.h"
#include "world/item/crafting/crafting_menu.h"
#include "world/item/creative_items.h"
#include "world/item/item.h"
#include "world/level/level.h"
#include "world/level/world.h"

extern Level g_level;
extern World g_world;
extern int g_autoJump, g_difficulty;

NdsScreen g_ndsScreen = NS_TITLE;
float g_ndsSense = 1.0f;

// ---- what the buttons do

int g_ndsScheme = 0;
struct Scheme { const char *name, *line1, *line2; bool arrowsWalk, lettersLook; int use, hit, jump, sneak, bag; };
static const Scheme kSchemes[SCHEMES] = {
    { "Touch look", "D-pad: move   Touch: look   L: break", "R, A: place   B: jump   Y: sneak   X: items", true, false, KEY_R | KEY_A, KEY_L, KEY_B, KEY_Y, KEY_X },
    { "Button look", "D-pad: move   A B X Y: look", "L: place   R: break   The rest by touch", true, true, KEY_L, KEY_R, 0, 0, 0 },
    { "Left-handed", "A B X Y: move   D-pad: look", "R: place   L: break   The rest by touch", false, false, KEY_R, KEY_L, 0, 0, 0 },
};
static int lettersAsArrows(int held) {
    return (held & KEY_X ? KEY_UP : 0) | (held & KEY_B ? KEY_DOWN : 0) | (held & KEY_Y ? KEY_LEFT : 0) | (held & KEY_A ? KEY_RIGHT : 0);
}
int ndsWalkKeys(int held) { return kSchemes[g_ndsScheme].arrowsWalk ? held : lettersAsArrows(held); }
// The buttons look around too: slowly at first, to aim, then faster.
static void lookWithButtons(int held, unsigned int now, NdsInput* in) {
    static unsigned int last;
    static float speed;
    float dt = (now - last) / 1000000.0f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;
    const Scheme& s = kSchemes[g_ndsScheme];
    const int k = s.lettersLook ? lettersAsArrows(held) : s.arrowsWalk ? 0 : held;
    const int x = (k & KEY_RIGHT ? 1 : 0) - (k & KEY_LEFT ? 1 : 0), y = (k & KEY_DOWN ? 1 : 0) - (k & KEY_UP ? 1 : 0);
    if (!x && !y) { speed = 0.3f; return; }
    speed = speed + dt * 2.5f > 1.0f ? 1.0f : speed + dt * 2.5f;
    in->lookX += x * 240.0f * speed * dt * g_ndsSense;
    in->lookY += y * 160.0f * speed * dt * g_ndsSense;
}

// ---- drawing into a picture of our own, sent to the screen when it is finished

enum { W = 256, H = 192 };
static u16* s_buf;               // on the heap: the program itself must stay under 3.5 MB
static u16* s_vram;
static bool s_dirty = true, s_ready = false;

#define C(r, g, b) (u16)(0x8000 | (r) | (g) << 5 | (b) << 10)
static const u16 INK = C(31, 31, 31), DIM = C(20, 20, 20), DARK = C(4, 4, 4), WARN = C(28, 6, 6), GOLD = C(31, 31, 20), LABEL = C(28, 28, 28), GREY = C(8, 8, 8);

static inline u16 mix(u16 a, u16 b, int k) {  // k / 32 of b
    const int r = ((a & 31) * (32 - k) + (b & 31) * k) >> 5, g = ((a >> 5 & 31) * (32 - k) + (b >> 5 & 31) * k) >> 5,
              l = ((a >> 10 & 31) * (32 - k) + (b >> 10 & 31) * k) >> 5;
    return (u16)(0x8000 | r | g << 5 | l << 10);
}

static void fill(int x, int y, int w, int h, u16 c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++) { u16* p = &s_buf[(y + j) * W + x]; for (int i = 0; i < w; i++) p[i] = c; }
}

// ---- pieces of the sheet the game's own touch pictures were packed into

static const u16* sheetPal() { return (const u16*)(g_ndsAssets + NA_SHEET_PAL); }
static inline u16 dim(u16 c, int k) { return k == 32 ? c : mix(0x8000, c, k); }

static void sprite(int sx, int sy, int w, int h, int x, int y, int scale = 1, int light = 32) {
    const u16* pal = sheetPal();
    for (int j = 0; j < h * scale; j++) {
        if (y + j < 0 || y + j >= H) continue;
        const unsigned char* row = g_ndsAssets + NA_SHEET + (sy + j / scale) * 256 + sx;
        for (int i = 0; i < w * scale; i++) {
            const int k = row[i / scale];
            if (k && x + i >= 0 && x + i < W) s_buf[(y + j) * W + x + i] = dim(pal[k] | 0x8000, light);
        }
    }
}

// The same piece at any size: its rim of `b` pixels stays as it is and its middle repeats.
struct Piece { short x, y, w, h, b; };
static const Piece kButton = { 68, 40, 32, 26, 3 }, kButtonOn = { 102, 40, 32, 26, 3 }, kStone = { 0, 194, 118, 20, 2 },
                   kSlot = { 180, 40, 12, 12, 1 }, kSlotOn = { 194, 40, 12, 12, 1 }, kBarCell = { 27, 3, 20, 20, 3 }, kPick = { 0, 2, 24, 24, 4 };
static inline int along(int i, int n, int from, int b) { return i < b ? i : i >= n - b ? from - (n - i) : b + (i - b) % (from - 2 * b); }
static void nine(const Piece& p, int x, int y, int w, int h, int light = 32) {
    const u16* pal = sheetPal();
    for (int j = 0; j < h; j++) {
        if (y + j < 0 || y + j >= H) continue;
        const unsigned char* row = g_ndsAssets + NA_SHEET + (p.y + along(j, h, p.h, p.b)) * 256 + p.x;
        for (int i = 0; i < w; i++) {
            const int k = row[along(i, w, p.w, p.b)];
            if (k && x + i >= 0 && x + i < W) s_buf[(y + j) * W + x + i] = dim(pal[k] | 0x8000, light);
        }
    }
}

// The light grey sheet the slots sit on.
static void panel(int x, int y, int w, int h) {
    fill(x, y, w, h, C(0, 0, 0));
    fill(x + 1, y + 1, w - 2, h - 2, INK);
    fill(x + 2, y + 2, w - 3, h - 3, C(10, 10, 10));
    fill(x + 2, y + 2, w - 4, h - 4, C(24, 24, 24));
}

static int glyph(const char*& s) {
    const unsigned char c = (unsigned char)*s++;
    if (c < 0x80) return c;
    const unsigned char d = *s ? (unsigned char)*s++ : 0;
    if (c == 0xC3) switch (d) {
        case 0xA0: return 0x85; case 0xA8: return 0x8A; case 0xA9: return 0x82;
        case 0xAC: return 0x8D; case 0xB2: return 0x95; case 0xB9: return 0x97; case 0x88: return 'E';
    }
    return '?';
}
static int textWidth(const char* s) {
    int w = 0;
    while (*s) w += g_ndsAssets[NA_FONT_W + glyph(s)];
    return w;
}
static void text(int x, int y, const char* s, u16 c, int scale = 1, int maxW = 999, bool shadow = true) {
    const int x0 = x;
    while (*s) {
        const int g = glyph(s), gw = g_ndsAssets[NA_FONT_W + g] * scale;
        if (x + gw - x0 > maxW) break;
        const unsigned char* rows = &g_ndsAssets[NA_FONT + g * 8];
        for (int j = 0; j < 8; j++)
            for (int i = 0; i < 8; i++)
                if (rows[j] >> i & 1) {
                    if (shadow) fill(x + (i + 1) * scale, y + (j + 1) * scale, scale, scale, DARK);
                }
        for (int j = 0; j < 8; j++)
            for (int i = 0; i < 8; i++)
                if (rows[j] >> i & 1) fill(x + i * scale, y + j * scale, scale, scale, c);
        x += gw;
    }
}
static void textMid(int cx, int y, const char* s, u16 c, int scale = 1, int maxW = 999, bool shadow = true) {
    int w = textWidth(s) * scale;
    if (w > maxW) w = maxW;
    text(cx - w / 2, y, s, c, scale, maxW, shadow);
}

// An item of the icon sheet, sixteen pixels or any other size.
static void picture(short id, short data, int x, int y, int size, bool faint = false) {
    int sx, sy, ss;
    unsigned int tint;
    if (!ndsItemIcon(id, data, &sx, &sy, &ss, &tint)) return;
    const unsigned char* src = g_ndsAssets + NA_ICONS + sy * 512 + sx;
    const u16* pal = (const u16*)(g_ndsAssets + NA_ICON_PAL);
    const int tr = tint & 255, tg = tint >> 8 & 255, tb = tint >> 16 & 255;
    for (int j = 0; j < size; j++) {
        if (y + j < 0 || y + j >= H) continue;
        const unsigned char* row = src + j * ss / size * 512;
        u16* out = &s_buf[(y + j) * W];
        for (int i = 0; i < size; i++) {
            const int k = row[i * ss / size];
            if (!k || x + i < 0 || x + i >= W) continue;
            u16 c = pal[k] | 0x8000;
            if ((tint & 0xFFFFFF) != 0xFFFFFF) c = C((c & 31) * tr / 255, (c >> 5 & 31) * tg / 255, (c >> 10 & 31) * tb / 255);
            out[x + i] = faint ? mix(c, out[x + i], 20) : c;
        }
    }
}

static void item(const ItemInstance* it, int x, int y) {
    if (!it || it->isNull()) return;
    picture(it->id, it->data, x, y, 16);
    if (it->count > 1) {
        char n[8];
        siprintf(n, "%d", it->count);
        text(x + 18 - textWidth(n), y + 9, n, INK);
    }
    if (it->isDamageableItem() && it->data > 0 && it->getMaxDamage() > 0) {
        const int left = 14 - it->data * 14 / it->getMaxDamage();
        fill(x + 1, y + 14, 14, 2, DARK);
        fill(x + 1, y + 14, left, 1, left > 7 ? C(6, 28, 8) : left > 3 ? GOLD : WARN);
    }
}

// Small drawings of our own for what the touch pictures lack, eleven by eleven.
enum Pic { P_NONE, P_DROP, P_HAND, P_RUN, P_BIN };
static const unsigned short kPics[][11] = {
    { 0 },
    { 0x020, 0x020, 0x020, 0x020, 0x1FC, 0x0F8, 0x070, 0x020, 0x000, 0x7FF, 0x7FF },
    { 0x0A0, 0x2A8, 0x2A8, 0x2A8, 0x3F8, 0x3F9, 0x3FB, 0x3FE, 0x1FC, 0x1F8, 0x0F0 },
    { 0x033, 0x066, 0x0CC, 0x198, 0x330, 0x660, 0x330, 0x198, 0x0CC, 0x066, 0x033 },
    { 0x070, 0x3FE, 0x000, 0x1FC, 0x154, 0x154, 0x154, 0x154, 0x154, 0x1FC, 0x0F8 },
};
static void pic(Pic p, int x, int y, u16 c, int scale = 1) {
    for (int j = 0; j < 11; j++)
        for (int i = 0; i < 11; i++)
            if (kPics[p][j] >> i & 1) {
                fill(x + i * scale, y + j * scale, scale, scale, c);
            }
}

// Dirt at twice its size and dark, behind everything.
static void backdrop() {
    enum { DIRT = 2 };
    const unsigned char* t = g_ndsAssets + NA_TILES + DIRT * 128;
    const u16* from = (const u16*)(g_ndsAssets + NA_TILE_PAL) + DIRT * 16;
    u16 pal[16];
    for (int i = 0; i < 16; i++) pal[i] = mix(0x8000, from[i] | 0x8000, 12);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int u = x >> 1 & 15, v = y >> 1 & 15;
            s_buf[y * W + x] = pal[t[v * 8 + (u >> 1)] >> (u & 1) * 4 & 15];
        }
}

// ---- buttons, set down while the screen is drawn and looked up when it is touched

enum Act {
    A_NONE, A_PAD, A_MENU, A_CRAFT, A_DROP, A_SNEAK, A_INV, A_FLY, A_SPRINT, A_JUMP, A_BREAK, A_USE, A_RISE, A_SINK, A_CLOSE,
    A_WORLDS, A_OPTIONS, A_ROLL, A_BIN, A_YES, A_VOLUME, A_NAME, A_SEED, A_SHIFT, A_ERASE, A_NEW, A_BACK, A_MODE, A_TYPE, A_DIFF, A_CREATE, A_DIST, A_SENSE, A_AUTOJUMP, A_SAVE, A_QUIT, A_RESPAWN,
    A_HALF, A_QUICK, A_TOSS, A_PAGE_UP, A_PAGE_DOWN, A_CLEAR, A_MAKE, A_FILTER, A_JOIN, A_FRIENDS, A_SCHEME,
    A_HOT = 100, A_SLOT = 200, A_TAB = 400, A_CELL = 500, A_KEY = 600,
};
struct Btn { short x, y, w, h, act; };
static Btn s_btn[140];
static int s_btnN;
static int s_press = A_NONE;     // what the stylus went down on
static bool s_pressIn = false;   // and whether it is still over it

static void zone(int x, int y, int w, int h, int act) {
    if (s_btnN < (int)(sizeof s_btn / sizeof s_btn[0])) s_btn[s_btnN++] = { (short)x, (short)y, (short)w, (short)h, (short)act };
}
static bool pressed(int act) { return act != A_NONE && s_press == act && s_pressIn; }

static void button(int x, int y, int w, int h, int act, const char* label, bool on = false) {
    zone(x, y, w, h, act);
    const bool dn = pressed(act);
    nine(on || dn ? kButtonOn : kButton, x, y, w, h);
    textMid(x + w / 2, y + (h - 8) / 2, label, on || dn ? GOLD : LABEL, 1, w - 6);
}

// One of the stone touch buttons, at once or twice its size.
struct Key { short x, y, size; };
static const Key kPause = { 172, 104, 18 }, kGrid = { 212, 104, 18 }, kDots = { 192, 104, 18 }, kSneak = { 152, 104, 18 }, kSneakOn = { 132, 104, 18 },
                 kLeafUp = { 54, 132, 22 }, kLeafDown = { 80, 132, 22 }, kWing = { 106, 132, 22 }, kJump = { 106, 106, 22 }, kSword = { 184, 132, 22 },
                 kLeft = { 20, 154, 18 }, kRight = { 40, 154, 18 }, kCross = { 140, 154, 18 };
static void key(int x, int y, int act, const Key& k, int scale = 2, bool on = false) {
    zone(x, y, k.size * scale, k.size * scale, act);
    sprite(k.x, k.y, k.size, k.size, x, y, scale, pressed(act) ? 22 : on ? 25 : 32);
}
static void ownKey(int x, int y, int size, int act, Pic p, bool on = false) {
    zone(x, y, size, size, act);
    sprite(kSneak.x, kSneak.y, 2, 2, x, y);
    const int light = pressed(act) ? 22 : on ? 25 : 32;
    nine(kStone, x, y, size, size, light);
    nine(kStone, x + 1, y + 1, size - 2, size - 2, light);
    pic(p, x + (size - 22) / 2, y + (size - 22) / 2, p == P_HAND || on ? C(28, 28, 28) : C(5, 5, 5), 2);
}

static void slot(int x, int y, int w, int h, int act, const ItemInstance* it, bool on = false) {
    zone(x, y, w, h, act);
    nine(on || pressed(act) ? kSlotOn : kSlot, x, y, w, h);
    item(it, x + (w - 16) / 2, y + (h - 16) / 2);
}

// The bar over the screens before the game: back on the left, what comes next on the right.
static void bar(const char* t, int act = 0, const char* next = "") {
    nine(kStone, 0, 0, W, 26);
    textMid(act ? 124 : W / 2, 9, t, LABEL, 1, 110);
    button(3, 2, 60, 22, A_BACK, "Back");
    if (act) button(187, 2, 66, 22, act, next);
}
static void header(const char* t, bool close = true) {
    nine(kStone, 0, 0, W, 24);
    textMid(W / 2, 8, t, LABEL, 1, 168);
    if (close) { key(235, 3, A_CLOSE, kCross, 1); zone(222, 0, 34, 24, A_CLOSE); }
}
// The pictures down the left side that sort what is listed.
static void tab(int i, int h, short id, bool on) {
    zone(0, 24 + i * h, 30, h, A_TAB + i);
    nine(on ? kButtonOn : kButton, 0, 24 + i * h, 30, h);
    picture(id, 0, 7, 24 + i * h + (h - 16) / 2, 16);
}

// ---- messages

static char s_toast[80];
static unsigned int s_toastTill;
void ndsUiDirty() { s_dirty = true; }
void ndsUiToast(const char* msg) {
    if (netServing()) { netTell(msg); return; }
    snprintf(s_toast, sizeof s_toast, "%s", msg);
    s_toastTill = sysTimeUs() + 3000000;
    s_dirty = true;
}
static int s_percent;
static const char* s_what = "";

// ---- the game's own screen

static bool s_sprint = false;
static LocalPlayer* player() { return g_level.player; }
static bool creative() { return g_gameMode && g_gameMode->isCreative(); }

// A bar of ten: the empty shape, with the full or the half one over it.
struct Gauge { short ex, ey, fx, fy, fw, fh, hx, hy, hw, hh, at; };
static void gauge(const Gauge& g, int x, int y, int step, int value) {
    for (int i = 0; i < 10; i++) {
        const int at = x + i * step;
        sprite(g.ex, g.ey, 9, 9, at, y);
        if (value >= i * 2 + 2) sprite(g.fx, g.fy, g.fw, g.fh, at + g.at, y + 1);
        else if (value == i * 2 + 1) sprite(g.hx, g.hy, g.hw, g.hh, at + (step < 0 ? g.at + g.fw - g.hw : g.at), y + 1);
    }
}
static const Gauge kHearts = { 0, 28, 12, 29, 7, 7, 34, 29, 4, 7, 1 }, kFood = { 110, 28, 228, 2, 8, 8, 123, 29, 6, 7, 1 };

static void hotbar() {
    Inventory* inv = player()->inventory;
    fill(7, 166, 242, 26, C(0, 0, 0));
    for (int i = 0; i < 10; i++) {
        const int x = 8 + i * 24;
        nine(kBarCell, x, 167, 24, 24);
        if (i < 9) { zone(x, 163, 24, 29, A_HOT + i); item(inv->getLinked(i), x + 4, 171); }
        else { zone(x, 163, 24, 29, A_INV); sprite(kDots.x, kDots.y, 18, 18, x + 3, 170, 1, pressed(A_INV) ? 22 : 32); }
    }
    nine(kPick, 6 + inv->selected * 24, 165, 28, 28);
    item(inv->getSelected(), 12 + inv->selected * 24, 171);
}

static void drawGame() {
    LocalPlayer* p = player();
    if (!p) return;
    const bool cr = creative();
    zone(40, 0, 168, 152, A_PAD);

    key(2, 2, A_MENU, kPause);
    key(2, 40, A_CRAFT, kGrid);
    ownKey(2, 78, 36, A_DROP, P_DROP);
    if (p->flying) ownKey(2, 116, 36, A_SINK, P_NONE), sprite(kLeafDown.x + 2, kLeafDown.y + 2, 18, 18, 11, 125, 1, pressed(A_SINK) ? 22 : 32);
    else key(2, 116, A_SNEAK, p->isSneaking() ? kSneakOn : kSneak);

    key(210, 4, A_BREAK, kSword);
    ownKey(210, 56, 44, A_USE, P_HAND);
    if (p->flying) key(210, 108, A_RISE, kLeafUp); else key(210, 108, A_JUMP, kJump);
    if (cr) key(162, 4, A_FLY, kWing, 2, p->flying);
    else    ownKey(170, 4, 36, A_SPRINT, P_RUN, s_sprint);

    if (cr) {
        char b[40];
        siprintf(b, "%d, %d, %d", (int)p->x, (int)(p->y - 1.0f), (int)p->z);
        text(44, 6, b, DIM);
    } else {
        gauge(kHearts, 8, 154, 8, p->health);
        gauge(kFood, 239, 154, -8, p->getFoodData()->getFoodLevel());
        if (p->experienceLevel > 0) {
            char b[12];
            siprintf(b, "%d", p->experienceLevel);
            textMid(128, 155, b, C(16, 31, 4));
        }
        if (p->airSupply < 300 && p->isUnderWater()) for (int i = 0; i * 30 < p->airSupply; i++) sprite(88, 28, 9, 9, 199 - i * 8, 143);
    }
    const ItemInstance* held = p->inventory->getSelected();
    if (s_toast[0]) textMid(124, 138, s_toast, GOLD, 1, 166);
    else if (held && !held->isNull()) textMid(124, 138, ndsItemName(*held), INK, 1, 166);
    hotbar();
}

// ---- title and new world

static const char* kModes[] = { "Survival", "Creative" };
static const char* kTypes[] = { "Normal", "Flat" };
static const char* kDiffs[] = { "Peaceful", "Easy", "Normal", "Hard" };
NdsNewWorld g_ndsNew = { 0, 0, 2, "", "" };

static void row(int y, int act, const char* name, const char* value, int h = 22) {
    text(14, y + (h - 8) / 2, name, LABEL);
    button(132, y, 110, h, act, value);
    zone(0, y, W, h, act);
}

static void drawTitle() {
    sprite(0, 214, 240, 42, 8, 8);
    textMid(128, 52, "DSi Edition", GOLD);
    button(48, 70, 160, 28, A_WORLDS, "Play");
    button(48, 102, 160, 28, A_JOIN, "Join Game");
    button(48, 134, 160, 28, A_OPTIONS, "Options");
    if (s_toast[0]) textMid(128, 168, s_toast, GOLD, 1, 250);
    text(3, 182, "CraftLink", DIM);
    const char* sd = ndsSavingWorks() ? "Saves to SD" : "No SD card";
    text(253 - textWidth(sd), 182, sd, ndsSavingWorks() ? DIM : WARN);
}

// ---- the worlds: a strip of pictures the finger rolls, the one in the middle is the chosen one

enum { PITCH = 124, STRIP_Y = 26, STRIP_H = 128, THUMB_Y = 32 };
static float s_roll;             // in pixels
static int s_chosen;
static bool s_rolling;

static void thumb(int i, int x) {
    const NdsWorld& w = ndsWorld(i);
    const bool on = i == s_chosen;
    fill(x - 2, THUMB_Y - 2, THUMB_W + 4, THUMB_H + 4, on ? INK : C(9, 9, 9));
    if (const u16* px = ndsWorldThumb(i)) {
        for (int k = 0; k < THUMB_W; k++) {
            if (x + k < 0 || x + k >= W) continue;
            for (int j = 0; j < THUMB_H; j++) { const u16 c = px[j * THUMB_W + k]; s_buf[(THUMB_Y + j) * W + x + k] = on ? c : mix(0x8000, c, 18); }
        }
    } else {
        fill(x, THUMB_Y, THUMB_W, THUMB_H, on ? C(15, 21, 31) : C(8, 12, 17));
        picture(BLOCK_GRASS, 0, x + (THUMB_W - 48) / 2, THUMB_Y + (THUMB_H - 48) / 2, 48);
    }
    const int cx = x + THUMB_W / 2;
    textMid(cx, THUMB_Y + THUMB_H + 5, w.name, on ? INK : DIM, 1, PITCH - 4);
    if (!on) return;
    char b[40];
    siprintf(b, "%s%s%s", w.date, w.date[0] ? "  " : "", w.mode ? "Creative" : "Survival");
    textMid(cx, THUMB_Y + THUMB_H + 17, b, DIM, 1, PITCH + 20);
}

static void drawWorlds() {
    for (int i = STRIP_Y * W; i < (STRIP_Y + STRIP_H) * W; i++) s_buf[i] = mix(0x8000, s_buf[i], 16);
    fill(0, STRIP_Y + STRIP_H, W, 1, C(0, 0, 0));
    zone(0, STRIP_Y, W, STRIP_H, A_ROLL);
    const int n = ndsWorldCount();
    for (int i = 0; i < n; i++) {
        const int x = (W - THUMB_W) / 2 + i * PITCH - (int)s_roll;
        if (x > -PITCH && x < W + 8) thumb(i, x);
    }
    if (!n) {
        textMid(128, 76, "You don't have any worlds yet", INK);
        textMid(128, 90, "Touch \"Create new\"", DIM);
    } else ownKey(111, 156, 34, A_BIN, P_BIN);
    if (s_toast[0]) { fill(0, 142, W, 12, C(0, 0, 0)); textMid(128, 144, s_toast, GOLD, 1, 250); }
    bar("Select World", A_NEW, "Create new");
}

static void drawDelete() {
    bar("Delete World");
    textMid(128, 60, "Are you sure you want to delete this world?", INK, 1, 250);
    char b[64];
    siprintf(b, "\"%s\"", ndsWorld(s_chosen).name);
    textMid(128, 78, b, GOLD, 1, 250);
    textMid(128, 92, "will be lost forever!", INK);
    button(22, 124, 100, 32, A_YES, "Delete");
    button(134, 124, 100, 32, A_BACK, "Cancel");
}

// ---- the other console's world

static void drawJoin() {
    bar("Join Game");
    const int n = std::min(netGames(), 3);
    for (int i = 0; i < n; i++) {
        char who[64];
        const char* world = netGameName(i, who);
        const int y = 34 + i * 40;
        zone(8, y, 240, 36, A_CELL + i);
        nine(pressed(A_CELL + i) ? kButtonOn : kButton, 8, y, 240, 36);
        picture(BLOCK_GRASS, 0, 14, y + 6, 24);
        text(46, y + 8, world, INK, 1, 194);
        text(46, y + 20, who, DIM, 1, 194);
    }
    if (!n) {
        textMid(128, 62, "On the other console open a world, then", LABEL, 1, 250);
        textMid(128, 76, "Game menu, \"Open to friends\"", GOLD, 1, 250);
        textMid(128, 100, "Both on the same Wi-Fi", DIM, 1, 250);
    }
    textMid(128, 166, netStatus(), n ? DIM : INK, 1, 250);
}

// ---- a new world, and the keys to name it with

static char* s_field = g_ndsNew.name;
static bool s_shift;

static void box(int x, int y, int w, int act, const char* now, const char* hint, bool caret = false) {
    zone(x, y, w, 20, act);
    fill(x, y, w, 20, C(20, 20, 20));
    fill(x + 1, y + 1, w - 2, 18, C(0, 0, 0));
    text(x + 6, y + 6, now[0] || caret ? now : hint, now[0] ? INK : C(12, 12, 12), 1, w - 12);
    if (caret) fill(x + 7 + textWidth(now), y + 4, 1, 12, INK);
}

static void drawNew() {
    bar("Create World", A_CREATE, "Create");
    text(28, 32, "World name", DIM);
    box(28, 42, 200, A_NAME, g_ndsNew.name, "New World");
    text(28, 68, "World generator seed", DIM);
    box(28, 78, 200, A_SEED, g_ndsNew.seed, "Random");
    char b[48];
    siprintf(b, "Game mode: %s", kModes[g_ndsNew.mode]);
    button(28, 105, 200, 26, A_MODE, b);
    textMid(128, 134, g_ndsNew.mode ? "Unlimited resources, free flying" : "Gather, build, survive", DIM, 1, 250);
    siprintf(b, "World: %s", kTypes[g_ndsNew.type]);
    button(8, 150, 104, 24, A_TYPE, b);
    siprintf(b, "Difficulty: %s", kDiffs[g_ndsNew.difficulty]);
    button(116, 150, 132, 24, A_DIFF, b);
    if (s_toast[0]) textMid(128, 180, s_toast, GOLD, 1, 250);
}

static void drawKeys() {
    static const char* const rows[4] = { "1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm,.-" };
    bar(s_field == g_ndsNew.name ? "World name" : "Seed", A_BACK, "Done");
    box(8, 34, 240, A_NONE, s_field, "", true);
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 10; i++) {
            char c[2] = { rows[j][i], 0 };
            if (s_shift && c[0] >= 'a' && c[0] <= 'z') c[0] -= 32;
            button(8 + i * 24, 62 + j * 25, 24, 25, A_KEY + c[0], c);
        }
    button(8, 163, 64, 25, A_SHIFT, "Shift", s_shift);
    button(74, 163, 108, 25, A_KEY + ' ', "Space");
    button(184, 163, 64, 25, A_ERASE, "Delete");
}

// ---- options, before the game and during it

static void settings(int y, int step, int h) {
    char b[24];
    siprintf(b, "%d blocks", g_ndsViewChunks * 16);
    row(y, A_DIST, "Render distance", b, h);
    siprintf(b, "%d%%", (int)(g_ndsSense * 100.0f + 0.5f));
    row(y + step, A_SENSE, "Sensitivity", b, h);
    row(y + step * 2, A_AUTOJUMP, "Auto-jump", g_autoJump ? "Yes" : "No", h);
    if (g_ndsVolume) siprintf(b, "%d%%", g_ndsVolume * 10); else strcpy(b, "Off");
    row(y + step * 3, A_VOLUME, "Sounds", b, h);
    row(y + step * 4, A_SCHEME, "Controls", kSchemes[g_ndsScheme].name, h);
}
static void drawOptions() {
    bar("Options");
    settings(30, 27, 24);
    textMid(128, 168, kSchemes[g_ndsScheme].line1, DIM, 1, 252);
    textMid(128, 179, kSchemes[g_ndsScheme].line2, DIM, 1, 252);
}

static void drawLoading() {
    textMid(128, 72, s_what, INK);
    char b[8];
    siprintf(b, "%d%%", s_percent);
    textMid(128, 88, b, DIM);
    fill(48, 106, 160, 4, C(16, 16, 16));
    fill(48, 106, s_percent * 160 / 100, 4, C(16, 31, 16));
}
void ndsUiProgress(int percent, const char* what) {
    if (percent == s_percent && what == s_what && !s_dirty) return;
    s_percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    s_what = what;
    s_dirty = true;
}

static void drawPause() {
    header(s_toast[0] ? s_toast : netOpen() ? netStatus() : "Game menu");
    if (netGuest()) {
        button(6, 28, 244, 28, A_CLOSE, "Back to game");
        settings(62, 20, 19);
        button(6, 165, 244, 24, A_QUIT, "Leave game");
        return;
    }
    button(6, 26, 120, 20, A_CLOSE, "Back to game");
    char with[32];
    siprintf(with, "With %s", netOther()[0] ? netOther() : "a friend");
    button(130, 26, 120, 20, A_FRIENDS, netHasGuest() ? with : netOpen() ? "Close to friends" : "Open to friends", netOpen());
    row(49, A_MODE, "Game mode", kModes[creative() ? 1 : 0], 16);
    row(66, A_DIFF, "Difficulty", kDiffs[g_difficulty & 3], 16);
    settings(83, 17, 16);
    button(6, 171, 120, 20, A_SAVE, "Save");
    button(130, 171, 120, 20, A_QUIT, "Quit to title");
}

static void drawDead() {
    for (int i = 0; i < W * H; i++) s_buf[i] = mix(s_buf[i], C(20, 2, 2), 10);
    textMid(128, 40, "You died!", INK, 2);
    button(48, 84, 160, 30, A_RESPAWN, "Respawn");
    button(48, 120, 160, 30, A_QUIT, "Title screen");
}

// ---- screens with slots: the inventory, chests and furnaces

static NetMenu s_ui;
static bool s_half, s_quick, s_table;
static int s_page;
ItemInstance& ndsUiCarried() { return s_ui.menu.carried; }

static void ownSlots() {
    for (int i = 0; i < 27; i++) slot(11 + i % 9 * 26, 86 + i / 9 * 20, 26, 20, A_SLOT + s_ui.invAt + i, &s_ui.menu.slots[s_ui.invAt + i]);
    for (int i = 0; i < 9; i++)  slot(11 + i * 26, 149, 26, 20, A_SLOT + s_ui.useAt + i, &s_ui.menu.slots[s_ui.useAt + i], player()->inventory->selected == i);
    button(3, 171, 58, 19, A_HALF, "Half", s_half);
    button(63, 171, 58, 19, A_QUICK, "Quick", s_quick);
    button(123, 171, 58, 19, A_TOSS, "Drop");
    // The stack on the finger.
    nine(kSlot, 185, 171, 67, 19);
    if (s_ui.menu.carried.isNull()) textMid(218, 177, "empty", DIM, 1, 60);
    else { item(&s_ui.menu.carried, 188, 172); text(209, 177, "in hand", INK, 1, 42); }
}

static void drawInventory() {
    s_ui.load(player());
    panel(0, 23, W, 169);
    header(s_ui.menu.carried.isNull() ? "Inventory" : ndsItemName(s_ui.menu.carried));
    static const Key worn[4] = { { 3, 71, 10 }, { 19, 70, 14 }, { 39, 70, 10 }, { 55, 71, 14 } };
    static const unsigned char tall[4] = { 9, 13, 13, 10 };
    for (int i = 0; i < 4; i++) {
        slot(11 + i * 30, 29, 28, 28, A_SLOT + i, &s_ui.menu.slots[i]);
        if (s_ui.menu.slots[i].isNull()) sprite(worn[i].x, worn[i].y, worn[i].size, tall[i], 11 + i * 30 + (28 - worn[i].size) / 2, 29 + (28 - tall[i]) / 2);
    }
    const int armour = player()->getArmorValue();
    for (int i = 0; i < 10; i++) sprite(armour >= i * 2 + 2 ? 77 : armour == i * 2 + 1 ? 66 : 55, 28, 9, 9, 12 + i * 9, 63);
    text(12, 76, "Backpack", GREY, 1, 999, false);
    button(146, 29, 100, 28, A_CRAFT, "    Craft");
    sprite(kGrid.x, kGrid.y, 18, 18, 156, 34);
    ownSlots();
}

static void drawContainer() {
    s_ui.load(player());
    panel(0, 23, W, 169);
    header(s_ui.menu.carried.isNull() ? s_ui.name.c_str() : ndsItemName(s_ui.menu.carried));
    if (s_ui.furnace) {
        slot(62, 27, 26, 20, A_SLOT + FUR_INGREDIENT, &s_ui.menu.slots[FUR_INGREDIENT]);
        slot(62, 64, 26, 20, A_SLOT + FUR_FUEL, &s_ui.menu.slots[FUR_FUEL]);
        slot(162, 41, 30, 28, A_SLOT + FUR_RESULT, &s_ui.menu.slots[FUR_RESULT]);
        sprite(0, 88, 13, 13, 69, 49);
        const int lit = s_ui.furnace->isLit() ? 1 + s_ui.furnace->getLitProgress(12) : 0;
        sprite(15, 88 + 13 - lit, 13, lit, 69, 49 + 13 - lit);
        sprite(30, 88, 22, 15, 114, 47);
        sprite(54, 88, s_ui.furnace->getBurnProgress(22), 15, 114, 47);
    } else {
        const int from = s_page * 27, n = std::min(27, s_ui.invAt - from);
        for (int i = 0; i < n; i++) slot(11 + i % 9 * 26, 26 + i / 9 * 19, 26, 19, A_SLOT + from + i, &s_ui.menu.slots[from + i]);
        if (s_ui.invAt > 27) button(3, 2, 56, 20, A_PAGE_DOWN, s_page ? "2 of 2" : "1 of 2");
    }
    ownSlots();
}

// ---- everything there is, for the creative mode

static int s_tab;
enum { ITEMS_PAGE = 48, CRAFT_PAGE = 28 };
static void drawCreative() {
    static const short face[CREATIVE_TABS] = { BLOCK_BRICKS, BLOCK_ROSE, ITEM_REDSTONE, ITEM_STICK, ITEM_APPLE, ITEM_PICKAXE_IRON, ITEM_POTION, ITEM_BUCKET };
    panel(29, 23, W - 29, 169);
    const int n = CreativeItems::tabCount(s_tab), pages = (n + ITEMS_PAGE - 1) / ITEMS_PAGE;
    if (s_page >= pages) s_page = 0;
    Inventory* inv = player()->inventory;
    const ItemInstance* h = inv->getSelected();
    header(h && !h->isNull() ? ndsItemName(*h) : "Inventory");
    for (int i = 0; i < CREATIVE_TABS; i++) tab(i, 21, face[i], i == s_tab);
    for (int i = 0; i < ITEMS_PAGE; i++) {
        const int at = s_page * ITEMS_PAGE + i;
        ItemInstance it;
        it.setNull();
        if (at < n) { const CreativeEntry* e = CreativeItems::at(s_tab, at); it = ItemInstance(e->id, 1, e->aux); }
        slot(34 + i % 8 * 27, 27 + i / 8 * 20, 27, 20, A_CELL + i, &it);
    }
    for (int i = 0; i < 9; i++) slot(34 + i * 24, 149, 24, 21, A_HOT + i, inv->getLinked(i), inv->selected == i);
    key(34, 172, A_PAGE_UP, kLeft, 1); zone(30, 170, 30, 22, A_PAGE_UP);
    key(104, 172, A_PAGE_DOWN, kRight, 1); zone(97, 170, 30, 22, A_PAGE_DOWN);
    char b[24];
    siprintf(b, "%d of %d", s_page + 1, pages);
    textMid(78, 177, b, GREY, 1, 50, false);
    button(186, 171, 64, 19, A_CLEAR, "Clear");
}

// ---- making things: pick a result, see what it takes, press the button

static std::vector<short> s_list;
static int s_pickRecipe = -1;
static bool s_onlyMakeable = false;
static int s_group = LCE_GROUP_STRUCTURE;

static void listRecipes() {
    lceRecheck(*player()->inventory);
    std::vector<LceRecipeInfo>& all = lceRecipes();
    s_list.clear();
    for (int pass = 0; pass < (s_onlyMakeable ? 1 : 2); pass++)
        for (int i = 0; i < (int)all.size(); i++)
            if (all[i].group == s_group && all[i].canMake == (pass == 0) && (s_table || all[i].size == Recipe::SIZE_2X2)) s_list.push_back((short)i);
    if (s_pickRecipe < 0 || std::find(s_list.begin(), s_list.end(), s_pickRecipe) == s_list.end()) s_pickRecipe = s_list.empty() ? -1 : s_list[0];
}

static void drawCraft() {
    panel(29, 23, 105, 169);
    panel(133, 23, W - 133, 169);
    static const char* names[LCE_GROUP_COUNT] = { "Structures", "Tools & Weapons", "Food", "Armour", "Mechanisms", "Transport", "Decorations" };
    static const short face[LCE_GROUP_COUNT] = { BLOCK_BRICKS, ITEM_PICKAXE_IRON, ITEM_APPLE, ITEM_CHESTPLATE_IRON, ITEM_REDSTONE, ITEM_MINECART, BLOCK_ROSE };
    char title[48];
    siprintf(title, "%s: %s", s_table ? "Workbench" : "Craft", names[s_group]);
    header(title);
    for (int i = 0; i < LCE_GROUP_COUNT; i++) tab(i, 24, face[i], i == s_group);

    const int pages = std::max(1, ((int)s_list.size() + CRAFT_PAGE - 1) / CRAFT_PAGE);
    if (s_page >= pages) s_page = pages - 1;
    std::vector<LceRecipeInfo>& all = lceRecipes();
    for (int i = 0; i < CRAFT_PAGE; i++) {
        const int at = s_page * CRAFT_PAGE + i, x = 33 + i % 4 * 24, y = 27 + i / 4 * 20;
        if (at >= (int)s_list.size()) { nine(kSlot, x, y, 24, 20); continue; }
        const LceRecipeInfo& r = all[s_list[at]];
        const ItemInstance it = r.recipe->getResultItem();
        slot(x, y, 24, 20, A_CELL + i, 0, s_list[at] == s_pickRecipe);
        picture(it.id, it.data, x + 4, y + 2, 16, !r.canMake);
    }
    key(33, 171, A_PAGE_UP, kLeft, 1);
    key(53, 171, A_PAGE_DOWN, kRight, 1);
    button(73, 170, 57, 20, A_FILTER, s_onlyMakeable ? "Ready" : "All", s_onlyMakeable);

    if (s_pickRecipe < 0) {
        textMid(194, 76, "You have no", GREY, 1, 999, false);
        textMid(194, 88, "materials", GREY, 1, 999, false);
        return;
    }
    const LceRecipeInfo& r = all[s_pickRecipe];
    const ItemInstance out = r.recipe->getResultItem();
    nine(kSlot, 138, 28, 36, 36);
    picture(out.id, out.data, 140, 30, 32);
    if (out.count > 1) { char b[8]; siprintf(b, "%d", out.count); text(173 - textWidth(b), 55, b, INK); }
    // The name, over two lines when it is long.
    {
        const char* name = ndsItemName(out);
        char a[48];
        siprintf(a, "%.47s", name);
        char* second = 0;
        if (textWidth(a) > 74) {
            char* fits = 0;
            for (char* q = a; *q; q++) {
                if (*q != ' ') continue;
                *q = 0;
                if (!fits || textWidth(a) <= 74) fits = q;
                *q = ' ';
            }
            if (fits) { *fits = 0; second = fits + 1; }
        }
        text(178, second ? 34 : 41, a, GREY, 1, 76, false);
        if (second) text(178, 45, second, GREY, 1, 76, false);
    }
    int y = 67;
    const int step = r.n > 4 ? 14 : 18;
    for (int i = 0; i < r.n && y < 142; i++, y += step) {
        picture(r.id[i], r.aux[i] < 0 ? 0 : r.aux[i], 139, y, 16);
        char b[8];
        siprintf(b, "%d", r.need[i]);
        text(158, y + 4, b, r.missing >> i & 1 ? C(22, 2, 2) : C(2, 13, 2), 1, 999, false);
        text(172, y + 4, ndsItemName(ItemInstance(r.id[i], 1, r.aux[i] < 0 ? 0 : r.aux[i])), GREY, 1, 80, false);
    }
    button(138, 152, 112, 36, A_MAKE, r.canMake ? "Craft" : "Not enough", r.canMake);
}

// ---- going from screen to screen

bool ndsUiCoversGame() { return g_ndsScreen == NS_PAUSE; }

static void leave() {
    const bool slots = g_ndsScreen == NS_INVENTORY || g_ndsScreen == NS_CONTAINER;
    if (slots && netGuest()) { netCloseBox(); s_ui.menu.carried.setNull(); }
    if (slots) s_ui.close(player());
    s_ui.box = 0; s_ui.furnace = 0;
}

void ndsUiShow(NdsScreen s) {
    if (g_ndsScreen != s) leave();
    g_ndsScreen = s;
    s_half = s_quick = false;
    s_page = 0;
    s_dirty = true;
    if (s == NS_INVENTORY) s_ui.bag();
    if (s == NS_WORLDS) { s_chosen = 0; s_roll = 0.0f; s_rolling = false; }
    if (s == NS_CRAFT) { s_pickRecipe = -1; listRecipes(); }
}

void ndsUiBagChanged() {
    s_dirty = true;
    if (g_ndsScreen == NS_CRAFT && player()) listRecipes();
}

static void boxGone(Container* c) {
    netBoxGone(c);
    if (c != s_ui.box) return;
    s_ui.box = 0; s_ui.furnace = 0;
    if (g_ndsScreen == NS_CONTAINER) { g_ndsScreen = NS_GAME; s_dirty = true; }
}

void ndsUiOpenContainer(Container* c, FurnaceTileEntity* f) {
    if (!c) { s_table = true; ndsUiShow(NS_CRAFT); return; }
    ndsUiShow(NS_CONTAINER);
    s_ui.open(c, f);
}

// ---- what a touch does

static int s_sx, s_sy, s_lx, s_ly;
static unsigned int s_since;
static bool s_moved, s_holding;
static unsigned int s_tapButton;

static bool mobAimedAt() {
    LocalPlayer* p = player();
    const float k = 3.14159265f / 180.0f, cp = cosf(p->xRot * k);
    const float dx = -cp * sinf(p->yRot * k), dy = sinf(p->xRot * k), dz = cp * cosf(p->yRot * k);
    const BlockHit h = worldPick(&g_world, p->x, p->y, p->z, p->yRot, p->xRot, 4.0f);
    float far = 4.0f;
    if (h.hit) { const float x = h.x + h.clickX - p->x, y = h.y + h.clickY - p->y, z = h.z + h.clickZ - p->z; far = sqrtf(x * x + y * y + z * z); }
    for (size_t i = 0; i < g_level.entities.size(); i++) {
        Entity* e = g_level.entities[i];
        if (!e || e->removed || !e->isMob() || e == (Entity*)p || fabsf(e->x - p->x) > 6 || fabsf(e->z - p->z) > 6) continue;
        float t;
        if (e->bb.grow(0.2f, 0.2f, 0.2f).clip(p->x, p->y, p->z, dx, dy, dz, 4.0f, t) && t < far) return true;
    }
    return false;
}

static bool heldIsHeld() {  // food and bows work by keeping the finger down
    const ItemInstance* it = player()->inventory->getSelected();
    return it && !it->isNull() && it->getItem() && (it->getItem()->getUseAnimation() != 0);
}

static void goBack() {
    switch (g_ndsScreen) {
        case NS_JOIN: netStop(); ndsUiShow(NS_TITLE); break;
        case NS_WORLDS: case NS_OPTIONS: ndsUiShow(NS_TITLE); break;
        case NS_NEW:  ndsUiShow(NS_WORLDS); break;
        case NS_KEYS: ndsUiShow(NS_NEW); break;
        // Back to the same world, not to the first one.
        case NS_DELETE: g_ndsScreen = NS_WORLDS; s_dirty = true; break;
        case NS_TITLE: case NS_LOADING: case NS_DEAD: break;
        default: ndsUiShow(NS_GAME);
    }
}

static void choose(int i) {
    const int n = ndsWorldCount();
    s_chosen = i < 0 ? 0 : i >= n ? (n ? n - 1 : 0) : i;
}

static void typed(char c) {
    const int n = strlen(s_field);
    if (n < 24 && textWidth(s_field) < 210) { s_field[n] = c; s_field[n + 1] = 0; }
    s_shift = false;
}

static void tapped(int act) {
    uiSound(act == A_MAKE ? UI_SFX_CRAFT : UI_SFX_PRESS);
    if (act >= A_KEY) { typed((char)(act - A_KEY)); return; }
    LocalPlayer* p = player();
    Inventory* inv = p ? p->inventory : 0;
    if (act >= A_CELL) {
        const int i = act - A_CELL;
        if (g_ndsScreen == NS_JOIN) { netJoin(i); return; }
        if (g_ndsScreen == NS_CREATIVE) {
            const int at = s_page * ITEMS_PAGE + i;
            if (at >= CreativeItems::tabCount(s_tab)) return;
            const CreativeEntry* e = CreativeItems::at(s_tab, at);
            // Into the next empty slot of the bar, or over the one in hand.
            int to = inv->selected;
            const ItemInstance* now = inv->getLinked(to);
            if (now && !now->isNull())
                for (int k = 0; k < 9; k++) { const ItemInstance* o = inv->getLinked(k); if (!o || o->isNull()) { to = k; break; } }
            ItemInstance it(e->id, 1, e->aux);
            it.count = (unsigned char)it.getMaxStackSize();
            if (netGuest()) netCreative(to, it); else inv->setItem(inv->getLinkedSlot(to), &it);
            inv->selected = to;
        } else if (s_page * CRAFT_PAGE + i < (int)s_list.size()) s_pickRecipe = s_list[s_page * CRAFT_PAGE + i];
        return;
    }
    if (act >= A_TAB) {
        s_page = 0;
        if (g_ndsScreen == NS_CRAFT) { s_group = act - A_TAB; listRecipes(); } else s_tab = act - A_TAB;
        return;
    }
    if (act >= A_SLOT) { if (netGuest()) netClick(act - A_SLOT, s_half, s_quick); else s_ui.click(p, act - A_SLOT, s_half, s_quick); return; }
    if (act >= A_HOT) { inv->selected = act - A_HOT; return; }
    switch (act) {
        case A_MENU:  ndsUiShow(NS_PAUSE); break;
        case A_INV:   ndsUiShow(creative() ? NS_CREATIVE : NS_INVENTORY); break;
        case A_CRAFT: s_table = false; ndsUiShow(NS_CRAFT); break;
        case A_DROP:  if (netGuest()) netDrop(); else playerDropSelected(false); break;
        case A_FLY:   p->flying = !p->flying; break;
        case A_SPRINT: s_sprint = !s_sprint; if (!s_sprint) p->setSprinting(false); break;
        case A_CLOSE: ndsUiShow(NS_GAME); break;
        case A_BACK:  goBack(); break;
        case A_WORLDS: ndsUiShow(NS_WORLDS); break;
        case A_JOIN:  netSearch(); ndsUiShow(NS_JOIN); break;
        case A_FRIENDS: if (!netOpen()) ndsOpenToFriends(); else if (!netHasGuest()) netStop(); break;
        case A_OPTIONS: ndsUiShow(NS_OPTIONS); break;
        case A_BIN:   if (s_chosen < ndsWorldCount()) { g_ndsScreen = NS_DELETE; s_dirty = true; } break;
        case A_YES: {
            const int was = s_chosen;
            const bool ok = ndsDeleteWorld(was);
            ndsUiShow(NS_WORLDS);
            choose(was); s_roll = s_chosen * PITCH;
            ndsUiToast(ok ? "World deleted" : "Couldn't delete all of it");
            break;
        }
        case A_NEW:   g_ndsNew = { 0, 0, 2, "", "" }; ndsUiShow(NS_NEW); break;
        case A_CREATE: ndsCreateWorld(); break;
        case A_NAME:  s_field = g_ndsNew.name; s_shift = !s_field[0]; ndsUiShow(NS_KEYS); break;
        case A_SEED:  s_field = g_ndsNew.seed; s_shift = false; ndsUiShow(NS_KEYS); break;
        case A_SHIFT: s_shift = !s_shift; break;
        case A_ERASE: if (s_field[0]) s_field[strlen(s_field) - 1] = 0; break;
        case A_VOLUME: g_ndsVolume = g_ndsVolume >= 10 ? 0 : g_ndsVolume + 2; if (!g_ndsVolume) soundStopAll(); ndsSaveOptions(); break;
        case A_MODE:
            if (g_ndsScreen == NS_NEW) g_ndsNew.mode ^= 1;
            else { gameModeSwitch(creative() ? 0 : 1); if (!creative()) p->flying = false; }
            break;
        case A_TYPE:  g_ndsNew.type ^= 1; break;
        case A_DIFF:
            if (g_ndsScreen == NS_NEW) g_ndsNew.difficulty = (g_ndsNew.difficulty + 1) & 3;
            else g_difficulty = (g_difficulty + 1) & 3;
            break;
        case A_DIST:  g_ndsViewChunks = g_ndsViewChunks >= 3 ? 1 : g_ndsViewChunks + 1; ndsSaveOptions(); break;
        case A_SENSE: g_ndsSense = g_ndsSense > 1.9f ? 0.5f : g_ndsSense + 0.25f; ndsSaveOptions(); break;
        case A_SCHEME: g_ndsScheme = (g_ndsScheme + 1) % SCHEMES; ndsSaveOptions(); break;
        case A_AUTOJUMP: g_autoJump = !g_autoJump; ndsSaveOptions(); break;
        case A_SAVE:  ndsSaveWorld(); break;
        case A_QUIT:  ndsQuitWorld(); break;
        case A_RESPAWN: if (netGuest()) netRespawn(); else ndsRespawn(p); break;
        case A_HALF:  s_half = !s_half; s_quick = false; break;
        case A_QUICK: s_quick = !s_quick; s_half = false; break;
        case A_TOSS:  if (netGuest()) netToss(); else s_ui.toss(p); break;
        case A_CLEAR: if (netGuest()) netClear(inv->selected); else inv->setItem(inv->getLinkedSlot(inv->selected), 0); break;
        case A_PAGE_UP: if (s_page > 0) s_page--; break;
        case A_PAGE_DOWN:
            if (g_ndsScreen == NS_CONTAINER) s_page ^= 1;
            else if (g_ndsScreen == NS_CREATIVE) s_page++;
            else if ((s_page + 1) * CRAFT_PAGE < (int)s_list.size()) s_page++;
            break;
        case A_FILTER: s_onlyMakeable = !s_onlyMakeable; s_page = 0; listRecipes(); break;
        case A_MAKE: {
            if (s_pickRecipe < 0 || !lceRecipes()[s_pickRecipe].canMake) break;
            if (netGuest()) { netCraft(s_pickRecipe); break; }
            ItemInstance drop[2];
            int n = 0;
            if (lceCraft(s_pickRecipe, *inv, drop, &n, &g_level, p))
                for (int i = 0; i < n; i++) p->drop(new ItemInstance(drop[i]));
            listRecipes();
            break;
        }
    }
}

static unsigned int signature() {
    unsigned int h = 17;
    auto add = [&](int v) { h = h * 31 + (unsigned int)v; };
    auto addItem = [&](const ItemInstance* it) { if (it && !it->isNull()) { add(it->id); add(it->count); add(it->data); } else add(0); };
    add(g_ndsScreen); add(s_press); add(s_pressIn); add(s_toast[0]);
    if (g_ndsScreen == NS_JOIN || g_ndsScreen == NS_PAUSE) {
        add((int)(size_t)netStatus()); add(netOpen()); add(netHasGuest());
        if (g_ndsScreen == NS_JOIN) for (int i = 0; i < netGames(); i++) { char b[64]; for (const char* c = netGameName(i, b); *c; c++) add(*c); for (const char* c = b; *c; c++) add(*c); }
    }
    LocalPlayer* p = player();
    if (!p || g_ndsScreen == NS_LOADING) return h;
    add(p->health); add(p->getFoodData()->getFoodLevel()); add(p->inventory->selected); add(p->flying); add(p->isSneaking());
    add(s_sprint); add(creative()); add(p->experienceLevel); add(p->airSupply / 30);
    if (creative() && g_ndsScreen == NS_GAME) { add((int)p->x); add((int)p->y); add((int)p->z); }
    for (int i = 0; i < 9; i++) addItem(p->inventory->getLinked(i));
    if (g_ndsScreen == NS_CONTAINER && s_ui.furnace) {
        add(s_ui.furnace->getBurnProgress(60)); add(s_ui.furnace->getLitProgress(13));
        for (int i = 0; i < 3; i++) addItem(&s_ui.furnace->items[i]);
    }
    return h;
}

static void render() {
    s_btnN = 0;
    backdrop();
    switch (g_ndsScreen) {
        case NS_TITLE: drawTitle(); break;
        case NS_NEW: drawNew(); break;
        case NS_LOADING: drawLoading(); break;
        case NS_GAME: drawGame(); break;
        case NS_PAUSE: drawPause(); break;
        case NS_INVENTORY: drawInventory(); break;
        case NS_CREATIVE: drawCreative(); break;
        case NS_CRAFT: drawCraft(); break;
        case NS_CONTAINER: if (s_ui.box) drawContainer(); break;
        case NS_DEAD: drawDead(); break;
        case NS_WORLDS: drawWorlds(); break;
        case NS_DELETE: drawDelete(); break;
        case NS_KEYS: drawKeys(); break;
        case NS_OPTIONS: drawOptions(); break;
        case NS_JOIN: drawJoin(); break;
    }
    DC_FlushRange(s_buf, W * H * 2);
    s_ready = true;
}

// In the blank, so that no half-old picture is ever seen.
void ndsUiPresent() {
    if (!s_ready) return;
    s_ready = false;
    dmaCopyWords(3, s_buf, s_vram, W * H * 2);
}

void ndsUiInit() {
    s_buf = (u16*)memalign(32, W * H * 2);
    videoSetModeSub(MODE_5_2D);
    vramSetBankC(VRAM_C_SUB_BG);
    s_vram = bgGetGfxPtr(bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0));
    fill(0, 0, W, H, DARK);
    Container::onDestroyed = boxGone;
}

static int hit(int x, int y) {
    for (int i = s_btnN - 1; i >= 0; i--) {
        const Btn& b = s_btn[i];
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return b.act;
    }
    return A_NONE;
}

void ndsUiFrame(int down, int held, NdsInput* in) {
    memset(in, 0, sizeof *in);
    const unsigned int now = sysTimeUs();
    if (s_toast[0] && (int)(now - s_toastTill) > 0) { s_toast[0] = 0; s_dirty = true; }
    if (g_ndsScreen == NS_CONTAINER && (!s_ui.box || !s_ui.box->stillValid(player()))) ndsUiShow(NS_GAME);

    const bool game = g_ndsScreen == NS_GAME;
    unsigned int btn = 0;
    if (held & KEY_TOUCH) {
        touchPosition t;
        touchRead(&t);
        const int x = t.px, y = t.py;
        if (down & KEY_TOUCH) {
            s_press = hit(x, y); s_pressIn = true;
            s_sx = s_lx = x; s_sy = s_ly = y;
            s_since = now; s_moved = s_holding = false;
        } else if (x || y) {
            if (s_press == A_PAD && game) {
                const int dx = x - s_lx, dy = y - s_ly;
                // A finger that jumps across the screen is a bad reading, not a look.
                if (abs(dx) < 60 && abs(dy) < 60) { in->lookX = dx * g_ndsSense; in->lookY = dy * g_ndsSense; }
                if (abs(x - s_sx) > 5 || abs(y - s_sy) > 5) s_moved = true;
            } else if (s_press == A_ROLL) {
                if (abs(x - s_sx) > 6) s_rolling = true;
                if (s_rolling) { s_roll -= x - s_lx; choose((int)(s_roll + PITCH / 2) / PITCH); s_dirty = true; }
            } else s_pressIn = hit(x, y) == s_press;
            s_lx = x; s_ly = y;
        }
        if (game && s_press == A_PAD && !s_moved && !s_holding && now - s_since > 320000) s_holding = true;
        if (game && s_holding) btn |= heldIsHeld() ? BTN_LTRIGGER : BTN_RTRIGGER;
    } else if (s_press != A_NONE) {
        const int act = s_press;
        const bool ok = s_pressIn;
        s_press = A_NONE;
        if (act == A_PAD) { if (game && !s_moved && !s_holding) s_tapButton = mobAimedAt() ? BTN_RTRIGGER : BTN_LTRIGGER; }
        else if (act == A_ROLL) {
            // A tap on the middle one opens it, on a side one brings it to the middle.
            if (!s_rolling && ndsWorldCount()) {
                const int i = s_sx < (W - PITCH) / 2 ? s_chosen - 1 : s_sx >= (W + PITCH) / 2 ? s_chosen + 1 : s_chosen;
                uiSound(UI_SFX_PRESS);
                if (i == s_chosen) ndsPlayWorld(i); else choose(i);
            }
            s_rolling = false;
        }
        else if (ok) { tapped(act); s_dirty = true; }
        s_holding = false;
    }

    if (g_ndsScreen == NS_GAME && player()) {
        LocalPlayer* p = player();
        const Scheme& s = kSchemes[g_ndsScheme];
        lookWithButtons(held, now, in);
        if (s_press == A_BREAK || held & s.hit) btn |= BTN_RTRIGGER;
        if (s_press == A_USE || held & s.use) btn |= BTN_LTRIGGER;
        if (s_press == A_JUMP || s_press == A_RISE || held & s.jump) btn |= BTN_START;
        if (s_press == A_SNEAK || s_press == A_SINK || held & s.sneak) btn |= BTN_DOWN;
        btn |= s_tapButton;
        s_tapButton = 0;
        if (s_sprint && ndsWalkKeys(held) & KEY_UP && !p->isSprinting() && !p->isSneaking() && p->getFoodData()->getFoodLevel() > 6) p->setSprinting(true);
        if (down & s.bag) ndsUiShow(creative() ? NS_CREATIVE : NS_INVENTORY);
        if (down & KEY_START) ndsUiShow(NS_PAUSE);
        if (down & KEY_SELECT) p->inventory->selected = (p->inventory->selected + 1) % 9;
    } else if (g_ndsScreen == NS_WORLDS && down & (KEY_LEFT | KEY_RIGHT | KEY_A | KEY_START)) {
        if (down & KEY_LEFT) choose(s_chosen - 1);
        else if (down & KEY_RIGHT) choose(s_chosen + 1);
        else if (ndsWorldCount()) ndsPlayWorld(s_chosen);
        s_dirty = true;
    } else if (down & (KEY_X | KEY_B | KEY_START)) {
        goBack();
    }
    if (g_ndsScreen == NS_WORLDS && !s_rolling && s_roll != s_chosen * PITCH) {
        const float left = s_chosen * PITCH - s_roll;
        s_roll = fabsf(left) < 1.5f ? s_chosen * PITCH : s_roll + left * 0.3f;
        s_dirty = true;
    }
    static unsigned int s_was;
    in->held = btn;
    in->pressed = btn & ~s_was;
    s_was = btn;

    static unsigned int s_drawn;
    const unsigned int sig = signature();
    if (s_dirty || sig != s_drawn) { s_dirty = false; s_drawn = sig; render(); }
}
