// Runs the real attach/detach/uninstall code against made-up playback devices in a scratch registry.
// Only for Wine: it writes to HKLM and to Program Files.
#include "../src/install.h"
#include "../src/shared.h"
#include <cstdio>
#include <map>
using std::wstring;
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("%s  ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); puts(""); fflush(stdout); if (!ok_) fails++; } while (0)
#define DEV L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\"
#define FX L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},"
#define MODES L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},"
#define A L"{AAAAAAAA-0000-0000-0000-000000000001}"
#define B L"{BBBBBBBB-0000-0000-0000-000000000002}"
#define OFF L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5"
typedef std::map<wstring, wstring> Reg;     // name -> type + raw data
static HKEY key(const wstring& p) { HKEY k; RegCreateKeyExW(HKEY_LOCAL_MACHINE, p.c_str(), 0, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, NULL, &k, NULL); return k; }
static Reg dump(const wstring& p) { Reg r; HKEY k = key(p); wchar_t n[300]; BYTE d[4096]; for (DWORD i = 0;; i++) { DWORD cn = 300, cd = sizeof d, t; if (RegEnumValueW(k, i, n, &cn, NULL, &t, d, &cd)) break; for (wchar_t* c = n; *c; c++) *c = towlower(*c); r[n] = std::to_wstring(t) + L":" + wstring((wchar_t*)d, cd / 2); } RegCloseKey(k); return r; }
static wstring sz(const wstring& s) { return L"1:" + s + L'\0'; }
static wstring multi(std::initializer_list<const wchar_t*> l) { wstring r = L"7:"; for (auto s : l) { r += s; r += L'\0'; } return r + L'\0'; }
static wstring low(wstring s) { for (auto& c : s) c = towlower(c); return s; }
int main() {
    CoInitialize(NULL);
    // Start from a clean slate: drop the made-up devices of an earlier run (all named {00000000-1111-2222-3333-...}).
    { HKEY k = key(DEV); wchar_t n[256]; for (DWORD i = 0, c; c = 256, RegEnumKeyExW(k, i, n, &c, NULL, NULL, NULL, NULL) == 0;) if (!wcsncmp(n, L"{00000000-1111-2222-3333-", 25) && !RegDeleteTreeW(k, n)) i = 0; else i++; RegCloseKey(k); } const wstring O = APO_CLSID_STR, mode = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}"; int n = 0;
    auto run = [&](const char* name, Reg before, const wchar_t* pos, Reg expect, bool combined = false) {
        wchar_t g[40]; swprintf(g, 40, L"{00000000-1111-2222-3333-%012d}", ++n); const wstring fx = wstring(DEV) + g + L"\\FxProperties"; HKEY k = key(fx);
        for (auto& v : before) RegSetValueExW(k, v.first.c_str(), 0, _wtoi(v.second.c_str()), (BYTE*)(v.second.c_str() + 2), (v.second.size() - 2) * 2);
        RegCloseKey(k); if (combined) { k = key(wstring(DEV) + g + L"\\Properties"); DWORD o = 1; RegSetValueExW(k, L"{b3f8fa53-0004-438e-9003-51a46e139bfc},41", 0, REG_DWORD, (BYTE*)&o, 4); RegCloseKey(k); }
        Reg orig = dump(fx); wstring e = attachDevice(g, pos); Reg got = dump(fx), want; for (auto& x : expect) want[low(x.first)] = x.second;
        // compare only the slot values; processing modes are checked separately
        Reg slots; bool modesOk = true; for (auto& x : got) if (x.first.find(L"{d04e") == 0) slots[x.first] = x.second;
        const wchar_t* S[3][3] = { { FX L"5", FX L"13", MODES L"5" }, { FX L"6", FX L"14", MODES L"6" }, { FX L"7", FX L"15", MODES L"7" } };
        for (auto& s : S) if ((got.count(s[0]) || got.count(s[1])) && !got.count(s[2])) modesOk = false;
        CHECK(e.empty() && slots == want, "%s: slots as expected", name); if (!e.empty()) printf("   %ls\n", e.c_str());
        if (slots != want) for (auto& x : slots) { printf("   got %ls =", x.first.c_str()); for (wchar_t c : x.second) putchar(c ? c : '|'); puts(""); }
        CHECK(modesOk && !got.count(OFF), "%s: processing modes set, enhancements on", name);
        e = attachDevice(g, pos); CHECK(e.empty() && dump(fx) == got, "%s: installing twice changes nothing", name);
        e = detachDevice(g); CHECK(e.empty() && dump(fx) == orig, "%s: removing restores the original exactly", name);
    };
    run("bare device", {}, L"auto", { { FX L"7", sz(O) } });
    run("bare device, mix", {}, L"mfx", { { FX L"6", sz(O) } });
    run("bluetooth", {}, L"auto", { { FX L"6", sz(O) } }, true);
    run("driver SFX+MFX", { { FX L"5", sz(A) }, { FX L"6", sz(B) }, { MODES L"5", multi({ mode.c_str() }) } }, L"auto", { { FX L"5", sz(A) }, { FX L"6", sz(B) }, { FX L"7", sz(O) } });
    run("driver EFX taken", { { FX L"5", sz(A) }, { FX L"7", sz(B) } }, L"auto", { { FX L"5", sz(A) }, { FX L"7", sz(B) }, { FX L"13", multi({ A }) }, { FX L"15", multi({ B, O.c_str() }) } });
    run("driver lists", { { FX L"13", multi({ A }) }, { FX L"14", multi({ A, B }) } }, L"mfx", { { FX L"13", multi({ A }) }, { FX L"14", multi({ A, B, O.c_str() }) } });
    run("driver lists, no EFX", { { FX L"14", multi({ A }) } }, L"auto", { { FX L"14", multi({ A }) }, { FX L"15", multi({ O.c_str() }) } });
    run("legacy LFX", { { FX L"1", sz(A) } }, L"auto", { { FX L"1", sz(A) }, { FX L"2", sz(O) } });
    run("legacy LFX+GFX", { { FX L"1", sz(A) }, { FX L"2", sz(B) } }, L"auto", { { FX L"1", sz(A) }, { FX L"2", sz(B) }, { FX L"5", sz(A) }, { FX L"6", sz(B) }, { FX L"7", sz(O) } });
    run("enhancements off", { { OFF, wstring(L"4:\1\0", 4) } }, L"auto", { { FX L"7", sz(O) } });
    CHECK(!attachDevice(L"{00000000-9999-2222-3333-000000000001}", L"auto").empty() && !attachDevice(L"..\\x", L"auto").empty() && !detachDevice(L"x\\y").empty(), "unknown or malformed devices are refused");
    { // driver update replaces our entry: removing must not write stale values back
        const wstring g = L"{00000000-1111-2222-3333-000000000099}", fx = DEV + g + L"\\FxProperties"; RegCloseKey(key(fx)); attachDevice(g, L"auto"); HKEY k = key(fx); wstring b = B; RegSetValueExW(k, FX L"7", 0, REG_SZ, (BYTE*)b.c_str(), (b.size() + 1) * 2); RegCloseKey(k); Reg now = dump(fx); CHECK(detachDevice(g).empty() && dump(fx) == now, "driver update since install: device left alone"); }
    CHECK(componentInstalled(), "component is registered and present on disk");
    { IUnknown* u = NULL; HRESULT hr = CoCreateInstance(CLSID_LoudnessApo, NULL, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&u); CHECK(hr == S_OK, "Windows COM can create the component from its registration (0x%08lx)", hr); if (u) u->Release(); CoFreeUnusedLibrariesEx(0, 0); }
    const wstring g = L"{00000000-1111-2222-3333-000000000098}"; RegCloseKey(key(DEV + g + L"\\FxProperties")); Reg o = dump(DEV + g + L"\\FxProperties"); attachDevice(g, L"auto");
    Reg audio = dump(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio"); CHECK(audio.count(L"disableprotectedaudiodg"), "unsigned components allowed while installed");
    CHECK(uninstallAll().empty() && dump(DEV + g + L"\\FxProperties") == o && !componentInstalled(), "uninstall restores attached devices and unregisters");
    CHECK(!dump(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio").count(L"disableprotectedaudiodg"), "uninstall puts the Windows protection setting back");
    printf("%d failed\n", fails); return fails != 0;
}
