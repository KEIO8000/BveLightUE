// The title bar of the game window: which output is on screen, the state of the shadows, of HDR and of the
// Unreal Engine application, and the keys that switch them (DeviceProxy::beginNextFrame calls updateTitle).
#include "title.h"
#include "uelink.h"

#include <algorithm>

using namespace bl;

// The Unreal Engine application's part of the title bar (updateTitle's `ue`); shown: its picture is on screen.
int ueTitleCode(const bl::UeLink* ue, bool shown) {
    if (!ue) return 0;
    using S = bl::UeLink::Status;
    const S s = ue->status();
    if (s == S::VersionMismatch) return 3;
    if (s == S::WrongAdapter) return 8;
    if (shown) return 2;
    switch (s) {
    case S::Starting: return 1;
    case S::Unlinked: return 4;
    case S::UnlinkedDialog: return 5;
    case S::UnlinkedVcRuntime: return 6;
    case S::Stopped: return 7;
    case S::Off: break;
    }
    return 0;
}

// A key's name in the title bar, after `modifier` (e.g. L"Shift+"): "F9" for F1..F24, with `letters` "L" for a
// letter or digit, else "キー 0x<virtual-key code>"; empty for no key (0)
static std::wstring keyLabel(int k, const wchar_t* modifier, bool letters) {
    wchar_t s[40] = L"";
    if (k >= VK_F1 && k <= VK_F24) swprintf(s, 40, L"%sF%d", modifier, k - VK_F1 + 1);
    else if (letters && ((k >= 'A' && k <= 'Z') || (k >= '0' && k <= '9'))) swprintf(s, 40, L"%s%c", modifier, (wchar_t)k);
    else if (k) swprintf(s, 40, L"%sキー 0x%X", modifier, k);
    return std::wstring(s);
}

// Shows which output is on screen in the title bar of the game window, e.g.
// "BVE Trainsim 6 | BveLightUE: DX12 表示中 (F9 で切替)". The two outputs look the same by design.
void updateTitle(TitleState& ts, HWND deviceWindow, bool hasRenderer, bool renderOn, int shadow, int post, int ue, int headlight) {
    int& shown = ts.shown;
    double& lastCheck = ts.lastCheck;
    const std::wstring marker = L" | BveLightUE: ";
    if (!config().showModeInTitle) {
        // switched off while BVE runs ([Render] ShowModeInTitle): take our part out of the title once
        if (shown != -2) {
            shown = -2;
            HWND top = GetAncestor(deviceWindow, GA_ROOT);
            wchar_t cur[512];
            const int len = top ? GetWindowTextW(top, cur, 512) : 0;
            const std::wstring title(cur, cur + std::max(len, 0));
            const size_t pos = title.find(marker);
            if (pos != std::wstring::npos) SetWindowTextW(top, title.substr(0, pos).c_str());
        }
        return;
    }
    // shadow / post: 0 = unavailable, 1 = off, 2 = on
    // ue (ueTitleCode): 0 = nothing to say (no application, or switched off), 1 = starting, or linked with its picture
    // not on screen ("待機中", waiting, as before the further codes), 2 = showing, 3 = the
    // application is of another version (not started), 4 = not linked, 5 = ... with a dialog of it open,
    // 6 = ... with a dialog asking for the Visual C++ runtime, 7 = given up, 8 = given up until BVE is started
    // again (the application cannot run on BVE's graphics adapter)
    constexpr int kUeCodes = 9;
    int state = hasRenderer ? (renderOn ? 2 + shadow + post * 3 + ue * 9 : 1) : 0;
    if (state >= 2 && ue == 2) state += 9 * kUeCodes * (1 + headlight);  // headlight: blf::HeadlightState
    double now = nowSec();
    if (state == shown && now - lastCheck < 1.0) return;  // re-check once a second: the game may set its own title
    lastCheck = now;

    HWND top = GetAncestor(deviceWindow, GA_ROOT);
    if (!top) return;
    wchar_t cur[512];
    int len = GetWindowTextW(top, cur, 512);
    std::wstring title(cur, cur + std::max(len, 0));
    size_t pos = title.find(marker);
    std::wstring base = pos == std::wstring::npos ? title : title.substr(0, pos);

    int vk = config().toggleKey;
    const std::wstring key = keyLabel(vk, L"", false);
    std::wstring text = marker;
    if (state >= 2) text += L"DX12 表示中";
    else if (state == 1) text += L"元の DX9 表示中";
    else text += L"元の DX9 表示のみ (DX12 は使用不可)";
    if (state != 0 && !key.empty()) text += std::wstring(L" (") + key + L" で切替)";
    auto extra = [&](const wchar_t* name, int st, int k, const wchar_t* modifier) {
        if (state < 2 || st == 0) return;
        text += std::wstring(L" / ") + name + (st == 2 ? L" ON" : L" OFF");
        const std::wstring s = keyLabel(k, k == vk ? modifier : L"", false);
        if (!s.empty()) text += std::wstring(L" (") + s + L")";
    };
    if (state >= 2 && ue == 2) {
        text += L" / 風景: UE5";  // the application draws sky and scenery; our shadows / HDR are not in use
        // head light of the own train, e.g. "前照灯 ハイ (L / K)"
        const int hlVk = config().headlightKey, hbVk = config().highBeamKey;
        text += headlight == 0 ? L" / 前照灯 切" : headlight == 2 ? L" / 前照灯 ハイ" : L" / 前照灯";
        std::wstring keys = keyLabel(hlVk, L"", true);
        const std::wstring hb = keyLabel(hbVk, hbVk == hlVk ? L"Shift+" : L"", true);
        if (!hb.empty()) keys += (keys.empty() ? L"" : L" / ") + hb;
        if (!keys.empty()) text += L" (" + keys + L")";
    } else {
        static const wchar_t* const kUeText[kUeCodes] = {
            nullptr,
            L" / UE5 待機中",
            nullptr,
            L" / UE5 版が違います (自前の描画)",
            L" / UE5 未接続 (自前の描画)",
            L" / UE5 未接続: UE アプリが確認画面を出しています",
            L" / UE5 未接続: Visual C++ ランタイム (x64) が必要です (UE アプリの確認画面を参照)",
            L" / UE5 停止中 (自前の描画。設定を変えると再試行)",
            L" / UE5 停止中: UE アプリが BVE と同じ GPU で動けません (自前の描画。BVE の再起動で再試行)",
        };
        if (state >= 2 && kUeText[ue]) text += kUeText[ue];
        extra(L"影", shadow, config().shadowKey, L"Shift+");
        extra(L"HDR", post, config().postKey, L"Ctrl+");
    }

    std::wstring want = base + text;
    if (want != title) SetWindowTextW(top, want.c_str());
    shown = state;
}
