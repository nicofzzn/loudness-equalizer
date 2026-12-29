#include "../src/dsp.h"
#include <cstdio>
#include <vector>
#include <cstdlib>
#include <chrono>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("%s  ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); puts(""); if (!ok_) fails++; } while (0)
typedef std::vector<float> V;
static V sine(float db, float sec, float fs = 48000, int ch = 2, float f = 1000) {
    V v((size_t)(sec * fs) * ch); float a = std::pow(10.f, db / 20);
    for (size_t i = 0; i < v.size(); i++) v[i] = a * std::sin(2 * M_PI * f * (i / ch) / fs);
    return v;
}
static float rmsDb(const V& v, size_t from) { double s = 0; for (size_t i = from; i < v.size(); i++) s += v[i] * v[i]; return 10 * std::log10(s / (v.size() - from)); }
static V run(const V& in, Settings s, float fs = 48000, int ch = 2, int block = 480) {
    LoudnessCompressor d; d.set(s); d.prepare(fs, ch, 0); d.reset(); V o(in.size());
    size_t fr = in.size() / ch;
    for (size_t i = 0; i < fr; i += block) d.process(&in[i * ch], &o[i * ch], std::min<size_t>(block, fr - i));
    return o;
}
int main() {
    const Settings s = { 1, -40, 4, 12, 10, 500, 18 };
    { // latency: an impulse must come out on the very same sample
        V in(9600); in[2000] = in[2001] = 0.01f; V o = run(in, s); size_t first = 0;
        while (first < o.size() && o[first] == 0) first++;
        CHECK(first == 2000, "impulse in at frame 1000 comes out at frame %zu", first / 2);
        size_t nz = 0; for (float x : o) nz += x != 0; CHECK(nz == 2, "impulse is not smeared (%zu non-zero samples)", nz);
        // causality: changing the future must not change the past
        V a = sine(-20, 1), b = a; for (size_t i = 48000; i < b.size(); i++) b[i] = 0.9f;
        V oa = run(a, s), ob = run(b, s); CHECK(!memcmp(oa.data(), ob.data(), 48000 * 4), "no lookahead: future input does not affect past output");
    }
    { V in = sine(-15, 1); V a = run(in, s, 48000, 2, 480), b = run(in, s, 48000, 2, 1), c = run(in, s, 48000, 2, 137);
      CHECK(a == b && a == c, "output is identical for any buffer size"); }
    { // static curve through real audio, slow release so ripple is negligible
        bool ok = true; float worst = 0;
        for (float r : {1.f, 2.f, 4.f, 20.f}) for (float kn : {0.f, 12.f}) for (float t : {-50.f, -30.f}) for (float l : {-70.f, -45.f, -30.f, -10.f}) {
            Settings q; q.ratio = r; q.knee = kn; q.threshold = t; q.makeup = 3; q.release = 1000; q.attack = 5;
            V in = sine(l, 4); V o = run(in, q);
            float lufs = l;                         // stereo 1 kHz sine: peak dBFS ~ LUFS
            float expect = curveGain(lufs, t, r, kn) + 3, got = rmsDb(o, o.size() / 2) - rmsDb(in, in.size() / 2);
            float e = std::fabs(got - expect); if (e > worst) worst = e; if (e > 0.5f) { ok = false; printf("  r%g k%g t%g l%g expect %.2f got %.2f\n", r, kn, t, l, expect, got); } }
        CHECK(ok, "threshold/ratio/knee/makeup match the curve (worst error %.2f dB)", worst); }
    { // timing: time to reach 63%% of the gain change
        for (float at : {1.f, 20.f, 100.f}) { Settings q; q.attack = at; q.knee = 0; q.makeup = 0; q.threshold = -40; q.release = 5000;
            LoudnessCompressor d; d.set(q); d.prepare(48000, 2, 0); d.reset(); V in = sine(-10, 2), o(in.size());
            float full = curveGain(-10, -40, 4, 0), ms = -1;
            for (size_t i = 0; i < in.size() / 2; i++) { d.process(&in[i * 2], &o[i * 2], 1); if (ms < 0 && d.getMeters().reductionDb < .632f * full) ms = i / 48.f; }
            CHECK(ms > at * .7f && ms < at * 2.6f + 1, "attack %g ms measured %.1f ms", at, ms); }
        for (float re : {50.f, 500.f, 2000.f}) { Settings q; q.release = re; q.attack = 1; q.makeup = 0;
            LoudnessCompressor d; d.set(q); d.prepare(48000, 2, 0); d.reset(); V in = sine(-10, 1), o(in.size()); d.process(&in[0], &o[0], 48000);
            float st = d.getMeters().reductionDb, z[2] = {}, ms = -1; for (int i = 0; i < 480000 && ms < 0; i++) { d.process(z, z, 1); if (d.getMeters().reductionDb > .368f * st) ms = i / 48.f; }
            CHECK(ms > re * .9f && ms < re * 1.2f + 25, "release %g ms measured %.1f ms", re, ms); } }
    { Settings q; q.makeup = 40; V in(96000); srand(1); for (size_t i = 0; i < in.size(); i++) in[i] = i < 48000 ? 1e-4f : (rand() / (float)RAND_MAX * 2 - 1) * 2; V o = run(in, q);
      float p = 0; for (float x : o) p = std::max(p, std::fabs(x)); CHECK(p <= LoudnessCompressor::kCeiling, "worst-case burst never clips (peak %.3f)", p); }
    { Settings q; q.enabled = 0; V in = sine(-3, 1); CHECK(run(in, q) == in, "switched off is bit-exact pass-through"); }
    { V in = sine(-20, 1); in[5000] = NAN; in[5001] = INFINITY; V o = run(in, s); bool ok = true; for (float x : o) ok &= std::isfinite(x); CHECK(ok && rmsDb(o, 48000) > -40, "recovers from NaN/Inf input"); }
    { V q = run(sine(-45, 3), s), l = run(sine(-5, 3), s); float d = rmsDb(l, 144000) - rmsDb(q, 144000); float e = 40 + curveGain(-5, -40, 4, 12) - curveGain(-45, -40, 4, 12); CHECK(std::fabs(d - e) < .3f, "4:1 at -40 dB shrinks a 40 dB loudness gap to %.1f dB (curve says %.1f)", d, e); }
    { float g0 = 0; bool ok = true; for (float fs : {44100.f, 48000.f, 96000.f, 192000.f}) { V in = sine(-20, 2, fs), o = run(in, s, fs); float g = rmsDb(o, o.size() / 2) - rmsDb(in, in.size() / 2); if (!g0) g0 = g; ok &= std::fabs(g - g0) < .2f; } CHECK(ok, "same gain at 44.1/48/96/192 kHz"); }
    { V in(48000 * 6); for (size_t i = 0; i < 48000; i++) in[i * 6 + 3] = .5f * std::sin(i * .01f); LoudnessCompressor d; d.prepare(48000, 6, 0x3f); V o(in.size()); d.process(&in[0], &o[0], 48000); CHECK(d.getMeters().reductionDb == 0, "5.1: LFE does not trigger the compressor"); }
    { Settings d; CHECK(d.attack == .1f && d.release == 150 && d.ratio == 5, "default matches the short Windows release (0.1 ms, 150 ms, 5:1)");
      for (float f : {40.f, 100.f, 1000.f}) { V o = run(sine(-20, 2, 48000, 2, f), d); double a = 0, b = 0, e = 0; for (int i = 48000; i < 96000; i++) { double w = 2 * M_PI * f * i / 48000, x = o[2 * i]; a += x * std::sin(w); b += x * std::cos(w); e += x * x; }
        double fund = (a * a + b * b) / 24000, thd = 100 * std::sqrt(std::fmax(0, e / fund - 1)); CHECK(thd < 1.5, "default preset: %g Hz tone distortion %.2f%%", f, thd); } }
    { LoudnessCompressor d; CHECK(!d.prepare(48000, 0, 0) && !d.prepare(48000, 33, 0) && !d.prepare(NAN, 2, 0), "rejects invalid formats"); }
    { V in = sine(-15, 60), o(in.size()); LoudnessCompressor d; d.prepare(48000, 2, 3); auto t = std::chrono::steady_clock::now(); for (size_t i = 0; i < in.size(); i += 960) d.process(&in[i], &o[i], 480);
      double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); CHECK(sec < 3, "CPU: %.2f%% of one core for 48 kHz stereo", sec / 60 * 100); }
    printf("%d failed\n", fails); return fails != 0;
}
