#include "PbPlugin.h"
#include "SpectralDsp.h"
#include "ProEditor.h"

using namespace juce;

/** FH Spectral: spektraler Dynamik-Prozessor mit bis zu 64 Bändern ohne Crossover-Filter (STFT, linearphasig).
    Erkennung nach Pegel oder Resonanzen, Kompression ab- und aufwärts, Arbeitsbereich mit Solo und Lernen,
    Sidechain-EQ, Neigung, Ausgangs-EQ ohne Nachschwingen, Freistellen, Mitte/Seite, Delta.
    Latenz = FFT-Größe (2048 Samples bis 48 kHz, 4096 bis 96 kHz), wird dem Host gemeldet. */
class SpectralProcessor : public pb::Processor
{
public:
    SpectralProcessor() : pb::Processor (createLayout())
    {
        const auto raw = [this] (const String& id) { return params.getRawParameterValue (id); };
        bands = raw ("bands");
        thrDown = raw ("thrDown"); ratioDown = raw ("ratioDown");
        thrUp = raw ("thrUp"); ratioUp = raw ("ratioUp"); range = raw ("range");
        knee = raw ("knee"); attack = raw ("attack"); release = raw ("release");
        mask = raw ("mask"); mix = raw ("mix"); output = raw ("output");
        detect = raw ("detect"); stereo = raw ("stereo"); lo = raw ("lo"); hi = raw ("hi");
        solo = raw ("solo"); delta = raw ("delta"); tilt = raw ("tilt"); depth = raw ("depth");
        for (int i = 0; i < SpectralDsp::eqNodes; ++i)
        {
            sc[(size_t) i] = raw (spectral::eqId ("sc", i));
            eq[(size_t) i] = raw (spectral::eqId ("eq", i));
        }
    }

    // Reihenfolge und IDs nie ändern (gespeicherte Projekte); neue Parameter nur hinten anhängen.
    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("bands", "param.bands", { "16", "24", "32", "48", "64" }, 2));
        layout.add (pb::dbParam ("thrDown", "param.thrDown", -60.0f, 0.0f, -24.0f));
        layout.add (pb::floatParam ("ratioDown", "param.ratioDown", 1.0f, 20.0f, 2.0f, ":1", 4.0f, 1));
        layout.add (pb::dbParam ("thrUp", "param.thrUp", -80.0f, -10.0f, -50.0f));
        layout.add (pb::floatParam ("ratioUp", "param.ratioUp", 1.0f, 4.0f, 1.0f, ":1", 2.0f, 2));
        layout.add (pb::dbParam ("range", "param.range", 0.0f, 24.0f, 12.0f));
        layout.add (pb::dbParam ("knee", "param.knee", 0.0f, 24.0f, 6.0f));
        layout.add (pb::msParam ("attack", "param.attack", 1.0f, 300.0f, 20.0f));
        layout.add (pb::msParam ("release", "param.release", 10.0f, 2000.0f, 200.0f));
        layout.add (pb::percentParam ("mask", "param.mask", 0.0f));   // Maskierungs-Reduktion
        const char* scNames[] = { "param.sc1", "param.sc2", "param.sc3", "param.sc4", "param.sc5" };
        const char* eqNames[] = { "param.eq1", "param.eq2", "param.eq3", "param.eq4", "param.eq5" };
        for (int i = 0; i < SpectralDsp::eqNodes; ++i)
            layout.add (pb::dbParam (spectral::eqId ("sc", i), scNames[i], -18.0f, 18.0f, 0.0f));
        for (int i = 0; i < SpectralDsp::eqNodes; ++i)
            layout.add (pb::dbParam (spectral::eqId ("eq", i), eqNames[i], -12.0f, 12.0f, 0.0f));
        layout.add (pb::percentParam ("mix", "param.mix", 1.0f));
        layout.add (pb::dbParam ("output", "param.output", -24.0f, 24.0f, 0.0f));
        // ab hier: Erkennung, Kanäle, Arbeitsbereich, Delta, Neigung, Ansicht
        layout.add (pb::choiceParam ("detect", "param.detect", { "choice.detect.level", "choice.detect.resonance" }, 0));
        layout.add (pb::choiceParam ("stereo", "param.stereo",
                                     { "choice.stereo.linked", "choice.stereo.ms", "choice.stereo.mid", "choice.stereo.side" }, 0));
        layout.add (pb::hzParam ("lo", "param.lo", 20.0f, 20000.0f, 20.0f));
        layout.add (pb::hzParam ("hi", "param.hi", 20.0f, 20000.0f, 20000.0f));
        layout.add (pb::boolParam ("solo", "param.solo", false));
        layout.add (pb::boolParam ("delta", "param.delta", false));
        layout.add (pb::floatParam ("tilt", "param.tilt", -100.0f, 100.0f, 0.0f, "%", 0.0f, 0));
        layout.add (pb::choiceParam ("view", "param.view", { "choice.view.spectrum", "choice.view.history" }, 0));
        layout.add (pb::dbParam ("depth", "param.depth", 0.0f, 48.0f, 24.0f));
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)
    // Akzent der Profi-Linie (palette.json): FH Spectral
    Colour getPluginColour() const override { return pb::pro::accentFor ("Spectral").dark; }

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Nur Abweichungen vom Standard
    // (32 Bänder, Pegel, ab −24 dB 2:1, auf aus, Knee 6, Attack 20, Release 200, EQs flach, Bereich 20 Hz-20 kHz).
    // bands: Index (4 = 64), detect 1 = Resonanzen, stereo 3 = nur Seite.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "Grundlagen", "Sanft glätten",           { { "thrDown", -30 }, { "ratioDown", 1.5f }, { "knee", 12 }, { "attack", 40 }, { "release", 400 } } },
            { "Grundlagen", "preset.resonanceGentle",  { { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "thrDown", -30 }, { "ratioDown", 2 }, { "attack", 5 }, { "release", 80 } } },
            { "Grundlagen", "Ab und auf",              { { "thrDown", -24 }, { "ratioDown", 2 }, { "thrUp", -48 }, { "ratioUp", 1.5f }, { "range", 6 } } },

            { "Mastering", "Master transparent",       { { "bands", 4 }, { "thrDown", -22 }, { "ratioDown", 1.4f }, { "knee", 12 }, { "attack", 30 }, { "release", 300 } } },
            { "Mastering", "preset.masterHarsh",       { { "detect", 1 }, { "depth", 6 }, { "bands", 4 }, { "lo", 2000 }, { "hi", 9000 }, { "thrDown", -28 }, { "ratioDown", 2.5f },
                                                         { "attack", 3 }, { "release", 60 } } },
            { "Mastering", "preset.masterLowMid",      { { "detect", 1 }, { "depth", 6 }, { "bands", 4 }, { "lo", 150 }, { "hi", 600 }, { "thrDown", -28 }, { "ratioDown", 2 },
                                                         { "attack", 15 }, { "release", 150 } } },
            { "Mastering", "Resonanzen zähmen",        { { "bands", 4 }, { "thrDown", -30 }, { "ratioDown", 3 }, { "knee", 6 }, { "attack", 10 }, { "release", 120 },
                                                         { "sc1", -6 }, { "sc4", 4 } } },
            { "Mastering", "Master verdichten",        { { "bands", 3 }, { "thrDown", -26 }, { "ratioDown", 2 }, { "thrUp", -44 }, { "ratioUp", 1.6f },
                                                         { "range", 6 }, { "attack", 25 }, { "release", 250 }, { "eq5", 1.5f } } },

            { "Mix", "Bus zusammenkleben",             { { "thrDown", -26 }, { "ratioDown", 2 }, { "attack", 30 }, { "release", 250 }, { "mask", 25 } } },
            { "Mix", "preset.sideHighs",               { { "stereo", 3 }, { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "lo", 4000 }, { "hi", 16000 }, { "thrDown", -30 },
                                                         { "ratioDown", 3 }, { "attack", 5 }, { "release", 80 } } },
            { "Mix", "Mitten entmatschen",             { { "thrDown", -28 }, { "ratioDown", 2.5f }, { "sc2", 6 }, { "sc3", 3 }, { "mask", 40 } } },

            { "Gesang", "Gesang glätten",              { { "bands", 3 }, { "thrDown", -28 }, { "ratioDown", 2.5f }, { "attack", 8 }, { "release", 100 }, { "sc1", -12 }, { "sc4", 3 } } },
            { "Gesang", "preset.vocalNasal",           { { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "lo", 700 }, { "hi", 2000 }, { "thrDown", -28 }, { "ratioDown", 3 },
                                                         { "attack", 5 }, { "release", 70 } } },
            { "Gesang", "preset.vocalSibilance",       { { "detect", 1 }, { "depth", 12 }, { "bands", 4 }, { "lo", 5000 }, { "hi", 11000 }, { "thrDown", -32 }, { "ratioDown", 4 },
                                                         { "attack", 1 }, { "release", 40 } } },
            { "Gesang", "Härten entschärfen",          { { "bands", 4 }, { "thrDown", -32 }, { "ratioDown", 5 }, { "attack", 3 }, { "release", 60 },
                                                         { "sc1", -18 }, { "sc2", -18 }, { "sc3", -12 }, { "sc4", 6 }, { "sc5", 6 } } },

            { "Drums", "preset.drumRing",              { { "detect", 1 }, { "depth", 12 }, { "bands", 4 }, { "lo", 150 }, { "hi", 1200 }, { "thrDown", -26 }, { "ratioDown", 4 },
                                                         { "attack", 2 }, { "release", 120 } } },
            { "Drums", "Drums auffalten",              { { "thrDown", -20 }, { "ratioDown", 2 }, { "thrUp", -40 }, { "ratioUp", 2 }, { "range", 9 },
                                                         { "attack", 15 }, { "release", 120 } } },

            { "Bass", "preset.bassBoom",               { { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "lo", 40 }, { "hi", 250 }, { "thrDown", -26 }, { "ratioDown", 3 },
                                                         { "attack", 10 }, { "release", 150 } } },
            { "Gitarre", "preset.guitarFizz",          { { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "lo", 3000 }, { "hi", 8000 }, { "thrDown", -30 }, { "ratioDown", 3 },
                                                         { "attack", 3 }, { "release", 60 } } },
            { "Raum", "preset.roomTones",              { { "detect", 1 }, { "depth", 9 }, { "bands", 4 }, { "lo", 100 }, { "hi", 800 }, { "thrDown", -30 }, { "ratioDown", 3 },
                                                         { "attack", 20 }, { "release", 250 }, { "mix", 80 } } },

            { "Kreativ", "Spektral plattdrücken",      { { "bands", 4 }, { "thrDown", -40 }, { "ratioDown", 8 }, { "thrUp", -40 }, { "ratioUp", 4 },
                                                         { "range", 18 }, { "knee", 0 }, { "attack", 5 }, { "release", 80 } } },
            { "Kreativ", "Rauschen nach vorn",         { { "ratioDown", 1 }, { "thrUp", -30 }, { "ratioUp", 3 }, { "range", 20 }, { "attack", 10 }, { "release", 300 }, { "mix", 70 } } },
            { "Kreativ", "Nur das Lauteste",           { { "bands", 4 }, { "ratioDown", 1 }, { "mask", 100 }, { "attack", 5 }, { "release", 80 } } },
        };
    }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Nur für Vorschaubilder (EditorSnapshot): PB_DEMO=1 schickt ein
    // Beispielsignal durch den DSP, PB_VIEW=1 zeigt den Verlauf.
    AudioProcessorEditor* createEditor() override
    {
        const bool demo = SystemStats::getEnvironmentVariable ("PB_DEMO", {}) == "1";
        if (demo)
            loadDemo();
        return new spui::Editor (*this, dsp.meter, [this] { return getProcessingSampleRate(); }, demo);
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        setDspLatency (dsp.getLatency());
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        dsp.process (buffer, settings());
    }

private:
    SpectralDsp::Settings settings() const
    {
        SpectralDsp::Settings s;
        s.bands = SpectralDsp::bandChoices[jlimit (0, 4, roundToInt (bands->load()))];
        s.thrDown = thrDown->load(); s.ratioDown = ratioDown->load();
        s.thrUp = thrUp->load(); s.ratioUp = ratioUp->load(); s.range = range->load();
        s.knee = knee->load(); s.attackMs = attack->load(); s.releaseMs = release->load();
        s.mask = mask->load(); s.mix = mix->load(); s.outputDb = output->load();
        s.detect = roundToInt (detect->load());
        s.stereo = roundToInt (stereo->load());
        s.lowHz = jmin (lo->load(), hi->load());
        s.highHz = jmax (lo->load(), hi->load());
        s.solo = solo->load() > 0.5f;
        s.delta = delta->load() > 0.5f;
        s.tilt = tilt->load();
        s.depth = depth->load();
        for (int i = 0; i < SpectralDsp::eqNodes; ++i)
        {
            s.scEq[(size_t) i] = sc[(size_t) i]->load();
            s.outEq[(size_t) i] = eq[(size_t) i]->load();
        }
        return s;
    }

    void loadDemo()
    {
        const auto set = [this] (const String& id, float v)
        {
            if (auto* p = params.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (v));
        };
        set ("detect", 1.0f); set ("bands", 4.0f); set ("thrDown", -30.0f); set ("ratioDown", 3.0f);
        set ("lo", 180.0f); set ("hi", 9000.0f); set ("sc1", -6.0f); set ("sc4", 4.0f);
        set ("eq1", 2.0f); set ("eq3", -1.5f); set ("eq5", 3.0f); set ("release", 250.0f); set ("attack", 8.0f);
        if (SystemStats::getEnvironmentVariable ("PB_VIEW", {}) == "1")
            set ("view", 1.0f);

        // rosa-ähnliches Rauschen mit Bass, zwei Resonanzen und Schlägen: Spektrum, Regelung und Verlauf zeigen etwas
        const double sr = 48000.0;
        dsp.prepare (sr, 1024, 2);
        Random rng (3);
        float b0 = 0, b1 = 0, b2 = 0;
        AudioBuffer<float> buffer (2, 1024);
        const auto s = settings();
        for (int round = 0; round < 260; ++round)
        {
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float white = rng.nextFloat() * 2.0f - 1.0f;
                b0 = 0.99765f * b0 + white * 0.0990460f;
                b1 = 0.96300f * b1 + white * 0.2965164f;
                b2 = 0.57000f * b2 + white * 1.0526913f;
                const double t = (round * buffer.getNumSamples() + i) / sr;
                const double beat = std::fmod (t, 0.5);
                const float kick = (float) (std::sin (MathConstants<double>::twoPi * 55.0 * t) * std::exp (-6.0 * beat));
                const float swell = (float) (0.6 + 0.4 * std::sin (MathConstants<double>::twoPi * 0.4 * t));
                const float ring = swell * (0.18f * (float) std::sin (MathConstants<double>::twoPi * 660.0 * t)
                                            + 0.06f * (float) std::sin (MathConstants<double>::twoPi * 3100.0 * t));
                const float pink = 0.08f * (b0 + b1 + b2 + white * 0.1848f) * (float) (0.5 + std::exp (-4.0 * beat));
                buffer.setSample (0, i, pink + 0.45f * kick + ring + 0.015f * white);
                buffer.setSample (1, i, 0.9f * pink + 0.45f * kick + ring + 0.015f * white);
            }
            dsp.process (buffer, s);
        }
    }

    std::atomic<float>* bands = nullptr, *thrDown = nullptr, *ratioDown = nullptr, *thrUp = nullptr, *ratioUp = nullptr,
                       *range = nullptr, *knee = nullptr, *attack = nullptr, *release = nullptr, *mask = nullptr,
                       *mix = nullptr, *output = nullptr, *detect = nullptr, *stereo = nullptr, *lo = nullptr,
                       *hi = nullptr, *solo = nullptr, *delta = nullptr, *tilt = nullptr, *depth = nullptr;
    std::array<std::atomic<float>*, SpectralDsp::eqNodes> sc {}, eq {};
    SpectralDsp dsp;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SpectralProcessor(); }
