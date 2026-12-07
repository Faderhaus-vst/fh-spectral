// Messprogramm für FH Spectral - läuft im Release-CI, Release nur wenn alles grün ist.
#include "SpectralDsp.h"
#include "PbTest.h"

using Settings = SpectralDsp::Settings;

namespace
{
    constexpr double sr = 48000.0;

    /** Wie ein Host: in Blöcken von 512 verarbeiten. */
    void run (SpectralDsp& dsp, pbtest::Buffer& b, const Settings& s, int block = 512)
    {
        for (int start = 0; start < b.getNumSamples(); start += block)
        {
            const int n = juce::jmin (block, b.getNumSamples() - start);
            juce::AudioBuffer<float> view (b.getArrayOfWritePointers(), b.getNumChannels(), start, n);
            dsp.process (view, s);
        }
    }

    Settings neutral()
    {
        Settings s;
        s.ratioDown = 1.0f;
        s.ratioUp = 1.0f;
        s.mask = 0.0f;
        return s;
    }

    pbtest::Buffer sum (std::initializer_list<std::pair<double, float>> tones, double seconds, int channels = 2)
    {
        auto b = pbtest::silence (seconds, sr, channels);
        for (auto [hz, amp] : tones)
        {
            auto t = pbtest::sine (hz, seconds, sr, amp, channels);
            for (int ch = 0; ch < channels; ++ch)
                b.addFrom (ch, 0, t, ch, 0, b.getNumSamples());
        }
        return b;
    }

    /** Pegel eines Tons im eingeschwungenen Teil (letzte 0,5 s), in dB. */
    float toneDb (const pbtest::Buffer& b, double hz)
    {
        const int len = (int) (0.5 * sr);
        return pbtest::toDb (pbtest::magnitudeAt (b, hz, sr, 0, b.getNumSamples() - len, len));
    }

    /** Größte Abweichung zwischen y und x um 'delay' verzögert. */
    float maxDelayedError (const pbtest::Buffer& y, const pbtest::Buffer& x, int delay, float factor = 1.0f)
    {
        float m = 0.0f;
        for (int ch = 0; ch < y.getNumChannels(); ++ch)
            for (int i = delay; i < y.getNumSamples(); ++i)
                m = juce::jmax (m, std::abs (y.getSample (ch, i) - factor * x.getSample (ch, i - delay)));
        return m;
    }
}

int main()
{
    pbtest::Report r ("FH Spectral");
    SpectralDsp dsp;

    //--- Latenz --------------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        const int latency = dsp.getLatency();
        r.check (latency == 2048, "Latenz bei 48 kHz: " + juce::String (latency) + " Samples (erwartet 2048)");

        auto x = pbtest::impulse (8192, 100);
        run (dsp, x, neutral());
        r.check (pbtest::indexOfPeak (x) == 100 + latency, "Impuls kommt nach genau der gemeldeten Latenz heraus (neutral)");

        Settings s;   // Standard: Kompression an
        s.outEq = { 4.0f, -3.0f, 2.0f, 6.0f, -2.0f };
        dsp.reset();
        auto y = pbtest::impulse (8192, 100);
        run (dsp, y, s);
        r.check (pbtest::indexOfPeak (y) == 100 + latency, "Impuls kommt auch mit EQ nach der gemeldeten Latenz (linearphasig)");

        SpectralDsp hi;
        hi.prepare (96000.0, 512, 2);
        r.check (hi.getLatency() == 4096, "Latenz bei 96 kHz: " + juce::String (hi.getLatency()) + " Samples (erwartet 4096)");
        auto z = pbtest::impulse (16384, 77);
        run (hi, z, neutral());
        r.check (pbtest::indexOfPeak (z) == 77 + hi.getLatency(), "96 kHz: Impuls nach der gemeldeten Latenz");
    }

    //--- Neutral: null Färbung --------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        auto x = pbtest::noise (2.0, sr, 0.5f, 2, 7);
        auto y = x;
        run (dsp, y, neutral());
        const float err = maxDelayedError (y, x, dsp.getLatency());
        r.check (err == 0.0f, "neutral: Ausgang bitgenau = verzögerter Eingang (Abweichung " + juce::String (err, 9) + ")");

        // Kompression an, aber Signal weit unter der Schwelle -> ebenfalls unverändert
        Settings s;
        s.thrDown = 0.0f;
        dsp.reset();
        auto q = pbtest::noise (2.0, sr, 0.01f, 2, 8);
        auto yq = q;
        run (dsp, yq, s);
        const float errQ = maxDelayedError (yq, q, dsp.getLatency());
        r.check (errQ == 0.0f, "leises Signal unter der Schwelle: bitgenau unverändert");

        // Mix 0 bei starker Regelung -> bitgenau trocken
        Settings m;
        m.thrDown = -50.0f; m.ratioDown = 20.0f; m.ratioUp = 4.0f; m.thrUp = -20.0f; m.mask = 1.0f; m.mix = 0.0f;
        dsp.reset();
        auto ym = x;
        run (dsp, ym, m);
        r.check (maxDelayedError (ym, x, dsp.getLatency()) == 0.0f, "Mix 0: bitgenau der verzögerte Eingang");

        // gleichmäßige +6,02 dB über den Ausgangs-EQ: Rekonstruktion (Fenster, Overlap-Add, Ausrichtung) exakt
        Settings e = neutral();
        e.outEq.fill (20.0f * std::log10 (2.0f));
        dsp.reset();
        auto ye = x;
        run (dsp, ye, e);
        const float errE = maxDelayedError (ye, x, dsp.getLatency(), 2.0f);
        r.check (errE < 1.0e-4f, "EQ überall +6,02 dB: Ausgang = 2 × verzögerter Eingang (Abweichung " + juce::String (errE, 7) + ")");
    }

    //--- Ausgangs-EQ: Frequenzgang und kein Nachschwingen -----------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings e = neutral();
        e.outEq = { 0.0f, 0.0f, 0.0f, 6.0f, 0.0f };
        auto x = sum ({ { 3200.0, 0.25f }, { 50.0, 0.25f }, { 800.0, 0.25f } }, 2.0);
        const float in3k = toneDb (x, 3200.0), in50 = toneDb (x, 50.0), in800 = toneDb (x, 800.0);
        run (dsp, x, e);
        const float d3k = toneDb (x, 3200.0) - in3k, d50 = toneDb (x, 50.0) - in50, d800 = toneDb (x, 800.0) - in800;
        r.check (pbtest::near (d3k, 6.0f, 0.3f), "EQ-Stütze 3,2 kHz +6 dB: gemessen " + pbtest::fmt (d3k) + " dB");
        r.check (pbtest::near (d50, 0.0f, 0.2f) && pbtest::near (d800, 0.0f, 0.3f),
                 "EQ: übrige Stützen unverändert (50 Hz " + pbtest::fmt (d50) + ", 800 Hz " + pbtest::fmt (d800) + " dB)");

        // Impulsantwort einer starken Anhebung: Energie mehr als 3 ms neben dem Hauptimpuls
        Settings b = neutral();
        b.outEq = { 0.0f, -12.0f, 12.0f, -12.0f, 12.0f };
        dsp.reset();
        auto imp = pbtest::impulse (16384, 4096);
        run (dsp, imp, b);
        const int centre = 4096 + dsp.getLatency(), spread = (int) (0.003 * sr);
        double inner = 0.0, outer = 0.0;
        for (int i = 0; i < imp.getNumSamples(); ++i)
        {
            const double v = (double) imp.getSample (0, i) * imp.getSample (0, i);
            (std::abs (i - centre) <= spread ? inner : outer) += v;
        }
        const float ring = (float) (10.0 * std::log10 (outer / inner + 1.0e-30));
        r.check (ring < -40.0f, "EQ ±12 dB: kein Nachschwingen, Energie > 3 ms neben dem Impuls " + pbtest::fmt (ring, 1) + " dB");
        r.check (pbtest::indexOfPeak (imp) == centre, "EQ ±12 dB: Hauptimpuls bleibt an der Latenz (kein Vorschwingen-Versatz)");
    }

    //--- Kompression abwärts: lauter Bereich wird leiser, leiser Bereich bleibt ---------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;
        auto x = sum ({ { 1000.0, 0.5f }, { 100.0, 0.01f } }, 2.0);
        const float in1k = toneDb (x, 1000.0), in100 = toneDb (x, 100.0);
        run (dsp, x, s);
        const float d1k = toneDb (x, 1000.0) - in1k, d100 = toneDb (x, 100.0) - in100;
        r.check (d1k < -12.0f && d1k > -24.0f, "abwärts: 1 kHz bei −6 dB, Schwelle −30, Ratio 4 -> " + pbtest::fmt (d1k) + " dB (erwartet etwa −18)");
        r.check (std::abs (d100) < 1.0f, "abwärts: leiser Ton bei 100 Hz bleibt (" + pbtest::fmt (d100) + " dB)");
        r.check (pbtest::allFinite (x), "abwärts: keine ungültigen Werte");

        int strongest = 0;
        for (int b = 0; b < dsp.meter.bands.load(); ++b)
            if (dsp.meter.gain[(size_t) b].load() < dsp.meter.gain[(size_t) strongest].load())
                strongest = b;
        const float centreHz = SpectralDsp::bandCentreHz (strongest, dsp.meter.bands.load());
        r.check (centreHz > 700.0f && centreHz < 1400.0f, "Anzeige: stärkste Regelung im Band um " + pbtest::fmt (centreHz, 0) + " Hz");
    }

    //--- Tiefe Töne unter Regelung: kein Klirr durch schwankende Rahmenleistung ----------------------
    for (double hz : { 63.0, 125.0 })
    {
        dsp.prepare (sr, 512, 2);
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 3.0f; s.attackMs = 10.0f; s.releaseMs = 120.0f;
        // über genau 1 s messen (ganze Perioden), sonst misst Goertzel Leckage statt Klirr
        const auto thdOf = [&] (const pbtest::Buffer& b, float& fundamental)
        {
            const int len = (int) sr, start = b.getNumSamples() - len;
            fundamental = pbtest::toDb (pbtest::magnitudeAt (b, hz, sr, 0, start, len));
            float harmonics = 0.0f;
            for (int h = 2; h <= 5; ++h)
                harmonics += std::pow (pbtest::magnitudeAt (b, hz * h, sr, 0, start, len), 2.0f);
            return 10.0f * std::log10 (harmonics + 1.0e-30f) - fundamental;
        };
        auto x = pbtest::sine (hz, 3.0, sr, 0.5f);
        float dryFundamental = 0.0f, fundamental = 0.0f;
        const float dryThd = thdOf (x, dryFundamental);
        run (dsp, x, s);
        const float thd = thdOf (x, fundamental);
        r.check (thd < -60.0f, juce::String (hz, 0) + " Hz bei −6 dB, Ratio 3: Klirr " + pbtest::fmt (thd, 1)
                                 + " dB (Eingang " + pbtest::fmt (dryThd, 1) + " dB, Regelung "
                                 + pbtest::fmt (fundamental - dryFundamental, 1) + " dB)");
    }

    //--- Kompression aufwärts: leiser Ton wird lauter, begrenzt durch Auf max -----------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings s = neutral();
        s.thrUp = -30.0f; s.ratioUp = 4.0f; s.range = 10.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;
        auto x = sum ({ { 1000.0, 0.003f } }, 2.0);
        const float in = toneDb (x, 1000.0);
        run (dsp, x, s);
        const float d = toneDb (x, 1000.0) - in;
        r.check (d > 8.0f && d < 10.5f, "aufwärts: Ton bei −50 dB, Schwelle −30, Auf max 10 -> +" + pbtest::fmt (d) + " dB");

        dsp.reset();
        auto silent = pbtest::silence (1.0, sr);
        run (dsp, silent, s);
        r.check (pbtest::peak (silent) == 0.0f, "aufwärts: Stille bleibt Stille (wird nicht angehoben)");
    }

    //--- Sidechain-EQ: macht einen Bereich empfindlicher -------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -20.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;
        dsp.prepare (sr, 512, 2);
        auto a = sum ({ { 3200.0, 0.05f } }, 2.0);     // −26 dB: unter der Schwelle
        const float in = toneDb (a, 3200.0);
        run (dsp, a, s);
        const float without = toneDb (a, 3200.0) - in;

        s.scEq = { 0.0f, 0.0f, 0.0f, 12.0f, 0.0f };     // 3,2 kHz reagiert 12 dB früher
        dsp.reset();
        auto b = sum ({ { 3200.0, 0.05f } }, 2.0);
        run (dsp, b, s);
        const float with = toneDb (b, 3200.0) - in;
        r.check (std::abs (without) < 0.5f && with < -3.0f,
                 "Sidechain-EQ +12 dB bei 3,2 kHz: ohne " + pbtest::fmt (without) + " dB, mit " + pbtest::fmt (with) + " dB");
    }

    //--- Entmaskieren: verdeckter leiser Ton neben einem lauten wird leiser ------------------------
    {
        Settings s = neutral();
        s.bands = 64;
        s.attackMs = 5.0f; s.releaseMs = 50.0f;
        dsp.prepare (sr, 512, 2);
        auto ref = sum ({ { 1000.0, 0.5f }, { 1200.0, 0.003f } }, 2.0);
        const float inLoud = toneDb (ref, 1000.0), inQuiet = toneDb (ref, 1200.0);
        auto x = ref;
        run (dsp, x, s);
        const float plainQuiet = toneDb (x, 1200.0) - inQuiet;

        s.mask = 1.0f;
        dsp.reset();
        auto y = ref;
        run (dsp, y, s);
        const float dQuiet = toneDb (y, 1200.0) - inQuiet, dLoud = toneDb (y, 1000.0) - inLoud;
        r.check (std::abs (plainQuiet) < 0.2f, "Entmaskieren aus: leiser Ton unverändert (" + pbtest::fmt (plainQuiet) + " dB)");
        r.check (dQuiet < -6.0f && std::abs (dLoud) < 1.0f,
                 "Entmaskieren 100 %: verdeckter Ton " + pbtest::fmt (dQuiet) + " dB, lauter Ton " + pbtest::fmt (dLoud) + " dB");
    }

    //--- Stabilität ---------------------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings s;
        s.thrDown = -60.0f; s.ratioDown = 20.0f; s.thrUp = -10.0f; s.ratioUp = 4.0f; s.range = 24.0f;
        s.knee = 0.0f; s.attackMs = 1.0f; s.releaseMs = 10.0f; s.mask = 1.0f; s.bands = 64;
        s.scEq = { 18.0f, -18.0f, 18.0f, -18.0f, 18.0f };
        s.outEq = { 12.0f, -12.0f, 12.0f, -12.0f, 12.0f };
        s.outputDb = 24.0f;
        auto n = pbtest::noise (2.0, sr, 1.0f);
        run (dsp, n, s, 333);
        r.check (pbtest::allFinite (n), "Extremwerte mit lautem Rauschen: keine NaN/Inf");

        auto d = pbtest::silence (1.0, sr);
        for (int i = 0; i < d.getNumSamples(); i += 997)
            d.setSample (0, i, 1.0e-30f);   // Denormal-Bereich
        run (dsp, d, s, 64);
        r.check (pbtest::allFinite (d), "winzige Werte: keine NaN/Inf");

        // Bandzahl wechseln während ein Sinus läuft: keine Sprünge
        Settings w = neutral();
        w.thrDown = -30.0f; w.ratioDown = 4.0f;
        dsp.reset();
        auto sig = pbtest::sine (1000.0, 3.0, sr, 0.5f);
        const int third = sig.getNumSamples() / 3;
        for (int part = 0; part < 3; ++part)
        {
            w.bands = SpectralDsp::bandChoices[part * 2];
            juce::AudioBuffer<float> view (sig.getArrayOfWritePointers(), 2, part * third, third);
            pbtest::Buffer tmp (2, third);
            for (int ch = 0; ch < 2; ++ch) tmp.copyFrom (ch, 0, view, ch, 0, third);
            run (dsp, tmp, w);
            for (int ch = 0; ch < 2; ++ch) view.copyFrom (ch, 0, tmp, ch, 0, third);
        }
        const float step = pbtest::maxStep (sig);
        const float sineStep = 0.5f * (float) (juce::MathConstants<double>::twoPi * 1000.0 / sr);
        r.check (step < sineStep * 1.05f, "Bandzahl 16 -> 32 -> 64 im laufenden Signal: keine Sprünge (" + pbtest::fmt (step, 4) + ")");
    }

    //--- Mono und Stereo -----------------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 1);
        Settings s;
        auto m = pbtest::sine (1000.0, 1.5, sr, 0.5f, 1);
        run (dsp, m, s);
        r.check (pbtest::allFinite (m) && pbtest::peak (m, (int) sr) > 0.05f, "Mono: läuft, gibt Signal aus");

        dsp.prepare (sr, 512, 2);
        auto st = pbtest::sine (1000.0, 1.5, sr, 0.5f);
        st.clear (1, 0, st.getNumSamples());
        s.outEq = { 3.0f, 3.0f, 3.0f, 3.0f, 3.0f };
        run (dsp, st, s);
        r.check (pbtest::peak (st, 0, -1, 1) == 0.0f, "Stereo: stiller rechter Kanal bleibt still");
    }

    //--- Ausgangspegel -------------------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings s = neutral();
        s.outputDb = -6.0f;
        auto x = pbtest::sine (1000.0, 1.0, sr, 0.5f);
        const float in = toneDb (x, 1000.0);
        run (dsp, x, s);
        const float d = toneDb (x, 1000.0) - in;
        r.check (pbtest::near (d, -6.0f, 0.05f), "Ausgang −6 dB: gemessen " + pbtest::fmt (d) + " dB");
    }

    //--- Max. Absenkung begrenzt die Regelung abwärts --------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -60.0f; s.ratioDown = 20.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f; s.depth = 6.0f;
        dsp.prepare (sr, 512, 2);
        auto x = pbtest::sine (1000.0, 2.0, sr, 0.5f);
        const float in = toneDb (x, 1000.0);
        run (dsp, x, s);
        const float d = toneDb (x, 1000.0) - in;
        r.check (pbtest::near (d, -6.0f, 0.5f), "Max. Absenkung 6 dB bei Ratio 20: " + pbtest::fmt (d) + " dB");
    }

    //--- Resonanz-Erkennung: Spitze über dem Verlauf wird leiser, breites Rauschen kaum ---------------
    {
        Settings s = neutral();
        s.detect = SpectralDsp::detectResonance;
        s.thrDown = -27.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f; s.bands = 64;

        dsp.prepare (sr, 512, 2);
        auto loud = pbtest::noise (3.0, sr, 0.5f, 2, 11);
        const float inRms = pbtest::rmsDb (loud, loud.getNumSamples() / 2);
        run (dsp, loud, s);
        const float noiseChange = pbtest::rmsDb (loud, loud.getNumSamples() / 2) - inRms;

        Settings a = s;
        a.detect = SpectralDsp::detectLevel;
        dsp.reset();
        auto loudA = pbtest::noise (3.0, sr, 0.5f, 2, 11);
        run (dsp, loudA, a);
        const float noiseChangeLevel = pbtest::rmsDb (loudA, loudA.getNumSamples() / 2) - inRms;
        r.check (std::abs (noiseChange) < 1.5f && noiseChangeLevel < -3.0f,
                 "Resonanzen: lautes Rauschen ohne Spitzen fast unverändert (" + pbtest::fmt (noiseChange)
                     + " dB, nach Pegel " + pbtest::fmt (noiseChangeLevel) + " dB)");

        dsp.reset();
        auto peak = pbtest::noise (3.0, sr, 0.05f, 2, 12);
        auto tone = pbtest::sine (2000.0, 3.0, sr, 0.2f);
        for (int ch = 0; ch < 2; ++ch)
            peak.addFrom (ch, 0, tone, ch, 0, peak.getNumSamples());
        const float inTone = toneDb (peak, 2000.0);
        run (dsp, peak, s);
        const float dTone = toneDb (peak, 2000.0) - inTone;
        r.check (dTone < -4.0f, "Resonanzen: Ton 2 kHz über dem Rauschen wird leiser (" + pbtest::fmt (dTone) + " dB)");
    }

    //--- Arbeitsbereich und Solo ------------------------------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;
        s.lowHz = 2000.0f; s.highHz = 8000.0f;
        dsp.prepare (sr, 512, 2);
        auto x = sum ({ { 1000.0, 0.5f }, { 4000.0, 0.5f } }, 2.0);
        const float in1k = toneDb (x, 1000.0), in4k = toneDb (x, 4000.0);
        run (dsp, x, s);
        const float d1k = toneDb (x, 1000.0) - in1k, d4k = toneDb (x, 4000.0) - in4k;
        r.check (std::abs (d1k) < 0.3f && d4k < -10.0f,
                 "Bereich 2-8 kHz: 1 kHz bleibt (" + pbtest::fmt (d1k) + " dB), 4 kHz geregelt (" + pbtest::fmt (d4k) + " dB)");

        Settings solo = neutral();
        solo.solo = true; solo.lowHz = 1000.0f; solo.highHz = 4000.0f;
        dsp.reset();
        auto y = sum ({ { 100.0, 0.25f }, { 2000.0, 0.25f } }, 2.0);
        const float in100 = toneDb (y, 100.0), in2k = toneDb (y, 2000.0);
        run (dsp, y, solo);
        const float d100 = toneDb (y, 100.0) - in100, d2k = toneDb (y, 2000.0) - in2k;
        r.check (d100 < -40.0f && std::abs (d2k) < 0.2f,
                 "Bereich solo 1-4 kHz: 100 Hz " + pbtest::fmt (d100, 1) + " dB, 2 kHz " + pbtest::fmt (d2k) + " dB");
    }

    //--- Delta: Ausgang + Delta = verzögerter Eingang ---------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f; s.outEq = { 0.0f, 3.0f, 0.0f, -3.0f, 0.0f };
        dsp.prepare (sr, 512, 2);
        auto x = pbtest::noise (2.0, sr, 0.5f, 2, 21);
        auto wet = x;
        run (dsp, wet, s);
        s.delta = true;
        dsp.reset();
        auto delta = x;
        run (dsp, delta, s);
        auto sumBuf = wet;
        for (int ch = 0; ch < 2; ++ch)
            sumBuf.addFrom (ch, 0, delta, ch, 0, sumBuf.getNumSamples());
        const float err = maxDelayedError (sumBuf, x, dsp.getLatency());
        r.check (err < 1.0e-5f && pbtest::peak (delta) > 0.01f, "Delta: Ausgang + Delta = Eingang (Abweichung " + juce::String (err, 7) + ")");

        Settings n = neutral();
        n.delta = true;
        dsp.reset();
        auto still = x;
        run (dsp, still, n);
        r.check (pbtest::peak (still) == 0.0f, "Delta neutral: Stille");
    }

    //--- Kanäle: Mitte/Seite ----------------------------------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;

        // reines Seitensignal (L = −R)
        auto side = pbtest::sine (1000.0, 2.0, sr, 0.5f);
        side.applyGain (1, 0, side.getNumSamples(), -1.0f);

        s.stereo = SpectralDsp::stereoMidOnly;
        dsp.prepare (sr, 512, 2);
        auto a = side;
        run (dsp, a, s);
        r.check (maxDelayedError (a, side, dsp.getLatency()) == 0.0f, "Nur Mitte: reines Seitensignal bitgenau unverändert");

        s.stereo = SpectralDsp::stereoSideOnly;
        dsp.reset();
        auto b = side;
        const float in = toneDb (b, 1000.0);
        run (dsp, b, s);
        const float dSide = toneDb (b, 1000.0) - in;
        r.check (dSide < -10.0f, "Nur Seite: Seitensignal geregelt (" + pbtest::fmt (dSide) + " dB)");

        // Mitte laut (1 kHz), Seite leise (3 kHz): Mitte/Seite regelt nur die Mitte
        s.stereo = SpectralDsp::stereoMidSide;
        dsp.reset();
        auto m = pbtest::silence (2.0, sr);
        for (int i = 0; i < m.getNumSamples(); ++i)
        {
            const float mid = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / sr);
            const float sd = 0.005f * (float) std::sin (juce::MathConstants<double>::twoPi * 3000.0 * i / sr);
            m.setSample (0, i, mid + sd);
            m.setSample (1, i, mid - sd);
        }
        auto ref = m;
        run (dsp, m, s);
        // Seite messen: (L − R) / 2
        auto sideOut = pbtest::silence (2.0, sr, 1), sideIn = pbtest::silence (2.0, sr, 1);
        for (int i = 0; i < m.getNumSamples(); ++i)
        {
            sideOut.setSample (0, i, 0.5f * (m.getSample (0, i) - m.getSample (1, i)));
            sideIn.setSample (0, i, 0.5f * (ref.getSample (0, i) - ref.getSample (1, i)));
        }
        const float dMid = toneDb (m, 1000.0) - toneDb (ref, 1000.0);
        const float dQuietSide = toneDb (sideOut, 3000.0) - toneDb (sideIn, 3000.0);
        r.check (dMid < -10.0f && std::abs (dQuietSide) < 0.5f,
                 "Mitte/Seite: laute Mitte " + pbtest::fmt (dMid) + " dB, leise Seite " + pbtest::fmt (dQuietSide) + " dB");
    }

    //--- Neigung: + = Höhen reagieren weniger ---------------------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f; s.knee = 0.0f; s.attackMs = 5.0f; s.releaseMs = 50.0f;
        dsp.prepare (sr, 512, 2);
        auto a = pbtest::sine (8000.0, 2.0, sr, 0.25f);
        const float in = toneDb (a, 8000.0);
        run (dsp, a, s);
        const float flat = toneDb (a, 8000.0) - in;
        s.tilt = 100.0f;
        dsp.reset();
        auto b = pbtest::sine (8000.0, 2.0, sr, 0.25f);
        run (dsp, b, s);
        const float bright = toneDb (b, 8000.0) - in;
        r.check (bright > flat + 4.0f, "Neigung +100 %: 8 kHz weniger geregelt (" + pbtest::fmt (flat) + " -> " + pbtest::fmt (bright) + " dB)");
    }

    //--- Lernen: findet den Bereich einer Resonanz ----------------------------------------------------
    {
        Settings s = neutral();
        s.bands = 64;
        dsp.prepare (sr, 512, 2);
        dsp.meter.learn.store (1);
        auto x = pbtest::noise (SpectralDsp::learnSeconds + 1.0, sr, 0.05f, 2, 31);
        auto tone = pbtest::sine (3000.0, SpectralDsp::learnSeconds + 1.0, sr, 0.3f);
        for (int ch = 0; ch < 2; ++ch)
            x.addFrom (ch, 0, tone, ch, 0, x.getNumSamples());
        run (dsp, x, s);
        const float lo = dsp.meter.learnLow.load(), hi = dsp.meter.learnHigh.load();
        r.check (dsp.meter.learn.load() == 3 && lo < 3000.0f && hi > 3000.0f && hi / lo < 4.0f,
                 "Lernen: Bereich " + pbtest::fmt (lo, 0) + " - " + pbtest::fmt (hi, 0) + " Hz um die Resonanz bei 3 kHz");
    }

    //--- Verlauf für die Anzeige ---------------------------------------------------------------------
    {
        Settings s = neutral();
        s.thrDown = -30.0f; s.ratioDown = 4.0f;
        dsp.prepare (sr, 512, 2);
        const unsigned before = dsp.meter.histPos.load();
        auto x = pbtest::sine (1000.0, 1.0, sr, 0.5f);
        run (dsp, x, s);
        const unsigned frames = dsp.meter.histPos.load() - before;
        const unsigned last = (dsp.meter.histPos.load() - 1) % SpectralDsp::Meter::historyLength;
        r.check (frames > 150 && dsp.meter.histDown[last].load() < -6.0f && dsp.meter.histIn[last].load() > -8.0f,
                 "Verlauf: " + juce::String (frames) + " Rahmen/s, Absenkung " + pbtest::fmt (dsp.meter.histDown[last].load(), 1) + " dB");
    }

    //--- Rechenzeit (nur Info, CI-Rechner schwanken) ---------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        Settings s;
        s.bands = 64; s.mask = 0.5f; s.ratioUp = 2.0f; s.outEq = { 2.0f, 0.0f, -2.0f, 0.0f, 3.0f };
        s.detect = SpectralDsp::detectResonance; s.stereo = SpectralDsp::stereoMidSide;
        auto x = pbtest::noise (10.0, sr, 0.3f);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        run (dsp, x, s);
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        std::printf ("\n  Info: 10 s Stereo mit 64 Bändern in %.0f ms (%.1f %% Echtzeit)\n", ms, ms / 100.0);
    }

    return r.finish();
}
