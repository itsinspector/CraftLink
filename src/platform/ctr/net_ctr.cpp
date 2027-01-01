// The 3DS's side of playing together: its sockets, and what the network asks of its screens.
#include "net/net.h"
#include <3ds.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#include "client/gui/hud.h"
#include "client/gui/screens/lce/lce_screen.h"
#include "client/gui/screens/menu.h"
#include "client/gui/screens/screen.h"
#include "client/player/player.h"
#include "net/link.h"
#include "platform/dialog.h"
#include "platform/sys.h"
#include "world/entity/local_player.h"
#include "world/item/item_instance.h"
#include "world/level/dimension.h"
#include "world/level/level.h"
#include "world/level/levelgen/tutorial_rules.h"
#include "world/level/tile/tile_gui_hooks.h"

extern Level g_level;
extern bool g_worldBuilt;

// ---- Wi-Fi

enum { SOC_BYTES = 0x40000 };
static u32* s_soc;
static unsigned int s_from;

static u32 ownAddress() {
    const u32 ip = gethostid();
    return ip == 0xFFFFFFFFu || (ip & 255) == 127 ? 0 : ip;
}

static void socStop() {
    if (!s_soc) return;
    socExit();
    free(s_soc);
    s_soc = 0;
}

bool wifiStart() {
    socStop();
    s_from = sysTimeUs();
    s_soc = (u32*)memalign(0x1000, SOC_BYTES);
    if (!s_soc) return false;
    if (R_FAILED(socInit(s_soc, SOC_BYTES))) { free(s_soc); s_soc = 0; return false; }
    return true;
}
int wifiState() {
    // Asking goes through the system, so not every frame.
    static unsigned int asked;
    static bool up;
    const unsigned int now = sysTimeUs();
    if (!s_soc) return -1;
    if (now - asked > 1000000 || now - s_from < 100000) { asked = now; up = ownAddress() != 0; }
    return up ? 1 : now - s_from > 10000000 ? -1 : 0;
}
void wifiStop() { socStop(); }

sockaddr_in wifiEveryone(int port) {
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    SOCU_IPInfo info = {};
    socklen_t len = sizeof info;
    if (SOCU_GetNetworkOpt(SOL_CONFIG, NETOPT_IP_INFO, &info, &len) == 0 && info.ip.s_addr && info.netmask.s_addr)
        a.sin_addr.s_addr = info.ip.s_addr | ~info.netmask.s_addr;
    else a.sin_addr.s_addr = ownAddress() | 0xFF000000u;
    return a;
}

int wifiSocket(int port) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    sockaddr_in me = {};
    me.sin_family = AF_INET;
    me.sin_port = htons(port);
    me.sin_addr.s_addr = 0;     // the one address only would miss what is sent to everyone
    int big = 0x8000;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
    if (bind(s, (sockaddr*)&me, sizeof me) != 0) {
        me.sin_addr.s_addr = gethostid();
        if (bind(s, (sockaddr*)&me, sizeof me) != 0) { close(s); return -1; }
    }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    return s;
}
void wifiClose(int s) { if (s >= 0) close(s); }

const char* linkOwnName() {
    static char name[12];
    if (name[0]) return name;
    char full[64];
    systemNickname(full, sizeof full);
    int n = 0;
    for (const char* c = full; *c && n < 10; c++) if (*c >= 32 && *c < 127) name[n++] = *c;
    name[n] = 0;
    if (!n) snprintf(name, sizeof name, "Friend");
    return name;
}

// ---- the screens

bool gameProgressScreenUp();
bool gameSettling();
bool gameGuestEnter(MenuState& s, int mode);
void craftBagChanged();
void lceJoinSay(const char* why);
extern bool g_craftOpen, g_furnaceOpen, g_chestOpen;

static ItemInstance& carried() {
    static ItemInstance it;
    static bool made = false;
    if (!made) { made = true; it.setNull(); }
    return it;
}

bool netUiWelcomes() { return g_worldBuilt && g_dimension == DIM_OVERWORLD && !tutorial::active() && !netUiBusy(); }
bool netUiBusy() {
    if (!g_lce.menu || g_lce.menu->screen != SCREEN_GAME) return false;
    return gameProgressScreenUp() || gameSettling() || g_dimHopTarget != DIM_NO_HOP;
}
void netUiToast(const char* msg) { if (g_worldBuilt && msg[0]) hudChatMessage(msg); }
void netUiJoining() {}
bool netUiEnter(int mode) { carried().setNull(); return gameGuestEnter(*g_lce.menu, mode); }
void netUiLeave(const char* why) {
    MenuState& s = *g_lce.menu;
    if (s.screen == SCREEN_GAME) {
        quitToMenuNoSave(s);
        if (!why[0]) return;
        lceGoTo(g_lce, LCE_JOIN);
    }
    lceJoinSay(why);
}
void netUiRespawn(LocalPlayer*) { playerRespawn(); }
ItemInstance& netUiCarried() { return carried(); }
void netUiBagChanged() { if (g_craftOpen) craftBagChanged(); }
void netUiBoxChanged() {}

// The other console already knows that the screen before is gone.
bool g_netQuiet = false;
void netUiOpenBox(Container* c, FurnaceTileEntity* f) {
    g_netQuiet = true;
    closeGameScreens();
    g_netQuiet = false;
    if (f) guiOpenFurnace(f);
    else if (c) guiOpenContainer(c);
    else guiOpenCrafting(0, -1, 0);
}
void netUiShutBox() {
    g_netQuiet = true;
    if (g_chestOpen || g_furnaceOpen) closeGameScreens();
    g_netQuiet = false;
}
