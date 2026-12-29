// LoudnessEqualizer.exe: control window. The sound is processed by LoudnessApo.dll inside Windows,
// so this window can be closed without changing what is heard.
#include "install.h"
#include "shared.h"
#include "settings.h"
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include <cstdio>
using namespace Gdiplus; using std::wstring;

static const int W = 860, H = 560;
static const Color BG(255, 20, 22, 27), PANEL(255, 30, 33, 40), LINE(255, 52, 57, 68), FG(255, 232, 235, 241), DIM(255, 150, 157, 171),
                   ACCENT(255, 77, 171, 247), GOOD(255, 81, 207, 102), WARN(255, 255, 192, 72);

struct Preset { const wchar_t* name; Settings s; };
static const Preset kPresets[] = {
    //                    on  thr  ratio knee att  rel   makeup
    { L"Windows-like",  { 1, -40, 5,    12,  .1f, 150,  18 } },
    { L"Gentle",        { 1, -30, 2,    12,  20,  800,  6  } },
    { L"Night",         { 1, -50, 8,    10,  5,   700,  22 } },
    { L"Footsteps",     { 1, -45, 5,    6,   .1f, 150,  24 } },
};

static HWND g_wnd; static float g_scale = 1; static Settings g_s; static std::vector<Device> g_dev; static wstring g_sel;
static MeterBlock* g_meter; static HANDLE g_map; static bool g_live; static MeterBlock g_m;
static int g_drag = -1, g_focus = 1; static bool g_installed, g_busy, g_keys; static wstring g_pos = L"auto";

enum { BTN_POWER = 100, BTN_DEVICE, BTN_APPLY, BTN_SLOT, BTN_PRESET0 = 200 };
struct Btn { int id; RectF r; };
static const RectF R_POWER(740, 22, 96, 32), R_DEVICE(24, 500, 420, 36), R_SLOT(456, 500, 176, 36), R_APPLY(644, 500, 192, 36), R_CURVE(24, 80, 330, 330);
static RectF sliderRect(int i) { return RectF(384, 80 + (i - 1) * 56.0f, 452, 50); }
static RectF presetRect(int i) { return RectF(384 + i * 115.0f, 424, 107, 34); }
static const float TRACK_X = 398, TRACK_W = 424;

static void loadSettings() {
    HKEY k; if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, KEY_READ | KEY_WOW64_64KEY, &k)) return;
    for (int i = 0; i < kParamCount; i++) { DWORD v, cb = 4, t; if (!RegQueryValueExW(k, kParams[i].key, NULL, &t, (BYTE*)&v, &cb) && t == REG_DWORD) g_s.*kParams[i].field = clampParam(i, fromReg(v)); }
    RegCloseKey(k);
}
static void saveSettings() {
    HKEY k; if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &k)) return;
    for (int i = 0; i < kParamCount; i++) { DWORD v = toReg(g_s.*kParams[i].field); RegSetValueExW(k, kParams[i].key, 0, REG_DWORD, (BYTE*)&v, 4); }
    RegCloseKey(k);
}
static Device* selected() { for (auto& d : g_dev) if (d.guid == g_sel) return &d; return NULL; }
static void refresh() {
    g_installed = componentInstalled(); g_dev = listDevices();
    if (!selected()) { g_sel = g_dev.empty() ? L"" : g_dev[0].guid; for (auto& d : g_dev) if (d.attached) { g_sel = d.guid; break; } }
    InvalidateRect(g_wnd, NULL, FALSE);
}
static void pollMeter() {
    if (!g_meter) { g_map = OpenFileMappingW(FILE_MAP_READ, FALSE, METER_NAME); if (g_map && !(g_meter = (MeterBlock*)MapViewOfFile(g_map, FILE_MAP_READ, 0, 0, sizeof(MeterBlock)))) { CloseHandle(g_map); g_map = NULL; } }
    const bool was = g_live; g_live = false;
    if (g_meter) {
        memcpy(&g_m, (const void*)g_meter, sizeof g_m);
        g_live = g_m.magic == kMeterMagic && GetTickCount() - (DWORD)g_m.heartbeat < 700;
        if (!g_live) { UnmapViewOfFile(g_meter); CloseHandle(g_map); g_meter = NULL; g_map = NULL; }   // the audio engine may have restarted
    }
    if (g_live || was) InvalidateRect(g_wnd, NULL, FALSE);
}

// Slider position 0..1 <-> value
static float toPos(int i, float v) { const ParamInfo& p = kParams[i]; return p.logScale ? std::log(v / p.lo) / std::log(p.hi / p.lo) : (v - p.lo) / (p.hi - p.lo); }
static float fromPos(int i, float x) {
    const ParamInfo& p = kParams[i]; x = std::max(0.f, std::min(1.f, x));
    float v = p.logScale ? p.lo * std::pow(p.hi / p.lo, x) : p.lo + x * (p.hi - p.lo);
    float step = !p.logScale ? 0.5f : v < 10 ? 0.1f : v < 100 ? 1.f : v < 1000 ? 5.f : 50.f;
    return clampParam(i, std::round(v / step) * step);
}
static wstring valueText(int i) {
    float v = g_s.*kParams[i].field; wchar_t b[64];
    swprintf(b, 64, (kParams[i].logScale && v >= 10) || i == 5 ? L"%.0f%ls%ls" : L"%.1f%ls%ls", v, i == 2 ? L"" : L" ", kParams[i].unit); return b;
}
static void setParam(int i, float v) { v = clampParam(i, v); if (g_s.*kParams[i].field == v) return; g_s.*kParams[i].field = v; saveSettings(); InvalidateRect(g_wnd, NULL, FALSE); }

// One step for the mouse wheel and arrow keys: the smallest move that changes the rounded value.
static void nudge(int i, float dir) {
    const float v = g_s.*kParams[i].field, p = toPos(i, v);
    for (float d = .01f; d < .2f; d += .01f) { float n = fromPos(i, p + dir * d); if (n != v) { setParam(i, n); return; } }
}

// ---- drawing ---------------------------------------------------------------------------------
static void roundRect(Graphics& g, const RectF& r, float rad, const Color& fill, const Color* line = NULL) {
    GraphicsPath p; float d = rad * 2; p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90); p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90); p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90); p.CloseFigure();
    SolidBrush b(fill); g.FillPath(&b, &p); if (line) { Pen pen(*line, 1); g.DrawPath(&pen, &p); }
}
static void text(Graphics& g, const wstring& s, const RectF& r, float size, const Color& c, int style = 0, StringAlignment h = StringAlignmentNear) {
    static FontFamily segoe(L"Segoe UI"); const FontFamily* fam = segoe.IsAvailable() ? &segoe : FontFamily::GenericSansSerif();
    Font f(fam, size, style, UnitPixel); SolidBrush b(c); StringFormat sf(StringFormatFlagsNoWrap); sf.SetAlignment(h); sf.SetLineAlignment(StringAlignmentCenter); sf.SetTrimming(StringTrimmingEllipsisCharacter);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
}
static void button(Graphics& g, const RectF& r, const wstring& s, bool primary, bool on = true, bool menu = false) {
    roundRect(g, r, 7, primary && on ? ACCENT : PANEL, &LINE); RectF t = r; t.Inflate(-12, 0);
    text(g, s, t, 13, primary && on ? BG : on ? FG : DIM, primary ? FontStyleBold : 0, StringAlignmentCenter);
    if (menu) { const float x = r.GetRight() - 20, y = r.Y + r.Height / 2 - 2; PointF p[3] = { { x, y }, { x + 9, y }, { x + 4.5f, y + 5 } }; SolidBrush b(DIM); g.FillPolygon(&b, p, 3); }
}
static void draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit); g.Clear(BG); g.ScaleTransform(g_scale, g_scale);
    const bool on = g_s.enabled > .5f; Device* d = selected();
    text(g, APP_NAME, RectF(24, 14, 400, 28), 20, FG, FontStyleBold);

    wstring st; Color sc = DIM;
    if (g_busy) { st = L"Working. Sound will pause for a few seconds."; sc = WARN; }
    else if (g_live) { wchar_t b[96]; swprintf(b, 96, on ? L"Active, 0 ms added delay (%.1f kHz, %d channels)" : L"Bypassed (%.1f kHz, %d channels)", g_m.sampleRate / 1000.0, (int)g_m.channels); st = b; sc = on ? GOOD : WARN; }
    else if (!d) st = L"No playback device found";
    else if (!g_installed || !d->attached) st = L"Not installed on this device yet. Click Install below.";
    else if (d->enhancementsOff) { st = L"Audio enhancements are off in Windows Sound settings for this device"; sc = WARN; }
    else { st = L"Installed. Play something to see it working."; sc = WARN; }
    { SolidBrush b(sc); g.FillEllipse(&b, 26.f, 50.f, 8.f, 8.f); } text(g, st, RectF(40, 43, 660, 22), 13, sc);
    button(g, R_POWER, on ? L"On" : L"Off", on);

    // Curve: input loudness across, output loudness up, both -80..0 dB.
    roundRect(g, R_CURVE, 8, PANEL);
    const RectF p(R_CURVE.X + 38, R_CURVE.Y + 14, 278, 278); auto px = [&](float db) { return p.X + (db + 80) / 80 * p.Width; }; auto py = [&](float db) { return p.GetBottom() - (std::max(-80.f, std::min(0.f, db)) + 80) / 80 * p.Height; };
    { Pen grid(LINE, 1); for (int v = -80; v <= 0; v += 20) { g.DrawLine(&grid, px(v), p.Y, px(v), p.GetBottom()); g.DrawLine(&grid, p.X, py(v), p.GetRight(), py(v)); wchar_t b[8]; swprintf(b, 8, L"%d", v);
          text(g, b, RectF(R_CURVE.X + 2, py(v) - 8, 32, 16), 10, DIM, 0, StringAlignmentFar); text(g, b, RectF(px(v) - 20, p.GetBottom() + 3, 40, 14), 10, DIM, 0, StringAlignmentCenter); }
      text(g, L"Input loudness (dB)", RectF(p.X, p.GetBottom() + 17, p.Width, 16), 10.5f, DIM, 0, StringAlignmentCenter);
      Pen unity(DIM, 1); unity.SetDashStyle(DashStyleDash); g.DrawLine(&unity, px(-80), py(-80), px(0), py(0)); }
    auto curve = [&](float in) { return in + curveGain(in, g_s.threshold, g_s.ratio, g_s.knee) + g_s.makeup; };
    { PointF pts[161]; for (int i = 0; i <= 160; i++) { float in = -80 + i * .5f; pts[i] = PointF(px(in), py(curve(in))); } Pen c(on ? ACCENT : DIM, 2.5f); g.DrawLines(&c, pts, 161); }
    if (g_live && on && g_m.inputDb > -80) { float in = std::min(0.f, (float)g_m.inputDb); SolidBrush b(GOOD); g.FillEllipse(&b, px(in) - 5, py(in + g_m.gainDb) - 5, 10.f, 10.f); }

    // Meters
    { struct { const wchar_t* n; float v, lo, hi; } m[3] = { { L"Input", g_live ? (float)g_m.inputDb : -80, -80, 0 }, { L"Gain", g_live && on ? (float)g_m.gainDb : 0, -40, 40 },
          { L"Output peak", g_live && g_m.outputPeak > 1e-4f ? 20 * std::log10((float)g_m.outputPeak) : -80, -80, 0 } };
      for (int i = 0; i < 3; i++) { float y = 419 + i * 21.0f; text(g, m[i].n, RectF(24, y, 84, 18), 12, DIM); RectF t(112, y + 5, 180, 8); roundRect(g, t, 4, PANEL);
          float a = (m[i].lo < 0 && m[i].hi > 0) ? -m[i].lo / (m[i].hi - m[i].lo) : 0, b = std::max(0.f, std::min(1.f, (m[i].v - m[i].lo) / (m[i].hi - m[i].lo))); if (a > b) std::swap(a, b);
          SolidBrush br(i == 2 && g_live && g_m.limiterDb < -.1f ? WARN : i == 1 ? ACCENT : GOOD); if (b > a) g.FillRectangle(&br, t.X + a * t.Width, t.Y, (b - a) * t.Width, t.Height);
          wchar_t s[24]; swprintf(s, 24, i == 1 ? L"%+.1f dB" : L"%.1f dB", m[i].v); text(g, g_live ? s : L"\x2013", RectF(296, y, 60, 18), 11.5f, FG, 0, StringAlignmentFar); } }

    for (int i = 1; i < kParamCount; i++) {
        RectF r = sliderRect(i); const bool foc = g_keys && g_focus == i; roundRect(g, r, 8, PANEL, foc ? &ACCENT : NULL);
        text(g, kParams[i].label, RectF(r.X + 12, r.Y + 4, 200, 20), 13, FG); text(g, valueText(i), RectF(r.GetRight() - 152, r.Y + 4, 140, 20), 13, FG, FontStyleBold, StringAlignmentFar);
        const float x = TRACK_X + toPos(i, g_s.*kParams[i].field) * TRACK_W, y = r.Y + 35; SolidBrush tr(LINE), ac(on ? ACCENT : DIM), kn(FG);
        g.FillRectangle(&tr, TRACK_X, y - 2, TRACK_W, 4.f); g.FillRectangle(&ac, TRACK_X, y - 2, x - TRACK_X, 4.f); g.FillEllipse(&kn, x - 7, y - 7, 14.f, 14.f);
    }
    for (int i = 0; i < 4; i++) { bool cur = true; for (int k = 1; k < kParamCount; k++) cur &= g_s.*kParams[k].field == kPresets[i].s.*kParams[k].field; RectF r = presetRect(i); roundRect(g, r, 7, PANEL, cur ? &ACCENT : &LINE); text(g, kPresets[i].name, r, 13, cur ? ACCENT : FG, 0, StringAlignmentCenter); }

    { Pen l(LINE, 1); g.DrawLine(&l, 24.f, 488.f, 836.f, 488.f); }
    button(g, R_DEVICE, (d ? d->name + (d->attached ? L"  (installed)" : L"") : wstring(L"No playback device")), false, true, true);
    const wstring pos = d && d->attached ? d->position : g_pos;
    button(g, R_SLOT, wstring(pos == L"efx" ? L"Position: device" : pos == L"mfx" ? L"Position: mix" : L"Position: automatic"), false, true, true);
    button(g, R_APPLY, d && d->attached ? L"Remove from device" : L"Install on device", !(d && d->attached), d && !g_busy);
}

// ---- actions ---------------------------------------------------------------------------------
struct Job { wstring args; DWORD err = 0, code = 0; };
static DWORD WINAPI elevate(void* p) {
    Job* j = (Job*)p; wchar_t self[MAX_PATH]; GetModuleFileNameW(NULL, self, MAX_PATH);
    SHELLEXECUTEINFOW e = { sizeof e }; e.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC; e.hwnd = g_wnd; e.lpVerb = L"runas"; e.lpFile = self; e.lpParameters = j->args.c_str(); e.nShow = SW_SHOWNORMAL;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!ShellExecuteExW(&e)) j->err = GetLastError();
    else if (e.hProcess) { WaitForSingleObject(e.hProcess, INFINITE); GetExitCodeProcess(e.hProcess, &j->code); CloseHandle(e.hProcess); }
    CoUninitialize(); PostMessageW(g_wnd, WM_APP, 0, (LPARAM)j); return 0;
}
static void runJob(const wstring& args) {
    if (g_busy) return;
    g_busy = true; InvalidateRect(g_wnd, NULL, FALSE);
    Job* j = new Job; j->args = args; HANDLE t = CreateThread(NULL, 0, elevate, j, 0, NULL); if (t) CloseHandle(t); else { g_busy = false; delete j; }
}
static int popup(const RectF& r, const std::vector<wstring>& items, int checked) {
    HMENU m = CreatePopupMenu(); for (size_t i = 0; i < items.size(); i++) AppendMenuW(m, MF_STRING | ((int)i == checked ? MF_CHECKED : 0), i + 1, items[i].c_str());
    POINT p = { (LONG)(r.X * g_scale), (LONG)(r.Y * g_scale) }; ClientToScreen(g_wnd, &p); int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_BOTTOMALIGN, p.x, p.y, 0, g_wnd, NULL); DestroyMenu(m); return c - 1;
}
static void click(float x, float y) {
    if (R_POWER.Contains(x, y)) { g_s.enabled = g_s.enabled > .5f ? 0 : 1; saveSettings(); }
    for (int i = 0; i < 4; i++) if (presetRect(i).Contains(x, y)) { float e = g_s.enabled; g_s = kPresets[i].s; g_s.enabled = e; saveSettings(); }
    Device* d = selected();
    if (R_DEVICE.Contains(x, y) && !g_busy) { refresh(); std::vector<wstring> l; int c = -1; for (size_t i = 0; i < g_dev.size(); i++) { l.push_back(g_dev[i].name + (g_dev[i].isDefault ? L" (default)" : L"") + (g_dev[i].attached ? L" (installed)" : L"")); if (g_dev[i].guid == g_sel) c = (int)i; }
        int r = l.empty() ? -1 : popup(R_DEVICE, l, c); if (r >= 0) g_sel = g_dev[r].guid; }
    if (R_SLOT.Contains(x, y) && !g_busy) {
        const wstring v[3] = { L"auto", L"efx", L"mfx" }; const wstring now = d && d->attached ? d->position : g_pos;
        int r = popup(R_SLOT, { L"Automatic", L"Device: everything this device plays", L"Mix: try this if Device stays inactive" }, now == L"efx" ? 1 : now == L"mfx" ? 2 : 0);
        if (r >= 0) { g_pos = v[r]; if (d && d->attached && g_pos != d->position) runJob(L"--attach " + d->guid + L" " + g_pos); }
    }
    if (R_APPLY.Contains(x, y) && d) runJob(d->attached ? L"--detach " + d->guid : L"--attach " + d->guid + L" " + g_pos);
    InvalidateRect(g_wnd, NULL, FALSE);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    const float x = GET_X_LPARAM(lp) / g_scale, y = GET_Y_LPARAM(lp) / g_scale;
    switch (m) {
    case WM_TIMER: pollMeter(); return 0;
    case WM_ACTIVATE: if (LOWORD(wp) && !g_busy) { loadSettings(); refresh(); } break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT r; GetClientRect(w, &r); { Bitmap bmp(std::max(1L, r.right), std::max(1L, r.bottom), PixelFormat32bppPARGB); { Graphics g(&bmp); draw(g); } Graphics s(dc); s.DrawImage(&bmp, 0, 0, bmp.GetWidth(), bmp.GetHeight()); } EndPaint(w, &ps); return 0; }
    case WM_LBUTTONDOWN: SetFocus(w); g_keys = false; for (int i = 1; i < kParamCount; i++) if (sliderRect(i).Contains(x, y)) { g_focus = g_drag = i; SetCapture(w); setParam(i, fromPos(i, (x - TRACK_X) / TRACK_W)); return 0; } click(x, y); return 0;
    case WM_LBUTTONDBLCLK: for (int i = 1; i < kParamCount; i++) if (sliderRect(i).Contains(x, y)) { setParam(i, kParams[i].def); return 0; } click(x, y); return 0;
    case WM_MOUSEMOVE: if (g_drag > 0) setParam(g_drag, fromPos(g_drag, (x - TRACK_X) / TRACK_W)); return 0;
    case WM_LBUTTONUP: if (g_drag > 0) { g_drag = -1; ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: g_drag = -1; return 0;
    case WM_MOUSEWHEEL: { POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; ScreenToClient(w, &p); for (int i = 1; i < kParamCount; i++) if (sliderRect(i).Contains(p.x / g_scale, p.y / g_scale)) { nudge(i, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1); } return 0; }
    case WM_KEYDOWN: { int i = g_focus; float dir = wp == VK_RIGHT || wp == VK_UP ? 1 : wp == VK_LEFT || wp == VK_DOWN ? -1 : 0; if (wp == VK_TAB) { g_keys = true; g_focus = (i - 1 + (GetKeyState(VK_SHIFT) < 0 ? 5 : 1)) % 6 + 1; InvalidateRect(w, NULL, FALSE); }
        else if (dir) { g_keys = true; nudge(i, dir); }
        return 0; }
    case WM_APP: { Job* j = (Job*)lp; g_busy = false; if (j->err && j->err != ERROR_CANCELLED) MessageBoxW(w, L"Windows did not let the app make this change.", APP_NAME, MB_ICONWARNING); delete j; loadSettings(); refresh(); return 0; }
    case WM_DPICHANGED: { g_scale = HIWORD(wp) / 96.f; RECT* r = (RECT*)lp; SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int argc; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc > 1) {                                     // maintenance commands, run elevated
        const wstring c = argv[1]; const bool quiet = lstrcmpW(argv[argc - 1], L"--quiet") == 0; wstring err;
        if (c == L"--uninstall" && !quiet && MessageBoxW(NULL, L"Remove Loudness Equalizer and restore the original audio settings?\n\nSound will pause for a few seconds.", APP_NAME, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        if (c == L"--uninstall" && !isElevated()) { wchar_t self[MAX_PATH]; GetModuleFileNameW(NULL, self, MAX_PATH); return (INT_PTR)ShellExecuteW(NULL, L"runas", self, L"--uninstall --quiet", NULL, SW_SHOWNORMAL) > 32 ? 0 : 1; }
        if (!isElevated()) err = L"Administrator rights are needed.";
        else if (c == L"--attach" && argc >= 4) err = attachDevice(argv[2], argv[3]);
        else if (c == L"--detach" && argc >= 3) err = detachDevice(argv[2]);
        else if (c == L"--uninstall") err = uninstallAll();
        else err = L"Unknown command.";
        if (!err.empty()) { if (quiet) fwprintf(stderr, L"%ls\n", err.c_str()); else MessageBoxW(NULL, err.c_str(), APP_NAME, MB_ICONERROR); }
        return err.empty() ? 0 : 1;
    }
    HANDLE once = CreateMutexW(NULL, FALSE, L"LoudnessEqualizerWindow");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) { if (HWND o = FindWindowW(L"LoudnessEqualizer", NULL)) { ShowWindow(o, SW_RESTORE); SetForegroundWindow(o); return 0; } }

    ULONG_PTR tok; GdiplusStartupInput gi; GdiplusStartup(&tok, &gi, NULL);
    WNDCLASSW wc = {}; wc.style = CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"LoudnessEqualizer"; wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW); wc.hIcon = LoadIconW(inst, L"APPICON"); RegisterClassW(&wc);
    HDC sdc = GetDC(NULL); g_scale = GetDeviceCaps(sdc, LOGPIXELSX) / 96.f; ReleaseDC(NULL, sdc);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX; RECT r = { 0, 0, (LONG)(W * g_scale), (LONG)(H * g_scale) }; AdjustWindowRect(&r, style, FALSE);
    loadSettings();
    g_wnd = CreateWindowW(L"LoudnessEqualizer", APP_NAME, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    refresh(); ShowWindow(g_wnd, show); SetTimer(g_wnd, 1, 33, NULL);
    MSG m; while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
