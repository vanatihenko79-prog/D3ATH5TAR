#pragma once
// DEATHSTAR DSP: plain C++ (no JUCE) so it can be unit-tested anywhere.
#include "Params.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ds
{
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

inline float sanitize (float x) { return std::isfinite (x) ? x : 0.0f; }
inline float clampf (float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
inline float db2lin (float db) { return std::pow (10.0f, db * 0.05f); }
inline float coefFromHz (float fc, float sr) { return 1.0f - std::exp (-kTwoPi * clampf (fc, 0.01f, sr * 0.45f) / sr); }
inline float coefFromSec (float t, float sr) { return 1.0f - std::exp (-1.0f / (t * sr)); }
inline float softLimit (float x)
{
    const float a = std::abs (x);
    if (a < 0.8f) return x;
    const float y = 0.8f + 0.2f * std::tanh ((a - 0.8f) / 0.2f);
    return x < 0 ? -y : y;
}

struct Rng
{
    uint32_t s = 22222u;
    float next01() { s = s * 1664525u + 1013904223u; return (float) (s >> 8) * (1.0f / 16777216.0f); }
    float bip() { return next01() * 2.0f - 1.0f; }
};

// Global key, scale and host clock (shared with every module)
inline const float kDivBeats[13] = { 0.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 1.5f, 0.75f, 0.375f, 2.0f / 3.0f, 1.0f / 3.0f, 1.0f / 6.0f };
struct Tonal
{
    int key = 9, n = 7;
    int sc[12] = { 0, 2, 3, 5, 7, 8, 10, 0, 0, 0, 0, 0 };
    bool mask[12] = {};
    float bpm = 120.0f; double ppq = 0.0;                         // running host position in quarter notes
    float mCut = 1.0f, mDrv = 0.0f, mRate = 1.0f, mDly = 1.0f; int mDeg = 0;   // 16-step modulator outputs

    void set (int k, int scaleIdx)
    {
        static const int T[8][12] = { { 0,2,4,5,7,9,11,0,0,0,0,0 }, { 0,2,3,5,7,8,10,0,0,0,0,0 }, { 0,2,3,5,7,9,10,0,0,0,0,0 },
                                      { 0,1,3,5,7,8,10,0,0,0,0,0 }, { 0,2,3,5,7,8,11,0,0,0,0,0 }, { 0,1,2,3,4,5,6,7,8,9,10,11 },
                                      { 0,2,3,5,7,9,11,0,0,0,0,0 }, { 0,3,5,7,10,0,0,0,0,0,0,0 } };
        static const int N[8] = { 7, 7, 7, 7, 7, 12, 7, 5 };
        scaleIdx = std::min (7, std::max (0, scaleIdx));
        key = std::min (11, std::max (0, k));
        n = N[scaleIdx];
        for (int i = 0; i < 12; ++i) { sc[i] = T[scaleIdx][i]; mask[i] = false; }
        for (int i = 0; i < n; ++i) mask[sc[i]] = true;
    }
    int semi (int d) const                                          // semitones above the key root for scale degree d
    {
        const int o = (int) std::floor ((float) d / (float) n);
        return sc[d - o * n] + 12 * o;
    }
    bool in (int midi) const { return mask[((midi - key) % 12 + 12) % 12]; }
    int degreeOf (float midi) const                                 // nearest scale degree of a (possibly off-scale) note
    {
        const float rel = midi - (float) key;
        const int oct = (int) std::floor (rel / 12.0f);
        const float pc = rel - 12.0f * (float) oct;
        int best = 0; float bd = 99.0f;
        for (int i = 0; i <= n; ++i)
        {
            const float sv = i < n ? (float) sc[i] : 12.0f + (float) sc[0];
            const float d = std::abs (pc - sv);
            if (d < bd) { bd = d; best = i; }
        }
        return oct * n + best;
    }
    float phase (int div, float& acc, float rate, float sr) const   // 0..1 LFO phase: free-running, or locked to the host grid
    {
        if (div <= 0 || div > 12) { acc += rate / sr; if (acc >= 1.0f) acc -= 1.0f; return acc; }
        const double c = ppq / (double) kDivBeats[div];
        return (float) (c - std::floor (c));
    }
};
inline float snapHz (float hz, const Tonal& t)
{
    const float m = 69.0f + 12.0f * std::log2 (std::max (1.0f, hz) / 440.0f);
    const int c = (int) std::lround (m);
    for (int d = 0; d < 7; ++d)
    {
        if (t.in (c + d)) return 440.0f * std::exp2 ((float) (c + d - 69) / 12.0f);
        if (t.in (c - d)) return 440.0f * std::exp2 ((float) (c - d - 69) / 12.0f);
    }
    return hz;
}

struct Ladder
{
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0;
    void reset() { b0 = b1 = b2 = b3 = b4 = 0; }
    float process (float in, float fc, float res)
    {
        float q = 1.0f - fc;
        const float p = fc + 0.8f * fc * q;
        const float f = p + p - 1.0f;
        q = res * (1.0f + 0.5f * q * (1.0f - q + 5.6f * q * q));
        in -= q * b4;
        float t1 = b1; b1 = (in + b0) * p - b1 * f;
        float t2 = b2; b2 = (b1 + t1) * p - b2 * f;
        t1 = b3;       b3 = (b2 + t2) * p - b3 * f;
        b4 = (b3 + t1) * p - b4 * f;
        b4 = b4 - b4 * b4 * b4 * 0.166667f;
        b0 = in;
        return b4;
    }
};

struct DelayLine
{
    std::vector<float> b;
    int mask = 0, w = 0;
    void init (int minSize) { int n = 16; while (n < minSize) n <<= 1; b.assign ((size_t) n, 0.0f); mask = n - 1; w = 0; }
    void clear() { std::fill (b.begin(), b.end(), 0.0f); }
    void write (float x) { b[(size_t) w] = x; w = (w + 1) & mask; }
    float read (float d) const
    {
        const float idx = (float) (w - 1) - d;
        const float fl = std::floor (idx);
        const float fr = idx - fl;
        const int i0 = (int) fl;
        const float s0 = b[(size_t) (i0 & mask)], s1 = b[(size_t) ((i0 + 1) & mask)];
        return s0 + (s1 - s0) * fr;
    }
};

// ------------------------------------------------------- IMPERIAL LADDER FILTER
struct FilterFx
{
    Ladder L[2];
    float env = 0, cutS = 2000, lfoPh = 0, atk = 0.01f, rel = 0.001f;
    bool init = false;
    void prepare (float sr) { atk = coefFromSec (0.004f, sr); rel = coefFromSec (0.12f, sr); reset(); }
    void reset() { L[0].reset(); L[1].reset(); env = 0; init = false; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        const int type = (int) p[P_f_type];
        float res = p[P_f_res];
        const float drv = p[P_f_drv];

        const float lvl = (std::abs (l) + std::abs (r)) * 0.5f;
        env += (lvl > env ? atk : rel) * (lvl - env);
        const float lfo = std::cos (kTwoPi * T.phase ((int) p[P_f_sync], lfoPh, p[P_f_rate] * T.mRate, sr)); // peaks on the downbeat when synced
        const float envN = std::min (1.0f, env * 4.0f);

        float target;
        if (type == 4)      { target = 200.0f * std::exp2 (envN * (2.0f + std::abs (p[P_f_env]) * 4.0f)) * (p[P_f_cut] / 2000.0f + 0.3f); res = std::max (res, 0.55f); }
        else if (type == 5) { target = clampf (p[P_f_cut], 300.0f, 2600.0f); res = std::max (res, 0.65f); }
        else                { target = p[P_f_cut] * std::exp2 (p[P_f_env] * envN * 4.0f + p[P_f_lfo] * lfo * 2.5f) * T.mCut; }
        if (p[P_f_kt] > 0.5f && type < 4) target = snapHz (target, T);
        if (! init) { cutS = target; init = true; }
        cutS += (target - cutS) * 0.05f;
        const float fc = clampf (cutS / (0.5f * sr), 0.0005f, 0.92f);

        const float g = 1.0f + drv * 8.0f;
        float in[2] = { l, r }, out[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            const float xs = std::tanh (in[ch] * g) * 0.9f;
            const float lp4 = L[ch].process (xs, fc, res);
            switch (type)
            {
                case 0:  out[ch] = lp4 * 1.4f; break;
                case 1:  out[ch] = L[ch].b2 * 1.2f; break;
                case 2:  out[ch] = (L[ch].b2 - lp4) * 3.0f; break;
                case 3:  out[ch] = xs - lp4; break;
                default: out[ch] = (L[ch].b2 - lp4) * 3.5f; break; // wah voicings
            }
        }
        l = out[0]; r = out[1];
    }
};

// -------------------------------------------------------------- IMPERIAL DRIVE
struct DistFx
{
    float tl[2] = { 0, 0 }, hold[2] = { 0, 0 }, dcx[2] = { 0, 0 }, dcy[2] = { 0, 0 };
    int cnt = 0;
    float lastTone = -1.0f, tcoef = 0.5f;
    void prepare (float) { reset(); }
    void reset() { for (int i = 0; i < 2; ++i) tl[i] = hold[i] = dcx[i] = dcy[i] = 0; cnt = 0; lastTone = -1.0f; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        const int type = (int) p[P_d_type];
        const float drv = clampf (p[P_d_drv] + T.mDrv, 0.0f, 1.0f), mix = p[P_d_mix], tone = p[P_d_tone];
        if (tone != lastTone) { lastTone = tone; tcoef = coefFromHz (400.0f * std::pow (40.0f, tone), sr); }
        const float tc = type == 3 ? tcoef * 0.5f : tcoef;
        const float g = std::exp2 (drv * 5.0f);
        const float lv = std::exp2 (11.0f - drv * 9.0f);
        const int ds = 1 + (int) (drv * drv * 20.0f);

        float in[2] = { l, r }, out[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            const float x = in[ch];
            float y;
            switch (type)
            {
                case 0:  y = std::tanh (x * g) * 0.6f; break;
                case 1:  y = (std::tanh (x * g * 1.2f + 0.25f) - std::tanh (0.25f)) * 0.6f; break;
                case 2:  y = clampf (x * g * 2.0f, -1.0f, 1.0f) * 0.5f; break;
                case 3:  y = std::tanh (x * g * 0.5f) * 0.9f; break;
                case 4:  if (cnt % ds == 0) hold[ch] = std::round (x * lv) / lv; y = hold[ch] * 0.9f; break;
                case 5:  y = (x > 0 ? std::tanh (g * x * 0.5f) : std::tanh (g * x * 0.9f) * 0.8f) * 0.7f - (std::abs (x) < 0.03f ? x * 0.3f : 0.0f); break;
                case 6:  y = (std::tanh (g * x * 1.1f) * 0.85f + 0.15f * std::sin (3.0f * x)) * 0.6f; break;
                default: y = (std::tanh (g * (std::abs (x) * 2.0f - 0.5f) * 0.8f) - 0.2f * std::tanh (g * x)) * 0.6f; break;
            }
            tl[ch] += tc * (y - tl[ch]);
            y = tl[ch];
            const float yb = y - dcx[ch] + 0.995f * dcy[ch];
            dcx[ch] = y; dcy[ch] = yb;
            out[ch] = x + mix * (yb - x);
        }
        if (++cnt >= 1000000) cnt = 0;
        l = out[0]; r = out[1];
    }
};

// --------------------------------------------------- RING MODULATOR / TREMOLO
struct RingFx
{
    float ph = 0, lfoPh = 0, hold = 0, tAcc = 0;
    Rng rng;
    void prepare (float) { reset(); }
    void reset() { ph = lfoPh = hold = 0; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        const int shape = (int) p[P_m_shape];
        lfoPh += p[P_m_fmrate] / sr;
        if (lfoPh >= 1.0f) lfoPh -= 1.0f;
        const float lfo = std::sin (kTwoPi * lfoPh);
        float f = p[P_m_freq];
        if (shape < 4 && p[P_m_kt] > 0.5f && f > 20.0f) f = snapHz (f, T);
        f = clampf (f * std::exp2 (p[P_m_fm] * lfo * 2.0f), 0.1f, sr * 0.4f);
        ph += f / sr;
        if (ph >= 1.0f) { ph -= 1.0f; hold = rng.bip(); }
        const float mix = p[P_m_mix];

        if (shape == 4)
        {
            const float gain = 1.0f - mix * 0.5f * (1.0f - std::cos (kTwoPi * T.phase ((int) p[P_m_sync], tAcc, p[P_m_freq], sr)));
            l *= gain; r *= gain;
            return;
        }
        float car;
        switch (shape)
        {
            case 0:  car = std::sin (kTwoPi * ph); break;
            case 1:  car = ph < 0.5f ? 1.0f : -1.0f; break;
            case 2:  car = 2.0f * ph - 1.0f; break;
            default: car = hold; break;
        }
        l += mix * (l * car - l);
        r += mix * (r * car - r);
    }
};

// ------------------------------------------------------- REACTOR PHASER / UNI-VIBE
struct PhaserFx
{
    float z[2][12] = {};
    float fbS[2] = { 0, 0 };
    float lfoPh = 0;
    void prepare (float) { reset(); }
    void reset() { for (auto& a : z) for (float& v : a) v = 0; fbS[0] = fbS[1] = 0; lfoPh = 0; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        const int st = (int) p[P_p_stages];
        const bool uni = st == 3;
        const int stages = uni ? 4 : 4 + 4 * st;
        const float depth = p[P_p_depth], fb = uni ? 0.3f : p[P_p_fb], mix = p[P_p_mix];
        const float basePh = T.phase ((int) p[P_p_sync], lfoPh, p[P_p_rate] * T.mRate, sr);

        float in[2] = { l, r }, out[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            float ph = basePh + (ch == 1 ? (uni ? 0.5f : 0.25f) : 0.0f);
            if (ph >= 1.0f) ph -= 1.0f;
            const float pos = 0.5f + 0.5f * depth * std::sin (kTwoPi * ph);
            const float f = uni ? 120.0f * std::pow (14.0f, pos) : 150.0f * std::pow (30.0f, pos);
            const float t = std::tan (kPi * clampf (f, 20.0f, sr * 0.45f) / sr);
            const float a = (t - 1.0f) / (t + 1.0f);
            float x = in[ch] + fb * fbS[ch];
            for (int s = 0; s < stages; ++s)
            {
                const float y = a * x + z[ch][s];
                z[ch][s] = x - a * y;
                x = y;
            }
            fbS[ch] = std::tanh (x);
            out[ch] = in[ch] + (uni ? 1.0f : 0.5f) * mix * (x - in[ch]);
        }
        l = out[0]; r = out[1];
    }
};

// ------------------------------------------- CHORUS / FLANGER / VIBRATO / ROTARY
struct ChorusFx
{
    DelayLine dl[2];
    float lfoPh = 0, shPh = 0, shT[2] = { 0, 0 }, shV[2] = { 0, 0 };
    Rng rng;
    void prepare (float sr) { dl[0].init ((int) (0.08f * sr) + 8); dl[1].init ((int) (0.08f * sr) + 8); reset(); }
    void reset() { dl[0].clear(); dl[1].clear(); lfoPh = shPh = 0; shT[0] = shT[1] = shV[0] = shV[1] = 0; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        const int mode = (int) p[P_c_mode];
        const float rate = p[P_c_rate], depth = p[P_c_depth], fb = p[P_c_fb], mix = p[P_c_mix];
        const float basePh = T.phase ((int) p[P_c_sync], lfoPh, rate * T.mRate, sr);
        shPh += rate / sr;
        if (shPh >= 1.0f) { shPh -= 1.0f; shT[0] = rng.bip(); shT[1] = rng.bip(); }
        const float shC = clampf (rate * 10.0f / sr, 0.0f, 0.2f);

        float in[2] = { l, r }, out[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            float ph = basePh + (ch == 1 ? 0.25f : 0.0f);
            if (ph >= 1.0f) ph -= 1.0f;
            const float lfo = std::sin (kTwoPi * ph);
            shV[ch] += (shT[ch] - shV[ch]) * shC;
            float base, mod;
            switch (mode)
            {
                case 0:  base = 0.018f * sr;  mod = depth * 0.007f * sr * lfo; break;
                case 1:  base = 0.0025f * sr; mod = depth * 0.0022f * sr * lfo; break;
                case 2:  base = 0.006f * sr;  mod = depth * 0.005f * sr * lfo; break;
                case 3:  base = 0.012f * sr;  mod = depth * 0.010f * sr * shV[ch]; break;
                default: base = 0.005f * sr;  mod = depth * 0.003f * sr * lfo; break;
            }
            const float d = std::max (1.0f, base + mod);
            float wet = dl[ch].read (d);
            dl[ch].write (sanitize (in[ch] + fb * std::tanh (wet)));
            if (mode == 4) wet *= 1.0f + 0.35f * depth * std::sin (kTwoPi * (ph + 0.25f));
            out[ch] = in[ch] + mix * (wet - in[ch]);
        }
        l = out[0]; r = out[1];
    }
};

// ----------------------------------------------------- KYBER HARMONIZER ENGINE
// Real-time YIN pitch tracker -> nearest scale degree -> diatonic interval per voice -> granular pitch shifter
struct HarmFx
{
    DelayLine dl[2];
    float ph[2][4] = { { 0.0f, 0.25f, 0.5f, 0.75f }, { 0.1f, 0.35f, 0.6f, 0.85f } };
    float fbS[2] = { 0, 0 }, lp[2] = { 0, 0 };
    float W = 2000, sr_ = 44100.0f;
    Rng rng;
    // tracker state
    std::vector<float> yb, dtau;
    int ymask = 0, yw = 0, yhop = 0, dsCnt = 0, Wn = 512, TM = 400, stable = 0;
    float dsAcc = 0, candMidi = -1.0f, curMidi = -1.0f;
    bool voiced = false;
    // voice state
    float rtgt[4] = { 1, 1, 1, 1 }, rcur[4] = { 1, 1, 1, 1 }, lastInt[4] = { 0, 0, 0, 0 };
    int arpStep = -1, arpDeg[4] = { -7, 2, 4, 6 };

    void prepare (float sr)
    {
        sr_ = sr; W = 0.045f * sr;
        const int n = (int) (0.12f * sr) + 16;
        dl[0].init (n); dl[1].init (n);
        const float srd = sr * 0.5f;
        Wn = std::max (256, (int) (srd * 0.012f));
        TM = std::max (64, (int) (srd / 55.0f));                    // lowest tracked pitch about 55 Hz
        int need = Wn + TM + 8, m = 16;
        while (m < need) m <<= 1;
        yb.assign ((size_t) m, 0.0f); ymask = m - 1;
        dtau.assign ((size_t) TM + 2, 1.0f);
        reset();
    }
    void reset()
    {
        dl[0].clear(); dl[1].clear(); fbS[0] = fbS[1] = lp[0] = lp[1] = 0;
        std::fill (yb.begin(), yb.end(), 0.0f);
        yw = yhop = dsCnt = stable = 0; dsAcc = 0; candMidi = curMidi = -1.0f; voiced = false; arpStep = -1;
        for (int v = 0; v < 4; ++v) { rtgt[v] = rcur[v] = 1.0f; lastInt[v] = 0; }
    }

    void detect()
    {
        const int base = yw - (Wn + TM);
        auto X = [&] (int i) { return yb[(size_t) ((base + i) & ymask)]; };
        double e = 0;
        for (int i = Wn; i < Wn + TM; ++i) { const double v = X (i); e += v * v; }
        if (e / TM < 1e-6) { voiced = false; return; }               // silence
        float run = 0.0f;
        dtau[0] = 1.0f;
        for (int tau = 1; tau <= TM; ++tau)
        {
            float sum = 0.0f;
            for (int j = 0; j < Wn; ++j) { const float dd = X (j) - X (j + tau); sum += dd * dd; }
            run += sum;
            dtau[(size_t) tau] = run > 1e-12f ? sum * (float) tau / run : 1.0f;   // cumulative mean normalised difference
        }
        int tauE = -1; float bestV = 1e9f;
        for (int tau = 8; tau < TM; ++tau)
            if (dtau[(size_t) tau] < 0.15f)
            {
                while (tau + 1 < TM && dtau[(size_t) tau + 1] < dtau[(size_t) tau]) ++tau;
                tauE = tau; break;
            }
        if (tauE < 0)
        {
            for (int tau = 8; tau < TM; ++tau) if (dtau[(size_t) tau] < bestV) { bestV = dtau[(size_t) tau]; tauE = tau; }
            if (bestV > 0.35f) { voiced = false; return; }
        }
        float t = (float) tauE;
        if (tauE > 1 && tauE < TM)
        {
            const float a = dtau[(size_t) tauE - 1], b = dtau[(size_t) tauE], c = dtau[(size_t) tauE + 1], den = a - 2.0f * b + c;
            if (std::abs (den) > 1e-9f) t += 0.5f * (a - c) / den;     // parabolic interpolation
        }
        const float m = 69.0f + 12.0f * std::log2 ((sr_ * 0.5f / t) / 440.0f);
        if (m < 24.0f || m > 100.0f) { voiced = false; return; }
        if (std::abs (m - candMidi) < 0.8f) ++stable; else { stable = 1; candMidi = m; }
        if (stable >= 2) { curMidi = m; voiced = true; }
    }

    void trackPush (float x)
    {
        dsAcc += x;
        if (++dsCnt < 2) return;
        yb[(size_t) yw] = dsAcc * 0.5f; yw = (yw + 1) & ymask; dsAcc = 0; dsCnt = 0;
        if (++yhop >= 256) { yhop = 0; detect(); trackedFlag = true; }
    }
    bool trackedFlag = false;

    void updateTargets (const Tonal& T, const float* p)
    {
        const bool fixedMode = p[P_h_mode] > 0.5f;
        int deg[4] = { (int) std::lround (p[P_h_d1]), (int) std::lround (p[P_h_d2]), (int) std::lround (p[P_h_d3]), (int) std::lround (p[P_h_d4]) };
        if (p[P_h_arp] > 0.5f) for (int v = 1; v < 4; ++v) deg[v] = arpDeg[v];
        int D = 0;
        if (! fixedMode) { if (! voiced) return; D = T.degreeOf ((float) std::lround (curMidi)); }
        const float fine = p[P_h_fine] * 0.01f;
        for (int v = 0; v < 4; ++v)
        {
            float it;
            if (fixedMode) it = (float) deg[v];
            else { const int k = deg[v] + (v > 0 ? T.mDeg : 0); it = (float) (T.semi (D + k) - T.semi (D)); }   // diatonic: major or minor 3rd, perfect or diminished 5th...
            lastInt[v] = it;
            rtgt[v] = std::exp2 ((it + (v % 2 ? -fine : fine)) / 12.0f);
        }
    }

    float tap (int ch, int v, float ratio)
    {
        float& q = ph[ch][v];
        q += (1.0f - ratio) / W;
        if (q >= 1.0f) q -= 1.0f;
        if (q < 0.0f) q += 1.0f;
        float qb = q + 0.5f;
        if (qb >= 1.0f) qb -= 1.0f;
        const float ga = 0.5f - 0.5f * std::cos (kTwoPi * q), gb = 0.5f - 0.5f * std::cos (kTwoPi * qb);
        return ga * dl[ch].read (q * W) + gb * dl[ch].read (qb * W);
    }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float)
    {
        trackPush (0.5f * (l + r));
        if (p[P_h_arp] > 0.5f)                                      // Sith Chaos Arp: new scale degrees on every 1/8 note of the host grid
        {
            const int st = (int) std::floor (T.ppq * 2.0);
            if (st != arpStep)
            {
                arpStep = st;
                arpDeg[1] = 1 + (int) (rng.next01() * 6.0f);
                arpDeg[2] = 2 + (int) (rng.next01() * 5.0f);
                arpDeg[3] = rng.next01() < 0.5f ? T.n : 5 + (int) (rng.next01() * 4.0f);
                trackedFlag = true;
            }
        }
        if (trackedFlag) { trackedFlag = false; updateTargets (T, p); }

        float lvl[4], gl[4], gr[4], sumSq = 1.0f;
        static const float posn[4] = { -1.0f, 1.0f, -0.5f, 0.5f };
        for (int v = 0; v < 4; ++v)
        {
            rcur[v] += (rtgt[v] - rcur[v]) * 0.003f;                // glide between intervals without clicks
            lvl[v] = p[P_h_l1 + v];
            sumSq += lvl[v] * lvl[v];
            const float a = (posn[v] * p[P_h_pan] + 1.0f) * kPi * 0.25f;
            gl[v] = std::cos (a) * 1.4142f; gr[v] = std::sin (a) * 1.4142f;
        }
        const float norm = 1.0f / std::sqrt (sumSq);
        const float fb = p[P_h_fb], form = p[P_h_form], mix = p[P_h_mix];
        const float lc = coefFromHz (1500.0f, sr);
        const float cw = std::cos (mix * kPi * 0.5f), sw = std::sin (mix * kPi * 0.5f);

        float in[2] = { l, r }, out[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            dl[ch].write (sanitize (in[ch] + fb * fbS[ch]));
            float wet = 0;
            for (int v = 0; v < 4; ++v)
                if (lvl[v] > 0.001f) wet += lvl[v] * (ch == 0 ? gl[v] : gr[v]) * tap (ch, v, rcur[v]);
            wet *= norm;
            lp[ch] += lc * (wet - lp[ch]);
            wet = lp[ch] * (1.0f - form * 0.7f) + (wet - lp[ch]) * (1.0f + form * 0.7f);
            fbS[ch] = std::tanh (wet);
            out[ch] = in[ch] * cw + wet * sw;
        }
        l = out[0]; r = out[1];
    }
};

// ------------------------------------------------------ TRACTOR BEAM RESAMPLER
struct ResampleFx
{
    std::vector<float> b[2];
    int size = 0, w = 0, stepLen = 22050, stepCtr = 0;
    bool active = false, cooldown = false;
    int remaining = 0, loopLen = 1, loopStart = 0, dir = 1, totalLen = 1, elapsed = 0;
    float pos = 0, speed = 1, aS = 0;
    Rng rng;

    void prepare (float sr) { size = (int) (sr * 4.0f); b[0].assign ((size_t) size, 0.0f); b[1].assign ((size_t) size, 0.0f); reset(); }
    void reset()
    {
        std::fill (b[0].begin(), b[0].end(), 0.0f); std::fill (b[1].begin(), b[1].end(), 0.0f);
        w = 0; stepCtr = 0; active = false; cooldown = false; remaining = 0; pos = 0; aS = 0;
    }
    void beginBlock (const float* p, float sr, float bpm, double ppq, bool havePpq)
    {
        static const float kBeats[5] = { 2.0f, 1.0f, 0.5f, 0.25f, 0.125f };
        const float beats = kBeats[std::min (4, std::max (0, (int) p[P_r_rate]))];
        stepLen = std::max (64, std::min (size - 16, (int) (beats * 60.0f / bpm * sr)));
        if (havePpq)
        {
            double fr = ppq / beats; fr -= std::floor (fr);
            const int expect = (int) (fr * stepLen);
            int diff = std::abs (expect - stepCtr);
            if (diff > stepLen / 2) diff = stepLen - diff;
            if (diff > 48) stepCtr = expect;
        }
        if (stepCtr >= stepLen) stepCtr = 0;
    }
    void onStep (const float* p)
    {
        const float chaos = p[P_r_chaos];
        if (active)
        {
            if (--remaining <= 0) { active = false; cooldown = true; }
            else if (chaos > 0.01f)
            {
                speed = std::exp2 ((p[P_r_pitch] + chaos * rng.bip() * 12.0f) / 12.0f);
                dir = rng.next01() < p[P_r_rev] ? -1 : 1;
            }
            return;
        }
        if (cooldown) { cooldown = false; return; }
        if (rng.next01() < p[P_r_chance])
        {
            active = true;
            remaining = std::max (1, (int) p[P_r_reps]); totalLen = remaining * stepLen; elapsed = 0;
            loopLen = std::max (32, std::min (stepLen, size - 16));
            loopStart = ((w - loopLen) % size + size) % size;
            dir = rng.next01() < p[P_r_rev] ? -1 : 1;
            speed = std::exp2 ((p[P_r_pitch] + chaos * rng.bip() * 12.0f) / 12.0f);
            pos = dir > 0 ? 0.0f : (float) (loopLen - 1);
        }
    }
    float readLoop (int ch, float x) const
    {
        const float fl = std::floor (x), fr = x - fl;
        const int i0 = (loopStart + (int) fl) % size, i1 = (i0 + 1) % size;
        return b[ch][(size_t) i0] * (1.0f - fr) + b[ch][(size_t) i1] * fr;
    }
    void process (float& l, float& r, const float* p, float, const Tonal&, float)
    {
        if (! (active || aS > 0.001f)) { b[0][(size_t) w] = l; b[1][(size_t) w] = r; if (++w >= size) w = 0; }
        if (++stepCtr >= stepLen) { stepCtr = 0; onStep (p); }
        aS += ((active ? 1.0f : 0.0f) - aS) * 0.02f;
        if (aS > 0.001f)
        {
            const float g = clampf (std::min (pos, (float) loopLen - pos) / 64.0f, 0.0f, 1.0f);
            const float wl = readLoop (0, pos) * g, wr = readLoop (1, pos) * g;
            float spd = speed * (p[P_r_half] > 0.5f ? 0.5f : 1.0f);
            if (p[P_r_stop] > 0.5f) spd *= std::max (0.0f, 1.0f - (float) elapsed / (float) std::max (1, totalLen));
            if (active) ++elapsed;
            pos += (float) dir * spd;
            while (pos >= (float) loopLen) pos -= (float) loopLen;
            while (pos < 0.0f) pos += (float) loopLen;
            const float m = aS * p[P_r_mix];
            l += m * (wl - l); r += m * (wr - r);
        }
    }
};

// ---------------------------------------------------------- HYPERSPACE DELAY
struct DelayFx
{
    DelayLine dl[2];
    float tS = 0, lp[2] = { 0, 0 }, ph1 = 0, ph2 = 0, maxD = 1000;
    bool init = false;
    void prepare (float sr) { dl[0].init ((int) (2.1f * sr)); dl[1].init ((int) (2.1f * sr)); maxD = 2.0f * sr; reset(); }
    void reset() { dl[0].clear(); dl[1].clear(); lp[0] = lp[1] = 0; init = false; }

    void process (float& l, float& r, const float* p, float sr, const Tonal& T, float bpm)
    {
        static const float wowK[3] = { 1.0f, 2.2f, 0.7f }, toneK[3] = { 0.85f, 0.6f, 0.75f };
        const int type = std::min (2, std::max (0, (int) p[P_y_type]));
        const int sync = std::min (12, std::max (0, (int) p[P_y_sync]));
        float target = sync == 0 ? p[P_y_time] * 0.001f * sr : kDivBeats[sync] * 60.0f / bpm * sr;
        target = clampf (target, 8.0f, maxD - 8.0f);
        if (! init) { tS = target; init = true; }
        tS += (target - tS) * 0.0008f;
        ph1 += 0.55f / sr; if (ph1 >= 1.0f) ph1 -= 1.0f;
        ph2 += 5.3f / sr;  if (ph2 >= 1.0f) ph2 -= 1.0f;
        const float mod = p[P_y_wow] * wowK[type] * (std::sin (kTwoPi * ph1) + 0.5f * std::sin (kTwoPi * ph2)) * 0.0025f * sr;
        const float d = clampf (tS + mod, 4.0f, maxD - 4.0f);
        const float tc = coefFromHz (600.0f * std::pow (24.0f, p[P_y_tone]) * toneK[type], sr);
        lp[0] += tc * (dl[0].read (d) - lp[0]);
        lp[1] += tc * (dl[1].read (d) - lp[1]);
        float wl = lp[0], wr = lp[1];
        if (type == 1) { wl = std::tanh (wl * 1.5f) / 1.5f; wr = std::tanh (wr * 1.5f) / 1.5f; }
        const float fb = p[P_y_fb];
        if (p[P_y_pp] > 0.5f)
        {
            dl[0].write (sanitize ((l + r) * 0.5f + fb * std::tanh (wr)));
            dl[1].write (sanitize (fb * std::tanh (wl)));
        }
        else
        {
            dl[0].write (sanitize (l + fb * std::tanh (wl)));
            dl[1].write (sanitize (r + fb * std::tanh (wr)));
        }
        l += p[P_y_mix] * T.mDly * wl; r += p[P_y_mix] * T.mDly * wr;
    }
};

// --------------------------------------------------------------- CORE REVERB
struct Comb
{
    std::vector<float> b; int i = 0; float store = 0;
    void init (int n) { b.assign ((size_t) std::max (1, n), 0.0f); i = 0; store = 0; }
    float process (float in, float fb, float damp)
    {
        const float o = b[(size_t) i];
        store = o * (1.0f - damp) + store * damp;
        b[(size_t) i] = in + store * fb;
        if (++i >= (int) b.size()) i = 0;
        return o;
    }
};
struct AllP
{
    std::vector<float> b; int i = 0;
    void init (int n) { b.assign ((size_t) std::max (1, n), 0.0f); i = 0; }
    float process (float in)
    {
        const float bo = b[(size_t) i], o = -in + bo;
        b[(size_t) i] = in + bo * 0.5f;
        if (++i >= (int) b.size()) i = 0;
        return o;
    }
};
struct ReverbFx
{
    Comb comb[2][8];
    AllP ap[2][4];
    void prepare (float sr)
    {
        static const int ct[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 }, at[4] = { 556, 441, 341, 225 };
        const float k = sr / 44100.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int i = 0; i < 8; ++i) comb[ch][i].init ((int) ((float) (ct[i] + ch * 23) * k));
            for (int i = 0; i < 4; ++i) ap[ch][i].init ((int) ((float) (at[i] + ch * 23) * k));
        }
    }
    void reset()
    {
        for (auto& c : comb) for (auto& x : c) { std::fill (x.b.begin(), x.b.end(), 0.0f); x.store = 0; }
        for (auto& a : ap) for (auto& x : a) std::fill (x.b.begin(), x.b.end(), 0.0f);
    }
    void process (float& l, float& r, const float* p, float, const Tonal&, float)
    {
        const int type = (int) p[P_v_type];
        float fb = p[P_v_size] * 0.28f + 0.7f, damp = p[P_v_damp] * 0.4f, width = p[P_v_width];
        if (type == 1) { fb = p[P_v_size] * 0.16f + 0.62f; damp = 0.25f + damp * 0.5f; }
        if (type == 2) { fb = p[P_v_size] * 0.2f + 0.76f; damp *= 0.4f; width *= 0.5f; }
        const float in = (l + r) * 0.015f;
        float o[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            float s = 0;
            for (int i = 0; i < 8; ++i) s += comb[ch][i].process (in, fb, damp);
            for (int i = 0; i < 4; ++i) s = ap[ch][i].process (s);
            o[ch] = s;
        }
        const float w1 = width * 0.5f + 0.5f, w2 = (1.0f - width) * 0.5f, mix = p[P_v_mix] * 3.0f;
        l += mix * (o[0] * w1 + o[1] * w2);
        r += mix * (o[1] * w1 + o[0] * w2);
    }
};

// ------------------------------------------------------------ OPTICAL SUSTAINER
struct SustainFx
{
    float env = 0, g = 1, atk = 0.01f, rel = 0.001f, gc = 0.01f;
    void prepare (float sr) { atk = coefFromSec (0.005f, sr); rel = coefFromSec (0.35f, sr); gc = coefFromSec (0.004f, sr); reset(); }
    void reset() { env = 0; g = 1; }
    void process (float& l, float& r, const float* p, float, const Tonal&, float)
    {
        const float sus = p[P_o_sus];
        const float lvl = std::max (std::abs (l), std::abs (r));
        env += (lvl > env ? atk : rel) * (lvl - env);
        const float thr = 0.35f - 0.32f * sus;
        float target = env > thr ? std::pow (env / thr, -0.88f) : 1.0f;
        target = std::min (target * (1.0f + sus * 2.5f), 30.0f);
        g += (target - g) * gc;
        const float m = p[P_o_mix];
        l += m * (l * g - l);
        r += m * (r * g - r);
    }
};

// --------------------------------------------------------------------- CHAIN
struct DeathChain
{
    static constexpr int kMods = 10;
    float sr = 44100.0f, bpm = 120.0f, actCoef = 0.01f;
    float lastIn = 1e9f, lastOut = 1e9f, gIn = 1.0f, gOut = 1.0f;
    Tonal tonal;
    FilterFx fil; DistFx dis; RingFx rng_; PhaserFx pha; ChorusFx cho; HarmFx har; ResampleFx rsm; DelayFx del; ReverbFx rev; SustainFx sus;
    float act[kMods] = {};
    bool was[kMods] = {};
    float seqVal = 0.5f, seqCoef = 0.01f; int seqIdx = 0;

    void updateSeq (const float* p)                                 // 16-step modulator locked to the host position
    {
        const int div = std::min (12, std::max (1, (int) p[P_q_rate]));
        const double x = tonal.ppq / (double) kDivBeats[div];
        seqIdx = (int) (((long long) std::floor (x)) & 15);
        seqVal += (p[P_q_s1 + seqIdx] - seqVal) * seqCoef;
        tonal.mCut = 1.0f; tonal.mDrv = 0.0f; tonal.mRate = 1.0f; tonal.mDly = 1.0f; tonal.mDeg = 0;
        if (p[P_q_on] > 0.5f)
        {
            const float d = (seqVal - 0.5f) * p[P_q_amt];
            switch ((int) p[P_q_dst])
            {
                case 0:  tonal.mCut = std::exp2 (d * 6.0f); break;
                case 1:  tonal.mDrv = d * 0.8f; break;
                case 2:  tonal.mDeg = (int) std::lround (d * 8.0f); break;
                case 3:  tonal.mDly = clampf (1.0f + d * 2.0f, 0.0f, 2.0f); break;
                default: tonal.mRate = std::exp2 (d * 3.0f); break;
            }
        }
    }

    void prepare (float s)
    {
        sr = s; actCoef = coefFromHz (60.0f, s); seqCoef = coefFromSec (0.004f, s);
        fil.prepare (s); dis.prepare (s); rng_.prepare (s); pha.prepare (s); cho.prepare (s);
        har.prepare (s); rsm.prepare (s); del.prepare (s); rev.prepare (s); rev.reset(); sus.prepare (s);
        for (int i = 0; i < kMods; ++i) { act[i] = 0; was[i] = false; }
    }
    void beginBlock (const float* p, double bpmIn, double ppq, bool havePpq)
    {
        if (bpmIn > 20.0 && bpmIn < 400.0) bpm = (float) bpmIn;
        tonal.set ((int) p[P_g_key], (int) p[P_g_scale]);
        tonal.bpm = bpm;
        if (havePpq) tonal.ppq = ppq;                               // re-lock to the host grid on every block (start, loop, locate)
        rsm.beginBlock (p, sr, bpm, ppq, havePpq);
    }
    void process (float& l, float& r, const float* p)
    {
        if (p[P_g_in] != lastIn)   { lastIn = p[P_g_in];   gIn = db2lin (lastIn); }
        if (p[P_g_out] != lastOut) { lastOut = p[P_g_out]; gOut = db2lin (lastOut); }
        tonal.ppq += (double) tonal.bpm / (60.0 * (double) sr);
        updateSeq (p);
        float L = sanitize (l) * gIn, R = sanitize (r) * gIn;
        const float dryL = L, dryR = R;

        auto run = [&] (int i, int onIdx, auto&& fn, auto&& rst)
        {
            const float target = p[onIdx] > 0.5f ? 1.0f : 0.0f;
            act[i] += (target - act[i]) * actCoef;
            if (std::abs (act[i] - target) < 1e-3f) act[i] = target;
            if (act[i] > 0.0f)
            {
                float wl = L, wr = R;
                fn (wl, wr);
                L += act[i] * (sanitize (wl) - L);
                R += act[i] * (sanitize (wr) - R);
                was[i] = true;
            }
            else if (was[i]) { rst(); was[i] = false; }
        };
        run (0, P_f_on, [&] (float& a, float& b) { fil.process  (a, b, p, sr, tonal, bpm); }, [&] { fil.reset(); });
        run (1, P_d_on, [&] (float& a, float& b) { dis.process  (a, b, p, sr, tonal, bpm); }, [&] { dis.reset(); });
        run (2, P_m_on, [&] (float& a, float& b) { rng_.process (a, b, p, sr, tonal, bpm); }, [&] { rng_.reset(); });
        run (3, P_p_on, [&] (float& a, float& b) { pha.process  (a, b, p, sr, tonal, bpm); }, [&] { pha.reset(); });
        run (4, P_c_on, [&] (float& a, float& b) { cho.process  (a, b, p, sr, tonal, bpm); }, [&] { cho.reset(); });
        run (5, P_h_on, [&] (float& a, float& b) { har.process  (a, b, p, sr, tonal, bpm); }, [&] { har.reset(); });
        run (6, P_r_on, [&] (float& a, float& b) { rsm.process  (a, b, p, sr, tonal, bpm); }, [&] { rsm.reset(); });
        run (7, P_y_on, [&] (float& a, float& b) { del.process  (a, b, p, sr, tonal, bpm); }, [&] { del.reset(); });
        run (8, P_v_on, [&] (float& a, float& b) { rev.process  (a, b, p, sr, tonal, bpm); }, [&] { rev.reset(); });
        run (9, P_o_on, [&] (float& a, float& b) { sus.process  (a, b, p, sr, tonal, bpm); }, [&] { sus.reset(); });

        const float m = p[P_g_mix];
        L = (dryL + (L - dryL) * m) * gOut;
        R = (dryR + (R - dryR) * m) * gOut;
        l = softLimit (sanitize (L));
        r = softLimit (sanitize (R));
    }
};
} // namespace ds
