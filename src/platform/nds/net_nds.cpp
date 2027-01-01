// The DSi's side of playing together: its Wi-Fi, through the connection saved in the console's
// settings, and what the network asks of its screens.
#include "platform/nds/nds_game.h"
#include <dswifi9.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#include "net/link.h"
#include "platform/sys.h"
#include "world/item/item_instance.h"

static bool s_init;
static unsigned int s_from;

bool wifiStart() {
    if (!s_init) s_init = Wifi_InitDefault(INIT_ONLY);
    if (!s_init) return false;
    Wifi_AutoConnect();
    s_from = sysTimeUs();
    return true;
}
int wifiState() {
    const int st = Wifi_AssocStatus();
    if (st == ASSOCSTATUS_ASSOCIATED) return 1;
    const unsigned int waited = sysTimeUs() - s_from;
    return (st == ASSOCSTATUS_CANNOTCONNECT && waited > 2000000) || waited > 40000000 ? -1 : 0;
}
void wifiStop() { if (s_init) Wifi_DisconnectAP(); }

sockaddr_in wifiEveryone(int port) {
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    in_addr gate, mask, d1, d2;
    const in_addr own = Wifi_GetIPInfo(&gate, &mask, &d1, &d2);
#if defined(NDS_FAKE_TWL)
    a.sin_addr = own; a.sin_addr = gate;    // each emulator is on a network of its own: the PC passes things on
#else
    a.sin_addr.s_addr = own.s_addr | ~mask.s_addr;
#endif
    return a;
}

int wifiSocket(int port) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in me = {};
    me.sin_family = AF_INET;
    me.sin_port = htons(port);
    int on = 1;
    if (s < 0) return -1;
    if (bind(s, (sockaddr*)&me, sizeof me) != 0) { closesocket(s); return -1; }
    ioctl(s, FIONBIO, &on);
    return s;
}
void wifiClose(int s) { if (s >= 0) closesocket(s); }

const char* linkOwnName() {
    static char name[12];
    int n = 0;
    for (int i = 0; i < 10 && i < PersonalData->nameLen; i++) {
        const int c = PersonalData->name[i];
        if (c >= 32 && c < 127) name[n++] = (char)c;
    }
    name[n] = 0;
    return n ? name : "Friend";
}

// ---- the screens

ItemInstance& ndsUiCarried();
void ndsUiBagChanged();

bool netUiWelcomes() { return true; }
bool netUiBusy() { return false; }
void netUiToast(const char* msg) { ndsUiToast(msg); }
void netUiJoining() { ndsUiShow(NS_LOADING); ndsUiProgress(0, "Joining game"); }
bool netUiEnter(int mode) { g_ndsNew.mode = mode; return ndsEnterAsGuest(); }
void netUiLeave(const char* why) { ndsLeaveAsGuest(why); }
void netUiRespawn(LocalPlayer* p) { ndsRespawn(p); }
ItemInstance& netUiCarried() { return ndsUiCarried(); }
void netUiBagChanged() { ndsUiBagChanged(); }
void netUiBoxChanged() { ndsUiDirty(); }
void netUiOpenBox(Container* c, FurnaceTileEntity* f) { ndsUiOpenContainer(c, f); }
void netUiShutBox() { if (g_ndsScreen == NS_CONTAINER) ndsUiShow(NS_GAME); }
