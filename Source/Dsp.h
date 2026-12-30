#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vh {
constexpr int N = 1 << 17, M = N - 1, HOP = 256, NM = 512;
constexpr float PI = 3.14159265f;

// Semitonos (con signo) desde la nota cantada hasta la nota de armonía
inline float harmonyShift (float midi, int interval, int key, int scale, bool fixedMode)
{
    static const int fixedSt[12] = { -12,-9,-7,-5,-4,0,4,5,7,9,11,12 };
    static const int degrees[12] = { -7,-5,-4,-3,-2,0,2,3,4,5,6,7 };
    static const int scales[5][7] = { {0,2,4,5,7,9,11}, {0,2,3,5,7,8,10}, {0,2,3,5,7,8,11},
                                      {0,2,4,5,7,9,10}, {0,2,3,5,7,9,10} };
    if (fixedMode) return (float) fixedSt[interval];
    const int note = (int) std::lround (midi);
    int best = 0, bestDist = 99;
    for (int i = -7; i < 80; ++i) {            // grado de escala más cercano
        const int oct = (i + 70) / 7 - 10, deg = (i + 70) % 7;
        const int d = std::abs (key + 12 * oct + scales[scale][deg] - note);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    auto pitchOf = [&] (int i) { const int oct = (i + 70) / 7 - 10, deg = (i + 70) % 7;
                                 return key + 12 * oct + scales[scale][deg]; };
    return (float) (pitchOf (best + degrees[interval]) - pitchOf (best));
}

class Engine
{
public:
    struct Voice { bool on = true; int interval = 6; float throat = 0; };
    std::array<Voice, 4> voice;
    int key = 0, scale = 0; bool fixedMode = false; float humanize = 0.6f;
    int latency = 0;

    void prepare (double sampleRate)
    {
        sr = (float) sampleRate;
        maxT = (int) (sr / 75.0f); minT = (int) (sr / 1000.0f);
        latency = 3 * maxT + 8;
        in.assign (N, 0.0f);
        for (auto& v : st) { v.out.assign (N, 0.0f); v.wgt.assign (N, 0.0f); v.next = 0; v.shift = 0; }
        marks.fill (0); markCount = 0; lastMark = 0; n = 0;
        periods.assign (N / HOP, 0.0f); midi = 60; note = 60; T0 = 0;
    }

    float detectedPeriod() const { return T0; }

    // Devuelve la voz principal retrasada y las 4 armonías (todas alineadas)
    float process (float x, float harm[4])
    {
        in[n & M] = x;
        if (n % HOP == 0) detect();
        addMarks();
        for (int i = 0; i < 4; ++i) synth (i);
        const int rd = (int) ((n - latency) & M);
        const float dry = n >= latency ? in[rd] : 0.0f;
        for (int i = 0; i < 4; ++i) {
            auto& v = st[i];
            const int k = (int) (n & M);
            harm[i] = v.out[k] / std::max (1.0f, v.wgt[k]);
            v.out[k] = 0; v.wgt[k] = 0;
        }
        ++n;
        return dry;
    }

private:
    struct State { std::vector<float> out, wgt; double next = 0; float shift = 0, drift = 0, target = 0, delay = 0; int count = 0; };
    std::array<State, 4> st;
    std::vector<float> in, periods;
    std::array<long long, NM> marks {};
    long long n = 0, lastMark = 0, markCount = 0;
    float sr = 48000, midi = 60, T0 = 0;
    int note = 60, maxT = 640, minT = 48;
    unsigned seed = 12345;

    float rnd() { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 8388608.0f - 1.0f; }
    float at (long long i) const { return i < 0 ? 0.0f : in[i & M]; }

    float diff (int tau, int step, int w) const
    {
        float s = 0;
        for (int j = 0; j < w; j += step) { const float d = at (n - w - tau + j) - at (n - w + j); s += d * d; }
        return s;
    }

    void detect()   // YIN: primero a baja resolución, luego se afina
    {
        const int step = std::max (1, (int) (sr / 12000.0f)), w = 2 * maxT;
        float energy = 0;
        for (int j = 0; j < w; j += step) energy += at (n - w + j) * at (n - w + j);
        float found = 0;
        if (energy / (float) (w / step) > 1.0e-6f) {
            float sum = 0, prev = 1; int count = 0, cand = 0;
            for (int tau = step; tau <= maxT; tau += step) {
                const float d = diff (tau, step, w);
                sum += d; ++count;
                const float c = sum > 0 ? d * (float) count / sum : 1.0f;
                if (tau >= minT) {
                    if (cand == 0 && c < 0.18f) cand = tau;
                    else if (cand != 0) { if (c < prev) cand = tau; else break; }
                }
                prev = c;
            }
            if (cand != 0) {
                float best = 1.0e30f; int bt = cand;
                for (int t = cand - step; t <= cand + step; ++t) {
                    const float d = diff (t, 1, w);
                    if (d < best) { best = d; bt = t; }
                }
                const float a = diff (bt - 1, 1, w), c = diff (bt + 1, 1, w), den = a - 2 * best + c;
                found = (float) bt + (den > 0 ? 0.5f * (a - c) / den : 0.0f);
            }
        }
        T0 = found;
        periods[(size_t) ((n / HOP) % (N / HOP))] = found;
        if (found > 0) {
            midi = 69.0f + 12.0f * std::log2 (sr / found / 440.0f);
            if (std::abs (midi - (float) note) > 0.65f) note = (int) std::lround (midi);
        }
    }

    float periodAt (long long t) const
    {
        long long h = std::min ((t + maxT) / HOP, n / HOP);
        return h < 0 ? 0.0f : periods[(size_t) (h % (N / HOP))];
    }

    void addMarks()   // una marca por ciclo de la voz, alineada por correlación
    {
        for (;;) {
            const float p = periodAt (lastMark);
            const int T = p > 0 ? (int) std::lround (p) : (int) (sr * 0.005f);
            const int r = p > 0 ? T / 5 : 0, half = T / 2;
            if (lastMark + T + r + half >= n) return;
            long long best = lastMark + T;
            if (r > 0) {
                float bestC = -1.0e30f;
                for (int o = -r; o <= r; ++o) {
                    float c = 0, e = 1.0e-9f;
                    for (int j = -half; j < half; j += 2) {
                        const float b = at (lastMark + T + o + j);
                        c += at (lastMark + j) * b; e += b * b;
                    }
                    c /= std::sqrt (e);
                    if (c > bestC) { bestC = c; best = lastMark + T + o; }
                }
            }
            lastMark = best;
            marks[(size_t) (markCount++ % NM)] = best;
        }
    }

    long long nearestMark (long long c) const
    {
        long long best = 0, dist = 1LL << 60;
        for (long long i = markCount - 1; i >= 0 && i > markCount - NM; --i) {
            const long long m = marks[(size_t) (i % NM)], d = std::llabs (m - c);
            if (d < dist) { dist = d; best = m; }
            if (m < c) break;
        }
        return best;
    }

    void synth (int i)   // TD-PSOLA: cambia la nota conservando los formantes
    {
        auto& v = st[i];
        const long long c = (long long) v.next;
        const float p = periodAt (std::max (0LL, c));
        const float T = p > 0 ? p : sr * 0.005f;
        const float f = std::pow (2.0f, voice[(size_t) i].throat / 12.0f);
        const int half = (int) (T / f);
        if (n < c + latency - half - 2) return;

        const float goal = p > 0 ? harmonyShift (midi, voice[(size_t) i].interval, key, scale, fixedMode) : 0.0f;
        const float glide = 1.0f - std::exp (-T / (sr * 0.025f));
        v.shift += glide * (goal - v.shift);
        if (v.count-- <= 0) { v.target = rnd(); v.count = 30 + (int) (20 * std::abs (rnd())); }
        v.drift += 0.06f * (v.target - v.drift);
        const float cents = humanize * (14.0f * v.drift + (i % 2 ? 6.0f : -6.0f));
        const float ratio = std::pow (2.0f, (v.shift + cents / 100.0f) / 12.0f);
        const float delayGoal = humanize * sr * (0.008f + 0.005f * (float) i + 0.004f * v.drift);
        v.delay += 0.02f * (delayGoal - v.delay);

        if (voice[(size_t) i].on && markCount > 0) {
            const long long m = nearestMark (c);
            const long long centre = c + latency + (long long) v.delay;
            const float level = p > 0 ? 1.0f : 0.45f;       // consonantes más suaves
            for (int j = -half; j <= half; ++j) {
                const long long o = centre + j;
                if (o < n) continue;
                const float w = 0.5f + 0.5f * std::cos (PI * (float) j / (float) (half + 1));
                const float pos = (float) j * f;
                const int ip = (int) std::floor (pos); const float fr = pos - (float) ip;
                const float s = at (m + ip) * (1 - fr) + at (m + ip + 1) * fr;
                v.out[o & M] += level * w * s; v.wgt[o & M] += w;
            }
        }
        v.next += p > 0 ? T / ratio : T;
    }
};
}
