// The worlds open nearby on the same Wi-Fi.
#include "client/gui/screens/lce/lce_screen.h"

#if defined(NET_PLAY)
#include "client/gui/screens/lce/lce_theme.h"
#include "client/gui/screens/lce/lce_widgets.h"
#include "client/gui/screens/menu.h"
#include "net/net.h"
#include "platform/input.h"

#include <cstdio>

namespace {

const float FRAME_W = LCE_JOIN_W + 2.0f * LCE_JOIN_PAD;
const float FRAME_X = (LCE_SCREEN_W - FRAME_W) * 0.5f;
const float PANE_X  = FRAME_X + LCE_JOIN_PAD;

char s_why[64] = "";

class JoinScreen : public LceScreen {
public:
    void renderContent(LceState& s);
    void handleInput(LceState& s, unsigned int pressed, unsigned int held);
};

void JoinScreen::renderContent(LceState& s) {
    lceLogo();
    lcePanel(FRAME_X, LCE_JOIN_FRAME_Y, FRAME_W, LCE_JOIN_FRAME_H);
    const float y = LCE_JOIN_LIST_Y, cx = PANE_X + LCE_JOIN_W * 0.5f;
    lcePanelRecess(PANE_X, y, LCE_JOIN_W, LCE_JOIN_LIST_H, LCE_JOIN_WELL_FOCUS);
    lceTextFlatCentered(cx, y + LCE_JOIN_HDR_TY, "Join Game", LCE_JOIN_HDR_COL, LCE_TEXT_1);

    const int count = netJoining() ? 0 : netGames();
    if (!count) {
        lceTextFlatCentered(cx, y + LCE_JOIN_LIST_H * 0.5f - 10.0f, netJoining() ? "Joining..." : netStatus(), LCE_JOIN_HDR_COL, LCE_TEXT_1);
        if (!netJoining())
            lceTextWrapped(PANE_X + 12.0f, y + LCE_JOIN_LIST_H * 0.5f + 8.0f, LCE_JOIN_W - 24.0f, 10.0f,
                           "Your friend opens a world, then picks Open to Friends in its pause menu.", LCE_JOIN_HDR_COL, true, false);
    }
    for (int i = 0; i < LCE_JOIN_ROWS && s.joinScroll + i < count; i++) {
        char who[64], line[96];
        const char* world = netGameName(s.joinScroll + i, who);
        std::snprintf(line, sizeof line, "%s (%s)", world, who);
        lceRow(PANE_X + LCE_JOIN_ROW_DX, y + LCE_JOIN_HDR_H + i * LCE_ROW_STEP, line, s.joinSel == s.joinScroll + i, true);
    }

    if (s_why[0]) {
        static const char* const kOk[1] = { "OK" };
        lceMessageBox("Join Game", s_why, kOk, 1, 0);
    }
    lceTooltips(s_why[0] || count ? "Select" : 0, s_why[0] ? 0 : netJoining() ? "Cancel" : "Back", 0, 0, 0, 0, 0, 0, 0, s.padHeld);
}

void JoinScreen::handleInput(LceState& s, unsigned int pressed, unsigned int) {
    if (s_why[0]) {
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) s_why[0] = 0;
        return;
    }
    if (pressed & BTN_CIRCLE) {
        const bool joining = netJoining();
        netStop();
        if (joining) netSearch();
        else lceGoBack(s);
        return;
    }
    if (netJoining()) return;
    const int count = netGames();
    if (s.joinSel >= count) s.joinSel = s.joinScroll = 0;
    if (!count) return;
    lceListCursor(pressed, count, LCE_JOIN_ROWS, &s.joinSel, &s.joinScroll, &s.startFlash, s.timeSec);
    if (pressed & BTN_CROSS) netJoin(s.joinSel);
}

JoinScreen s_screen;

}

LceScreen& lceJoinScreen() { return s_screen; }

// Looking again, and why the last try ended.
void lceJoinSay(const char* why) {
    std::snprintf(s_why, sizeof s_why, "%s", why);
    if (why[0]) netSearch();
}
#endif
