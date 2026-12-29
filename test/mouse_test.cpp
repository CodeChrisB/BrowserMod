// Does Mouse::hold hide the movement and one key, and only that, from the .exe it runs in? Moves the real cursor by 3 px and back, presses F23 and F24.
//   cl /nologo /std:c++20 /EHsc mouse_test.cpp user32.lib && mouse_test.exe
#include "../plugin/mouse.h"
#include <cstdio>
#include <initializer_list>
static int moved, wheel, raw[2], msgs[2];
static void take(RAWINPUT* r) { if (r->header.dwType == RIM_TYPEKEYBOARD && !(r->data.keyboard.Flags & RI_KEY_BREAK)) { int k = r->data.keyboard.VKey - VK_F23; if (k == 0 || k == 1) raw[k]++; } if (r->header.dwType == RIM_TYPEMOUSE && !r->header.hDevice) { /* no device = from SendInput, not the user's hand */ moved += abs(r->data.mouse.lLastX); if (r->data.mouse.usButtonFlags & RI_MOUSE_WHEEL) wheel++; } }
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM l) {
    if (m == WM_INPUT) { alignas(8) BYTE b[256]; UINT n = sizeof b; if (GetRawInputData((HRAWINPUT)l, RID_INPUT, b, &n, sizeof(RAWINPUTHEADER)) != (UINT)-1) take((RAWINPUT*)b); }
    if (m == WM_KEYDOWN && (a == VK_F23 || a == VK_F24)) msgs[a - VK_F23]++;
    return DefWindowProcW(w, m, a, l);
}
static void round_(bool buffer) {
    moved = wheel = 0;
    for (int i = 0; i < 4; i++) { INPUT in{INPUT_MOUSE}; in.mi.dx = i % 2 ? -3 : 3; in.mi.dwFlags = MOUSEEVENTF_MOVE; SendInput(1, &in, sizeof in); }
    Sleep(150);
    if (buffer) { alignas(8) static BYTE b[8192]; UINT n = sizeof b, c = GetRawInputBuffer((RAWINPUT*)b, &n, sizeof(RAWINPUTHEADER)); auto* r = (RAWINPUT*)b; if (c != (UINT)-1) for (UINT i = 0; i < c; i++, r = (RAWINPUT*)(((ULONG_PTR)r + r->header.dwSize + 7) & ~(ULONG_PTR)7)) take(r); }
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}
int main() {
    WNDCLASSW c{}; c.lpfnWndProc = proc; c.lpszClassName = L"mouse_test"; RegisterClassW(&c);
    HWND w = CreateWindowW(c.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    RAWINPUTDEVICE d[]{{1, 2, RIDEV_INPUTSINK, w}, {1, 6, RIDEV_INPUTSINK, w}}; RegisterRawInputDevices(d, 2, sizeof *d);
    Mouse m; int bad = 0;
    for (int buffer = 0; buffer < 2; buffer++) for (int step = 0; step < 3; step++) {
        m.hold(step == 1, true); round_(buffer);
        bool ok = step == 1 ? moved == 0 : moved > 0; bad += !ok;
        printf("%s %s, %s: moved %d\n", ok ? "ok  " : "FAIL", buffer ? "buffer" : "data", step == 1 ? "held" : "free", moved);
    }
    for (int percent : {200, 50}) {  // 4 moves of 3 px
        m.hold(true, false); Mouse::scale = percent; round_(false); int a = moved; Mouse::scale = 100; round_(false); m.hold(false, false);
        bool ok = moved && abs(a * 100 - moved * percent) <= 300; bad += !ok; printf("%s scale %d: %d instead of %d\n", ok ? "ok  " : "FAIL", percent, a, moved);
    }
    Mouse::hidden = VK_F24;
    for (int buffer = 0; buffer < 2; buffer++) for (int step = 0; step < 4; step++) {  // 0 free, 1 held, 2 held but looking around is allowed, 3 free
        const bool held = step == 1 || step == 2; m.hold(held, step == 1);
        memset(raw, 0, sizeof raw); memset(msgs, 0, sizeof msgs); int state[2];
        for (int i = 0; i < 2; i++) {
            INPUT in{INPUT_KEYBOARD}; in.ki.wVk = (WORD)(VK_F23 + i); SendInput(1, &in, sizeof in); Sleep(30);
            state[i] = (GetAsyncKeyState(VK_F23 + i) & 0x8000) != 0;
            in.ki.dwFlags = KEYEVENTF_KEYUP; SendInput(1, &in, sizeof in); PostMessageW(w, WM_KEYDOWN, VK_F23 + i, 0);
        }
        round_(buffer);
        bool ok = state[0] && raw[0] && msgs[0] && !state[1] == held && !raw[1] == held && !msgs[1] == held && (moved == 0) == (step == 1); bad += !ok;
        printf("%s %s, step %d: other key %d %d %d, hidden key %d %d %d, moved %d\n", ok ? "ok  " : "FAIL", buffer ? "buffer" : "data", step, state[0], raw[0], msgs[0], state[1], raw[1], msgs[1], moved);
    }
    puts(bad ? "FAILED" : "all ok"); return bad;
}
