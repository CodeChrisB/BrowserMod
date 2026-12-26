// Self-check for the plugin's text helpers: cl /nologo /utf-8 /std:c++20 /EHsc /I..\plugin\sdk_include test_strings.cpp
#include "../plugin/browser.cpp"
#include <assert.h>
#include <stdio.h>
int main() {
    assert(js_str(L"ab 1") == L"'ab 1'");
    assert(js_str(L"a'\\\nä") == L"'a\\u0027\\u005c\\u000a\\u00e4'");
    assert(json_str(L"\"x\\\"y\\\\z\\n\\u00e4\"") == L"x\"y\\z\nä");
    assert(json_str(L"null").empty());
    puts("ok");
}
