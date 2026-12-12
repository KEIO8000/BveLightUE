// The title bar of the game window (title.cpp): which output is on screen and the state of what it shows.
#pragma once
#include "common.h"

namespace bl { class UeLink; }

// What updateTitle (title.cpp) last put into the title bar of the game window: -1 = nothing yet,
// -2 = our part taken out ([Render] ShowModeInTitle = 0), else the state shown.
struct TitleState {
    int shown = -1;
    double lastCheck = -10.0;
};

// updateTitle's `ue` for the Unreal Engine application (null: none); shown: its picture is on screen
int ueTitleCode(const bl::UeLink* ue, bool shown);
// Puts BveLightUE's part into the title bar of the game window (the top window of deviceWindow), at most once a
// second unless the state changed. shadow / post: 0 = unavailable, 1 = off, 2 = on; ue: ueTitleCode;
// headlight: blf::HeadlightState
void updateTitle(TitleState& ts, HWND deviceWindow, bool hasRenderer, bool renderOn, int shadow, int post, int ue, int headlight);
