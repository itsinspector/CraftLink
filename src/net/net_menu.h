#pragma once
// A screen with slots, whoever is looking at it: the player of this console or the guest.
#include <string>
#include "world/inventory/container_click.h"
#include "world/level/tile/entity/furnace_tile_entity.h"
class LocalPlayer;

struct NetMenu {
    ContainerMenu menu;
    Container* box = 0;
    FurnaceTileEntity* furnace = 0;
    std::string name;
    int invAt = INV_SLOT_START, useAt = INV_USE_START;      // where the player's own slots start

    void bag();                                 // the inventory with what is worn
    void open(Container* c, FurnaceTileEntity* f);
    void close(LocalPlayer* p);                 // what is on the finger goes back to the bag
    void load(LocalPlayer* p);
    void click(LocalPlayer* p, int slot, bool half, bool quick);
    void toss(LocalPlayer* p);
private:
    void takeIn(int i, const ItemInstance* it);
    void store(LocalPlayer* p, const ItemInstance* before);
};
