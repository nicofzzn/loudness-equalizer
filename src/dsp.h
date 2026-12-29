// Zero-latency loudness compressor. Output sample n depends only on input samples <= n and is
// written in the same call, so no delay is added: there is no lookahead and no block buffering.
//
//   input --+------------------------------------------> x gain -> peak limiter -> output
//           +-> K-weighting -> mean square -> dB curve -> attack/release -> + makeup --^
//
// The filters sit only in the detector path, so the audio itself gets no phase shift either.
#pragma once
#include "settings.h"
#include <cmath>
#include <cstring>

class LoudnessCompressor {
public:
    static const int kMaxChannels = 32;
    static constexpr float kCeiling = 0.944f;   // -0.5 dBFS

    struct Meters { float inputDb, gainDb, reductionDb, limiterDb, outputPeak; };

    // Returns false when the format cannot be processed.
    bool prepare(float sampleRate, int channels, uint32_t channelMask) {
        if (!(sampleRate >= 8000 && sampleRate <= 768000) || channels < 1 || channels > kMaxChannels) return false;
        fs = sampleRate; ch = channels;
        // The LFE channel does not count towards loudness (ITU-R BS.1770).
        lfe = -1;
        if (channelMask & 0x8) lfe = __builtin_popcount(channelMask & 0x7);
        else if (!channelMask && (channels == 6 || channels == 8)) lfe = 3;
        if (lfe >= channels || channels == 1) lfe = -1;

        const double pi = 3.14159265358979323846;
        { // high shelf
            const double K = std::tan(pi * 1681.974450955533 / fs), Q = 0.7071752369554196;
            const double Vh = std::pow(10.0, 3.999843853973347 / 20), Vb = std::pow(Vh, 0.4996667741545416);
            const double a0 = 1 + K / Q + K * K;
            shelf = { (Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                      2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
        }
        { // high pass
            const double K = std::tan(pi * 38.13547087602444 / fs), Q = 0.5003270373238773;
            const double a0 = 1 + K / Q + K * K;
            hipass = { 1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
        }
        smoothCoef = coef(20);
        limRelease = 1 - coef(60);
        set(cur, true);
        reset();
        return true;
    }

    void reset() {
        std::memset(state, 0, sizeof state);
        power = 0; reductionDb = 0; limGain = 1;
        makeupDb = cur.makeup; mix = cur.enabled > 0.5f ? 1.0f : 0.0f;
        meters = { -120, 0, 0, 0, 0 };
    }

    void set(const Settings& s, bool force = false) {
        if (!force && std::memcmp(&s, &cur, sizeof s) == 0) return;
        cur = s;
        for (int i = 0; i < kParamCount; i++) cur.*kParams[i].field = clampParam(i, cur.*kParams[i].field);
        attackCoef = coef(cur.attack);
        releaseCoef = coef(cur.release);
        // The averaging window never outlasts the attack, so a short attack stays short.
        powerCoef = coef(cur.attack < 5 ? cur.attack : 5);
    }

    // Interleaved float audio. in and out may be the same buffer.
    void process(const float* in, float* out, unsigned frames) {
        const float target = cur.enabled > 0.5f ? 1.0f : 0.0f;
        float peakIn = 0, peakOut = 0, minLim = 1, level = -120;
        float totalDb = 0;
        for (unsigned n = 0; n < frames; n++, in += ch, out += ch) {
            float x[kMaxChannels];
            double sum = 0; float peak = 0;
            for (int c = 0; c < ch; c++) {
                float v = in[c];
                if (!(std::fabs(v) < 1e4f)) v = 0;      // drop NaN, Inf and garbage
                x[c] = v;
                const float a = std::fabs(v);
                if (a > peak) peak = a;
                if (c != lfe) {
                    const double w = run(hipass, state[c][1], run(shelf, state[c][0], v));
                    sum += w * w;
                }
            }
            if (peak > peakIn) peakIn = peak;

            power = sum + powerCoef * (power - sum);
            level = power > 1e-12 ? (float)(-0.691 + 10 * std::log10(power)) : -120.0f;

            const float want = curveGain(level, cur.threshold, cur.ratio, cur.knee);
            const float k = want < reductionDb ? attackCoef : releaseCoef;
            reductionDb = want + k * (reductionDb - want);
            makeupDb = cur.makeup + smoothCoef * (makeupDb - cur.makeup);

            mix = target + smoothCoef * (mix - target);
            if (std::fabs(mix - target) < 1e-4f) mix = target;
            if (mix == 0) {                             // switched off: bit-exact pass-through
                for (int c = 0; c < ch; c++) out[c] = x[c];
                if (peak > peakOut) peakOut = peak;
                limGain = 1;
                continue;
            }

            totalDb = reductionDb + makeupDb;
            const float g = 1 + mix * (std::pow(10.0f, totalDb / 20) - 1);

            // Instant-attack limiter: catches the peaks that arrive before the attack has reacted.
            limGain += (1 - limGain) * limRelease;
            if (peak * g * limGain > kCeiling) limGain = kCeiling / (peak * g);
            if (limGain < minLim) minLim = limGain;

            const float total = g * limGain;
            for (int c = 0; c < ch; c++) {
                float y = x[c] * total;
                if (y > kCeiling) y = kCeiling; else if (y < -kCeiling) y = -kCeiling;  // rounding guard
                out[c] = y;
            }
            if (peak * total > peakOut) peakOut = peak * total;
        }
        meters.inputDb = level;
        meters.reductionDb = reductionDb;
        meters.gainDb = totalDb;
        meters.limiterDb = 20 * std::log10(minLim);
        meters.outputPeak = peakOut;
    }

    const Meters& getMeters() const { return meters; }

private:
    struct Biquad { double b0, b1, b2, a1, a2; };
    static double run(const Biquad& f, double* z, double x) {
        const double y = f.b0 * x + z[0];
        z[0] = f.b1 * x - f.a1 * y + z[1];
        z[1] = f.b2 * x - f.a2 * y;
        return y;
    }
    float coef(float ms) const { return std::exp(-1000.0f / (ms * fs)); }

    float fs = 48000; int ch = 2, lfe = -1;
    Settings cur;
    Biquad shelf{}, hipass{};
    double state[kMaxChannels][2][2] = {};
    double power = 0;
    float attackCoef = 0, releaseCoef = 0, powerCoef = 0, smoothCoef = 0, limRelease = 0;
    float reductionDb = 0, makeupDb = 0, limGain = 1, mix = 1;
    Meters meters{};
};
