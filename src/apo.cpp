// LoudnessApo.dll: runs inside the Windows audio engine (audiodg.exe) and processes each buffer
// in place as the engine passes it through.
#include "apo_abi.h"
#include "shared.h"
#include "dsp.h"
#include <sddl.h>
#include <xmmintrin.h>
#include <new>

static LONG g_objects = 0;

static void readSettings(HKEY key, Settings& s) {
    for (int i = 0; i < kParamCount; i++) {
        DWORD v, cb = sizeof v, type;
        if (RegQueryValueExW(key, kParams[i].key, NULL, &type, (BYTE*)&v, &cb) == ERROR_SUCCESS && type == REG_DWORD)
            s.*kParams[i].field = clampParam(i, fromReg(v));
    }
}

class LoudnessApo final : public IAudioProcessingObject, public IAudioProcessingObjectRT,
                          public IAudioProcessingObjectConfiguration, public IAudioSystemEffects {
    // The engine may aggregate this object, so identity lives in a separate inner IUnknown.
    struct Inner final : public IUnknown {
        LoudnessApo* o;
        STDMETHODIMP QueryInterface(REFIID iid, void** ppv) override { return o->innerQuery(iid, ppv); }
        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&o->refs); }
        STDMETHODIMP_(ULONG) Release() override { ULONG r = InterlockedDecrement(&o->refs); if (!r) delete o; return r; }
    } inner;
    IUnknown* outer;
    LONG refs = 1;
    bool initialized = false, locked = false;
    UINT32 channels = 0;
    LoudnessCompressor dsp;

    // Settings go from the watcher thread to the audio thread one 32-bit value at a time.
    volatile LONG live[kParamCount];
    HANDLE stopEvent = NULL, thread = NULL;
    HANDLE mapping = NULL; MeterBlock* meter = NULL;

    HRESULT innerQuery(REFIID iid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (iid == IID_IUnknown) *ppv = &inner;
        else if (iid == kIID_APO) *ppv = static_cast<IAudioProcessingObject*>(this);
        else if (iid == kIID_APO_RT) *ppv = static_cast<IAudioProcessingObjectRT*>(this);
        else if (iid == kIID_APO_Config) *ppv = static_cast<IAudioProcessingObjectConfiguration*>(this);
        else if (iid == kIID_SysFx) *ppv = static_cast<IAudioSystemEffects*>(this);
        else { *ppv = NULL; return E_NOINTERFACE; }
        ((IUnknown*)*ppv)->AddRef();
        return S_OK;
    }

    static LONG bits(float f) { LONG l; memcpy(&l, &f, 4); return l; }
    void publish(const Settings& s) { for (int i = 0; i < kParamCount; i++) InterlockedExchange(&live[i], bits(s.*kParams[i].field)); }
    Settings current() const {
        Settings s;
        for (int i = 0; i < kParamCount; i++) { LONG l = live[i]; memcpy(&(s.*kParams[i].field), &l, 4); }
        return s;
    }

    static DWORD WINAPI watch(void* p) {
        LoudnessApo* self = (LoudnessApo*)p;
        HKEY key;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return 0;
        HANDLE changed = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE waits[2] = { self->stopEvent, changed };
        while (changed) {
            // Subscribe first, then read, so that no change is missed in between.
            if (RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed, TRUE) != ERROR_SUCCESS) break;
            Settings s; readSettings(key, s); self->publish(s);
            if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
        }
        if (changed) CloseHandle(changed);
        RegCloseKey(key);
        return 0;
    }

    void openMeter() {
        if (meter) return;
        // The audio engine writes, signed-in users may only read.
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GA;;;S-1-5-33)(A;;GR;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) return;
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(MeterBlock), METER_NAME);
        LocalFree(sa.lpSecurityDescriptor);
        if (mapping) meter = (MeterBlock*)MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(MeterBlock));
    }

    static bool usable(IAudioMediaType* t, UNCOMPRESSEDAUDIOFORMAT& f) {
        return t && SUCCEEDED(t->GetUncompressedAudioFormat(&f)) && f.guidFormatType == kFormatFloat
            && f.dwBytesPerSampleContainer == 4 && f.dwValidBitsPerSample == 32
            && f.dwSamplesPerFrame >= 1 && f.dwSamplesPerFrame <= (DWORD)LoudnessCompressor::kMaxChannels;
    }
    static bool same(const UNCOMPRESSEDAUDIOFORMAT& a, const UNCOMPRESSEDAUDIOFORMAT& b) {
        return a.dwSamplesPerFrame == b.dwSamplesPerFrame && a.fFramesPerSecond == b.fFramesPerSecond;
    }
    HRESULT negotiate(IAudioMediaType* opposite, IAudioMediaType* requested, IAudioMediaType** result) {
        if (!requested || !result) return E_POINTER;
        *result = NULL;
        UNCOMPRESSEDAUDIOFORMAT r, o;
        const bool rOk = usable(requested, r), oOk = usable(opposite, o);
        if (rOk && (!opposite || (oOk && same(r, o)))) { requested->AddRef(); *result = requested; return S_OK; }
        if (oOk) { opposite->AddRef(); *result = opposite; return S_FALSE; }   // suggest the other side's format
        return APOERR_FORMAT_NOT_SUPPORTED;
    }

public:
    LoudnessApo(IUnknown* o) { inner.o = this; outer = o ? o : &inner; publish(Settings()); InterlockedIncrement(&g_objects); }
    ~LoudnessApo() {
        if (thread) { SetEvent(stopEvent); WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
        if (stopEvent) CloseHandle(stopEvent);
        if (meter) UnmapViewOfFile(meter);
        if (mapping) CloseHandle(mapping);
        InterlockedDecrement(&g_objects);
    }
    IUnknown* innerUnknown() { return &inner; }

    STDMETHODIMP QueryInterface(REFIID iid, void** ppv) override { return outer->QueryInterface(iid, ppv); }
    STDMETHODIMP_(ULONG) AddRef() override { return outer->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return outer->Release(); }

    STDMETHODIMP Reset() override { if (locked) dsp.reset(); return S_OK; }
    STDMETHODIMP GetLatency(HNSTIME* t) override { if (!t) return E_POINTER; *t = 0; return S_OK; }
    STDMETHODIMP GetRegistrationProperties(APO_REG_PROPERTIES** pp) override {
        if (!pp) return E_POINTER;
        APO_REG_PROPERTIES* p = (APO_REG_PROPERTIES*)CoTaskMemAlloc(sizeof *p);
        *pp = p;
        if (!p) return E_OUTOFMEMORY;
        memset(p, 0, sizeof *p);
        p->clsid = CLSID_LoudnessApo; p->Flags = kApoFlags;
        lstrcpynW(p->szFriendlyName, APP_NAME, 256);
        p->u32MajorVersion = 1;
        p->u32MinInputConnections = p->u32MaxInputConnections = p->u32MinOutputConnections = p->u32MaxOutputConnections = 1;
        p->u32MaxInstances = 0xFFFFFFFF; p->u32NumAPOInterfaces = 1; p->iidAPOInterfaceList[0] = kIID_APO;
        return S_OK;
    }
    STDMETHODIMP Initialize(UINT32 cb, BYTE* data) override {
        if (initialized) return APOERR_ALREADY_INITIALIZED;
        if ((!data && cb) || (data && cb < sizeof(APOInitBaseStruct))) return E_INVALIDARG;
        initialized = true;
        return S_OK;
    }
    STDMETHODIMP IsInputFormatSupported(IAudioMediaType* o, IAudioMediaType* r, IAudioMediaType** s) override { return negotiate(o, r, s); }
    STDMETHODIMP IsOutputFormatSupported(IAudioMediaType* o, IAudioMediaType* r, IAudioMediaType** s) override { return negotiate(o, r, s); }
    STDMETHODIMP GetInputChannelCount(UINT32* n) override { if (!n) return E_POINTER; if (!locked) return APOERR_NOT_INITIALIZED; *n = channels; return S_OK; }

    STDMETHODIMP LockForProcess(UINT32 nIn, APO_CONNECTION_DESCRIPTOR** in, UINT32 nOut, APO_CONNECTION_DESCRIPTOR** out) override {
        if (!initialized) return APOERR_NOT_INITIALIZED;
        if (locked) return APOERR_APO_LOCKED;
        if (nIn != 1 || nOut != 1) return APOERR_NUM_CONNECTIONS_INVALID;
        if (!in || !out || !in[0] || !out[0]) return E_POINTER;
        UNCOMPRESSEDAUDIOFORMAT fi, fo;
        if (!usable(in[0]->pFormat, fi) || !usable(out[0]->pFormat, fo) || !same(fi, fo)) return APOERR_INVALID_CONNECTION_FORMAT;
        if (!thread) {
            HKEY key;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_SETTINGS, 0, KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
                Settings s; readSettings(key, s); publish(s); RegCloseKey(key);
            }
            if (!stopEvent) stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (stopEvent) thread = CreateThread(NULL, 0, watch, this, 0, NULL);
        }
        openMeter();
        dsp.set(current());
        if (!dsp.prepare(fi.fFramesPerSecond, fi.dwSamplesPerFrame, fi.dwChannelMask)) return APOERR_INVALID_CONNECTION_FORMAT;
        channels = fi.dwSamplesPerFrame;
        if (meter) { meter->sampleRate = (LONG)fi.fFramesPerSecond; meter->channels = channels; meter->magic = kMeterMagic; }
        locked = true;
        return S_OK;
    }
    STDMETHODIMP UnlockForProcess() override { if (!locked) return APOERR_ALREADY_UNLOCKED; locked = false; return S_OK; }

    STDMETHODIMP_(UINT32) CalcInputFrames(UINT32 n) override { return n; }
    STDMETHODIMP_(UINT32) CalcOutputFrames(UINT32 n) override { return n; }

    // Real-time thread: no locks, no allocation, no system calls beyond GetTickCount.
    STDMETHODIMP_(void) APOProcess(UINT32, APO_CONNECTION_PROPERTY** in, UINT32, APO_CONNECTION_PROPERTY** out) override {
        const UINT32 frames = in[0]->u32ValidFrameCount;
        const APO_BUFFER_FLAGS flags = in[0]->u32BufferFlags;
        out[0]->u32ValidFrameCount = frames;
        if (!locked || flags == BUFFER_INVALID) { out[0]->u32BufferFlags = flags; return; }
        float* src = (float*)in[0]->pBuffer;
        float* dst = (float*)out[0]->pBuffer;

        const unsigned csr = _mm_getcsr();
        _mm_setcsr(csr | 0x8040);                       // flush denormals while processing
        if (flags == BUFFER_SILENT) memset(src, 0, (size_t)frames * channels * sizeof(float));
        dsp.set(current());
        dsp.process(src, dst, frames);
        _mm_setcsr(csr);
        out[0]->u32BufferFlags = flags;                 // silence in is silence out

        if (meter) {
            const LoudnessCompressor::Meters& m = dsp.getMeters();
            meter->inputDb = m.inputDb; meter->gainDb = m.gainDb; meter->reductionDb = m.reductionDb;
            meter->limiterDb = m.limiterDb; meter->outputPeak = m.outputPeak;
            meter->heartbeat = (LONG)GetTickCount();
        }
    }
};

struct Factory final : public IClassFactory {
    STDMETHODIMP QueryInterface(REFIID iid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) { *ppv = this; return S_OK; }
        *ppv = NULL; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        if (outer && iid != IID_IUnknown) return CLASS_E_NOAGGREGATION;
        LoudnessApo* o = new (std::nothrow) LoudnessApo(outer);
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->innerUnknown()->QueryInterface(iid, ppv);
        o->innerUnknown()->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override { if (lock) InterlockedIncrement(&g_objects); else InterlockedDecrement(&g_objects); return S_OK; }
};
static Factory g_factory;

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** ppv) {
    if (clsid != CLSID_LoudnessApo) { if (ppv) *ppv = NULL; return CLASS_E_CLASSNOTAVAILABLE; }
    return g_factory.QueryInterface(iid, ppv);
}
extern "C" HRESULT WINAPI DllCanUnloadNow() { return g_objects ? S_FALSE : S_OK; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void*) { if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
