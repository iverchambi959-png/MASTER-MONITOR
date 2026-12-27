#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>
#include <vector>

namespace mm
{
inline float toDb (float g)      { return g > 1.0e-6f ? 20.0f * std::log10 (g) : -120.0f; }
inline float powerToDb (double p) { return p > 1.0e-12 ? (float) (10.0 * std::log10 (p)) : -120.0f; }

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() { z1 = z2 = 0; }
    double process (double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// Ponderación K de ITU-R BS.1770-4, recalculada para cualquier frecuencia de muestreo
struct KWeighting
{
    Biquad shelf, highpass;

    void prepare (double fs)
    {
        const double pi = juce::MathConstants<double>::pi;
        {
            const double f0 = 1681.974450955533, gain = 3.999843853973347, q = 0.7071752369554196;
            const double k = std::tan (pi * f0 / fs), vh = std::pow (10.0, gain / 20.0);
            const double vb = std::pow (vh, 0.4996667741545416), a0 = 1.0 + k / q + k * k;
            shelf = { (vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0,
                      (vh - vb * k / q + k * k) / a0, 2.0 * (k * k - 1.0) / a0,
                      (1.0 - k / q + k * k) / a0 };
        }
        {
            const double f0 = 38.13547087602444, q = 0.5003270373238773;
            const double k = std::tan (pi * f0 / fs), a0 = 1.0 + k / q + k * k;
            highpass = { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
        }
    }
    void reset() { shelf.reset(); highpass.reset(); }
    double process (float x) { return highpass.process (shelf.process (x)); }
};

// Short-Term (3 s) e Integrado con gating. Usa un histograma: sin memoria dinámica.
class Loudness
{
public:
    void prepare (double fs)
    {
        for (auto& f : filters) f.prepare (fs);
        blockSize = juce::jmax (1, (int) std::lround (fs * 0.1));
        reset();
    }

    void reset()
    {
        for (auto& f : filters) f.reset();
        ring.fill (0.0);
        counts.fill (0);
        energies.fill (0.0);
        sum = 0.0;
        count = pos = filled = 0;
        shortTerm = integrated = -120.0f;
    }

    void push (float l, float r)
    {
        const double a = filters[0].process (l), b = filters[1].process (r);
        sum += a * a + b * b;
        if (++count < blockSize) return;

        ring[(size_t) pos] = sum / blockSize;
        pos = (pos + 1) % (int) ring.size();
        filled = juce::jmin (filled + 1, (int) ring.size());
        sum = 0.0;
        count = 0;

        shortTerm = toLufs (meanOfLast (juce::jmin (filled, 30)));
        if (filled >= 4) addGatingBlock (meanOfLast (4)); // 400 ms, solape 75 %
    }

    float shortTerm = -120.0f, integrated = -120.0f;

private:
    static float toLufs (double z) { return z > 1.0e-12 ? (float) (-0.691 + 10.0 * std::log10 (z)) : -120.0f; }

    double meanOfLast (int n) const
    {
        double s = 0.0;
        for (int i = 1; i <= n; ++i)
            s += ring[(size_t) ((pos - i + (int) ring.size()) % (int) ring.size())];
        return s / juce::jmax (1, n);
    }

    void addGatingBlock (double z)
    {
        const float l = toLufs (z);
        if (l < -70.0f) return; // puerta absoluta

        const auto bin = (size_t) juce::jlimit (0, bins - 1, (int) ((l + 70.0f) * 10.0f));
        ++counts[bin];
        energies[bin] += z;

        double e = 0.0;
        juce::int64 n = 0;
        for (size_t i = 0; i < (size_t) bins; ++i) { e += energies[i]; n += counts[i]; }

        const float gate = toLufs (e / (double) n) - 10.0f; // puerta relativa
        const int first = juce::jlimit (0, bins - 1, (int) std::ceil ((gate + 70.0f) * 10.0f));
        e = 0.0;
        n = 0;
        for (auto i = (size_t) first; i < (size_t) bins; ++i) { e += energies[i]; n += counts[i]; }
        if (n > 0) integrated = toLufs (e / (double) n);
    }

    static constexpr int bins = 850; // -70 .. +15 LUFS en pasos de 0.1
    std::array<KWeighting, 2> filters;
    std::array<double, 30> ring {};
    std::array<juce::int64, bins> counts {};
    std::array<double, bins> energies {};
    double sum = 0.0;
    int blockSize = 4800, count = 0, pos = 0, filled = 0;
};

// Interpolador polifásico 4x (sinc con ventana). Devuelve el pico entre muestras.
class TruePeak
{
public:
    static constexpr int taps = 32, latency = 16;

    TruePeak()
    {
        const double pi = juce::MathConstants<double>::pi;
        for (int p = 0; p < 4; ++p)
        {
            double total = 0.0;
            for (int n = 0; n < taps; ++n)
            {
                const double t = n - (taps / 2 - 1) - p / 4.0;
                const double sinc = std::abs (t) < 1.0e-9 ? 1.0 : std::sin (pi * t) / (pi * t);
                const double window = 0.5 + 0.5 * std::cos (pi * t / (taps / 2 + 0.5));
                coeffs[(size_t) p][(size_t) n] = (float) (sinc * window);
                total += sinc * window;
            }
            for (auto& c : coeffs[(size_t) p]) c = (float) (c / total);
        }
    }

    void reset() { history.fill (0.0f); index = 0; }

    float push (float x)
    {
        history[(size_t) index] = history[(size_t) (index + taps)] = x;
        index = (index + 1) % taps;
        const float* h = history.data() + index; // de la más antigua a la más nueva
        float peak = 0.0f;
        for (const auto& phase : coeffs)
        {
            float y = 0.0f;
            for (int n = 0; n < taps; ++n) y += phase[(size_t) n] * h[n];
            peak = juce::jmax (peak, std::abs (y));
        }
        return peak;
    }

private:
    std::array<std::array<float, taps>, 4> coeffs {};
    std::array<float, taps * 2> history {};
    int index = 0;
};

// Limitador true-peak con anticipación: atrapa los picos que genera el filtro de bajada.
class TruePeakLimiter
{
public:
    void prepare (double fs)
    {
        window = juce::jmax (8, (int) std::lround (fs * 0.0015));
        releaseCoeff = (float) (1.0 - std::exp (-1.0 / (0.05 * fs)));
        required.assign ((size_t) window, 1.0f);
        held.assign ((size_t) window, 1.0f);
        for (auto& d : delay) d.assign ((size_t) (window + TruePeak::latency), 0.0f);
        reset();
    }

    void reset()
    {
        for (auto& d : detectors) d.reset();
        for (auto& d : delay) std::fill (d.begin(), d.end(), 0.0f);
        std::fill (required.begin(), required.end(), 1.0f);
        std::fill (held.begin(), held.end(), 1.0f);
        heldSum = (double) window;
        envelope = 1.0f;
        previousPeak = 0.0f;
        w = d = 0;
    }

    int getLatency() const { return window - 1 + TruePeak::latency; }

    // Devuelve la ganancia aplicada (1 = sin reducción)
    float process (float& l, float& r, float ceiling)
    {
        const float peak = juce::jmax (detectors[0].push (l), detectors[1].push (r));
        const float worst = juce::jmax (peak, previousPeak);
        previousPeak = peak;
        required[(size_t) w] = worst > ceiling ? ceiling / worst : 1.0f;

        float minimum = 1.0f;
        for (float v : required) minimum = juce::jmin (minimum, v);
        envelope = juce::jmin (minimum, envelope + (1.0f - envelope) * releaseCoeff);

        heldSum += (double) envelope - (double) held[(size_t) w];
        held[(size_t) w] = envelope;
        w = (w + 1) % window;
        const float gain = (float) (heldSum / window);

        const int size = (int) delay[0].size();
        delay[0][(size_t) d] = l;
        delay[1][(size_t) d] = r;
        const int read = (d - getLatency() + size) % size;
        l = juce::jlimit (-ceiling, ceiling, delay[0][(size_t) read] * gain);
        r = juce::jlimit (-ceiling, ceiling, delay[1][(size_t) read] * gain);
        d = (d + 1) % size;
        return gain;
    }

private:
    std::array<TruePeak, 2> detectors;
    std::array<std::vector<float>, 2> delay;
    std::vector<float> required, held;
    double heldSum = 0.0;
    float envelope = 1.0f, previousPeak = 0.0f, releaseCoeff = 0.001f;
    int window = 72, w = 0, d = 0;
};

// drive01 = 0..1 (0..+12 dB). Asimetría sutil = armónicos pares además de impares.
inline float saturateAndClip (float x, float driveGain, float drive01, float ceiling, bool hard)
{
    float y = x * driveGain;
    if (drive01 > 0.0f)
    {
        const float bias = 0.18f, tb = std::tanh (bias);
        const float warm = (std::tanh (y + bias) - tb) / (1.0f - tb * tb); // pendiente 1 en el origen
        y += drive01 * (warm - y);
    }

    if (hard)
        return juce::jlimit (-ceiling, ceiling, y);

    const float knee = ceiling * 0.7f, a = std::abs (y);
    if (a <= knee) return y;
    return std::copysign (knee + (ceiling - knee) * std::tanh ((a - knee) / (ceiling - knee)), y);
}
} // namespace mm
