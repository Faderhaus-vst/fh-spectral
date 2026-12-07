#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

/** DSP von FH Spectral - ohne JUCE-Processor, damit der Test ihn direkt messen kann.

    Spektraler Dynamik-Prozessor auf einer STFT (Hann-Analyse und -Synthese, 8-fache Überlappung):
      - bis zu 64 Bänder, gleichmäßig auf der ERB-Skala zwischen 25 Hz und 18 kHz verteilt. Jedes FFT-Bin
        gehört mit dreieckigen Gewichten zu den zwei nächsten Bändern (Summe 1) - es gibt keine Crossover-Filter,
        also auch keine Phasendrehung: die Verstärkung ist reell, die Phase jedes Bins bleibt unverändert.
      - Erkennung nach Pegel (klassisch) oder nach Resonanzen (Abstand zum Verlauf der Nachbarbänder).
      - je Band Kompression abwärts (über der Ab-Schwelle) und aufwärts (unter der Auf-Schwelle, bis "Max").
      - Sidechain-EQ und Neigung: verschieben den gemessenen Pegel je Bereich (wie stark ein Bereich reagiert).
      - Arbeitsbereich (unten/oben, weiche Kanten): nur dort wird geregelt; Solo hört nur den Bereich.
      - Ausgangs-EQ: weiche Kurve über 5 Stützstellen, direkt als reelle Spektralverstärkung -> linearphasig.
      - Freistellen: Bänder, die von lauten Nachbarn verdeckt werden, werden leiser.
      - Kanäle: Stereo (gemeinsam), Mitte/Seite getrennt, nur Mitte, nur Seite.
      - Delta: nur das hören, was die Regelung wegnimmt (bzw. hinzufügt).
    Ausgang = verzögerter Eingang + Overlap-Add von X·(G − 1). Sind alle Verstärkungen 1, wird nichts addiert:
    der Ausgang ist bitgenau der verzögerte Eingang. Latenz = FFT-Größe (2048 bis 48 kHz, 4096 bis 96 kHz). */
class SpectralDsp
{
public:
    static constexpr int maxBands = 64;
    static constexpr int eqNodes = 5;
    static constexpr int specPoints = 256;
    static constexpr int overlap = 8;
    static constexpr float eqHz[eqNodes] = { 50.0f, 200.0f, 800.0f, 3200.0f, 12800.0f };
    static constexpr int bandChoices[] = { 16, 24, 32, 48, 64 };

    enum Detect { detectLevel = 0, detectResonance = 1 };
    enum Stereo { stereoLinked = 0, stereoMidSide = 1, stereoMidOnly = 2, stereoSideOnly = 3 };

    struct Settings
    {
        int bands = 32;
        float thrDown = -24.0f, ratioDown = 2.0f;          // dB, 1..20 (1 = aus)
        float thrUp = -50.0f, ratioUp = 1.0f;              // dB, 1..4  (1 = aus)
        float range = 12.0f;                               // größte Anhebung aufwärts, dB
        float knee = 6.0f;                                 // dB
        float attackMs = 20.0f, releaseMs = 200.0f;
        float mask = 0.0f;                                 // 0..1
        std::array<float, eqNodes> scEq {};                // dB, Sidechain-EQ
        std::array<float, eqNodes> outEq {};               // dB, Ausgangs-EQ
        float mix = 1.0f;                                  // 0..1
        float outputDb = 0.0f;
        int detect = detectLevel;
        int stereo = stereoLinked;
        float lowHz = 20.0f, highHz = 20000.0f;            // Arbeitsbereich
        bool solo = false, delta = false;
        float tilt = 0.0f;                                 // -100..100 %: + = heller (Höhen reagieren weniger)
        float depth = 24.0f;                               // größte Absenkung abwärts, dB
    };

    /** Für die Anzeige (Audio-Thread schreibt, Editor liest). */
    struct Meter
    {
        Meter();
        static constexpr int historyLength = 1024;

        std::atomic<int> bands { 32 }, units { 1 };
        std::array<std::atomic<float>, maxBands> level, gain, gainSide;  // Detektorpegel (dB), Regelung (dB) Mitte/Seite
        std::array<std::atomic<float>, specPoints> specIn, specOut;      // Spektrum je Anzeigepunkt (dB)
        std::atomic<unsigned> frames { 0 };

        // Verlauf: je STFT-Rahmen Eingangsspitze, stärkste Absenkung, stärkste Anhebung (dB)
        std::array<std::atomic<float>, historyLength> histIn, histDown, histUp;
        std::atomic<unsigned> histPos { 0 };

        // Lernen: 0 aus, 1 angefordert, 2 läuft, 3 fertig (Ergebnis in learnLow/learnHigh)
        std::atomic<int> learn { 0 };
        std::atomic<float> learnLow { 20.0f }, learnHigh { 20000.0f }, learnProgress { 0.0f };
    };

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    /** Verarbeitet den Block an Ort und Stelle (1 oder 2 Kanäle). Einstellungen gelten ab dem nächsten STFT-Rahmen;
        Wechsel werden durch die Überlappung weich überblendet. */
    void process (juce::AudioBuffer<float>&, const Settings&);

    int getLatency() const noexcept { return fftSize; }
    static int fftSizeFor (double sampleRate);

    //--- Geometrie, gemeinsam mit der Anzeige -------------------------------------------
    static float hzToErb (float hz);
    static float erbToHz (float erb);
    static float bandCentreHz (int band, int bands);
    static float eqCurveDb (float hz, const float* gains);        // weiche Kurve über die 5 Stützstellen
    static float specPointHz (int point);                         // 20 Hz .. 20 kHz logarithmisch
    static float regionWeight (float hz, float lowHz, float highHz);   // 1 im Bereich, weiche Kanten (1/3 Oktave)

    /** Abstand der Resonanz-Erkennung: ein Band genau auf dem Verlauf misst so viel (dB). */
    static constexpr float resonanceReference = -30.0f;
    static constexpr float learnSeconds = 4.0f;

    Meter meter;

private:
    static constexpr int maxUnits = 2;

    void processFrame (const Settings&);
    void setLayout (int bands);
    float staticGainDb (float levelDb, const Settings&) const;
    void computeTrend (const float* lvl, float* trend) const;
    void finishLearning();

    double sampleRate = 48000.0;
    int numChannels = 2, fftSize = 2048, hop = 256, numBins = 1025;
    std::unique_ptr<juce::dsp::FFT> fft;

    std::vector<float> window;
    float powerNorm = 1.0f, olaScale = 1.0f;

    struct Channel
    {
        std::vector<float> frame, accum, ready, dry, work;
        int dryPos = 0;
    };
    std::array<Channel, 2> channels;
    int inCount = 0, outCount = 0;
    float hopPeak = 0.0f;

    // Bänder
    int bands = 0;
    std::vector<int> binBand;        // unteres Band jedes Bins
    std::vector<float> binWeight;    // Gewicht des oberen Bandes (0..1)
    std::vector<float> binHz;
    std::vector<float> binDynDb, binSmoothDb, binRegion;
    std::array<float, maxBands> centreErb {};
    std::array<std::array<float, maxBands>, maxUnits> envelope {}, level {}, bandSmooth {};
    float bandNorm = 1.0f;

    std::array<std::vector<float>, maxUnits> power, gainLin;
    std::array<int, specPoints> specLo {}, specHi {};
    std::array<float, specPoints> specPos {};   // >= 0: Bin-Position zum Interpolieren

    // Lernen
    std::array<double, maxBands> learnSum {};
    int learnCount = 0;

    juce::SmoothedValue<float> outGain { 1.0f };
};
