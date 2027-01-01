// The picture and the name of an item, as the console hud picks them (client/gui/hud.cpp).
#include "platform/nds/nds_game.h"
#include <stdio.h>

#include "client/gui/hud.h"
#include "client/gui/strings.h"
#include "gpu/gui_block_icons.h"
#include "gpu/item_icons.h"
#include "gpu/spawn_egg_colors.h"
#include "gpu/texture.h"
#include "world/item/armor_item.h"
#include "world/item/item.h"
#include "world/item/bucket_item.h"
#include "world/item/potion_item.h"
#include "world/item/record_item.h"
#include "world/level/tile/tile.h"

extern const unsigned short g_itemDescriptionIds[256];

static const unsigned int kWoolTint[16] = {
    0xFFFFFFFFu, 0xFF4890FCu, 0xFFD95DCFu, 0xFFE79F7Bu, 0xFF2DBFCCu, 0xFF41C84Cu, 0xFFB098EFu, 0xFF4A4A4Au,
    0xFFB9B9B2u, 0xFF9E7F36u, 0xFFD14792u, 0xFFA34135u, 0xFF243A5Bu, 0xFF20513Du, 0xFF383CADu, 0xFF1A1A1Eu,
};

int getGuiBlockIcon(short id, unsigned char data) {
    if (id >= 256) return -2;
    for (const GuiBlockIcon& g : kGuiBlockIcons)
        if (g.id == id && (data & g.mask) == g.value) return g.cell;
    return -1;
}

int itemFlatIcon(short id, short data) {
    if (isRecord(id)) return kItemIconRecord[id - ITEM_RECORD_13];
    if (id < 256 || id >= 512) return -1;
    switch (id) {
        case ITEM_COAL:       return kItemIconCoal[data & 15];
        case ITEM_DYE_POWDER: return kItemIconDye[data & 15];
        case ITEM_BUCKET:
            return isWaterId((unsigned char)data) ? II_BUCKET_WATER : isLavaId((unsigned char)data) ? II_BUCKET_LAVA
                 : data == BUCKET_MILK ? II_BUCKET_MILK : II_BUCKET_EMPTY;
        case ITEM_SPAWN_EGG:  return II_SPAWN_EGG_BASE;
        case ITEM_POTION:     return PotionItem::isThrowable(data) ? II_POTION_SPLASH : II_POTION_BOTTLE;
        case ITEM_SKULL:      return kItemIconSkull[data < SKULL_TYPE_COUNT ? data : SKULL_SKELETON];
        case ITEM_FIRE_CHARGE: if (data > 0) return II_DRAGON_FIREBALL; break;
    }
    return kItemIcon[id - 256];
}

bool itemLayers(short id, short data, ItemLayers* out, int color) {
    if (id == ITEM_SPAWN_EGG) {
        out->icon[0] = II_SPAWN_EGG_BASE; out->icon[1] = II_SPAWN_EGG_OVERLAY;
        spawnEggColors(data, &out->abgr[0], &out->abgr[1]);
        return true;
    }
    if (id == ITEM_POTION) {
        out->icon[0] = II_POTION_CONTENTS;     out->abgr[0] = eggAbgr((unsigned int)PotionItem::getColor(data));
        out->icon[1] = itemFlatIcon(id, data); out->abgr[1] = 0xFFFFFFFFu;
        return true;
    }
    if (id >= ITEM_HELMET_CLOTH && id <= ITEM_BOOTS_CLOTH) {
        static const int overlay[4] = { II_LEATHER_HELMET_OVERLAY, -1, II_LEATHER_LEGGINGS_OVERLAY, II_LEATHER_BOOTS_OVERLAY };
        ItemInstance probe(id, 1, data);
        probe.customColor = color;
        const int ov = overlay[id - ITEM_HELMET_CLOTH];
        out->icon[0] = itemFlatIcon(id, data);
        out->abgr[0] = eggAbgr((unsigned int)ArmorItem::getColor(probe));
        out->icon[1] = ov >= 0 ? ov : out->icon[0];
        out->abgr[1] = ov >= 0 ? 0xFFFFFFFFu : out->abgr[0];
        return true;
    }
    return false;
}

bool ndsItemIcon(short id, short data, int* x, int* y, int* size, unsigned int* tint) {
    *tint = 0xFFFFFFFFu;
    int cell;
    if (id < 256) {
        cell = getGuiBlockIcon(id, (unsigned char)data);
        if (cell < 0) {
            short item = -1, aux = 0;
            switch (id) {
                case BLOCK_CAKE:          item = ITEM_CAKE; break;
                case BLOCK_REPEATER_OFF:
                case BLOCK_REPEATER_ON:   item = ITEM_REPEATER; break;
                case BLOCK_COMPARATOR:    item = ITEM_COMPARATOR; break;
                case BLOCK_BREWING_STAND: item = ITEM_BREWING_STAND; break;
                case BLOCK_CAULDRON:      item = ITEM_CAULDRON; break;
                case BLOCK_FLOWER_POT:    item = ITEM_FLOWER_POT; break;
                case BLOCK_SKULL:         item = ITEM_SKULL; break;
                case BLOCK_REDSTONE_WIRE: item = ITEM_REDSTONE; break;
                case BLOCK_SIGN:
                case BLOCK_WALL_SIGN:     item = ITEM_SIGN; break;
                case BLOCK_TRIPWIRE:      item = ITEM_STRING; break;
                case BLOCK_NETHER_WART:   item = ITEM_NETHER_WART; break;
                case BLOCK_COCOA:         item = ITEM_DYE_POWDER; aux = 3; break;
            }
            return item >= 0 && ndsItemIcon(item, aux, x, y, size, tint);
        }
        if (isWool((unsigned char)id) || isCarpet((unsigned char)id)) *tint = kWoolTint[data & 15];
        if (cell < 128) { *x = cell % 16 * 32; *y = cell / 16 * 32; *size = 32; return true; }
        cell -= 128;
    } else cell = itemFlatIcon(id, data);
    if (cell < 0) return false;
    float fx, fy;
    flatIconCell(cell, &fx, &fy);
    *x = (int)fx; *y = (int)fy; *size = 16;
    return true;
}

const char* ndsItemName(const ItemInstance& it) {
    const short id = it.id, data = it.data;
    const char* n = 0;
    if (it.hasCustomHoverName()) {
        static char buf[ItemInstance::MAX_NAME * 3 + 1];
        it.getCustomNameUtf8(buf, sizeof buf);
        return buf;
    }
    if (id < 256) {
        if (id > 0 && Tile::tiles[id]) n = getString(Tile::tiles[id]->getDescriptionId(data));
        return n ? n : "";
    }
    if (isRecord(id)) return recordName(id);
    switch (id) {
        case ITEM_POTION: return PotionItem::hoverName(data);
        case ITEM_COAL:   return getString(data == 1 ? IDS_ITEM_CHARCOAL : IDS_ITEM_COAL);
        case ITEM_BUCKET: return getString(isWaterId((unsigned char)data) ? IDS_ITEM_BUCKET_WATER : isLavaId((unsigned char)data)
                                           ? IDS_ITEM_BUCKET_LAVA : data == BUCKET_MILK ? IDS_ITEM_BUCKET_MILK : IDS_ITEM_BUCKET);
        case ITEM_DYE_POWDER: {
            static const unsigned short k[16] = {
                IDS_ITEM_DYE_POWDER_BLACK, IDS_ITEM_DYE_POWDER_RED, IDS_ITEM_DYE_POWDER_GREEN, IDS_ITEM_DYE_POWDER_BROWN,
                IDS_ITEM_DYE_POWDER_BLUE, IDS_ITEM_DYE_POWDER_PURPLE, IDS_ITEM_DYE_POWDER_CYAN, IDS_ITEM_DYE_POWDER_SILVER,
                IDS_ITEM_DYE_POWDER_GRAY, IDS_ITEM_DYE_POWDER_PINK, IDS_ITEM_DYE_POWDER_LIME, IDS_ITEM_DYE_POWDER_YELLOW,
                IDS_ITEM_DYE_POWDER_LIGHT_BLUE, IDS_ITEM_DYE_POWDER_MAGENTA, IDS_ITEM_DYE_POWDER_ORANGE, IDS_ITEM_DYE_POWDER_WHITE };
            return getString(k[data & 15]);
        }
        case ITEM_SPAWN_EGG: {
            static const struct { short id; const char* name; } eggs[] = {
                { 10, "Chicken" }, { 11, "Cow" }, { 12, "Pig" }, { 13, "Sheep" }, { 14, "Wolf" }, { 15, "Villager" }, { 16, "Mooshroom" },
                { 17, "Squid" }, { 19, "Bat" }, { 22, "Ocelot" }, { 32, "Zombie" }, { 33, "Creeper" }, { 34, "Skeleton" }, { 35, "Spider" },
                { 36, "Zombie Pigman" }, { 37, "Slime" }, { 38, "Enderman" }, { 39, "Silverfish" }, { 40, "Cave Spider" }, { 41, "Ghast" },
                { 42, "Magma Cube" }, { 43, "Blaze" }, { 45, "Witch" }, { 48, "Wither Skeleton" } };
            static char buf[32];
            for (const auto& e : eggs) if (e.id == data) { siprintf(buf, "Spawn %s", e.name); return buf; }
            return "Spawn Egg";
        }
        case ITEM_CAMERA:         return "Camera";
        case ITEM_BEETROOT:       return "Beetroot";
        case ITEM_BEETROOT_SOUP:  return "Beetroot Soup";
        case ITEM_SEEDS_BEETROOT: return "Beetroot Seeds";
    }
    if (id < 512) n = getString(g_itemDescriptionIds[id - 256]);
    return n ? n : "";
}
