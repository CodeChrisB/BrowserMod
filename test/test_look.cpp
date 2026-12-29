// The filter on the screen: grey inside the viewfinder's hole, untouched around it, clicks go through, it follows the window. Shows a small
// orange window in the corner of a side screen for about 3 seconds.
//   cl /nologo /std:c++20 /EHsc test_look.cpp user32.lib gdi32.lib d3d11.lib dwmapi.lib mmdevapi.lib ole32.lib windowsapp.lib && test_look
#include "../plugin/camera.h"
#include <cstdio>
static int bad;
static void check(const char* n, bool ok, const char* more = "") { printf("%s %s  %s\n", ok ? "ok  " : "FAIL", n, more); bad += !ok; }
static void wait(DWORD ms) { for (ULONGLONG e = GetTickCount64() + ms; GetTickCount64() < e; Sleep(5)) for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m); }
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM l) { if (m == WM_TIMER) { static int k; SetPixel(GetDC(w), 1, 1, k++ & 1 ? 0xFFFFFF : 0); return 0; } return DefWindowProcW(w, m, a, l); }
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c{}; c.lpfnWndProc = proc; c.lpszClassName = L"test_look"; c.hbrBackground = CreateSolidBrush(RGB(200, 100, 40)); RegisterClassW(&c);
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN) + 40, y = 60;
    HWND w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP, x, y, 640, 360, nullptr, nullptr, nullptr, nullptr); ShowWindow(w, SW_SHOWNOACTIVATE); SetTimer(w, 1, 15, nullptr);
    auto at = [&](int px, int py) { HDC d = GetDC(nullptr); COLORREF k = GetPixel(d, x + px, y + py); ReleaseDC(nullptr, d); return k; };
    auto grey = [](COLORREF k) { return abs(GetRValue(k) - GetGValue(k)) < 4 && abs(GetGValue(k) - GetBValue(k)) < 4; };
    auto orange = [](COLORREF k) { return abs(GetRValue(k) - 200) < 5 && abs(GetGValue(k) - 100) < 5 && abs(GetBValue(k) - 40) < 5; };
    char b[120]; wait(300); check("before", orange(at(320, 180)));
    Look look; g_look = 6; look.start(w, [](const char* s) { printf("log %s\n", s); }); wait(700);
    sprintf_s(b, "%06lX %06lX", at(320, 180), at(100, 180));
    check("upright: grey in the hole only", grey(at(320, 180)) && grey(at(235, 180)) && orange(at(200, 180)) && orange(at(440, 180)) && orange(at(320, 8)) && orange(at(320, 352)), b);
    check("clicks go to the game", WindowFromPoint({x + 320, y + 180}) == w); check("not taken for the game", game_window(nullptr) == w);
    look.part = CAM_WIDE; wait(400); check("sideways", grey(at(110, 180)) && grey(at(530, 180)) && orange(at(80, 180)) && orange(at(320, 40)));
    x += 100; SetWindowPos(w, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); wait(400); check("follows the window", grey(at(530, 180)) && grey(at(110, 180)) && orange(at(560, 180)) && orange(at(80, 180)));
    for (int i = 1; i < LOOKS; i++) { g_look = i; wait(150); COLORREF m = at(320, 180), e = at(112, 60); printf("     filter %d: middle %d %d %d, corner %d %d %d\n", i, GetRValue(m), GetGValue(m), GetBValue(m), GetRValue(e), GetGValue(e), GetBValue(e)); }
    ULONGLONG t = GetTickCount64(); look.stop(); sprintf_s(b, "%llu ms", GetTickCount64() - t); wait(200); check("gone afterwards", orange(at(320, 180)), b);
    printf(bad ? "FAILED\n" : "all ok\n"); return bad;
}
