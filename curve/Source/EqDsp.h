#pragma once
#include "Params.h"
#include <array>
#include <cmath>
#include <complex>

namespace kcv
{
    // Everything the filter design needs. Shared by the audio path and the curve display,
    // so what you see is exactly what is processed.
    struct BandSpec
    {
        BandType  type  = BandType::Bell;
        Placement place = Placement::Stereo;
        int   order  = 2;      // cuts only: 1..16 (6 dB/oct per order)
        float freq   = 1000.f;
        float gainDb = 0.f;
        float q      = 1.f;

        bool sameStructure (const BandSpec& o) const { return type == o.type && place == o.place && (! typeHasSlope (type) || order == o.order); }
    };

    // One section: Simper's linear trapezoidal SVF (2nd order) or a TPT one-pole (1st order).
    // Both are the bilinear transform of an analog prototype, stable under fast modulation.
    struct Section
    {
        enum Kind { SVF, LP1, HP1 } kind = SVF;
        double g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0, scale = 1;

        void setSVF (double gIn, double kIn, double M0, double M1, double M2, double sc = 1.0)
        {
            kind = SVF; g = gIn; k = kIn; m0 = M0; m1 = M1; m2 = M2; scale = sc;
            a1 = 1.0 / (1.0 + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
        }
        void setOnePole (bool highpass, double gIn)
        {
            kind = highpass ? HP1 : LP1; g = gIn; a1 = g / (1.0 + g); scale = 1;
        }

        // Analog prototype evaluated at the bilinear-warped frequency = exact digital response.
        std::complex<double> response (double w /* tan(pi f / fs) */) const
        {
            const std::complex<double> s (0.0, w / g);
            if (kind == LP1) return 1.0 / (1.0 + s);
            if (kind == HP1) return s / (1.0 + s);
            const auto d = s * s + k * s + 1.0;
            return scale * (m0 * d + m1 * s + m2) / d;
        }
    };

    struct SectionState
    {
        double ic1 = 0, ic2 = 0;
        void reset() { ic1 = ic2 = 0; }

        inline float process (const Section& c, float xIn)
        {
            const double x = xIn;
            if (c.kind == Section::SVF)
            {
                const double v3 = x - ic2;
                const double v1 = c.a1 * ic1 + c.a2 * v3;
                const double v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
                ic1 = 2.0 * v1 - ic1;
                ic2 = 2.0 * v2 - ic2;
                return (float) (c.scale * (c.m0 * x + c.m1 * v1 + c.m2 * v2));
            }
            const double v  = (x - ic1) * c.a1;
            const double lp = v + ic1;
            ic1 = lp + v;
            return (float) (c.kind == Section::LP1 ? lp : x - lp);
        }
    };

    constexpr int kMaxSections = 8;

    struct Design
    {
        std::array<Section, kMaxSections> s {};
        int n = 0;

        std::complex<double> response (double freq, double fs) const
        {
            const double f = std::min (freq, 0.4999 * fs);
            const double w = std::tan (juce::MathConstants<double>::pi * f / fs);
            std::complex<double> h (1.0, 0.0);
            for (int i = 0; i < n; ++i) h *= s[(size_t) i].response (w);
            return h;
        }
        double magnitudeDb (double freq, double fs) const
        {
            return 20.0 * std::log10 (std::max (1.0e-12, std::abs (response (freq, fs))));
        }
    };

    inline double clampFreq (double f, double fs) { return juce::jlimit (5.0, 0.49 * fs, f); }

    inline Design design (const BandSpec& b, double fs, float gainScale = 1.f)
    {
        Design d;
        const double pi = juce::MathConstants<double>::pi;
        const double f  = clampFreq (b.freq, fs);
        const double w  = std::tan (pi * f / fs);
        const double q  = juce::jlimit (0.025, 40.0, (double) b.q);
        const double gDb = (double) b.gainDb * gainScale;
        const double A  = std::pow (10.0, gDb / 40.0);

        switch (b.type)
        {
            case BandType::Bell:
            {
                const double k = 1.0 / (q * A);
                d.s[0].setSVF (w, k, 1.0, k * (A * A - 1.0), 0.0);
                d.n = 1;
                break;
            }
            case BandType::LowShelf:
            {
                const double k = 1.0 / q;
                d.s[0].setSVF (w / std::sqrt (A), k, 1.0, k * (A - 1.0), A * A - 1.0);
                d.n = 1;
                break;
            }
            case BandType::HighShelf:
            {
                const double k = 1.0 / q;
                d.s[0].setSVF (w * std::sqrt (A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A);
                d.n = 1;
                break;
            }
            case BandType::TiltShelf:
            {
                // High shelf of the full gain, then pulled down by half: -g/2 below, +g/2 above the pivot.
                const double k = 1.0 / q;
                d.s[0].setSVF (w * std::sqrt (A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A, 1.0 / A);
                d.n = 1;
                break;
            }
            case BandType::Notch:
            {
                const double k = 1.0 / q;
                d.s[0].setSVF (w, k, 1.0, -k, 0.0);
                d.n = 1;
                break;
            }
            case BandType::BandPass:
            {
                const double k = 1.0 / q;
                d.s[0].setSVF (w, k, 0.0, k, 0.0);
                d.n = 1;
                break;
            }
            case BandType::LowCut:
            case BandType::HighCut:
            {
                // Butterworth cascade; Q above 0.707 adds resonance to the sharpest section.
                const bool hp = b.type == BandType::LowCut;
                const int order = juce::jlimit (1, 16, b.order);
                const double res = q / std::sqrt (0.5);
                int idx = 0;
                if (order % 2 == 1)
                    d.s[(size_t) idx++].setOnePole (hp, w);
                const int pairs = order / 2;
                for (int i = 1; i <= pairs; ++i)
                {
                    const double theta = (order % 2 == 0) ? (2.0 * i - 1.0) * pi / (2.0 * order) : i * pi / order;
                    double qs = 1.0 / (2.0 * std::cos (theta));
                    if (i == pairs) qs *= res;
                    const double k = 1.0 / qs;
                    if (hp) d.s[(size_t) idx++].setSVF (w, k, 1.0, -k, -1.0);
                    else    d.s[(size_t) idx++].setSVF (w, k, 0.0, 0.0, 1.0);
                }
                d.n = idx;
                break;
            }
        }
        return d;
    }

    // Solo/listen filter: what the band "touches", as a band pass around its frequency.
    inline Design designListen (const BandSpec& b, double fs)
    {
        BandSpec l = b;
        l.type = BandType::BandPass;
        l.q = juce::jlimit (0.3f, 40.f, typeHasSlope (b.type) || b.type == BandType::TiltShelf
                                         || b.type == BandType::LowShelf || b.type == BandType::HighShelf ? 0.7f : b.q);
        return design (l, fs);
    }
}
