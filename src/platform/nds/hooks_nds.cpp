// What the game's rules call in the client, for the parts the DSi build does without
// (particles, hints, the tutorial world) or does its own way (the screens).
#include <nds.h>
#include <stdlib.h>

#include "client/gui/game_hints.h"
#include "client/renderer/item_hand.h"
#include "client/renderer/particle.h"
#include "platform/nds/nds_game.h"
#include "platform/power.h"
#include "render/render_manager.h"
#include "world/entity/local_player.h"
#include "world/level/level.h"
#include "world/level/local_players.h"
#include "world/level/levelgen/tutorial_rules.h"
#include "world/level/tile/entity/furnace_tile_entity.h"
#include "world/level/tile/tile_gui_hooks.h"

World g_world;
Level g_level(&g_world);
bool  g_worldBuilt = false;
int   g_difficulty = 2;
float g_viewDist = 48.0f, g_viewDistEff = 48.0f;
int   g_hints = 0;

// ---- particles: none yet
void particlesDestroyBlock(World*, int, int, int, unsigned char, unsigned char) {}
void particlesTileCrack(float, float, float, unsigned char, unsigned char, float, float, float) {}
void particlesCrackHit(World*, int, int, int, unsigned char, unsigned char, int) {}
void particlesEat(float, float, float, float, float, int, int) {}
void particlesThrowPoof(float, float, float, int) {}
void particlesBreakingItem(float, float, float, int, float, float, float) {}
void particlesExplosion(World*, float, float, float) {}
void particlesLargeExplode(float, float, float) {}
void particlesExplodeBlast(float, float, float, float, float, float) {}
void particlesHeart(float, float, float, float, float, float) {}
void particlesAngryVillager(float, float, float, float, float, float) {}
void particlesHappyVillager(float, float, float, float, float, float) {}
void particlesMobSpell(float, float, float, float, float, float) {}
void particlesPotionSplash(float, float, float, int, unsigned int) {}
void particlesNote(float, float, float, float) {}
void particlesHeartBurst(float, float, float, float, float) {}
void particlesMobDeath(float, float, float, float, float) {}
void particlesRedstonePoof(World*, int, int, int) {}
void particlesSuspended(float, float, float) {}
void particlesBubble(float, float, float, float, float, float) {}
void particlesEnder(float, float, float, float, float, float) {}
void particlesSplash(float, float, float, float, float, float) {}
void particlesDripWater(float, float, float) {}
void particlesCrit(float, float, float, float, float, float) {}
void particlesMagicCrit(float, float, float, float, float, float) {}
void particlesCritEmitter(int, bool) {}
void particlesTorchAnimate(World*, int, int, int, unsigned char) {}
void particlesRedstoneAnimate(World*, int, int, int, int) {}
void particlesPortalAnimate(World*, int, int, int) {}
void particlesLava(float, float, float) {}
void particlesEnchantmentTable(float, float, float, float, float, float) {}
void particlesEntityFlame(int, float, float, float, float, float, float, float) {}
void particlesSmoke(float, float, float, float, float, float) {}
void particlesEndPortal(float, float, float) {}
void particlesFireworkTrail(float, float, float, float, float, float) {}
void particlesFirework(float, float, float, float, float, float, const ItemExtra&) {}
int  particlesSparkCount() { return 0; }
void particlesDragonBreath(float, float, float, float, float, float, float) {}
void particlesFlameSmoke(float, float, float) {}
void particlesFlame(float, float, float, float, float, float) {}
void particlesMobTileSpawn(int, int, int) {}
void particlesLargeSmoke(float, float, float) {}
void particlesSnowShovel(float, float, float, float, float, float) {}
void particlesFurnaceFire(int, int, int, unsigned char) {}

// ---- hints and the tutorial: none
void hintsInit(bool) {}
void hintsTick(const HintsPlayer&) {}
void hintsOnLookAt(int, int) {}
void hintsOnLookAtEntity(int) {}
void hintsStartDestroyBlock(int, int, float) {}
void hintsDestroyBlock(int) {}
void hintsItemDamaged() {}
void hintsAttack(int, bool) {}
void hintsOnTake(int, int, int, int) {}
void hintsOnCrafted(int, int) {}
void hintsUseItem(int) {}
void hintsUseItemOn(int) {}
void hintsCompleteUsingItem(int) {}
void hintsOnEffectChanged(int, bool) {}
bool hintsFreezeTime() { return false; }
void hintsCompletionGet(char* out, int n) { if (n > 0) out[0] = 0; }
void hintsCompletionSet(const char*) {}
namespace tutorial {
void open(const char*) {}
bool active() { return false; }
bool tutorialMode() { return false; }
long long seed() { return 0; }
void spawn(int*, int*, int*) {}
bool intersects(int, int, int, int, int, int) { return false; }
bool isFeatureChunk(int, int, int) { return false; }
void applyChunk(World*, int, int) {}
void releaseIdle(unsigned int) {}
}

// ---- the hand

bool  g_swinging = false;
int   g_swingTime = 0;
float g_attackAnim = 0.0f, g_oAttackAnim = 0.0f;
PLAYER_STATE(g_swinging) PLAYER_STATE(g_swingTime) PLAYER_STATE(g_attackAnim) PLAYER_STATE(g_oAttackAnim)
void playerSwing() {
    if (!g_swinging || g_swingTime >= SWING_DURATION / 2 || g_swingTime < 0) { g_swingTime = -1; g_swinging = true; }
}
void itemHandTick() {
    g_oAttackAnim = g_attackAnim;
    if (g_swinging && ++g_swingTime >= SWING_DURATION) { g_swingTime = 0; g_swinging = false; }
    if (!g_swinging) g_swingTime = 0;
    g_attackAnim = g_swingTime / (float)SWING_DURATION;
}
void itemHandSnapEquip() {}
void itemHandItemUsed() { ndsUiDirty(); }

// ---- the screens

void hudChatMessage(const char* msg) { ndsUiToast(msg); }
void guiChatMessage(const char* msg) { ndsUiToast(msg); }
static void openBox(Container* c, FurnaceTileEntity* f) { if (netServing()) netOpenBox(c, f, !c); else if (!netGuest()) ndsUiOpenContainer(c, f); }
void guiOpenCrafting(int, int, int) { openBox(0, 0); }
void guiOpenContainer(Container* c) { openBox(c, 0); }
void guiOpenFurnace(FurnaceTileEntity* te) { openBox(te, te); }
static void notYet() { if (!netNotHere()) ndsUiToast("Not available on DSi yet"); }
void guiOpenSignEditor(SignTileEntity*) {}
void signStartEdit(SignTileEntity*) {}
void guiOpenBrewingStand(BrewingStandTileEntity*) { notYet(); }
void guiOpenBeacon(BeaconTileEntity*) { notYet(); }
void guiOpenEnchanting(int, int, int) { notYet(); }
void guiOpenRepairing(int, int, int) { notYet(); }
void guiOpenFireworks() { notYet(); }
void guiOpenBook() { notYet(); }
void guiOpenTrading(Villager*) { notYet(); }
void guiOpenEndPoem() {}
void guiPlayRecord(int, int, int, int) {}
bool guiContainerMenuOpen() { return g_ndsScreen == NS_CONTAINER; }
const char* guiPlayerName(const void*) { return "Player"; }
void playerRequestDimensionChange(int) { ndsUiToast("Other dimensions are not here yet"); }

// ---- the rest

void powerHoldAcquire() {}
void powerHoldRelease() {}
void optionsSaveLater() {}
void pistonLandedBlock(int, int, int, int, int) {}
int controlSchemeActive() { return 0; }
bool controlSchemeSwapped(int) { return false; }
void activeWorldSetGameMode(int) {}
