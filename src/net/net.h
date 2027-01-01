#pragma once
// Two consoles in one world: a Nintendo DSi or 3DS hosts, another one joins over the same Wi-Fi.

struct ItemInstance;
class Container;
class FurnaceTileEntity;
class LocalPlayer;

bool netGuest();                            // this console plays in the other one's world
bool netJoining();                          // it is on its way there
bool netHasGuest();                         // this console's world has the other one in it
bool netOpen();                             // this console's world can be joined
const char* netOther();                     // the other player's name
const char* netStatus();                    // how the network is doing, in words
void netHost(const char* world, int mode);
void netStop();
void netSearch();
int  netGames();
const char* netGameName(int i, char* line); // the world, and who plays in it
void netJoin(int i);
void netReceive();                          // once a frame, before everything
void netSend();                             // and after everything

void netHostInput();                        // what the guest's fingers do, once a frame
void netHostTick();                         // the guest's own moment
void netHostAfterTick();
bool netServing();                          // the game is at work for the guest right now
void netTell(const char* msg);
bool netNotHere();                          // true, and says so, when it is the guest who opens what only the host can
void netOpenBox(Container* c, FurnaceTileEntity* f, bool table);
void netBoxGone(Container* c);
void netSoundHere(const char* name, float volume, float pitch);
void netSoundOwn(const char* name, float volume, float pitch);  // for this console's player, whoever caused it
void netSoundAt(float x, float y, float z, const char* name, float volume, float pitch);

void netGuestInput(unsigned int pressed, unsigned int held);
void netGuestTick(unsigned int btn, unsigned char lx, unsigned char ly, unsigned char rx = 128, unsigned char ry = 128);
void netGuestStream();
int  netGuestReady();                       // percent of the first chunks
int  netViewChunks();                       // how far the land goes around the player, 0 when alone
void netClick(int slot, bool half, bool quick);
void netToss();
void netCloseBox();
void netCraft(int recipe);
void netCreative(int hot, const ItemInstance& it);
void netClear(int hot);
void netDrop(bool all = false);
void netRespawn();

// ---- what each console does in its own way (platform/nds/net_nds.cpp, platform/ctr/net_ctr.cpp)

bool netUiWelcomes();                       // someone may come in: this is a world that can be shared
bool netUiBusy();                           // the world is being loaded or saved: nobody touches it now
void netUiToast(const char* msg);
void netUiJoining();
bool netUiEnter(int mode);                  // a world to be filled by the one who hosts
void netUiLeave(const char* why);
void netUiRespawn(LocalPlayer* p);
ItemInstance& netUiCarried();
void netUiBagChanged();
void netUiBoxChanged();
void netUiOpenBox(Container* c, FurnaceTileEntity* f);  // neither of them: the crafting table
void netUiShutBox();
