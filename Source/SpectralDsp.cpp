#include "SpectralDsp.h"
#include "FhSmooth.h"

using namespace juce;

namespace
{
    constexpr float lowestHz = 25.0f, highestHz = 18000.0f;
    constexpr float silenceDb = -150.0f;

    inline float powerToDb (float p) { return 10.0f * std::log10 (p + 1.0e-15f); }
    inline float dbToGain (float db) { return std::pow (10.0f, db * 0.05f); }

    /** Weiche Kennlinie (dB): 0 unterhalb von -knee/2, quadratischer Übergang, darüber over. */
    inline float softOver (float over, float knee)
    {
        if (knee <= 0.0f)
            return jmax (0.0f, over);
        if (over <= -0.5f * knee)
            return 0.0f;
        if (over >= 0.5f * knee)
            return over;
        const float x = over + 0.5f * knee;
        return x * x / (2.0f * knee);
    }

    inline float smoothStep (float x) { x = jlimit (0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); }
}

SpectralDsp::Meter::Meter()
{
    for (auto& v : level)    v.store (silenceDb);
    for (auto& v : gain)     v.store (0.0f);
    for (auto& v : gainSide) v.store (0.0f);
    for (auto& v : specIn)   v.store (silenceDb);
    for (auto& v : specOut)  v.store (silenceDb);
    for (auto& v : histIn)   v.store (silenceDb);
    for (auto& v : histDown) v.store (0.0f);
    for (auto& v : histUp)   v.store (0.0f);
}

//==============================================================================
float SpectralDsp::hzToErb (float hz)  { return 21.4f * std::log10 (1.0f + 0.00437f * hz); }
float SpectralDsp::erbToHz (float erb) { return (std::pow (10.0f, erb / 21.4f) - 1.0f) / 0.00437f; }

float SpectralDsp::bandCentreHz (int band, int numBands)
{
    const float lo = hzToErb (lowestHz), hi = hzToErb (highestHz);
    return erbToHz (lo + (hi - lo) * (float) band / (float) jmax (1, numBands - 1));
}

float SpectralDsp::eqCurveDb (float hz, const float* gains)
{
    const float pos = jlimit (0.0f, (float) (eqNodes - 1), 0.5f * std::log2 (jmax (1.0f, hz) / eqHz[0]));
    const int i = jmin (eqNodes - 2, (int) pos);
    const float t = pos - (float) i;
    const float s = 0.5f - 0.5f * std::cos (MathConstants<float>::pi * t);
    return gains[i] + (gains[i + 1] - gains[i]) * s;
}

float SpectralDsp::specPointHz (int point)
{
    return 20.0f * std::pow (1000.0f, (float) point / (float) (specPoints - 1));
}

float SpectralDsp::regionWeight (float hz, float lowHz, float highHz)
{
    if (lowHz <= 20.5f && highHz >= 19900.0f)
        return 1.0f;
    hz = jmax (1.0f, hz);
    constexpr float edge = 1.0f / 3.0f;   // Übergang 1/3 Oktave, zur Hälfte innerhalb
    const float lowW  = lowHz <= 20.5f    ? 1.0f : smoothStep ((std::log2 (hz / lowHz) + 0.5f * edge) / edge);
    const float highW = highHz >= 19900.0f ? 1.0f : smoothStep ((std::log2 (highHz / hz) + 0.5f * edge) / edge);
    return lowW * highW;
}

int SpectralDsp::fftSizeFor (double sr)
{
    int size = 2048;
    while (sr > 50000.0 * (size / 2048) && size < 16384)
        size *= 2;
    return size;
}

//==============================================================================
void SpectralDsp::prepare (double newSampleRate, int, int newNumChannels)
{
    sampleRate = newSampleRate;
    numChannels = jlimit (1, 2, newNumChannels);
    fftSize = fftSizeFor (sampleRate);
    hop = fftSize / overlap;
    numBins = fftSize / 2 + 1;
    fft = std::make_unique<dsp::FFT> (roundToInt (std::log2 ((double) fftSize)));

    // periodisches Hann-Fenster; Analyse und Synthese: Summe der w² über alle Rahmen ist konstant
    window.resize ((size_t) fftSize);
    double sumSquares = 0.0;
    for (int n = 0; n < fftSize; ++n)
    {
        window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (MathConstants<double>::twoPi * n / fftSize));
        sumSquares += (double) window[(size_t) n] * window[(size_t) n];
    }

    std::vector<float> work ((size_t) fftSize * 2, 0.0f);

    // Skalierung des Rückwegs messen (FFT-Implementierungen unterscheiden sich) -> Overlap-Add-Faktor
    work[5] = 1.0f;
    fft->performRealOnlyForwardTransform (work.data(), true);
    fft->performRealOnlyInverseTransform (work.data());
    const double roundTrip = work[5];
    olaScale = (float) (1.0 / (roundTrip * sumSquares / hop));

    // Leistung so normieren, dass ein Sinus mit Amplitude 1 als 0 dB gemessen wird
    std::fill (work.begin(), work.end(), 0.0f);
    for (int n = 0; n < fftSize; ++n)
        work[(size_t) n] = window[(size_t) n] * (float) std::sin (MathConstants<double>::twoPi * (fftSize / 8) * n / fftSize);
    fft->performRealOnlyForwardTransform (work.data(), true);
    double total = 0.0;
    for (int k = 0; k < numBins; ++k)
        total += (double) work[(size_t) (2 * k)] * work[(size_t) (2 * k)] + (double) work[(size_t) (2 * k + 1)] * work[(size_t) (2 * k + 1)];
    powerNorm = (float) (1.0 / total);

    for (auto& c : channels)
    {
        c.frame.assign ((size_t) fftSize, 0.0f);
        c.accum.assign ((size_t) fftSize, 0.0f);
        c.ready.assign ((size_t) hop, 0.0f);
        c.dry.assign ((size_t) fftSize, 0.0f);
        c.work.assign ((size_t) fftSize * 2, 0.0f);
    }

    binHz.resize ((size_t) numBins);
    for (int k = 0; k < numBins; ++k)
        binHz[(size_t) k] = (float) (k * sampleRate / fftSize);
    binBand.assign ((size_t) numBins, 0);
    binWeight.assign ((size_t) numBins, 0.0f);
    binDynDb.assign ((size_t) numBins, 0.0f);
    binSmoothDb.assign ((size_t) numBins, 0.0f);
    binRegion.assign ((size_t) numBins, 1.0f);
    for (int u = 0; u < maxUnits; ++u)
    {
        power[(size_t) u].assign ((size_t) numBins, 0.0f);
        gainLin[(size_t) u].assign ((size_t) numBins, 1.0f);
    }

    // Anzeigepunkte -> Bin-Bereiche (mindestens ein Bin)
    const float binWidth = (float) (sampleRate / fftSize);
    const float halfStep = std::pow (1000.0f, 0.5f / (float) (specPoints - 1));
    for (int p = 0; p < specPoints; ++p)
    {
        const float f = specPointHz (p);
        specLo[(size_t) p] = jlimit (1, numBins - 1, (int) std::floor (f / halfStep / binWidth + 0.5f));
        specHi[(size_t) p] = jlimit (specLo[(size_t) p], numBins - 1, (int) std::floor (f * halfStep / binWidth + 0.5f));
        // schmaler als ein Bin (Bass): zwischen den Bins interpolieren statt Treppen
        specPos[(size_t) p] = specHi[(size_t) p] - specLo[(size_t) p] <= 1 ? jlimit (0.0f, (float) (numBins - 2), f / binWidth) : -1.0f;
    }

    bands = 0;
    setLayout (32);
    outGain.reset (sampleRate, 0.03);
    reset();
}

void SpectralDsp::reset()
{
    for (auto& c : channels)
    {
        std::fill (c.frame.begin(), c.frame.end(), 0.0f);
        std::fill (c.accum.begin(), c.accum.end(), 0.0f);
        std::fill (c.ready.begin(), c.ready.end(), 0.0f);
        std::fill (c.dry.begin(), c.dry.end(), 0.0f);
        c.dryPos = 0;
    }
    inCount = fftSize - hop;
    outCount = 0;
    hopPeak = 0.0f;
    for (int u = 0; u < maxUnits; ++u)
    {
        envelope[(size_t) u].fill (0.0f);
        bandSmooth[(size_t) u].fill (0.0f);
        level[(size_t) u].fill (silenceDb);
    }
    outGain.setCurrentAndTargetValue (outGain.getTargetValue());
}

void SpectralDsp::setLayout (int newBands)
{
    newBands = jlimit (2, maxBands, newBands);
    if (newBands == bands)
        return;

    // Regelung auf die neuen Bänder übertragen (nächstes Band), damit ein Wechsel nicht springt
    const auto oldEnvelope = envelope, oldSmooth = bandSmooth;
    const auto oldCentre = centreErb;
    const int oldBands = bands;

    const float lo = hzToErb (lowestHz), hi = hzToErb (highestHz);
    for (int b = 0; b < newBands; ++b)
        centreErb[(size_t) b] = lo + (hi - lo) * (float) b / (float) (newBands - 1);

    for (int b = 0; b < newBands; ++b)
    {
        int nearest = -1;
        float best = 1.0e9f;
        for (int j = 0; j < oldBands; ++j)
            if (std::abs (oldCentre[(size_t) j] - centreErb[(size_t) b]) < best)
            {
                best = std::abs (oldCentre[(size_t) j] - centreErb[(size_t) b]);
                nearest = j;
            }
        for (int u = 0; u < maxUnits; ++u)
        {
            envelope[(size_t) u][(size_t) b] = nearest >= 0 ? oldEnvelope[(size_t) u][(size_t) nearest] : 0.0f;
            bandSmooth[(size_t) u][(size_t) b] = nearest >= 0 ? oldSmooth[(size_t) u][(size_t) nearest] : 0.0f;
        }
    }

    for (int k = 0; k < numBins; ++k)
    {
        const float e = hzToErb (binHz[(size_t) k]);
        int band = 0;
        float w = 0.0f;
        if (e >= centreErb[(size_t) (newBands - 1)])
            band = newBands - 1;
        else if (e > centreErb[0])
        {
            while (band < newBands - 2 && e >= centreErb[(size_t) (band + 1)])
                ++band;
            w = (e - centreErb[(size_t) band]) / (centreErb[(size_t) (band + 1)] - centreErb[(size_t) band]);
        }
        binBand[(size_t) k] = band;
        binWeight[(size_t) k] = jlimit (0.0f, 1.0f, w);
    }

    // Bandpegel unabhängig von der Bandzahl: bei Rauschen gleich wie mit 32 Bändern
    bandNorm = (float) (newBands - 1) / 31.0f;
    bands = newBands;
    meter.bands.store (newBands);
}

float SpectralDsp::staticGainDb (float levelDb, const Settings& s) const
{
    float g = 0.0f;
    if (levelDb <= silenceDb + 1.0f)
        return g;
    if (s.ratioDown > 1.0f)
        g -= jmin (s.depth, softOver (levelDb - s.thrDown, s.knee) * (1.0f - 1.0f / s.ratioDown));
    if (s.ratioUp > 1.0f && s.range > 0.0f)
        g += jmin (s.range, softOver (s.thrUp - levelDb, s.knee) * (1.0f - 1.0f / s.ratioUp));
    return g;
}

/** Verlauf je Band: gewichtetes Mittel (dB) der Nachbarbänder im Abstand bis 3 ERB, ohne das Band selbst. */
void SpectralDsp::computeTrend (const float* lvl, float* trend) const
{
    constexpr float reach = 3.0f;
    for (int b = 0; b < bands; ++b)
    {
        double sum = 0.0, weights = 0.0;
        for (int j = 0; j < bands; ++j)
        {
            if (j == b || lvl[j] <= silenceDb + 1.0f)
                continue;
            const float d = std::abs (centreErb[(size_t) j] - centreErb[(size_t) b]);
            if (d >= reach)
                continue;
            const double w = 1.0 - d / reach;
            sum += w * lvl[j];
            weights += w;
        }
        trend[b] = weights > 0.0 ? (float) (sum / weights) : lvl[b];
    }
}

void SpectralDsp::finishLearning()
{
    // Bereich um die Bänder, die im Mittel am deutlichsten über dem Verlauf lagen
    std::array<float, maxBands> prominence {};
    float strongest = 0.0f;
    for (int b = 0; b < bands; ++b)
    {
        prominence[(size_t) b] = (float) (learnSum[(size_t) b] / jmax (1, learnCount));
        strongest = jmax (strongest, prominence[(size_t) b]);
    }

    float low = 20.0f, high = 20000.0f;
    if (strongest > 0.75f)
    {
        const float limit = jmax (0.75f, 0.5f * strongest);
        int first = -1, last = -1;
        for (int b = 0; b < bands; ++b)
            if (prominence[(size_t) b] >= limit)
            {
                if (first < 0) first = b;
                last = b;
            }
        const float sixth = std::pow (2.0f, 1.0f / 6.0f);
        low = bandCentreHz (first, bands) / sixth;
        high = bandCentreHz (last, bands) * sixth;
        if (high / low < 2.0f)   // mindestens eine Oktave
        {
            const float centre = std::sqrt (low * high);
            low = centre / std::sqrt (2.0f);
            high = centre * std::sqrt (2.0f);
        }
        low = jlimit (20.0f, 20000.0f, low);
        high = jlimit (low, 20000.0f, high);
    }
    meter.learnLow.store (low);
    meter.learnHigh.store (high);
    meter.learnProgress.store (1.0f);
    meter.learn.store (3);
}

//==============================================================================
void SpectralDsp::process (AudioBuffer<float>& buffer, const Settings& s)
{
    ScopedNoDenormals noDenormals;
    const int chans = jmin (numChannels, buffer.getNumChannels());
    const int n = buffer.getNumSamples();
    outGain.setTargetValue (dbToGain (s.outputDb));

    for (int i = 0; i < n; ++i)
    {
        const float g = outGain.getNextValue();
        for (int ch = 0; ch < chans; ++ch)
        {
            auto& c = channels[(size_t) ch];
            float* data = buffer.getWritePointer (ch);
            const float x = data[i];
            hopPeak = jmax (hopPeak, std::abs (x));

            // Ausgang: um fftSize verzögerter Eingang + fertiger Anteil der Regelung (Delta: nur der Anteil, umgedreht)
            const float dry = c.dry[(size_t) c.dryPos];
            c.dry[(size_t) c.dryPos] = x;
            c.dryPos = c.dryPos + 1 == fftSize ? 0 : c.dryPos + 1;
            const float change = c.ready[(size_t) outCount];
            data[i] = (s.delta ? -change : dry + change) * g;

            c.frame[(size_t) inCount] = x;
            if (chans == 1 && numChannels == 2)
                channels[1].frame[(size_t) inCount] = x;   // Mono-Block: zweiter Kanal misst dasselbe
        }

        ++outCount;
        if (++inCount == fftSize)
        {
            processFrame (s);
            inCount = fftSize - hop;
            outCount = 0;
        }
    }
}

void SpectralDsp::processFrame (const Settings& s)
{
    const int chans = numChannels;
    const bool midSide = chans == 2 && s.stereo != stereoLinked;
    const int units = midSide ? 2 : 1;
    setLayout (s.bands);

    // Analyse: Fenster, FFT
    for (int ch = 0; ch < chans; ++ch)
    {
        auto& c = channels[(size_t) ch];
        for (int i = 0; i < fftSize; ++i)
            c.work[(size_t) i] = c.frame[(size_t) i] * window[(size_t) i];
        std::fill (c.work.begin() + fftSize, c.work.end(), 0.0f);
        fft->performRealOnlyForwardTransform (c.work.data(), true);
    }

    // Mitte/Seite: M = (L + R) / 2, S = (L − R) / 2 (linear, also auch im Spektrum)
    if (midSide)
    {
        auto& a = channels[0].work;
        auto& b = channels[1].work;
        for (int i = 0; i < 2 * numBins; ++i)
        {
            const float l = a[(size_t) i], r = b[(size_t) i];
            a[(size_t) i] = 0.5f * (l + r);
            b[(size_t) i] = 0.5f * (l - r);
        }
    }

    // Leistung je Bin und Einheit (Stereo gemeinsam: Mittel der Kanäle -> gleiche Regelung, Stereobild bleibt)
    for (int u = 0; u < units; ++u)
    {
        auto& p = power[(size_t) u];
        std::fill (p.begin(), p.end(), 0.0f);
        const int from = midSide ? u : 0, to = midSide ? u + 1 : chans;
        for (int ch = from; ch < to; ++ch)
        {
            const auto& w = channels[(size_t) ch].work;
            for (int k = 0; k < numBins; ++k)
            {
                const float re = w[(size_t) (2 * k)], im = w[(size_t) (2 * k + 1)];
                p[(size_t) k] += (re * re + im * im) * powerNorm / (float) (to - from);
            }
        }
    }

    const float frameSeconds = (float) hop / (float) sampleRate;
    const float attack = std::exp (-frameSeconds / jmax (1.0e-4f, s.attackMs * 0.001f));
    const float release = std::exp (-frameSeconds / jmax (1.0e-4f, s.releaseMs * 0.001f));

    std::array<float, maxBands> regionBand {};
    for (int b = 0; b < bands; ++b)
        regionBand[(size_t) b] = regionWeight (erbToHz (centreErb[(size_t) b]), s.lowHz, s.highHz);

    const int learnState = meter.learn.load (std::memory_order_relaxed);
    if (learnState == 1)
    {
        learnSum.fill (0.0);
        learnCount = 0;
        meter.learnProgress.store (0.0f);
        meter.learn.store (2);
    }

    for (int u = 0; u < units; ++u)
    {
        auto& lvl = level[(size_t) u];
        auto& env = envelope[(size_t) u];

        // Bandpegel (dreieckige Gewichte), Sidechain-EQ, Neigung
        std::array<float, maxBands> bandPower {};
        const auto& p = power[(size_t) u];
        for (int k = 0; k < numBins; ++k)
        {
            const int b = binBand[(size_t) k];
            const float w = binWeight[(size_t) k];
            bandPower[(size_t) b] += (1.0f - w) * p[(size_t) k];
            if (w > 0.0f)
                bandPower[(size_t) (b + 1)] += w * p[(size_t) k];
        }
        for (int b = 0; b < bands; ++b)
        {
            const float hz = erbToHz (centreErb[(size_t) b]);
            // Tiefe Töne: die Rahmenleistung schwankt mit der Phase (nur wenige Perioden im Fenster) -> mindestens
            // zwei Perioden mitteln. Bei 1 kHz ist das vernachlässigbar.
            const float smoothing = std::exp (-frameSeconds * hz * 0.5f);
            auto& smoothed = bandSmooth[(size_t) u][(size_t) b];
            smoothed = bandPower[(size_t) b] + (smoothed - bandPower[(size_t) b]) * smoothing;
            if (smoothed < 1.0e-30f)
                smoothed = 0.0f;
            const float raw = smoothed * bandNorm;
            lvl[(size_t) b] = raw > 1.0e-15f ? powerToDb (raw) + eqCurveDb (hz, s.scEq.data())
                                                 - 0.03f * s.tilt * std::log2 (hz / 1000.0f)
                                             : silenceDb;
        }

        std::array<float, maxBands> trend {};
        computeTrend (lvl.data(), trend.data());

        if (u == 0 && learnState >= 1 && meter.learn.load (std::memory_order_relaxed) == 2)
        {
            for (int b = 0; b < bands; ++b)
                if (lvl[(size_t) b] > -80.0f)
                    learnSum[(size_t) b] += jmax (0.0f, lvl[(size_t) b] - trend[(size_t) b]);
            ++learnCount;
            const int needed = roundToInt (learnSeconds / frameSeconds);
            meter.learnProgress.store ((float) learnCount / (float) needed);
            if (learnCount >= needed)
                finishLearning();
        }

        const bool bypassUnit = (s.stereo == stereoMidOnly && u == 1) || (s.stereo == stereoSideOnly && u == 0);

        for (int b = 0; b < bands; ++b)
        {
            const float l = lvl[(size_t) b];
            const float detected = s.detect == detectResonance && l > silenceDb + 1.0f
                                       ? l - trend[(size_t) b] + resonanceReference : l;
            float target = staticGainDb (detected, s);

            if (s.mask > 0.0f && l > silenceDb + 1.0f)
            {
                // Mithörschwelle aus den anderen Bändern: 10 dB unter dem Maskierer, Abfall 10 dB/ERB nach oben
                // (tiefe Maskierer verdecken weit nach oben) und 24 dB/ERB nach unten
                float threshold = silenceDb;
                for (int j = 0; j < bands; ++j)
                {
                    if (j == b || lvl[(size_t) j] <= silenceDb + 1.0f)
                        continue;
                    const float distance = centreErb[(size_t) b] - centreErb[(size_t) j];
                    const float slope = distance > 0.0f ? 10.0f : 24.0f;
                    threshold = jmax (threshold, lvl[(size_t) j] - 10.0f - slope * std::abs (distance));
                }
                target -= s.mask * jlimit (0.0f, 12.0f, threshold - l);
            }

            target = bypassUnit ? 0.0f : target * regionBand[(size_t) b];

            auto& e = env[(size_t) b];
            e = target + (e - target) * (target < e ? attack : release);
            if (std::abs (e) < 1.0e-6f)
                e = 0.0f;
        }
    }

    // Verstärkung je Bin: Bänder interpoliert und über 7 Bins geglättet, Mix, Ausgangs-EQ, Solo
    const bool eqActive = std::any_of (s.outEq.begin(), s.outEq.end(), [] (float v) { return v != 0.0f; });
    if (s.solo)
        for (int k = 0; k < numBins; ++k)
            binRegion[(size_t) k] = regionWeight (binHz[(size_t) k], s.lowHz, s.highHz);
    const float mix = jlimit (0.0f, 1.0f, s.mix);
    float maxDiff = 0.0f;

    for (int u = 0; u < units; ++u)
    {
        const auto& env = envelope[(size_t) u];
        bool dynActive = false;
        for (int k = 0; k < numBins; ++k)
        {
            const int b = binBand[(size_t) k];
            const float w = binWeight[(size_t) k];
            binDynDb[(size_t) k] = w > 0.0f ? env[(size_t) b] * (1.0f - w) + env[(size_t) (b + 1)] * w : env[(size_t) b];
            dynActive |= binDynDb[(size_t) k] != 0.0f;
        }

        // Im Bass sind die Bänder schmaler als ein Bin: ein steiler Verlauf ergäbe eine lange Impulsantwort
        // (Zeit-Aliasing). Dreieck über 7 Bins; oben ändert das nichts.
        if (dynActive)
        {
            constexpr float kernel[] = { 1, 2, 3, 4, 3, 2, 1 };
            for (int k = 0; k < numBins; ++k)
            {
                float acc = 0.0f;
                for (int j = -3; j <= 3; ++j)
                {
                    int i = std::abs (k + j);                                  // an DC spiegeln
                    if (i >= numBins) i = 2 * (numBins - 1) - i;               // an Nyquist spiegeln
                    acc += kernel[j + 3] * binDynDb[(size_t) i];
                }
                binSmoothDb[(size_t) k] = acc / 16.0f;
            }
        }

        auto& g = gainLin[(size_t) u];
        for (int k = 0; k < numBins; ++k)
        {
            const float dynDb = dynActive ? binSmoothDb[(size_t) k] : 0.0f;
            float gk = dynDb != 0.0f ? 1.0f + mix * (dbToGain (dynDb) - 1.0f) : 1.0f;
            if (eqActive)
                gk *= dbToGain (eqCurveDb (binHz[(size_t) k], s.outEq.data()));
            if (s.solo)
                gk *= binRegion[(size_t) k];
            g[(size_t) k] = gk;
            maxDiff = jmax (maxDiff, std::abs (gk - 1.0f));
        }
    }

    // Synthese: nur die Änderung X·(G − 1) zurück in den Zeitbereich (neutral = bitgenau der Eingang)
    if (maxDiff > 1.0e-7f)
    {
        for (int ch = 0; ch < chans; ++ch)
        {
            auto& w = channels[(size_t) ch].work;
            const auto& g = gainLin[(size_t) jmin (ch, units - 1)];
            for (int k = 0; k < numBins; ++k)
            {
                const float d = g[(size_t) k] - 1.0f;
                w[(size_t) (2 * k)] *= d;
                w[(size_t) (2 * k + 1)] *= d;
            }
        }
        if (midSide)   // zurück: L = M + S, R = M − S
        {
            auto& a = channels[0].work;
            auto& b = channels[1].work;
            for (int i = 0; i < 2 * numBins; ++i)
            {
                const float m = a[(size_t) i], sd = b[(size_t) i];
                a[(size_t) i] = m + sd;
                b[(size_t) i] = m - sd;
            }
        }
        for (int ch = 0; ch < chans; ++ch)
        {
            auto& c = channels[(size_t) ch];
            for (int i = 2 * numBins; i < 2 * fftSize; ++i)
                c.work[(size_t) i] = 0.0f;
            fft->performRealOnlyInverseTransform (c.work.data());
            for (int i = 0; i < fftSize; ++i)
                c.accum[(size_t) i] += c.work[(size_t) i] * window[(size_t) i] * olaScale;
        }
    }

    for (int ch = 0; ch < chans; ++ch)
    {
        auto& c = channels[(size_t) ch];
        std::copy (c.accum.begin(), c.accum.begin() + hop, c.ready.begin());
        std::copy (c.accum.begin() + hop, c.accum.end(), c.accum.begin());
        std::fill (c.accum.end() - hop, c.accum.end(), 0.0f);
        std::copy (c.frame.begin() + hop, c.frame.end(), c.frame.begin());
    }

    //--- Anzeige ------------------------------------------------------------------------
    float down = 0.0f, up = 0.0f;
    for (int b = 0; b < bands; ++b)
    {
        meter.level[(size_t) b].store (level[0][(size_t) b], std::memory_order_relaxed);
        meter.gain[(size_t) b].store (envelope[0][(size_t) b], std::memory_order_relaxed);
        meter.gainSide[(size_t) b].store (units > 1 ? envelope[1][(size_t) b] : 0.0f, std::memory_order_relaxed);
        for (int u = 0; u < units; ++u)
        {
            down = jmin (down, envelope[(size_t) u][(size_t) b]);
            up = jmax (up, envelope[(size_t) u][(size_t) b]);
        }
    }
    meter.units.store (units, std::memory_order_relaxed);

    const auto spectrumAt = [&] (int k, float& in, float& out)
    {
        for (int u = 0; u < units; ++u)
        {
            const auto& p = power[(size_t) u];
            const auto& g = gainLin[(size_t) u];
            in += p[(size_t) k];
            out += p[(size_t) k] * g[(size_t) k] * g[(size_t) k];
        }
    };
    for (int p = 0; p < specPoints; ++p)
    {
        float in = 0.0f, out = 0.0f;
        if (const float pos = specPos[(size_t) p]; pos >= 0.0f)
        {
            // weiche Kurve durch die vier Nachbar-Bins (in dB), keine Ecken im Bass
            const int k = (int) pos;
            float bi[4], bo[4];
            for (int j = 0; j < 4; ++j)
            {
                float pi = 0.0f, po = 0.0f;
                spectrumAt (jlimit (0, numBins - 1, k - 1 + j), pi, po);
                bi[j] = 10.0f * std::log10 (pi + 1.0e-15f);
                bo[j] = 10.0f * std::log10 (po + 1.0e-15f);
            }
            const float at = 1.0f + pos - (float) k;
            in = std::pow (10.0f, 0.1f * pb::smooth::cubicAt (bi, 4, at));
            out = std::pow (10.0f, 0.1f * pb::smooth::cubicAt (bo, 4, at));
        }
        else
            for (int k = specLo[(size_t) p]; k <= specHi[(size_t) p]; ++k)
            {
                float bi = 0.0f, bo = 0.0f;
                spectrumAt (k, bi, bo);
                in = jmax (in, bi);
                out = jmax (out, bo);
            }
        meter.specIn[(size_t) p].store (in > 1.0e-15f ? powerToDb (in) : silenceDb, std::memory_order_relaxed);
        meter.specOut[(size_t) p].store (out > 1.0e-15f ? powerToDb (out) : silenceDb, std::memory_order_relaxed);
    }

    const unsigned pos = meter.histPos.load (std::memory_order_relaxed) % (unsigned) Meter::historyLength;
    meter.histIn[pos].store (hopPeak > 1.0e-8f ? 20.0f * std::log10 (hopPeak) : silenceDb, std::memory_order_relaxed);
    meter.histDown[pos].store (down, std::memory_order_relaxed);
    meter.histUp[pos].store (up, std::memory_order_relaxed);
    meter.histPos.fetch_add (1, std::memory_order_release);
    hopPeak = 0.0f;

    meter.frames.fetch_add (1, std::memory_order_relaxed);
}
