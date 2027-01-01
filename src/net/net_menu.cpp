#include "net/net_menu.h"
#include "client/achievements.h"
#include "world/entity/local_player.h"
#include "world/inventory/inventory.h"

void NetMenu::bag() {
    box = 0; furnace = 0;
    invAt = INV_SLOT_START; useAt = INV_USE_START;
    inventoryMenuInit(menu);
}

void NetMenu::open(Container* c, FurnaceTileEntity* f) {
    box = c; furnace = f;
    if (f) { furnaceMenuInit(menu); invAt = FUR_SLOT_START; name = "Furnace"; }
    else {
        const int n = c->getContainerSize();
        chestMenuInit(menu, n);
        invAt = n;
        name = n >= 27 ? "Chest" : c->getName();
        c->startOpen();
    }
    useAt = invAt + 27;
}

void NetMenu::close(LocalPlayer* p) {
    if (p && !menu.carried.isNull()) {
        p->inventory->add(menu.carried);
        if (menu.carried.count > 0) toss(p);
    }
    menu.carried.setNull();
    if (box && !furnace) { achievementsOnContainerClosed(box); box->stopOpen(); }
    box = 0; furnace = 0;
}

void NetMenu::toss(LocalPlayer* p) {
    if (!p || menu.carried.isNull()) return;
    p->drop(new ItemInstance(menu.carried));
    menu.carried.setNull();
}

void NetMenu::takeIn(int i, const ItemInstance* it) {
    if (it && !it->isNull()) menu.slots[i] = *it;
    else { menu.slots[i] = ItemInstance(); menu.slots[i].setNull(); }
}

void NetMenu::load(LocalPlayer* p) {
    Inventory* inv = p->inventory;
    for (int i = 0; i < 27; i++) takeIn(invAt + i, inv->getItem(inv->firstGridSlot() + 9 + i));
    for (int i = 0; i < 9; i++)  takeIn(useAt + i, inv->getItem(inv->firstGridSlot() + i));
    if (furnace)  for (int i = 0; i < 3; i++) takeIn(i, &furnace->items[i]);
    else if (box) for (int i = 0; i < invAt; i++) takeIn(i, box->getItem(i));
    else          for (int i = 0; i < 4; i++) takeIn(i, p->getArmor(i));
}

void NetMenu::store(LocalPlayer* p, const ItemInstance* before) {
    Inventory* inv = p->inventory;
    for (int i = 0; i < menu.count; i++) {
        ItemInstance& now = menu.slots[i];
        if (now.id == before[i].id && now.count == before[i].count && now.data == before[i].data) continue;
        ItemInstance* it = now.isNull() ? 0 : &now;
        if (i >= useAt)      inv->setItem(inv->firstGridSlot() + i - useAt, it);
        else if (i >= invAt) inv->setItem(inv->firstGridSlot() + 9 + i - invAt, it);
        else if (box)        box->setItem(i, it);
        else                 p->setArmor(i, it);
    }
    if (box) box->setChanged();
}

void NetMenu::click(LocalPlayer* p, int slot, bool half, bool quick) {
    static ItemInstance before[ContainerMenu::MAX_SLOTS];
    if (slot < 0 || slot >= menu.count) return;
    load(p);
    for (int k = 0; k < menu.count; k++) before[k] = menu.slots[k];
    menu.clicked(slot, half ? 1 : 0, quick && menu.carried.isNull());
    store(p, before);
    if (furnace && !before[FUR_RESULT].isNull()) {
        const ItemInstance& now = menu.slots[FUR_RESULT];
        const int took = now.isNull() || now.id != before[FUR_RESULT].id ? before[FUR_RESULT].count : before[FUR_RESULT].count - now.count;
        if (took > 0) FurnaceTileEntity::awardTakeExperience(before[FUR_RESULT].id, took);
    }
}
