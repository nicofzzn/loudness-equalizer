// Names and layouts shared by the app and the audio component.
#pragma once
#include <windows.h>

// {5D1B7C1E-3F0A-4C57-9E53-8B1A6C2F7D41}
static const GUID CLSID_LoudnessApo = { 0x5d1b7c1e, 0x3f0a, 0x4c57, { 0x9e, 0x53, 0x8b, 0x1a, 0x6c, 0x2f, 0x7d, 0x41 } };
#define APO_CLSID_STR   L"{5D1B7C1E-3F0A-4C57-9E53-8B1A6C2F7D41}"
#define APP_NAME        L"Loudness Equalizer"
#define APP_VERSION     L"1.0.1"
#define REG_ROOT        L"SOFTWARE\\LoudnessEqualizer"
#define REG_SETTINGS    REG_ROOT L"\\Settings"
#define REG_DEVICES     REG_ROOT L"\\Devices"
#define METER_NAME      L"Global\\LoudnessEqualizerMeter1"

// Written by the audio component, read by the app. Plain aligned 32-bit fields, no locking.
struct MeterBlock {
    volatile LONG magic;            // 'LEQ1'
    volatile LONG heartbeat;        // GetTickCount() of the last processed buffer
    volatile LONG sampleRate, channels;
    volatile float inputDb, gainDb, reductionDb, limiterDb, outputPeak;
    volatile LONG reserved[7];
};
static const LONG kMeterMagic = 0x3151454C;
