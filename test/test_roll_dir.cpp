// Self-check of roll_dir.h in an empty folder:  cl /std:c++20 /EHsc test_roll_dir.cpp && test_roll_dir <empty folder>
#include "../plugin/roll_dir.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int wmain(int, wchar_t** v) {
    fs::path d = fs::absolute(v[1]);
    auto set = [](const wchar_t* n, const std::wstring& s) { SetEnvironmentVariableW(n, s.empty() ? nullptr : s.c_str()); };
    auto photo = [](const fs::path& data) { fs::create_directories(data / "7952987A/storage"); std::ofstream(data / "7952987A/storage/GA811_1") << "x"; };
    for (auto n : {L"LARP_DATA_DIR", L"DARNER_DATA_DIR", L"DARNER_HOME", L"VICTORY_DATA_DIR", L"HUSTLER_AMD_HOME", L"T"}) set(n, L"");
    set(L"APPDATA", d / "r"); set(L"LOCALAPPDATA", d / "l");
    CHECK(roll_dir(L"T").empty());
    fs::create_directories(d / "l/larp/data/7952987A/storage"); CHECK(roll_dir(L"T").empty());         // a runner without photos
    photo(d / "l/darner/data"); CHECK(roll_dir(L"T") == (d / "l").wstring() + L"\\darner\\data");
    photo(d / "r/app.skuza.vodka/data"); CHECK(roll_dir(L"T") == (d / "r").wstring() + L"\\app.skuza.vodka\\data");
    photo(d / "l/test/data"); CHECK(roll_dir(L"T") == (d / "l").wstring() + L"\\test\\data");           // named like this .exe: test_roll_dir.exe
    set(L"LARP_DATA_DIR", d / "nowhere"); CHECK(roll_dir(L"T") == (d / "l").wstring() + L"\\test\\data");
    photo(d / "portable"); set(L"LARP_DATA_DIR", d / "portable"); CHECK(roll_dir(L"T") == (d / "portable").wstring());  // VODKA with its own data folder
    set(L"LARP_DATA_DIR", L""); photo(d / "h/data"); set(L"DARNER_HOME", d / "h"); CHECK(roll_dir(L"T") == (d / "h").wstring() + L"\\data");
    set(L"T", L"x"); CHECK(roll_dir(L"T") == L"x");
    puts("ok"); return 0;
}
