// Minimal declarations of the documented Windows Audio Processing Object interfaces.
// mingw-w64 does not ship audioenginebaseapo.h. IIDs, method order and struct layouts follow
// the Windows SDK (10.0.28000).
#pragma once
#include <windows.h>
#include <unknwn.h>
#include <mmreg.h>
#include <audioapotypes.h>

struct UNCOMPRESSEDAUDIOFORMAT { GUID guidFormatType; DWORD dwSamplesPerFrame, dwBytesPerSampleContainer, dwValidBitsPerSample; FLOAT fFramesPerSecond; DWORD dwChannelMask; };

struct IAudioMediaType : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType*, DWORD*) = 0;
    virtual const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT*) = 0;
};

enum APO_CONNECTION_BUFFER_TYPE { APO_CONNECTION_BUFFER_TYPE_ALLOCATED, APO_CONNECTION_BUFFER_TYPE_EXTERNAL, APO_CONNECTION_BUFFER_TYPE_DEPENDANT };
struct APO_CONNECTION_DESCRIPTOR { APO_CONNECTION_BUFFER_TYPE Type; UINT_PTR pBuffer; UINT32 u32MaxFrameCount; IAudioMediaType* pFormat; UINT32 u32Signature; };
struct APO_REG_PROPERTIES {
    CLSID clsid; UINT32 Flags; WCHAR szFriendlyName[256]; WCHAR szCopyrightInfo[256];
    UINT32 u32MajorVersion, u32MinorVersion, u32MinInputConnections, u32MaxInputConnections, u32MinOutputConnections, u32MaxOutputConnections, u32MaxInstances, u32NumAPOInterfaces;
    IID iidAPOInterfaceList[1];
};
struct APOInitBaseStruct { UINT32 cbSize; CLSID clsid; };

// INPLACE | SAMPLESPERFRAME_MUST_MATCH | FRAMESPERSECOND_MUST_MATCH | BITSPERSAMPLE_MUST_MATCH
static const UINT32 kApoFlags = 0xF;

struct IAudioProcessingObjectRT : public IUnknown {
    virtual void   STDMETHODCALLTYPE APOProcess(UINT32, APO_CONNECTION_PROPERTY**, UINT32, APO_CONNECTION_PROPERTY**) = 0;
    virtual UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32) = 0;
    virtual UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32) = 0;
};
struct IAudioProcessingObjectConfiguration : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE LockForProcess(UINT32, APO_CONNECTION_DESCRIPTOR**, UINT32, APO_CONNECTION_DESCRIPTOR**) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnlockForProcess() = 0;
};
struct IAudioProcessingObject : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Reset() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRegistrationProperties(APO_REG_PROPERTIES**) = 0;
    virtual HRESULT STDMETHODCALLTYPE Initialize(UINT32, BYTE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsInputFormatSupported(IAudioMediaType*, IAudioMediaType*, IAudioMediaType**) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(IAudioMediaType*, IAudioMediaType*, IAudioMediaType**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32*) = 0;
};
struct IAudioSystemEffects : public IUnknown {};

static const IID kIID_APO_RT     = { 0x9E1D6A6D, 0xDDBC, 0x4E95, { 0xA4, 0xC7, 0xAD, 0x64, 0xBA, 0x37, 0x84, 0x6C } };
static const IID kIID_APO_Config = { 0x0E5ED805, 0xABA6, 0x49c3, { 0x8F, 0x9A, 0x2B, 0x8C, 0x88, 0x9C, 0x4F, 0xA8 } };
static const IID kIID_APO        = { 0xFD7F2B29, 0x24D0, 0x4b5c, { 0xB1, 0x77, 0x59, 0x2C, 0x39, 0xF9, 0xCA, 0x10 } };
static const IID kIID_SysFx      = { 0x5FA00F27, 0xADD6, 0x499a, { 0x8A, 0x9D, 0x6B, 0x98, 0x52, 0x1F, 0xA7, 0x5B } };
static const GUID kFormatFloat   = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

#define APOERR_ALREADY_INITIALIZED       ((HRESULT)0x887D0001)
#define APOERR_NOT_INITIALIZED           ((HRESULT)0x887D0002)
#define APOERR_FORMAT_NOT_SUPPORTED      ((HRESULT)0x887D0003)
#define APOERR_ALREADY_UNLOCKED          ((HRESULT)0x887D0006)
#define APOERR_NUM_CONNECTIONS_INVALID   ((HRESULT)0x887D0007)
#define APOERR_INVALID_CONNECTION_FORMAT ((HRESULT)0x887D0009)
#define APOERR_APO_LOCKED                ((HRESULT)0x887D000A)
