// Wi-Fi through the connection saved in the console's settings, and UDP between two consoles on it.
// The stream is cut into numbered pieces; each packet says which ones have arrived, and what is
// missing goes out again.
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net/link.h"
#include "platform/sys.h"

enum { PORT = 28190, VERSION = 2, PIECE = 1100, PIECES = 24, IN_MAX = 128 * 1024, SILENCE_US = 15000000 };
enum Packet { P_WHO = 1, P_HERE, P_JOIN, P_REFUSED, P_PIECE, P_LOOSE, P_ACK, P_BYE };

struct __attribute__((packed)) Head { char mark[2]; unsigned char version, type; unsigned int session; unsigned short ack; unsigned int also; };
struct Piece { unsigned int sentAt; unsigned short len; bool held, got; unsigned char tries; unsigned char data[PIECE]; };
struct Line { Piece out[PIECES], in[PIECES]; };

std::vector<LinkGame> g_linkGames;
LinkGame g_linkMine;
LinkRole g_linkRole = ROLE_NONE;
void (*g_linkLoose)(int, const unsigned char*, int) = 0;
int g_linkResent, g_linkLostIn;

static LinkWifi s_wifi = LINK_OFF;
static unsigned int s_calledAt, s_heardAt, s_ackAt;
static int s_sock = -1;
static sockaddr_in s_peer;
static unsigned int s_session;
static bool s_alive, s_refused, s_ackOwed;
static Line* s_line;
static unsigned short s_outBase, s_outNext, s_inNext;
static std::vector<unsigned char> s_out, s_in;
static size_t s_outAt, s_inAt;

LinkWifi linkWifi() { return s_wifi; }
bool linkAlive() { return s_alive; }
unsigned int linkSession() { return s_alive ? s_session : 0; }
bool linkRefused() { return s_refused; }

// ---- the network

void linkWifiStart() {
    if (s_wifi == LINK_UP || s_wifi == LINK_CONNECTING) return;
    if (!wifiStart()) { s_wifi = LINK_FAILED; return; }
    s_wifi = LINK_CONNECTING;
}

void linkWifiStop() {
    linkRole(ROLE_NONE);
    if (s_sock >= 0) { wifiClose(s_sock); s_sock = -1; }
    if (s_wifi != LINK_OFF) wifiStop();
    s_wifi = LINK_OFF;
}

static void watchWifi() {
    if (s_wifi == LINK_OFF || s_wifi == LINK_FAILED) return;
    const int st = wifiState();
    if (s_wifi == LINK_CONNECTING) {
        if (st > 0) { s_sock = wifiSocket(PORT); s_wifi = s_sock < 0 ? LINK_FAILED : LINK_UP; }
        else if (st < 0) s_wifi = LINK_FAILED;
    } else if (st <= 0) {
        linkHangUp();
        wifiClose(s_sock);
        s_sock = -1;
        s_wifi = LINK_FAILED;
    }
}

static sockaddr_in everyone() { return wifiEveryone(PORT); }

static void put(const sockaddr_in& to, int type, unsigned int session, const void* data, int len) {
    static unsigned char buf[1460];
    if (s_sock < 0 || len > (int)(sizeof buf - sizeof(Head))) return;
    Head h = { { 'O', 'G' }, VERSION, (unsigned char)type, session, s_inNext, 0 };
    if (s_line) for (int i = 0; i < PIECES - 1; i++) if (s_line->in[(unsigned short)(s_inNext + 1 + i) % PIECES].got) h.also |= 1u << i;
    memcpy(buf, &h, sizeof h);
    if (len) memcpy(buf + sizeof h, data, len);
    sendto(s_sock, buf, sizeof h + len, 0, (const sockaddr*)&to, sizeof to);
    if (type == P_PIECE || type == P_LOOSE || type == P_ACK) { s_ackOwed = false; s_ackAt = sysTimeUs(); }
}

// ---- the line

static void lineStart(const sockaddr_in& peer, unsigned int session) {
    if (!s_line) s_line = (Line*)malloc(sizeof(Line));
    if (!s_line) return;
    memset(s_line, 0, sizeof *s_line);
    s_peer = peer; s_session = session;
    s_outBase = s_outNext = s_inNext = 0;
    s_out.clear(); s_in.clear(); s_outAt = s_inAt = 0;
    s_ackOwed = true; s_refused = false;
    s_heardAt = sysTimeUs();
}

static void lineEnd() {
    s_alive = false;
    free(s_line); s_line = 0;
    std::vector<unsigned char>().swap(s_out);
    std::vector<unsigned char>().swap(s_in);
    s_outAt = s_inAt = 0;
    s_session = 0;
}

void linkHangUp() {
    if (s_line) for (int i = 0; i < 3; i++) put(s_peer, P_BYE, s_session, 0, 0);
    lineEnd();
}

void linkRole(LinkRole r) {
    if (r == g_linkRole) return;
    linkHangUp();
    g_linkRole = r;
    s_refused = false;
    s_calledAt = sysTimeUs() - 5000000;
    if (r == ROLE_SEARCH) g_linkGames.clear();
}

void linkJoin(const LinkGame& g) {
    linkRole(ROLE_GUEST);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = g.port;
    a.sin_addr.s_addr = g.ip;
    lineStart(a, (unsigned int)sysTimeUs() * 2654435761u | 1);
}

void linkSend(int type, const void* data, int len) {
    if (!s_line) return;
    const unsigned char h[4] = { (unsigned char)type, (unsigned char)len, (unsigned char)(len >> 8), (unsigned char)(len >> 16) };
    s_out.insert(s_out.end(), h, h + 4);
    s_out.insert(s_out.end(), (const unsigned char*)data, (const unsigned char*)data + len);
}
void linkSend(int type, const std::vector<unsigned char>& v) { linkSend(type, v.data(), v.size()); }
int linkBacklog() { return s_line ? (int)(s_out.size() - s_outAt) + (unsigned short)(s_outNext - s_outBase) * PIECE : 0; }

void linkSendLoose(int type, const std::vector<unsigned char>& v) {
    static unsigned char b[1400];
    if (!s_alive || v.size() >= sizeof b) return;
    b[0] = (unsigned char)type;
    memcpy(b + 1, v.data(), v.size());
    put(s_peer, P_LOOSE, s_session, b, v.size() + 1);
}

static void sendPiece(unsigned short n) {
    Piece& p = s_line->out[n % PIECES];
    unsigned char b[PIECE + 2];
    b[0] = (unsigned char)n; b[1] = (unsigned char)(n >> 8);
    memcpy(b + 2, p.data, p.len);
    p.sentAt = sysTimeUs();
    if (p.tries < 255) p.tries++;
    put(s_peer, P_PIECE, s_session, b, p.len + 2);
}

bool linkNext(int* type, const unsigned char** data, int* len) {
    if (s_in.size() - s_inAt < 4) return false;
    const unsigned char* h = &s_in[s_inAt];
    const int n = h[1] | h[2] << 8 | h[3] << 16;
    if (n > IN_MAX - 4096) { linkHangUp(); return false; }
    if ((int)(s_in.size() - s_inAt) < 4 + n) return false;
    *type = h[0]; *data = h + 4; *len = n;
    s_inAt += 4 + n;
    return true;
}

static void takeIn() {
    if (s_inAt > 16384 || s_inAt == s_in.size()) { s_in.erase(s_in.begin(), s_in.begin() + s_inAt); s_inAt = 0; }
    while (s_in.size() < IN_MAX) {
        Piece& p = s_line->in[s_inNext % PIECES];
        if (!p.got) break;
        s_in.insert(s_in.end(), p.data, p.data + p.len);
        p.got = false;
        s_inNext++;
    }
}

static void acked(unsigned short upTo, unsigned int also) {
    if ((unsigned short)(upTo - s_outBase) > (unsigned short)(s_outNext - s_outBase)) return;
    while (s_outBase != upTo) s_line->out[s_outBase++ % PIECES].held = false;
    int newest = -1;
    for (int i = 0; i < PIECES - 1; i++) {
        const unsigned short n = upTo + 1 + i;
        if (!(also >> i & 1) || (unsigned short)(n - s_outBase) >= (unsigned short)(s_outNext - s_outBase)) continue;
        s_line->out[n % PIECES].held = false;
        newest = i;
    }
    // What came later has arrived: these were lost.
    const unsigned int now = sysTimeUs();
    for (int i = -1; i < newest - 2; i++) {
        const unsigned short n = upTo + 1 + i;
        Piece& p = s_line->out[n % PIECES];
        if (p.held && now - p.sentAt > 45000) { g_linkResent++; sendPiece(n); }
    }
}

static void hereIam(const sockaddr_in& to) {
    unsigned char b[2 + 28 + 12];
    b[0] = g_linkMine.mode; b[1] = s_alive || g_linkMine.full;
    memcpy(b + 2, g_linkMine.world, 28);
    memcpy(b + 30, g_linkMine.host, 12);
    put(to, P_HERE, 0, b, sizeof b);
}

static void packet(const sockaddr_in& from, const unsigned char* b, int n) {
    Head h;
    if (n < (int)sizeof h) return;
    memcpy(&h, b, sizeof h);
    if (h.mark[0] != 'O' || h.mark[1] != 'G') return;
    b += sizeof h; n -= sizeof h;
    if (h.type == P_JOIN && g_linkRole == ROLE_HOST) {
        if (s_line && h.session == s_session) { s_ackOwed = true; return; }
        // The same console again: it was switched off or lost the network, and starts over.
        if (h.version != VERSION || (g_linkMine.full && !s_line) || (s_line && from.sin_addr.s_addr != s_peer.sin_addr.s_addr)) { put(from, P_REFUSED, h.session, 0, 0); return; }
        lineStart(from, h.session);
        s_alive = s_line != 0;
        return;
    }
    if (h.version != VERSION) return;
    if (h.type == P_WHO && g_linkRole == ROLE_HOST) { hereIam(from); return; }
    if (h.type == P_HERE && g_linkRole == ROLE_SEARCH && n >= 42) {
        LinkGame g = { (unsigned int)from.sin_addr.s_addr, from.sin_port, b[0], b[1], "", "", sysTimeUs() };
        memcpy(g.world, b + 2, 27); memcpy(g.host, b + 30, 11);
        for (LinkGame& o : g_linkGames) if (o.ip == g.ip && o.port == g.port) { o = g; return; }
        if (g_linkGames.size() < 8) g_linkGames.push_back(g);
        return;
    }
    if (!s_line || h.session != s_session || from.sin_addr.s_addr != s_peer.sin_addr.s_addr) return;
    if (h.type == P_REFUSED) { s_refused = !s_alive; return; }
    if (h.type == P_BYE) { lineEnd(); return; }
    s_alive = true;
    s_heardAt = sysTimeUs();
    if (h.type == P_PIECE && n > 2 && n - 2 <= PIECE) {
        s_ackOwed = true;
        const unsigned short k = b[0] | b[1] << 8;
        Piece& p = s_line->in[k % PIECES];
        if ((unsigned short)(k - s_inNext) < PIECES && !p.got) { p.got = true; p.len = n - 2; memcpy(p.data, b + 2, p.len); }
        else g_linkLostIn++;
    }
    acked(h.ack, h.also);
    if (h.type == P_LOOSE && n > 1 && g_linkLoose) g_linkLoose(b[0], b + 1, n - 1);
}

void linkPump() {
    watchWifi();
    if (s_wifi != LINK_UP || g_linkRole == ROLE_NONE) return;
    static unsigned char buf[1500];
    for (int i = 0; i < 40 && s_sock >= 0; i++) {
        sockaddr_in from;
        socklen_t fl = sizeof from;
        const int n = recvfrom(s_sock, buf, sizeof buf, 0, (sockaddr*)&from, &fl);
        if (n <= 0) break;
        packet(from, buf, n);
    }
    const unsigned int now = sysTimeUs();
    if (s_line) {
        takeIn();
        if (now - s_heardAt > SILENCE_US) linkHangUp();
    }
    if (g_linkRole == ROLE_SEARCH) {
        for (size_t i = 0; i < g_linkGames.size(); ) if (now - g_linkGames[i].seen > 6000000) g_linkGames.erase(g_linkGames.begin() + i); else i++;
        if (now - s_calledAt > 700000) { s_calledAt = now; put(everyone(), P_WHO, 0, 0, 0); }
    } else if (g_linkRole == ROLE_HOST && now - s_calledAt > 1500000) { s_calledAt = now; hereIam(everyone()); }
    else if (g_linkRole == ROLE_GUEST && s_line && !s_alive && now - s_calledAt > 300000) { s_calledAt = now; put(s_peer, P_JOIN, s_session, 0, 0); }
}

void linkFlush() {
    if (!s_line || !s_alive || s_sock < 0) return;
    const unsigned int now = sysTimeUs();
    int budget = 6;
    for (unsigned short n = s_outBase; n != s_outNext && budget; n++) {
        Piece& p = s_line->out[n % PIECES];
        const unsigned int patience = 160000u * (p.tries > 3 ? 4 : p.tries);
        if (p.held && now - p.sentAt > patience) { g_linkResent++; sendPiece(n); budget--; }
    }
    while (budget && s_outAt < s_out.size() && (unsigned short)(s_outNext - s_outBase) < PIECES - 1) {
        Piece& p = s_line->out[s_outNext % PIECES];
        p.len = s_out.size() - s_outAt > PIECE ? PIECE : (unsigned short)(s_out.size() - s_outAt);
        memcpy(p.data, &s_out[s_outAt], p.len);
        p.held = true; p.tries = 0;
        s_outAt += p.len;
        sendPiece(s_outNext++);
        budget--;
    }
    if (s_outAt == s_out.size()) { s_out.clear(); s_outAt = 0; }
    else if (s_outAt > 16384) { s_out.erase(s_out.begin(), s_out.begin() + s_outAt); s_outAt = 0; }
    if (s_ackOwed || now - s_ackAt > 1000000) put(s_peer, P_ACK, s_session, 0, 0);
}
