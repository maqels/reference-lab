#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

// ---------------------------------------------------------------------------
// ITU-R BS.1770 loudness (K-weighted, gated) + peak + stereo correlation.
// process() runs on the audio thread; results are published through atomics.
// ---------------------------------------------------------------------------
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    inline double p (double v) noexcept
    {
        const double o = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = v; y2 = y1; y1 = o;
        return o;
    }
    void reset() noexcept { x1 = x2 = y1 = y2 = 0; }
};

inline void makeKWeighting (double fs, Biquad& s1, Biquad& s2)
{
    const double pi = juce::MathConstants<double>::pi;
    double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
    double K = std::tan (pi * f0 / fs), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
    double a0 = 1.0 + K / Q + K * K;
    s1.b0 = (Vh + Vb * K / Q + K * K) / a0; s1.b1 = 2.0 * (K * K - Vh) / a0; s1.b2 = (Vh - Vb * K / Q + K * K) / a0;
    s1.a1 = 2.0 * (K * K - 1.0) / a0;        s1.a2 = (1.0 - K / Q + K * K) / a0;
    f0 = 38.13547087602444; Q = 0.5003270373238773; K = std::tan (pi * f0 / fs); a0 = 1.0 + K / Q + K * K;
    s2.b0 = 1; s2.b1 = -2; s2.b2 = 1; s2.a1 = 2.0 * (K * K - 1.0) / a0; s2.a2 = (1.0 - K / Q + K * K) / a0;
}

inline double lufsOf (double z) noexcept { return -0.691 + 10.0 * std::log10 (std::max (z, 1.0e-12)); }

class LoudnessMeter
{
public:
    static constexpr float off = -99.0f;

    void prepare (double fs)
    {
        sr = fs;
        for (int c = 0; c < 2; ++c) makeKWeighting (fs, k1[c], k2[c]);
        segLen = std::max (1, (int) std::round (fs * 0.1));
        lpA   = std::exp (-2.0 * juce::MathConstants<double>::pi * 120.0 / fs);
        emaD  = std::exp (-1.0 / (fs * 3.0));
        reset();
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c) { k1[c].reset(); k2[c].reset(); }
        segAcc = 0; segN = 0; segCount = 0; ringPos = 0; ring.fill (0);
        histN.fill (0); histE.fill (0);
        peak = 0; ll = rr = lr = lll = lrr = llr = 0; pl = ql = pr = qr = 0; maxSt = -1000;
        momentary = off; shortTerm = off; integrated = off; maxShortTerm = off; peakDb = off;
        correlation = 0; lowCorrelation = 0; gatedBlocks = 0;
    }

    void process (const float* L, const float* R, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const double l = L[i], r = R[i];
            peak = std::max (peak, std::max (std::abs (l), std::abs (r)));
            const double kl = k2[0].p (k1[0].p (l)), kr = k2[1].p (k1[1].p (r));
            segAcc += kl * kl + kr * kr;
            if (++segN == segLen) { pushSeg (segAcc / segLen); segAcc = 0; segN = 0; }

            ll = ll * emaD + l * l; rr = rr * emaD + r * r; lr = lr * emaD + l * r;
            pl = (1 - lpA) * l + lpA * pl; ql = (1 - lpA) * pl + lpA * ql;
            pr = (1 - lpA) * r + lpA * pr; qr = (1 - lpA) * pr + lpA * qr;
            lll = lll * emaD + ql * ql; lrr = lrr * emaD + qr * qr; llr = llr * emaD + ql * qr;
        }
        if (ll * rr > 1.0e-14)   correlation    = (float) (lr / std::sqrt (ll * rr));
        if (lll * lrr > 1.0e-16) lowCorrelation = (float) (llr / std::sqrt (lll * lrr));
        peakDb = (float) juce::Decibels::gainToDecibels (peak, -99.0);
    }

    std::atomic<float> momentary { off }, shortTerm { off }, integrated { off }, maxShortTerm { off }, peakDb { off };
    std::atomic<float> correlation { 0 }, lowCorrelation { 0 };
    std::atomic<int> gatedBlocks { 0 };

private:
    static constexpr int nBins = 800; // 0.1 LU bins from -70 to +10

    void pushSeg (double e) noexcept
    {
        ring[(size_t) ringPos] = e; ringPos = (ringPos + 1) % 30; ++segCount;
        if (segCount >= 4)
        {
            double z = 0;
            for (int k = 1; k <= 4; ++k) z += ring[(size_t) ((ringPos - k + 30) % 30)];
            z /= 4.0;
            const double lu = lufsOf (z);
            momentary = (float) lu;
            if (lu > -70.0)
            {
                const int idx = juce::jlimit (0, nBins - 1, (int) ((lu + 70.0) * 10.0));
                histN[(size_t) idx] += 1; histE[(size_t) idx] += z;
                gatedBlocks = gatedBlocks.load() + 1;
                computeIntegrated();
            }
        }
        if (segCount >= 30)
        {
            double z = 0; for (auto v : ring) z += v;
            const double lu = lufsOf (z / 30.0);
            shortTerm = (float) lu;
            if (lu > maxSt) { maxSt = lu; maxShortTerm = (float) lu; }
        }
    }

    void computeIntegrated() noexcept
    {
        double E = 0, N = 0;
        for (int b = 0; b < nBins; ++b) { E += histE[(size_t) b]; N += histN[(size_t) b]; }
        if (N <= 0) return;
        const double rel = lufsOf (E / N) - 10.0;
        const int start = juce::jlimit (0, nBins, (int) std::ceil ((rel + 70.0) * 10.0));
        double E2 = 0, N2 = 0;
        for (int b = start; b < nBins; ++b) { E2 += histE[(size_t) b]; N2 += histN[(size_t) b]; }
        integrated = (float) (N2 > 0 ? lufsOf (E2 / N2) : lufsOf (E / N));
    }

    double sr = 48000, segAcc = 0, peak = 0, lpA = 0, emaD = 0, maxSt = -1000;
    double ll = 0, rr = 0, lr = 0, lll = 0, lrr = 0, llr = 0, pl = 0, ql = 0, pr = 0, qr = 0;
    int segLen = 4800, segN = 0, segCount = 0, ringPos = 0;
    std::array<double, 30> ring {};
    std::array<double, nBins> histN {}, histE {};
    Biquad k1[2], k2[2];
};

// ---------------------------------------------------------------------------
// Lock-free mono feed from the audio thread to the UI for spectrum analysis.
// ---------------------------------------------------------------------------
class SpectrumFeed
{
public:
    SpectrumFeed() : buf ((size_t) size, 0.0f) {}
    void reset() { fifo.reset(); }
    void push (const float* L, const float* R, int n) noexcept
    {
        int s1, z1, s2, z2;
        fifo.prepareToWrite (n, s1, z1, s2, z2);
        for (int i = 0; i < z1; ++i) buf[(size_t) (s1 + i)] = 0.5f * (L[i] + R[i]);
        for (int i = 0; i < z2; ++i) buf[(size_t) (s2 + i)] = 0.5f * (L[z1 + i] + R[z1 + i]);
        fifo.finishedWrite (z1 + z2);
    }
    int pull (float* dst, int maxN)
    {
        int s1, z1, s2, z2;
        fifo.prepareToRead (maxN, s1, z1, s2, z2);
        std::copy (buf.begin() + s1, buf.begin() + s1 + z1, dst);
        std::copy (buf.begin() + s2, buf.begin() + s2 + z2, dst + z1);
        fifo.finishedRead (z1 + z2);
        return z1 + z2;
    }
private:
    static constexpr int size = 1 << 17;
    juce::AbstractFifo fifo { size };
    std::vector<float> buf;
};

// ---------------------------------------------------------------------------
// Named bands shared by the analyser and the advice text.
// ---------------------------------------------------------------------------
struct BandInfo { const char* name; const char* range; float lo, hi; const char* more; const char* less; };

inline const std::array<BandInfo, 7>& bandInfo()
{
    static const std::array<BandInfo, 7> b {{
        { "Sub", "20-60 Hz", 20, 60,
          "Too much sub. Check 808/kick tails and high-pass everything that isn't bass or kick.",
          "Not enough sub. Bring the 808/bass up around 40-60 Hz, or saturate it so it reads on small speakers." },
        { "Bass", "60-250 Hz", 60, 250,
          "Low end is bloated. Cut 150-250 Hz on keys, pads, guitars and vocals before touching the bass.",
          "Mix sounds thin. Give kick and bass more body around 80-120 Hz." },
        { "Low mids", "250-500 Hz", 250, 500,
          "Boxy/muddy. Try a wide 2-3 dB cut around 300-400 Hz on the busiest parts.",
          "A bit hollow. Ease off low-mid cuts on keys and vocals." },
        { "Mids", "500 Hz-2 kHz", 500, 2000,
          "Honky or nasal. Look at vocals and keys around 800 Hz-1.2 kHz.",
          "Scooped mids, so the vocal may feel far away. Turn it up or lift 1-2 kHz." },
        { "Upper mids", "2-4 kHz", 2000, 4000,
          "Harsh and tiring. Check vocals, snares and synths around 2.5-3.5 kHz.",
          "Missing bite. Lift the vocal or snare a little around 3 kHz." },
        { "Presence", "4-8 kHz", 4000, 8000,
          "Sibilant or edgy. De-ess the vocal and tame the hats.",
          "Dull. A gentle boost around 5 kHz on the vocal or drum bus brings it forward." },
        { "Air", "8-20 kHz", 8000, 20000,
          "Brittle or hissy on top. Pull the high shelf back and check the hats and cymbals.",
          "Needs air. Try a soft high shelf at 10-12 kHz on the vocal or mix bus." } }};
    return b;
}

// ---------------------------------------------------------------------------
// UI-side spectrum analyser: 1/6-octave tonal balance, normalised to the
// signal's own total power so curves compare shape, not level.
// ---------------------------------------------------------------------------
class SpectrumAnalyser
{
public:
    static constexpr int order = 12, N = 1 << order, hop = N / 2, nPoints = 60;

    SpectrumAnalyser() : fft (order), window ((size_t) N), hist ((size_t) N, 0.0f), work ((size_t) (2 * N), 0.0f)
    {
        for (int i = 0; i < N; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) (N - 1));
        setSampleRate (48000);
    }

    void setSampleRate (double fs)
    {
        sr = fs;
        auto bin = [this] (double f) { return juce::jlimit (1, N / 2 - 1, (int) std::round (f * N / sr)); };
        for (int k = 0; k < nPoints; ++k)
        {
            const double f = 20.0 * std::pow (2.0, k / 6.0);
            freqs[(size_t) k] = (float) f;
            pLo[(size_t) k] = bin (f / std::pow (2.0, 1.0 / 12.0));
            pHi[(size_t) k] = std::max (pLo[(size_t) k], bin (f * std::pow (2.0, 1.0 / 12.0)));
        }
        for (size_t b = 0; b < 7; ++b)
        {
            bLo[b] = bin (bandInfo()[b].lo);
            bHi[b] = std::max (bLo[b], bin (std::min ((double) bandInfo()[b].hi, sr / 2 - 1)));
        }
        totLo = bin (20); totHi = bin (std::min (20000.0, sr / 2 - 1));
        emaA = std::exp (-(double) hop / (sr * 5.0));
        reset();
    }

    void reset()
    {
        fill = 0; frames = 0; std::fill (hist.begin(), hist.end(), 0.0f);
        ema.fill (0); cum.fill (0); emaB.fill (0); cumB.fill (0);
    }

    void feed (const float* x, int n)
    {
        while (n > 0)
        {
            const int take = std::min (n, N - fill);
            std::copy (x, x + take, hist.begin() + fill);
            fill += take; x += take; n -= take;
            if (fill == N)
            {
                processFrame();
                std::copy (hist.begin() + hop, hist.end(), hist.begin());
                fill = N - hop;
            }
        }
    }

    // mode 0 = last ~5 s, 1 = everything since reset. Returns false if no data yet.
    bool curveDb (int mode, std::array<float, nPoints>& out) const
    {
        if (frames < 4) return false;
        for (size_t k = 0; k < (size_t) nPoints; ++k)
            out[k] = 10.0f * std::log10 ((float) std::max (1.0e-12, mode == 0 ? ema[k] : cum[k] / (double) frames));
        return true;
    }
    bool bandsDb (int mode, std::array<float, 7>& out) const
    {
        if (frames < 4) return false;
        for (size_t b = 0; b < 7; ++b)
            out[b] = 10.0f * std::log10 ((float) std::max (1.0e-12, mode == 0 ? emaB[b] : cumB[b] / (double) frames));
        return true;
    }
    const std::array<float, nPoints>& frequencies() const { return freqs; }
    long frameCount() const { return frames; }

private:
    void processFrame()
    {
        for (int i = 0; i < N; ++i) work[(size_t) i] = hist[(size_t) i] * window[(size_t) i];
        std::fill (work.begin() + N, work.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (work.data(), true);
        double total = 0;
        for (int k = totLo; k <= totHi; ++k) total += (double) work[(size_t) k] * work[(size_t) k];
        if (total < 1.0e-7) return; // silence: don't let it drag the average around
        const double a = frames == 0 ? 0.0 : emaA;
        auto avg = [&] (int lo, int hi) { double s = 0; for (int k = lo; k <= hi; ++k) s += (double) work[(size_t) k] * work[(size_t) k]; return s / (hi - lo + 1) / total; };
        for (size_t k = 0; k < (size_t) nPoints; ++k) { const double v = avg (pLo[k], pHi[k]); ema[k] = ema[k] * a + v * (1 - a); cum[k] += v; }
        for (size_t b = 0; b < 7; ++b)                { const double v = avg (bLo[b], bHi[b]) * (bHi[b] - bLo[b] + 1); emaB[b] = emaB[b] * a + v * (1 - a); cumB[b] += v; }
        ++frames;
    }

    juce::dsp::FFT fft;
    std::vector<float> window, hist, work;
    int fill = 0, totLo = 1, totHi = 1;
    long frames = 0;
    double sr = 48000, emaA = 0.9;
    std::array<float, nPoints> freqs {};
    std::array<int, nPoints> pLo {}, pHi {};
    std::array<int, 7> bLo {}, bHi {};
    std::array<double, nPoints> ema {}, cum {};
    std::array<double, 7> emaB {}, cumB {};
};
