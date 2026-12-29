#include "install.h"
#include "shared.h"
#include "settings.h"
#include <mmdeviceapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <sddl.h>
#include <algorithm>
using std::wstring; using std::vector;

#define MMDEV L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render"
#define FX    L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},"
#define MODES L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},"
static const wchar_t* kDisableFx   = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";
static const wchar_t* kDefaultMode = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}";
static const wchar_t* kCombined    = L"{b3f8fa53-0004-438e-9003-51a46e139bfc},41";
// Every value the app may touch on a device. All are backed up first.
static const wchar_t* kTouched[] = { FX L"2", FX L"5", FX L"6", FX L"7", FX L"13", FX L"14", FX L"15", MODES L"5", MODES L"6", MODES L"7", kDisableFx };
static const REGSAM W64 = KEY_WOW64_64KEY;

// ---- registry helpers ------------------------------------------------------------------------
struct Key {
    HKEY h = NULL;
    Key() {} Key(const Key&) = delete; Key& operator=(const Key&) = delete;
    ~Key() { if (h) RegCloseKey(h); }
    bool open(const wstring& p, REGSAM sam = KEY_READ) { return RegOpenKeyExW(HKEY_LOCAL_MACHINE, p.c_str(), 0, sam | W64, &h) == ERROR_SUCCESS; }
    LONG create(const wstring& p, DWORD opt = 0) { return RegCreateKeyExW(HKEY_LOCAL_MACHINE, p.c_str(), 0, NULL, opt, KEY_READ | KEY_WRITE | W64, NULL, &h, NULL); }
};
struct Value { bool present = false; DWORD type = 0; vector<BYTE> data; };

static Value getValue(HKEY k, const wchar_t* name) {
    Value v; DWORD cb = 0;
    if (RegQueryValueExW(k, name, NULL, &v.type, NULL, &cb) != ERROR_SUCCESS) return v;
    v.data.resize(cb);
    if (cb && RegQueryValueExW(k, name, NULL, &v.type, v.data.data(), &cb) != ERROR_SUCCESS) return v;
    v.data.resize(cb); v.present = true; return v;
}
static LONG setValue(HKEY k, const wchar_t* name, const Value& v) {
    if (!v.present) { LONG r = RegDeleteValueW(k, name); return r == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : r; }
    return RegSetValueExW(k, name, 0, v.type, v.data.empty() ? NULL : v.data.data(), (DWORD)v.data.size());
}
static Value makeStr(const wstring& s) { Value v; v.present = true; v.type = REG_SZ; const BYTE* p = (const BYTE*)s.c_str(); v.data.assign(p, p + (s.size() + 1) * 2); return v; }
static Value makeDword(DWORD d) { Value v; v.present = true; v.type = REG_DWORD; v.data.assign((BYTE*)&d, (BYTE*)&d + 4); return v; }
static Value makeMulti(const vector<wstring>& l) { Value v; v.present = true; v.type = REG_MULTI_SZ; wstring s; for (auto& x : l) { s += x; s += L'\0'; } s += L'\0'; const BYTE* p = (const BYTE*)s.data(); v.data.assign(p, p + s.size() * 2); return v; }
static vector<wstring> strings(const Value& v) {
    vector<wstring> out;
    if (!v.present || (v.type != REG_SZ && v.type != REG_MULTI_SZ && v.type != REG_EXPAND_SZ)) return out;
    wstring s((const wchar_t*)v.data.data(), v.data.size() / 2);
    for (size_t i = 0; i < s.size();) { size_t e = s.find(L'\0', i); if (e == wstring::npos) e = s.size(); if (e > i) out.push_back(s.substr(i, e - i)); i = e + 1; }
    return out;
}
static wstring str(HKEY k, const wchar_t* n) { auto l = strings(getValue(k, n)); return l.empty() ? L"" : l[0]; }
static DWORD dword(HKEY k, const wchar_t* n, DWORD def = 0) { Value v = getValue(k, n); return v.type == REG_DWORD && v.data.size() == 4 ? *(DWORD*)v.data.data() : def; }
static bool isOurs(const wstring& s) { return lstrcmpiW(s.c_str(), APO_CLSID_STR) == 0; }
static bool containsOurs(const Value& v) { for (auto& s : strings(v)) if (isOurs(s)) return true; return false; }
static bool holdsClsid(const Value& v) { for (auto& s : strings(v)) if (lstrcmpiW(s.c_str(), L"{00000000-0000-0000-0000-000000000000}")) return true; return false; }

static wstring errText(const wchar_t* what, LONG code) {
    wchar_t* m = NULL; FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, (wchar_t*)&m, 0, NULL);
    wstring r = wstring(what) + L" (error " + std::to_wstring(code) + L")" + (m ? L": " + wstring(m) : L""); if (m) LocalFree(m); return r;
}

static void enablePrivilege(const wchar_t* name) {
    HANDLE t; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) return;
    TOKEN_PRIVILEGES tp = { 1, {} }; tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid)) AdjustTokenPrivileges(t, FALSE, &tp, 0, NULL, NULL);
    CloseHandle(t);
}
// Device keys belong to TrustedInstaller. Backup/restore access lets an administrator write to them
// without changing their owner or permissions.
static LONG openFx(const wstring& guid, Key& k) {
    const wstring path = MMDEV L"\\" + guid + L"\\FxProperties";
    LONG r = k.create(path);
    if (r == ERROR_SUCCESS) return r;
    enablePrivilege(L"SeBackupPrivilege"); enablePrivilege(L"SeRestorePrivilege");
    return k.create(path, REG_OPTION_BACKUP_RESTORE);
}

bool isElevated() {
    HANDLE t; TOKEN_ELEVATION e = {}; DWORD cb;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    bool ok = GetTokenInformation(t, TokenElevation, &e, sizeof e, &cb) && e.TokenIsElevated; CloseHandle(t); return ok;
}

// ---- files, COM registration, audio service --------------------------------------------------
static wstring installDir() {
    wchar_t p[MAX_PATH]; SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, 0, p); return wstring(p) + L"\\" APP_NAME;
}
static wstring startMenuLink() {
    wchar_t p[MAX_PATH]; SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, p); return wstring(p) + L"\\" APP_NAME L".lnk";
}

static bool waitState(SC_HANDLE s, DWORD want) {
    SERVICE_STATUS st; for (int i = 0; i < 150; i++) { if (!QueryServiceStatus(s, &st)) return false; if (st.dwCurrentState == want) return true; Sleep(100); } return false;
}
// Stops Windows Audio while files or device settings change, and starts it again afterwards,
// whichever way the function that uses it returns.
struct AudioPause {
    SC_HANDLE m = NULL, s = NULL; vector<wstring> dependents; bool wasRunning = false;
    AudioPause() {
        m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT); if (!m) return;
        s = OpenServiceW(m, L"audiosrv", SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS); if (!s) return;
        SERVICE_STATUS st; wasRunning = QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING;
        if (!wasRunning) return;
        DWORD need = 0, n = 0; EnumDependentServicesW(s, SERVICE_ACTIVE, NULL, 0, &need, &n);
        if (need) {
            vector<BYTE> b(need); ENUM_SERVICE_STATUSW* e = (ENUM_SERVICE_STATUSW*)b.data();
            if (EnumDependentServicesW(s, SERVICE_ACTIVE, e, need, &need, &n))
                for (DWORD i = 0; i < n; i++) if (SC_HANDLE d = OpenServiceW(m, e[i].lpServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS)) {
                    if (ControlService(d, SERVICE_CONTROL_STOP, &st) && waitState(d, SERVICE_STOPPED)) dependents.push_back(e[i].lpServiceName);
                    CloseServiceHandle(d);
                }
        }
        if (ControlService(s, SERVICE_CONTROL_STOP, &st)) waitState(s, SERVICE_STOPPED);
    }
    ~AudioPause() {
        if (s && wasRunning) {
            for (int i = 0; i < 20 && !StartServiceW(s, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING; i++) Sleep(250);
            waitState(s, SERVICE_RUNNING);
            for (size_t i = dependents.size(); i--;) if (SC_HANDLE d = OpenServiceW(m, dependents[i].c_str(), SERVICE_START)) { StartServiceW(d, 0, NULL); CloseServiceHandle(d); }
        }
        if (s) CloseServiceHandle(s);
        if (m) CloseServiceHandle(m);
    }
};

static LONG writeFile(const wstring& path, const void* data, DWORD cb) {
    // A DLL that is still loaded cannot be overwritten, but it can be renamed out of the way.
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(path.c_str())) {
        wstring old = path + L"." + std::to_wstring(GetTickCount()) + L".old";
        if (MoveFileExW(path.c_str(), old.c_str(), 0)) MoveFileExW(old.c_str(), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD w = 0; BOOL ok = WriteFile(f, data, cb, &w, NULL); LONG e = ok && w == cb ? ERROR_SUCCESS : ERROR_WRITE_FAULT; CloseHandle(f); return e;
}

bool componentInstalled() {
    Key k; if (!k.open(L"SOFTWARE\\Classes\\CLSID\\" APO_CLSID_STR L"\\InprocServer32")) return false;
    return GetFileAttributesW(str(k.h, NULL).c_str()) != INVALID_FILE_ATTRIBUTES;
}

static wstring installComponent() {
    const wstring dir = installDir(), dll = dir + L"\\LoudnessApo.dll", exe = dir + L"\\LoudnessEqualizer.exe";
    CreateDirectoryW(dir.c_str(), NULL);
    HRSRC r = FindResourceW(NULL, L"APODLL", (LPCWSTR)RT_RCDATA);
    if (!r) return L"The app file is damaged: the audio component is missing from it.";
    LONG e = writeFile(dll, LockResource(LoadResource(NULL, r)), SizeofResource(NULL, r));
    if (e) return errText(L"Could not write LoudnessApo.dll", e);

    wchar_t self[MAX_PATH]; GetModuleFileNameW(NULL, self, MAX_PATH);
    if (lstrcmpiW(self, exe.c_str()) != 0 && !CopyFileW(self, exe.c_str(), FALSE)) {
        wstring old = exe + L"." + std::to_wstring(GetTickCount()) + L".old";      // the installed copy is running
        if (MoveFileExW(exe.c_str(), old.c_str(), 0)) MoveFileExW(old.c_str(), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        if (!CopyFileW(self, exe.c_str(), FALSE)) return errText(L"Could not copy the app", GetLastError());
    }

    { Key k; if ((e = k.create(L"SOFTWARE\\Classes\\CLSID\\" APO_CLSID_STR))) return errText(L"Could not register the audio component", e);
      setValue(k.h, NULL, makeStr(APP_NAME)); }
    { Key k; if ((e = k.create(L"SOFTWARE\\Classes\\CLSID\\" APO_CLSID_STR L"\\InprocServer32"))) return errText(L"Could not register the audio component", e);
      setValue(k.h, NULL, makeStr(dll)); setValue(k.h, L"ThreadingModel", makeStr(L"Both")); }
    { Key k; if ((e = k.create(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\" APO_CLSID_STR))) return errText(L"Could not register the audio component", e);
      setValue(k.h, L"FriendlyName", makeStr(APP_NAME)); setValue(k.h, L"Copyright", makeStr(L""));
      struct { const wchar_t* n; DWORD v; } d[] = { { L"MajorVersion", 1 }, { L"MinorVersion", 0 }, { L"Flags", 0xF }, { L"MinInputConnections", 1 }, { L"MaxInputConnections", 1 },
          { L"MinOutputConnections", 1 }, { L"MaxOutputConnections", 1 }, { L"MaxInstances", 0xFFFFFFFF }, { L"NumAPOInterfaces", 1 } };
      for (auto& x : d) setValue(k.h, x.n, makeDword(x.v));
      setValue(k.h, L"APOInterface0", makeStr(L"{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}")); }

    Key root; if ((e = root.create(REG_ROOT))) return errText(L"Could not save the app settings", e);
    { // Windows only loads audio components that Microsoft has signed unless this is set.
      Key k; if ((e = k.create(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio"))) return errText(L"Could not allow the audio component", e);
      if (dword(k.h, L"DisableProtectedAudioDG") != 1) {
          if ((e = setValue(k.h, L"DisableProtectedAudioDG", makeDword(1)))) return errText(L"Could not allow the audio component", e);
          setValue(root.h, L"WeDisabledProtectedAudioDG", makeDword(1));
      } }
    { // Any signed-in user may move the sliders, so the app itself does not need elevation.
      Key k; if ((e = k.create(REG_SETTINGS))) return errText(L"Could not save the app settings", e);
      Settings def; for (int i = 0; i < kParamCount; i++) if (!getValue(k.h, kParams[i].key).present) setValue(k.h, kParams[i].key, makeDword(toReg(def.*kParams[i].field)));
      PSECURITY_DESCRIPTOR sd = NULL; HKEY acl;
      if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;LS)(A;;KRKW;;;IU)(A;;KR;;;BU)", SDDL_REVISION_1, &sd, NULL)) {
          if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, WRITE_DAC | W64, &acl) == ERROR_SUCCESS) { RegSetKeySecurity(acl, DACL_SECURITY_INFORMATION, sd); RegCloseKey(acl); }
          LocalFree(sd);
      } }
    { Key k; if (!k.create(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LoudnessEqualizer")) {
          setValue(k.h, L"DisplayName", makeStr(APP_NAME)); setValue(k.h, L"DisplayVersion", makeStr(APP_VERSION)); setValue(k.h, L"DisplayIcon", makeStr(exe));
          setValue(k.h, L"UninstallString", makeStr(L"\"" + exe + L"\" --uninstall")); setValue(k.h, L"NoModify", makeDword(1)); setValue(k.h, L"NoRepair", makeDword(1)); } }
    IShellLinkW* sl = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
        sl->SetPath(exe.c_str()); IPersistFile* pf = NULL;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) { pf->Save(startMenuLink().c_str(), TRUE); pf->Release(); }
        sl->Release();
    }
    return L"";
}

// ---- devices ---------------------------------------------------------------------------------
static wstring positionOf(HKEY fx) {
    if (containsOurs(getValue(fx, FX L"15")) || containsOurs(getValue(fx, FX L"7"))) return L"efx";
    if (containsOurs(getValue(fx, FX L"14")) || containsOurs(getValue(fx, FX L"6")) || containsOurs(getValue(fx, FX L"2"))) return L"mfx";
    return L"";
}

vector<Device> listDevices() {
    vector<Device> out;
    IMMDeviceEnumerator* en = NULL; IMMDeviceCollection* col = NULL; IMMDevice* def = NULL; wstring defId;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return out;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &def)) && def) { LPWSTR id; if (SUCCEEDED(def->GetId(&id))) { defId = id; CoTaskMemFree(id); } def->Release(); }
    UINT n = 0;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) col->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice* d; LPWSTR id; if (FAILED(col->Item(i, &d))) continue;
        if (SUCCEEDED(d->GetId(&id))) {
            Device x; wstring s = id; CoTaskMemFree(id); x.isDefault = s == defId;
            size_t p = s.rfind(L'{'); if (p != wstring::npos) x.guid = s.substr(p);
            IPropertyStore* ps;
            if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
                static const PROPERTYKEY nameKey = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
                PROPVARIANT v; PropVariantInit(&v); if (SUCCEEDED(ps->GetValue(nameKey, &v)) && v.vt == VT_LPWSTR) x.name = v.pwszVal; PropVariantClear(&v); ps->Release();
            }
            if (x.name.empty()) x.name = L"Playback device";
            Key fx; if (fx.open(MMDEV L"\\" + x.guid + L"\\FxProperties")) { x.position = positionOf(fx.h); x.attached = !x.position.empty(); x.enhancementsOff = dword(fx.h, kDisableFx) != 0; }
            if (!x.guid.empty()) out.push_back(x);
        }
        d->Release();
    }
    if (col) col->Release();
    en->Release();
    std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) { return a.isDefault > b.isDefault; });
    return out;
}

static bool validGuid(const wstring& g) { GUID x; return g.size() == 38 && SUCCEEDED(CLSIDFromString(g.c_str(), &x)); }

// Puts back the values saved by attachRegistry.
static LONG restoreRegistry(const wstring& guid, bool force = false) {
    const wstring bpath = REG_DEVICES L"\\" + guid;
    Key fx; LONG e = openFx(guid, fx), first = e;
    if (!e) {
        Key b;
        // If a driver update has already replaced our entry, the old backup is stale: leave the device alone.
        if ((force || !positionOf(fx.h).empty()) && b.open(bpath))
            for (auto n : kTouched) if ((e = setValue(fx.h, n, getValue(b.h, n))) && !first) first = e;
    } else if (e == ERROR_FILE_NOT_FOUND) first = 0;
    if (!first) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, bpath.c_str(), W64, 0);
    return first;
}

static LONG attachRegistry(const wstring& guid, const wstring& position) {
    Key fx, props; LONG e = openFx(guid, fx); if (e) return e;
    // 1. Save the originals, so that detaching restores exactly what was there.
    { Key b; if ((e = b.create(REG_DEVICES L"\\" + guid))) return e;
      for (auto n : kTouched) if ((e = setValue(b.h, n, getValue(fx.h, n)))) return e; }

    // 2. Pick the slot. EFX sees everything the device plays. Combined Bluetooth devices only support MFX.
    bool efx = position != L"mfx";
    if (position == L"auto" && props.open(MMDEV L"\\" + guid + L"\\Properties") && getValue(props.h, kCombined).present) efx = false;

    // 3. Add our component behind whatever is there already, so the driver's own effects keep working.
    //    If any list ("composite") value exists, Windows reads the lists and ignores the single values.
    //    If any SFX/MFX/EFX value exists, it ignores the older LFX/GFX values.
    const wchar_t* single[3] = { FX L"5", FX L"6", FX L"7" };
    const wchar_t* list[3]   = { FX L"13", FX L"14", FX L"15" };
    const int slot = efx ? 2 : 1;
    bool anySingle = false, anyList = false;
    for (int i = 0; i < 3; i++) { anySingle |= holdsClsid(getValue(fx.h, single[i])); anyList |= holdsClsid(getValue(fx.h, list[i])); }
    const Value lfx = getValue(fx.h, FX L"1"), gfx = getValue(fx.h, FX L"2");
    const wstring ours = APO_CLSID_STR;

    if (anyList) {
        vector<wstring> l = strings(getValue(fx.h, list[slot])); l.push_back(ours);
        e = setValue(fx.h, list[slot], makeMulti(l));
    } else if (anySingle && !holdsClsid(getValue(fx.h, single[slot]))) {
        e = setValue(fx.h, single[slot], makeStr(ours));
    } else if (anySingle) {
        for (int i = 0; i < 3 && !e; i++) {
            vector<wstring> l; if (holdsClsid(getValue(fx.h, single[i]))) l = strings(getValue(fx.h, single[i]));
            if (i == slot) l.push_back(ours);
            if (!l.empty()) e = setValue(fx.h, list[i], makeMulti(l));
        }
    } else if (holdsClsid(lfx) && !holdsClsid(gfx)) {
        e = setValue(fx.h, FX L"2", makeStr(ours));
    } else {
        if (holdsClsid(lfx)) e = setValue(fx.h, single[0], lfx);
        if (!e && holdsClsid(gfx)) {
            if (slot == 1) e = setValue(fx.h, list[1], makeMulti({ strings(gfx)[0], ours }));
            else { e = setValue(fx.h, single[1], gfx); if (!e) e = setValue(fx.h, single[2], makeStr(ours)); }
            if (!e && slot == 1 && holdsClsid(lfx)) e = setValue(fx.h, list[0], makeMulti({ strings(lfx)[0] }));
        } else if (!e) e = setValue(fx.h, single[slot], makeStr(ours));
    }
    // 4. Each used slot needs a list of processing modes, and enhancements must not be switched off.
    const wchar_t* modes[3] = { MODES L"5", MODES L"6", MODES L"7" };
    for (int i = 0; i < 3 && !e; i++)
        if ((holdsClsid(getValue(fx.h, single[i])) || holdsClsid(getValue(fx.h, list[i]))) && !getValue(fx.h, modes[i]).present) e = setValue(fx.h, modes[i], makeMulti({ kDefaultMode }));
    if (!e) e = setValue(fx.h, kDisableFx, Value());
    return e;
}

wstring attachDevice(const wstring& guid, const wstring& position) {
    if (!validGuid(guid) || (position != L"auto" && position != L"efx" && position != L"mfx")) return L"Unknown device.";
    { Key k; if (!k.open(MMDEV L"\\" + guid)) return L"That playback device no longer exists."; }
    AudioPause pause;
    wstring m = installComponent(); if (!m.empty()) return m;
    bool attached = false; { Key fx; attached = fx.open(MMDEV L"\\" + guid + L"\\FxProperties") && !positionOf(fx.h).empty(); }
    if (attached) if (LONG e = restoreRegistry(guid)) return errText(L"Could not update the playback device", e);
    if (LONG e = attachRegistry(guid, position)) { restoreRegistry(guid, true); return errText(L"Could not change the playback device", e); }
    return L"";
}
wstring detachDevice(const wstring& guid) {
    if (!validGuid(guid)) return L"Unknown device.";
    AudioPause pause;
    LONG e = restoreRegistry(guid); return e ? errText(L"Could not restore the playback device", e) : L"";
}

wstring uninstallAll() {
    AudioPause pause;
    vector<wstring> guids;
    { Key k; if (k.open(REG_DEVICES)) { wchar_t n[256]; DWORD cch; for (DWORD i = 0; cch = 256, RegEnumKeyExW(k.h, i, n, &cch, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++) guids.push_back(n); } }
    // Nothing else is removed until every device is back to normal.
    for (auto& g : guids) if (LONG e = restoreRegistry(g)) return errText(L"Could not restore a playback device", e);
    // Equalizer APO needs the same Windows setting, so leave it on if that is installed.
    { Key root, k, eq; if (!eq.open(L"SOFTWARE\\EqualizerAPO") && root.open(REG_ROOT) && dword(root.h, L"WeDisabledProtectedAudioDG") == 1 && !k.create(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio")) RegDeleteValueW(k.h, L"DisableProtectedAudioDG"); }
    for (auto p : { L"SOFTWARE\\Classes\\CLSID\\" APO_CLSID_STR L"\\InprocServer32", L"SOFTWARE\\Classes\\CLSID\\" APO_CLSID_STR,
                    L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\" APO_CLSID_STR, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LoudnessEqualizer",
                    REG_SETTINGS, REG_DEVICES, REG_ROOT }) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, p, W64, 0);
    DeleteFileW(startMenuLink().c_str());
    const wstring dir = installDir();
    for (auto f : { L"\\LoudnessApo.dll", L"\\LoudnessEqualizer.exe" }) { wstring p = dir + f; if (!DeleteFileW(p.c_str())) MoveFileExW(p.c_str(), NULL, MOVEFILE_DELAY_UNTIL_REBOOT); }
    if (!RemoveDirectoryW(dir.c_str())) MoveFileExW(dir.c_str(), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    return L"";
}
