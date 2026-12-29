// Self-check of camera.h: crop and echo subtraction (no game, no sound card).
//   cl /std:c++20 /O2 /EHsc test_camera.cpp d3d11.lib dwmapi.lib mmdevapi.lib windowsapp.lib user32.lib && test_camera
#include "../plugin/camera.h"
#include <cstdio>
#include <cmath>
#include <random>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main() {
    RECT s = cam_source({0, 0, 1920, 1080}, true); CHECK(s.left == 420 && s.right == 1500 && s.top == 0 && s.bottom == 1080);
    RECT d = cam_fit(s); CHECK(d.left == 280 && d.right == 1000 && d.top == 0 && d.bottom == 720);
    s = cam_source({8, 31, 1288, 751}, false); d = cam_fit(s); CHECK(s.left == 8 && d.left == 0 && d.right == 1280 && d.bottom == 720);
    d = cam_fit({0, 0, 3440, 1440}); CHECK(d.left == 0 && d.right == 1280 && d.bottom - d.top == 536);
    s = cam_source({0, 0, 1920, 1080}, CAM_TALL); d = cam_fit(s, CAM_H, CAM_W); CHECK(s.left == 686 && s.right == 1233 && s.top == 54 && s.bottom == 1026 && d.left <= 1 && d.right >= 719 && d.top <= 1 && d.bottom >= 1279);
    s = cam_source({0, 0, 1920, 1080}, CAM_WIDE); d = cam_fit(s); CHECK(s.left == 288 && s.right == 1632 && s.top == 162 && s.bottom == 918 && d.left == 0 && d.right == 1280 && d.bottom == 720);

    std::mt19937 g(1); std::normal_distribution<float> game(0, 0.1f), voice(0, 0.03f);
    for (int lag = -4; lag <= 3; lag++) {  // the voice is `lag` packets away from where the timestamps say; -4 = not in the mix
        EchoCut c; std::vector<Packet> v(400), m(400);
        for (int i = 0; i < 400; i++) for (int j = 0; j < SND_N * 2; j++) { v[i].s[j] = i >= 100 ? voice(g) : 0; m[i].s[j] = game(g); }
        std::vector<Packet> clean = m;
        if (lag > -4) for (int i = 4; i < 396; i++) for (int j = 0; j < SND_N * 2; j++) m[i].s[j] += v[i + lag].s[j];
        for (int i = 0; i < 400; i++) c.ref[i] = v[i];
        int muted = 0;
        for (int i = 4; i < 396; i++) {
            Packet o = c.cut(i, m[i]); double err = 0;
            for (int j = 0; j < SND_N * 2; j++) err += fabs(o.s[j] - clean[i].s[j]);
            if (EchoCut::silent(o)) { muted++; continue; }
            CHECK(err / (SND_N * 2) < 1e-6);  // exact game sound, no trace of the voice
        }
        printf("lag %+d: %d of 296 voice packets muted while finding out\n", lag, muted); CHECK(muted < 40);
    }
    EchoCut c; Packet p{}; p.s[0] = 1; CHECK(EchoCut::silent(c.cut(5, p)));  // pages' sound unknown -> silence
    printf("all ok\n"); return 0;
}
