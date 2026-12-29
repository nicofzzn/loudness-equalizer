// Settings shared by the control app and the audio component.
#pragma once
#include <cmath>
#include <cstdint>

struct Settings {
    float enabled   = 1;
    float threshold = -40;   // LUFS-style loudness, dB
    float ratio     = 5;     // N:1
    float knee      = 12;    // dB, total width
    float attack    = 0.1f;   // ms
    float release   = 150;   // ms
    float makeup    = 18;    // dB
};

struct ParamInfo { const wchar_t* key; const wchar_t* label; const wchar_t* unit; float lo, hi, def; bool logScale; float Settings::*field; };

// Index 0 is the on/off switch, 1..6 are the sliders.
static const ParamInfo kParams[] = {
    { L"Enabled",   L"Enabled",   L"",   0,    1,    1,   false, &Settings::enabled   },
    { L"Threshold", L"Threshold", L"dB", -70,  0,    -40, false, &Settings::threshold },
    { L"Ratio",     L"Ratio",     L":1", 1,    20,   5,   true,  &Settings::ratio     },
    { L"Knee",      L"Knee",      L"dB", 0,    30,   12,  false, &Settings::knee      },
    { L"Attack",    L"Attack",    L"ms", 0.1f, 200,  0.1f, true,  &Settings::attack    },
    { L"Release",   L"Release",   L"ms", 10,   5000, 150, true,  &Settings::release   },
    { L"Makeup",    L"Makeup",    L"dB", 0,    40,   18,  false, &Settings::makeup    },
};
static const int kParamCount = 7;

inline float clampParam(int i, float v) {
    const ParamInfo& p = kParams[i];
    if (!(v >= p.lo)) return p.lo;   // also catches NaN
    return v > p.hi ? p.hi : v;
}

// Values are stored in the registry as signed thousandths in a REG_DWORD.
inline uint32_t toReg(float v)      { return (uint32_t)(int32_t)std::lround(v * 1000.0f); }
inline float    fromReg(uint32_t d) { return (float)(int32_t)d / 1000.0f; }

// Static compressor curve: gain change in dB (<= 0) for a given level, before makeup.
inline float curveGain(float level, float threshold, float ratio, float knee) {
    const float slope = 1.0f / ratio - 1.0f;
    const float over = level - threshold;
    if (2 * over <= -knee) return 0;
    if (2 * over < knee) { const float t = over + knee / 2; return slope * t * t / (2 * knee); }
    return slope * over;
}
