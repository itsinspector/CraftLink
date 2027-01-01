// Only for trying the DSi build in an emulator that gives a DS program 16 MB (make EXTRA_CFLAGS=-DNDS_FAKE_TWL).
#if defined(NDS_FAKE_TWL)
#include "platform/nds/nds_game.h"
#include <math.h>
#include "world/entity/entity_types.h"
#include "world/entity/local_player.h"
#include "world/entity/mob.h"
#include "world/entity/mob_factory.h"
#include "world/inventory/inventory.h"
#include "world/level/level.h"
#include "world/level/world.h"
extern World g_world;
extern Level g_level;
// With L held: A mobs, Y six hours later, X things to try, B a wound.
void ndsTestKeys(int down, int held) {
    LocalPlayer* p = g_level.player;
    if (!(held & KEY_L) || !p) return;
    if (down & KEY_A) {
        static int next = 0;
        static const int kinds[] = { 10, 11, 12, 13, 14, 15, 32, 33, 34, 35, 38, 37, 22, 20, 49, 17 };
        const float a = p->yRot * 0.0174533f, fx = -sinf(a), fz = cosf(a);
        for (int i = 0; i < 4; i++) {
            Mob* m = MobFactory::createMob(kinds[next++ & 15], &g_level);
            if (!m) continue;
            const float side = (i - 1.5f) * 1.6f;
            m->setPos(p->x + fx * 5 + fz * side, p->y + 0.6f, p->z + fz * 5 - fx * side);
            g_level.addEntity(m);
        }
    }
    if (down & KEY_Y) g_world.dayTime += 6000;
    if (down & KEY_X) {
        static const short things[] = { 54, 58, 61, 17, 263, 265, 50, 267, 297 };
        for (int i = 0; i < 9; i++) { ItemInstance it(things[i], i == 7 ? 1 : 16, 0); for (LocalPlayer* q : g_level.players) if (q) q->inventory->setItem(q->inventory->getLinkedSlot(i), &it); }
    }
    if (down & KEY_B) for (LocalPlayer* q : g_level.players) if (q) q->health -= 9;
}
#include <nds.h>
extern "C" { extern char *fake_heap_start, *fake_heap_end; }
__attribute__((constructor(101), target("arm"))) static void moreMemory() {
    asm volatile("mcr p15, 0, %0, c6, c1, 0" ::"r"(0x02000000 | 23 << 1 | 1));
    fake_heap_start = (char*)0x02400000;
    fake_heap_end = (char*)0x02F00000;
}
#endif
