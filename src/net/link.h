#pragma once
// Two consoles on the same Wi-Fi: finding each other, and a line between them that loses nothing.
#include <netinet/in.h>
#include <vector>

enum LinkWifi { LINK_OFF, LINK_CONNECTING, LINK_UP, LINK_FAILED };
LinkWifi linkWifi();
void linkWifiStart();
void linkWifiStop();

// What each console does in its own way.
bool wifiStart();                           // false when it cannot work at all
int  wifiState();                           // 0 still trying, 1 connected, -1 no way
void wifiStop();
sockaddr_in wifiEveryone(int port);         // all the consoles on this network
int  wifiSocket(int port);                  // UDP, never waits; -1 when it fails
void wifiClose(int sock);

struct LinkGame { unsigned int ip; unsigned short port; unsigned char mode, full; char world[28], host[12]; unsigned int seen; };
extern std::vector<LinkGame> g_linkGames;   // what the search has found, freshest data
extern LinkGame g_linkMine;                 // what this console answers while it hosts

enum LinkRole { ROLE_NONE, ROLE_HOST, ROLE_SEARCH, ROLE_GUEST };
extern LinkRole g_linkRole;
void linkRole(LinkRole r);
void linkJoin(const LinkGame& g);           // ROLE_GUEST towards that game
bool linkAlive();                           // someone at the other end
unsigned int linkSession();                 // 0 when alone
bool linkRefused();                         // the game is full or of another version
void linkHangUp();

void linkPump();                            // receives; once a frame
void linkFlush();                           // sends what is waiting; once a frame, after the game's own work

// Everything arrives, in order.
void linkSend(int type, const void* data, int len);
void linkSend(int type, const std::vector<unsigned char>& v);
int  linkBacklog();                         // bytes that have not left yet
bool linkNext(int* type, const unsigned char** data, int* len);
// May be lost; only the newest counts.
void linkSendLoose(int type, const std::vector<unsigned char>& v);
extern void (*g_linkLoose)(int type, const unsigned char* data, int len);

const char* linkOwnName();
extern int g_linkResent, g_linkLostIn;
