#define _USE_MATH_DEFINES
// Loads LoudnessApo.dll the way the audio engine does: create, initialize, negotiate, lock, process.
#include "../src/apo_abi.h"
#include "../src/shared.h"
#include "../src/dsp.h"
#include <cstdio>
#include <vector>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("%s  ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); puts(""); fflush(stdout); if (!ok_) fails++; } while (0)
struct Media : IAudioMediaType {
    UNCOMPRESSEDAUDIOFORMAT f; LONG refs = 1;
    Media(DWORD ch, float fs, DWORD bytes = 4) { f = { kFormatFloat, ch, bytes, bytes * 8, fs, ch == 2 ? 3u : 0u }; }
    STDMETHODIMP QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; } STDMETHODIMP_(ULONG) Release() override { return --refs; }
    STDMETHODIMP IsCompressedFormat(BOOL* b) override { *b = FALSE; return S_OK; } STDMETHODIMP IsEqual(IAudioMediaType*, DWORD*) override { return E_NOTIMPL; }
    const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() override { return NULL; }
    STDMETHODIMP GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT* o) override { *o = f; return S_OK; }
};
struct Outer : IUnknown { LONG refs = 1; IUnknown* in = NULL;
    STDMETHODIMP QueryInterface(REFIID i, void** p) override { if (i == IID_IUnknown) { *p = this; AddRef(); return S_OK; } return in->QueryInterface(i, p); }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; } STDMETHODIMP_(ULONG) Release() override { return --refs; } };
static void setReg(const wchar_t* n, float v) { HKEY k; RegCreateKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, NULL, &k, NULL); DWORD d = toReg(v); RegSetValueExW(k, n, 0, REG_DWORD, (BYTE*)&d, 4); RegCloseKey(k); }
int main() {
    CoInitialize(NULL);
    const Settings def = { 1, -40, 4, 12, 10, 500, 18 }; for (int i = 0; i < kParamCount; i++) setReg(kParams[i].key, def.*kParams[i].field);
    HMODULE h = LoadLibraryW(L"LoudnessApo.dll"); CHECK(h != NULL, "DLL loads"); if (!h) return 1;
    typedef HRESULT (WINAPI *GCO)(REFCLSID, REFIID, void**); typedef HRESULT (WINAPI *CUN)();
    GCO gco = (GCO)(void*)GetProcAddress(h, "DllGetClassObject"); CUN cun = (CUN)(void*)GetProcAddress(h, "DllCanUnloadNow");
    IClassFactory* cf = NULL; CHECK(gco && cun && gco(CLSID_LoudnessApo, IID_IClassFactory, (void**)&cf) == S_OK, "class factory");
    { Outer o; CHECK(cf->CreateInstance(&o, IID_IUnknown, (void**)&o.in) == S_OK, "can be aggregated");
      IAudioProcessingObject* a = NULL; CHECK(o.QueryInterface(kIID_APO, (void**)&a) == S_OK && o.refs == 2, "aggregate: references count on the outer object");
      IUnknown* u = NULL; a->QueryInterface(IID_IUnknown, (void**)&u); CHECK(u == &o, "aggregate: identity is the outer object"); u->Release(); a->Release(); CHECK(o.in->Release() == 0 && cun() == S_OK, "aggregate is destroyed cleanly"); }
    IAudioProcessingObject* apo = NULL; cf->CreateInstance(NULL, kIID_APO, (void**)&apo);
    IAudioProcessingObjectRT* rt = NULL; IAudioProcessingObjectConfiguration* cfg = NULL; IUnknown* fx = NULL;
    CHECK(apo && !apo->QueryInterface(kIID_APO_RT, (void**)&rt) && !apo->QueryInterface(kIID_APO_Config, (void**)&cfg) && !apo->QueryInterface(kIID_SysFx, (void**)&fx), "exposes all required interfaces"); fx->Release();
    HNSTIME lat = -1; apo->GetLatency(&lat); CHECK(lat == 0, "reports %lld ns latency", (long long)lat * 100);
    APO_REG_PROPERTIES* rp = NULL; CHECK(apo->GetRegistrationProperties(&rp) == S_OK && rp->Flags == 0xF && sizeof *rp == 1092, "registration properties (size %zu)", sizeof *rp); CoTaskMemFree(rp);
    Media st(2, 48000), mono(1, 48000), i16(2, 48000, 2); IAudioMediaType* sug = NULL;
    CHECK(apo->IsInputFormatSupported(NULL, &st, &sug) == S_OK && sug == &st, "accepts float32 stereo"); sug->Release();
    CHECK(apo->IsInputFormatSupported(&st, &mono, &sug) == S_FALSE && sug == &st, "suggests the matching format"); sug->Release();
    CHECK(apo->IsInputFormatSupported(NULL, &i16, &sug) == APOERR_FORMAT_NOT_SUPPORTED && !sug, "refuses 16-bit integer");
    APO_CONNECTION_DESCRIPTOR d = { APO_CONNECTION_BUFFER_TYPE_ALLOCATED, 0, 480, &st, 0 }, *pd = &d;
    CHECK(cfg->LockForProcess(1, &pd, 1, &pd) == APOERR_NOT_INITIALIZED, "lock before initialize is refused");
    APOInitBaseStruct ib = { sizeof ib, CLSID_LoudnessApo }; CHECK(apo->Initialize(sizeof ib, (BYTE*)&ib) == S_OK, "initialize");
    CHECK(cfg->LockForProcess(1, &pd, 1, &pd) == S_OK && cfg->LockForProcess(1, &pd, 1, &pd) == APOERR_APO_LOCKED, "lock for processing");
    std::vector<float> in(960), out(960);
    APO_CONNECTION_PROPERTY pi = { (UINT_PTR)in.data(), 480, BUFFER_VALID, 0 }, po = { (UINT_PTR)out.data(), 0, BUFFER_INVALID, 0 }, *ppi = &pi, *ppo = &po;
    size_t t = 0; auto tone = [&](int blocks, float amp, bool inplace) { double s = 0; for (int b = 0; b < blocks; b++) { for (int i = 0; i < 480; i++, t++) in[2 * i] = in[2 * i + 1] = amp * std::sin(2 * M_PI * 1000 * t / 48000.0);
        APO_CONNECTION_PROPERTY* o = inplace ? ppi : ppo; rt->APOProcess(1, &ppi, 1, &o); s = 0; for (float x : inplace ? in : out) s += x * x; } return 10 * std::log10(s / 960) - 20 * std::log10(amp) + 3.01; };
    float expect = curveGain(-20, -40, 4, 12) + 18; double g = tone(300, .1f, false);
    CHECK(std::fabs(g - expect) < .3 && po.u32ValidFrameCount == 480 && po.u32BufferFlags == BUFFER_VALID, "separate buffers: gain %.2f dB, expected %.2f", g, expect);
    g = tone(50, .1f, true); CHECK(std::fabs(g - expect) < .3, "in-place buffers: gain %.2f dB", g);
    HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, METER_NAME); MeterBlock* mb = m ? (MeterBlock*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof *mb) : NULL;
    CHECK(mb && mb->magic == kMeterMagic && std::fabs(mb->inputDb + 20) < .3 && mb->sampleRate == 48000, "meter is visible to the app (input %.1f dB)", mb ? mb->inputDb : 0);
    setReg(L"Makeup", 6); setReg(L"Ratio", 1); DWORD t0 = GetTickCount(); float e2 = 6; double g2 = 0; while (GetTickCount() - t0 < 2000 && std::fabs(g2 - e2) > .2) g2 = tone(1, .1f, false), Sleep(1);
    CHECK(std::fabs(g2 - e2) < .2, "live settings change is heard without a restart (gain %.2f dB)", g2);
    setReg(L"Enabled", 0); Sleep(200); g2 = tone(100, .1f, false); CHECK(in == out, "off switch gives bit-exact audio");
    pi.u32BufferFlags = BUFFER_SILENT; in.assign(960, 7.f); rt->APOProcess(1, &ppi, 1, &ppo); bool z = true; for (float x : out) z &= x == 0; CHECK(z && po.u32BufferFlags == BUFFER_SILENT, "silent buffers stay silent");
    CHECK(cfg->UnlockForProcess() == S_OK && cfg->UnlockForProcess() == APOERR_ALREADY_UNLOCKED, "unlock");
    cfg->Release(); rt->Release(); CHECK(apo->Release() == 0 && cun() == S_OK, "released cleanly"); CHECK(FreeLibrary(h), "DLL unloads");
    for (int i = 0; i < kParamCount; i++) setReg(kParams[i].key, def.*kParams[i].field);
    printf("%d failed\n", fails); return fails != 0;
}
