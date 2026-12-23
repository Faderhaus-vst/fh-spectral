#pragma once

// FH Spectral im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Spectral",
// mockups/quelle/Spectral.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   oben        Spectrum/History als Pillen, Legende, LEARN, SOLO, DELTA
//   Anzeige     Spektrum In (Fläche) / Out (Linie), Schwellen "Down" und "Up" als waagerechte Linien mit Chips
//               (senkrecht ziehen), Bereichsgrenzen als Chips (waagerecht ziehen, außerhalb abgedunkelt);
//               darunter "Gain change per band": je Band ein Balken (Absenkung nach unten, Anhebung nach oben)
//               Ansicht History: Wellenform mit Regelung über die Zeit
//   Mini-EQs    Sidechain EQ und Output EQ, je 5 Punkte, senkrecht ziehen
//   Konsole     Downward: Threshold als Ring, Ratio, Max Cut. Upward (blau): Threshold, Ratio, Max Boost.
//               Attack, Release, Knee, Tilt, Unmask als Bogenschieber
//   Fuß         Detection, Channels, Bands, Mix, Output

#include "FhPro.h"
#include "SpectralDsp.h"
#include "FhSmooth.h"
#include <functional>
#include <memory>
#include <vector>

namespace spectral
{
    inline juce::String eqId (const char* prefix, int node) { return juce::String (prefix) + juce::String (node + 1); }
}

namespace spui
{
    namespace pro = pb::pro;

    inline float X (float hz)   { return 14.0f + std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f) * 932.0f; }
    inline float F (float x)    { return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, (x - 14.0f) / 932.0f)); }
    inline float Y (float db)   { return 40.0f + (-db - 12.0f) / 66.0f * 156.0f; }

    /** Zweitfarbe für Anhebung und Output-EQ (upC im Mockup). */
    inline pro::Accent upAccent()      { return { juce::Colour (0xff6ab8ff), juce::Colour (0xff1f6fb8), juce::Colour (0xff1f6fb8) }; }
    inline juce::Colour upColour (const pro::Look& look) { return look.dark ? upAccent().dark : upAccent().light; }
    inline juce::Colour cutColour (const pro::Look& look) { return look.dark ? juce::Colour (0xffff8a7a) : juce::Colour (0xffc0392b); }

    inline juce::String hzShort (float hz)
    {
        return hz >= 1000.0f ? pro::fmt::number (hz / 1000.0f, std::abs (hz / 1000.0f - std::round (hz / 1000.0f)) < 0.01f ? 0 : 1) + "k"
                             : juce::String (juce::roundToInt (hz));
    }

    //==============================================================================
    /** Fläche mit eigenem Akzent (Upward-Regler und Output-EQ in Blau). Klicks auf freie Stellen gehen durch. */
    class AccentBox : public juce::Component, public pro::LookHolder
    {
    public:
        AccentBox()   { setInterceptsMouseClicks (false, true); }
        void sync (const pro::Look& base, pro::Accent a)
        {
            const auto next = pro::Look::make (base.dark, a, base.bypassed);
            if (next.dark != look.dark || next.bypassed != look.bypassed || next.accent.dark != look.accent.dark)
            {
                look = next;
                repaint();
            }
        }
    };

    //==============================================================================
    /** Schild 22 hoch (LEARN, SOLO, DELTA oben rechts): an einen Bool-Parameter oder als Aktion. */
    class TopTag : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        TopTag (juce::AudioProcessorValueTreeState& p, const juce::String& id, const juce::String& key) : textKey (key)
        {
            if (id.isNotEmpty())
                param = std::make_unique<pro::ParamRef> (p, id);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        std::function<void()> onClick;
        bool forcedOn = false;
        juce::String extra;   // z.B. Lernfortschritt

        juce::String text() const   { return pro::upper (pb::tr (textKey)) + (extra.isNotEmpty() ? " " + extra : juce::String()); }
        int preferredWidth() const  { return (int) std::ceil (10.0f + 6.0f + 6.0f + pro::textWidth (font(), text()) + 10.0f + 2.0f); }
        bool isOn() const           { return forcedOn || (param != nullptr && param->value01() > 0.5f); }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const bool on = isOn();
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            if (on)
            {
                g.setColour (look.A (look.dark ? 0.16f : 0.12f));
                g.fillRoundedRectangle (b, 11.0f);
            }
            else if (isMouseOver())
            {
                g.setColour (T.ctrl);
                g.fillRoundedRectangle (b, 11.0f);
            }
            g.setColour (on ? acc : T.line2);
            g.drawRoundedRectangle (b, 11.0f, 1.0f);
            const auto dot = juce::Rectangle<float> (10.5f, b.getCentreY() - 3.0f, 6.0f, 6.0f);
            if (on)
            {
                g.setColour (acc.withAlpha (0.45f));
                g.fillEllipse (dot.expanded (2.0f));
                g.setColour (acc);
                g.fillEllipse (dot);
            }
            else
            {
                g.setColour (T.faint);
                g.drawEllipse (dot.reduced (0.75f), 1.5f);
            }
            pro::drawText (g, text(), b.withTrimmedLeft (22.0f).withTrimmedRight (9.0f), font(), on ? (look.dark ? acc : T.text) : T.muted,
                           juce::Justification::centredLeft);
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            if (param != nullptr)
                param->setOnce01 (param->value01() > 0.5f ? 0.0f : 1.0f);
            if (onClick)
                onClick();
            repaint();
        }

    private:
        static juce::Font font()   { return pro::font (10.0f, pro::Weight::bold, 0.14f); }
        std::unique_ptr<pro::ParamRef> param;
        juce::String textKey;
    };

    //==============================================================================
    /** Anzeige 0..960 x 360: Spektrum bzw. Verlauf, Schwellen, Bereich, Regelung je Band, zwei Mini-EQs. */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Display (juce::AudioProcessorValueTreeState& p, SpectralDsp::Meter& m, std::function<double()> rate)
            : params (p), meter (m), sampleRate (std::move (rate)),
              thrDown (p, "thrDown"), thrUp (p, "thrUp"), lo (p, "lo"), hi (p, "hi"), view (p, "view")
        {
            for (int i = 0; i < SpectralDsp::eqNodes; ++i)
            {
                nodes.push_back (std::make_unique<pro::ParamRef> (p, spectral::eqId ("sc", i)));
                nodes.push_back (std::make_unique<pro::ParamRef> (p, spectral::eqId ("eq", i)));
            }
        }

        bool frozen = false;
        float peakCut() const
        {
            float m = 0.0f;
            for (int b = 0; b < bands; ++b)
                m = juce::jmax (m, -gain[(size_t) b]);
            return m;
        }

        /** Je Bild: Spektrum vom DSP holen und weich nachführen (ohne neue Rahmen ausblenden). */
        void pullSpectrum (double dt, bool immediate)
        {
            const unsigned frames = meter.frames.load();
            if (frames != lastSpecFrames || immediate)
            {
                lastSpecFrames = frames;
                in.feed ([this] (int p) { return meter.specIn[(size_t) p].load(); }, 1.4f);
                out.feed ([this] (int p) { return meter.specOut[(size_t) p].load(); }, 1.4f);
            }
            else if (frozen)
                return;   // Vorschaubild: Demo-Signal stehen lassen
            if (immediate)
            {
                in.snap();
                out.snap();
                return;
            }
            in.advance (dt, 30.0f, 90.0f);
            out.advance (dt, 30.0f, 90.0f);
        }

        /** 30 Hz: Regelung vom DSP holen. */
        void pull (bool immediate)
        {
            const unsigned frames = meter.frames.load();
            const bool fresh = frames != lastFrames;
            lastFrames = frames;
            if (! fresh && ! immediate && frozen)
                return;   // Vorschaubild: Demo-Signal stehen lassen
            bands = juce::jlimit (2, SpectralDsp::maxBands, meter.bands.load());
            for (int b = 0; b < SpectralDsp::maxBands; ++b)
                gain[(size_t) b] = fresh || immediate ? meter.gain[(size_t) b].load() : gain[(size_t) b] * 0.8f;
        }

        bool hitTest (int, int y) override   { return y < 362; }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto upC = upColour (look);
            const bool history = juce::roundToInt (view.plain()) == 1;
            const auto sf = pro::font (10.0f, pro::Weight::semiBold, 0.0f, true);

            // Legende
            {
                float x = 220.0f;
                const auto lf = pro::font (10.0f, pro::Weight::bold, 0.1f);
                const std::pair<const char*, int> items[] = { { "label.input", 0 }, { "label.output", 1 }, { "label.cut", 2 }, { "label.boost", 3 } };
                for (auto& [key, kind] : items)
                {
                    const float cy = 19.0f;
                    if (kind == 0)
                    {
                        g.setColour (look.dark ? juce::Colour (170, 178, 190).withAlpha (0.4f) : juce::Colour (80, 88, 100).withAlpha (0.3f));
                        g.fillRoundedRectangle ({ x, cy - 4.0f, 12.0f, 8.0f }, 2.0f);
                        x += 18.0f;
                    }
                    else if (kind == 1)
                    {
                        g.setColour (look.lineColour());
                        g.fillRect (juce::Rectangle<float> (x, cy - 1.0f, 14.0f, 2.0f));
                        x += 20.0f;
                    }
                    else
                    {
                        g.setColour (kind == 2 ? acc : upC);
                        g.fillRoundedRectangle ({ x, cy - 4.0f, 8.0f, 8.0f }, 2.0f);
                        x += 14.0f;
                    }
                    const auto t = pro::upper (pb::tr (key));
                    const float w = pro::textWidth (lf, t);
                    pro::drawText (g, t, { x, 12.0f, w + 1.0f, 14.0f }, lf, T.muted, juce::Justification::centredLeft);
                    x += w + 12.0f;
                }
            }

            //--- Spektrum bzw. Verlauf ------------------------------------------------------
            if (! history)
            {
                for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
                {
                    g.setColour (T.grid);
                    g.fillRect (juce::Rectangle<float> (X (hz) - 0.5f, 38.0f, 1.0f, 222.0f));
                    pro::drawText (g, hzShort (hz), { X (hz) + 3.0f, 246.0f, 40.0f, pro::lineHeight (10.0f) }, sf, T.faint, juce::Justification::centredLeft);
                }
                for (float d : { -24.0f, -36.0f, -48.0f, -60.0f })
                {
                    g.setColour (T.grid);
                    g.fillRect (juce::Rectangle<float> (14.0f, Y (d) - 0.5f, 932.0f, 1.0f));
                    pro::drawText (g, pro::fmt::realMinus (juce::String ((int) d)), { 892.0f, Y (d) - 13.0f, 50.0f, pro::lineHeight (10.0f) }, sf,
                                   T.faint, juce::Justification::centredRight);
                }
                {
                    juce::Graphics::ScopedSaveState s (g);
                    g.reduceClipRegion (juce::Rectangle<int> (14, 38, 932, 158));
                    juce::Path inP, outP;
                    inP.startNewSubPath (14.0f, 196.0f);
                    std::vector<juce::Point<float>> pts ((size_t) SpectralDsp::specPoints);
                    const auto add = [&] (juce::Path& path, const pb::smooth::SmoothValues& v, bool startNew)
                    {
                        for (int i = 0; i < SpectralDsp::specPoints; ++i)
                            pts[(size_t) i] = { X (SpectralDsp::specPointHz (i)), juce::jmin (196.0f, Y (v[(size_t) i])) };
                        pb::smooth::addCurve (path, pts, startNew);
                    };
                    add (inP, in, false);
                    add (outP, out, true);
                    inP.lineTo (946.0f, 196.0f);
                    inP.closeSubPath();
                    g.setColour (look.dark ? juce::Colour (170, 178, 190).withAlpha (0.14f) : juce::Colour (80, 88, 100).withAlpha (0.10f));
                    g.fillPath (inP);
                    g.setColour (look.lineColour());
                    g.strokePath (outP, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                    for (auto [ref, col] : { std::pair<pro::ParamRef*, juce::Colour> { &thrDown, acc }, { &thrUp, upC } })
                    {
                        juce::Path line, dashed;
                        const float y = juce::jlimit (38.0f, 196.0f, Y (ref->plain()));
                        line.startNewSubPath (14.0f, y);
                        line.lineTo (946.0f, y);
                        const float dash[] = { 7.0f, 5.0f };
                        juce::PathStrokeType (hot == (ref == &thrDown ? Hot::down : Hot::up) ? 2.0f : 1.4f).createDashedStroke (dashed, line, dash, 2);
                        g.setColour (col);
                        g.fillPath (dashed);
                    }
                }
            }
            else
                paintHistory (g, look);

            // Regelung je Band
            g.setColour (look.dark ? juce::Colours::white.withAlpha (0.03f) : juce::Colours::black.withAlpha (0.03f));
            g.fillRoundedRectangle ({ 14.0f, 196.0f, 932.0f, 64.0f }, 6.0f);
            g.setColour (T.grid2);
            g.fillRect (juce::Rectangle<float> (14.0f, 227.5f, 932.0f, 1.0f));
            for (int b = 0; b < bands; ++b)
            {
                const float c = X (SpectralDsp::bandCentreHz (b, bands));
                const float l = b == 0 ? 14.0f : 0.5f * (c + X (SpectralDsp::bandCentreHz (b - 1, bands)));
                const float r = b == bands - 1 ? 946.0f : 0.5f * (c + X (SpectralDsp::bandCentreHz (b + 1, bands)));
                const float gv = gain[(size_t) b];
                const float h = juce::jmax (1.5f, juce::jmin (30.0f, std::abs (gv) * 3.0f));
                const float op = std::abs (gv) < 0.1f ? 0.25f : 0.55f + 0.45f * juce::jmin (1.0f, std::abs (gv) / 12.0f);
                g.setColour ((gv > 0.0f ? upC : acc).withAlpha (op));
                g.fillRoundedRectangle ({ l + 1.0f, gv > 0.0f ? 228.0f - h : 228.0f, juce::jmax (1.5f, r - l - 2.0f), h }, 2.0f);
            }

            // Arbeitsbereich: außerhalb abgedunkelt, Grenzen mit Chips
            if (! history)
            {
                const float xl = X (lowHz()), xh = X (highHz());
                g.setColour (look.dark ? juce::Colours::black.withAlpha (0.4f) : juce::Colours::white.withAlpha (0.6f));
                g.fillRect (juce::Rectangle<float> (14.0f, 38.0f, juce::jmax (0.0f, xl - 14.0f), 222.0f));
                g.fillRect (juce::Rectangle<float> (xh, 38.0f, juce::jmax (0.0f, 946.0f - xh), 222.0f));
                g.setColour (acc);
                g.fillRect (juce::Rectangle<float> (xl - 0.65f, 38.0f, 1.3f, 222.0f));
                g.fillRect (juce::Rectangle<float> (xh - 0.65f, 38.0f, 1.3f, 222.0f));

                drawChip (g, look, thrChip (true), thrText (true), acc, hot == Hot::down);
                drawChip (g, look, thrChip (false), thrText (false), upC, hot == Hot::up);
                drawChip (g, look, regionChip (true), lo.text(), acc, hot == Hot::low, true);
                drawChip (g, look, regionChip (false), hi.text(), acc, hot == Hot::high, true);
            }
            pro::drawText (g, pro::upper (pb::tr ("label.gainPerBand")) + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (bands),
                           { 22.0f, 199.0f, 400.0f, pro::lineHeight (9.0f) }, pro::font (9.0f, pro::Weight::bold, 0.14f), T.muted,
                           juce::Justification::centredLeft);
            if (status.isNotEmpty())
                pro::drawText (g, status, { 22.0f, 174.0f, 400.0f, 18.0f }, pro::font (12.0f, pro::Weight::bold), look.accText(),
                               juce::Justification::centredLeft);

            //--- Mini-EQs --------------------------------------------------------------------
            paintEq (g, look, 0, acc);
            paintEq (g, look, 1, upC);
        }

        //--- Maus ------------------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hitAt (e.position);
            if (h != hot)
            {
                hot = h;
                repaint();
            }
            setMouseCursor (h == Hot::down || h == Hot::up || h >= Hot::node0 ? juce::MouseCursor::UpDownResizeCursor
                          : h == Hot::low || h == Hot::high ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        }

        void mouseExit (const juce::MouseEvent&) override   { hot = Hot::none; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            drag = hitAt (e.position);
            if (auto* r = refFor (drag))
            {
                startValue = r->value01();
                r->begin();
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            auto* r = refFor (drag);
            if (r == nullptr)
                return;
            const bool fine = e.mods.isShiftDown();
            if (drag == Hot::low || drag == Hot::high)
            {
                // Chip folgt der Maus (Chip sitzt 40 px innen neben der Grenze)
                float hz = F (e.position.x + (drag == Hot::low ? -40.0f : 40.0f));
                hz = drag == Hot::low ? juce::jmin (hz, highHz() / 1.12f) : juce::jmax (hz, lowHz() * 1.12f);
                r->setPlain (hz);
            }
            else
            {
                const float full = drag >= Hot::node0 ? 68.0f : 190.0f;
                r->set01 (startValue + pro::interact::dragDelta ((float) -e.getDistanceFromDragStartY(), full, fine));
            }
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (auto* r = refFor (drag))
                r->end();
            drag = Hot::none;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (auto* r = refFor (hitAt (e.position)))
                r->reset();
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            if (p.y >= 270.0f)
                return pb::tr (p.x < 480.0f ? "tip.scEq" : "tip.outEq");
            if (p.y >= 38.0f && p.y < 196.0f && juce::roundToInt (view.plain()) == 0)
                return pb::tr ("tip.region");
            if (p.y < 30.0f)
                return {};
            return {};
        }

        juce::String status;

    private:
        enum Hot { none = -1, down = 0, up, low, high, node0 };

        float lowHz() const    { return juce::jmin (lo.plain(), hi.plain()); }
        float highHz() const   { return juce::jmax (lo.plain(), hi.plain()); }

        juce::String thrText (bool isDown) const
        {
            return pb::tr (isDown ? "label.down" : "label.up") + " " + (isDown ? thrDown : thrUp).text();
        }

        static juce::Font chipFont()   { return pro::font (11.0f, pro::Weight::bold, 0.0f, true); }
        static juce::Font edgeFont()   { return pro::font (10.5f, pro::Weight::bold, 0.0f, true); }

        juce::Rectangle<float> thrChip (bool isDown) const
        {
            const float y = juce::jlimit (38.0f, 196.0f, Y ((isDown ? thrDown : thrUp).plain()));
            const float w = std::ceil (pro::textWidth (chipFont(), thrText (isDown))) + 20.0f + 2.0f;
            return { isDown ? 70.0f : 180.0f, y - 11.0f, w, 22.0f };
        }

        juce::Rectangle<float> regionChip (bool isLow) const
        {
            const auto t = isLow ? lo.text() : hi.text();
            const float w = std::ceil (pro::textWidth (edgeFont(), t)) + 16.0f + 2.0f;
            const float x = juce::jlimit (50.0f, 910.0f, isLow ? X (lowHz()) + 40.0f : X (highHz()) - 40.0f);
            return { x - w * 0.5f, 42.0f, w, 20.0f };
        }

        void drawChip (juce::Graphics& g, const pro::Look& look, juce::Rectangle<float> r, const juce::String& text, juce::Colour border,
                       bool isHot, bool small = false) const
        {
            g.setColour (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white);
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (border);
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f - 0.5f, isHot ? 1.6f : 1.0f);
            pro::drawText (g, text, r, small ? edgeFont() : chipFont(), look.tokens().text);
        }

        //--- Mini-EQs ----------------------------------------------------------------------
        static float eqX0 (int k)   { return k == 0 ? 14.0f : 486.0f; }
        static float eqRange (int k) { return k == 0 ? 18.0f : 12.0f; }
        static float EX (int k, float hz) { return eqX0 (k) + 20.0f + std::log (hz / 20.0f) / std::log (1000.0f) * 420.0f; }
        static float EY (int k, float db) { return 318.0f - db / eqRange (k) * 34.0f; }

        pro::ParamRef& node (int k, int i) const   { return *nodes[(size_t) (i * 2 + k)]; }

        juce::Rectangle<float> dot (int k, int i) const
        {
            return juce::Rectangle<float> (14.0f, 14.0f).withCentre ({ EX (k, SpectralDsp::eqHz[i]), EY (k, node (k, i).plain()) });
        }

        void paintEq (juce::Graphics& g, const pro::Look& look, int k, juce::Colour col) const
        {
            const auto& T = look.tokens();
            const auto box = juce::Rectangle<float> (eqX0 (k), 270.0f, 460.0f, 90.0f);
            g.setColour (look.dark ? juce::Colour (12, 14, 16).withAlpha (0.55f) : juce::Colours::white.withAlpha (0.7f));
            g.fillRoundedRectangle (box, 10.0f);
            g.setColour (T.line2);
            g.drawRoundedRectangle (box.reduced (0.5f), 10.0f, 1.0f);
            g.setColour (T.grid2);
            g.fillRect (juce::Rectangle<float> (box.getX() + 12.0f, 317.5f, 436.0f, 1.0f));

            float gains[SpectralDsp::eqNodes];
            for (int i = 0; i < SpectralDsp::eqNodes; ++i)
                gains[i] = node (k, i).plain();
            juce::Path curve, fill;
            for (int i = 0; i <= 80; ++i)
            {
                const float hz = 20.0f * std::pow (1000.0f, (float) i / 80.0f);
                const float x = EX (k, hz), y = juce::jlimit (274.0f, 356.0f, EY (k, SpectralDsp::eqCurveDb (hz, gains)));
                if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, y); }
                else        { curve.lineTo (x, y); fill.lineTo (x, y); }
            }
            fill.lineTo (EX (k, 20000.0f), 318.0f);
            fill.lineTo (EX (k, 20.0f), 318.0f);
            fill.closeSubPath();
            g.setColour (col.withAlpha (0.14f));
            g.fillPath (fill);
            g.setColour (col);
            g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            pro::drawText (g, pro::upper (pb::tr (k == 0 ? "label.scEq" : "label.outEq")), { box.getX() + 14.0f, 274.0f, 430.0f, pro::lineHeight (9.0f) },
                           pro::font (9.0f, pro::Weight::bold, 0.14f), T.muted, juce::Justification::centredLeft);
            const auto lf = pro::font (9.0f, pro::Weight::semiBold, 0.0f, true);
            for (int i = 0; i < SpectralDsp::eqNodes; ++i)
            {
                pro::drawText (g, hzShort (SpectralDsp::eqHz[i]), { EX (k, SpectralDsp::eqHz[i]) - 20.0f, 340.0f, 40.0f, pro::lineHeight (9.0f) }, lf, T.faint);
                const bool isHot = hot == node0 + i * 2 + k || drag == node0 + i * 2 + k;
                auto d = dot (k, i);
                if (isHot)
                    d = d.withSizeKeepingCentre (14.0f * pro::interact::hoverGrow, 14.0f * pro::interact::hoverGrow);
                const bool set = std::abs (node (k, i).plain()) > 0.05f;
                g.setColour (set ? col : (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white));
                g.fillEllipse (d);
                g.setColour (col);
                g.drawEllipse (d.reduced (1.0f), 2.0f);
            }
            const int shown = drag >= node0 ? drag : hot;
            if (shown >= node0 && (shown - node0) % 2 == k)
            {
                const int i = (shown - node0) / 2;
                const auto d = dot (k, i);
                const auto txt = node (k, i).name() + " " + node (k, i).text();
                const float w = pro::chipBounds ({}, txt, pro::ChipStyle::plain).getWidth();
                const float x = juce::jlimit (box.getX() + 4.0f, box.getRight() - 4.0f - w, d.getCentreX() - w * 0.5f);
                pro::drawChip (g, { x, d.getCentreY() < 318.0f ? d.getBottom() + 4.0f : d.getY() - 26.0f }, txt, look, pro::ChipStyle::plain);
            }
        }

        //--- Verlauf -----------------------------------------------------------------------
        static float gy (float db)   { return juce::jmap (juce::jlimit (-24.0f, 6.0f, db), 6.0f, -24.0f, 40.0f, 194.0f); }

        void paintHistory (juce::Graphics& g, const pro::Look& look) const
        {
            const auto& T = look.tokens();
            constexpr int n = SpectralDsp::Meter::historyLength;
            const unsigned pos = meter.histPos.load (std::memory_order_acquire);
            const auto at = [&] (const auto& arr, int i) { return arr[(size_t) ((pos + (unsigned) i) % (unsigned) n)].load (std::memory_order_relaxed); };
            const auto xAt = [&] (int i) { return 14.0f + 932.0f * (float) i / (float) (n - 1); };
            const double sr = sampleRate ? juce::jmax (8000.0, sampleRate()) : 48000.0;
            const double fps = sr / (SpectralDsp::fftSizeFor (sr) / SpectralDsp::overlap);
            const double span = n / fps;
            const auto sf = pro::font (10.0f, pro::Weight::semiBold, 0.0f, true);
            for (int s = 1; s <= (int) span; ++s)
            {
                const float x = 946.0f - 932.0f * (float) (s / span);
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (x - 0.5f, 38.0f, 1.0f, 158.0f));
                pro::drawText (g, pro::fmt::realMinus ("-" + juce::String (s) + " s"), { x + 3.0f, 182.0f, 40.0f, pro::lineHeight (10.0f) }, sf,
                               T.faint, juce::Justification::centredLeft);
            }
            for (float d : { 6.0f, 0.0f, -6.0f, -12.0f, -18.0f })
            {
                g.setColour (d == 0.0f ? T.grid2 : T.grid);
                g.fillRect (juce::Rectangle<float> (14.0f, gy (d) - 0.5f, 932.0f, 1.0f));
                pro::drawText (g, d == 0.0f ? juce::String ("0") : (d > 0.0f ? "+" : pro::fmt::realMinus ("-")) + juce::String ((int) std::abs (d)),
                               { 892.0f, gy (d) - 13.0f, 50.0f, pro::lineHeight (10.0f) }, sf, T.faint, juce::Justification::centredRight);
            }
            juce::Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (juce::Rectangle<int> (14, 38, 932, 158));
            juce::Path wave;
            const float centre = 117.0f, half = 76.0f;
            const auto amp = [&] (int i) { return half * juce::jlimit (0.0f, 1.0f, juce::Decibels::decibelsToGain (at (meter.histIn, i))); };
            wave.startNewSubPath (14.0f, centre);
            for (int i = 0; i < n; i += 2) wave.lineTo (xAt (i), centre - amp (i));
            for (int i = n - 1; i >= 0; i -= 2) wave.lineTo (xAt (i), centre + amp (i));
            wave.closeSubPath();
            g.setColour (look.dark ? juce::Colour (170, 178, 190).withAlpha (0.14f) : juce::Colour (80, 88, 100).withAlpha (0.10f));
            g.fillPath (wave);
            juce::Path down, downLine, upLine;
            down.startNewSubPath (14.0f, gy (0.0f));
            bool anyUp = false;
            for (int i = 0; i < n; i += 2)
            {
                const float y = gy (at (meter.histDown, i)), yu = gy (at (meter.histUp, i));
                anyUp |= at (meter.histUp, i) > 0.05f;
                down.lineTo (xAt (i), y);
                if (i == 0) { downLine.startNewSubPath (xAt (i), y); upLine.startNewSubPath (xAt (i), yu); }
                else        { downLine.lineTo (xAt (i), y); upLine.lineTo (xAt (i), yu); }
            }
            down.lineTo (946.0f, gy (0.0f));
            down.closeSubPath();
            g.setColour (look.A (0.2f));
            g.fillPath (down);
            pro::strokeGlow (g, downLine, look.acc(), 0.0f, 6.0f);
            g.setColour (look.lineColour());
            g.strokePath (downLine, juce::PathStrokeType (1.8f));
            if (anyUp)
            {
                g.setColour (upColour (look));
                g.strokePath (upLine, juce::PathStrokeType (1.5f));
            }
        }

        Hot hitAt (juce::Point<float> p) const
        {
            for (int k = 0; k < 2; ++k)
                for (int i = 0; i < SpectralDsp::eqNodes; ++i)
                    if (dot (k, i).expanded (3.0f).contains (p))
                        return (Hot) (node0 + i * 2 + k);
            if (juce::roundToInt (view.plain()) == 1)
                return none;
            if (regionChip (true).expanded (2.0f).contains (p))   return low;
            if (regionChip (false).expanded (2.0f).contains (p))  return high;
            if (thrChip (true).expanded (2.0f).contains (p))      return down;
            if (thrChip (false).expanded (2.0f).contains (p))     return up;
            if (p.y >= 38.0f && p.y < 196.0f)
            {
                if (std::abs (p.y - Y (thrDown.plain())) < 5.0f) return down;
                if (std::abs (p.y - Y (thrUp.plain())) < 5.0f)   return up;
            }
            if (p.y >= 38.0f && p.y < 260.0f)
            {
                if (std::abs (p.x - X (lowHz())) < 5.0f)  return low;
                if (std::abs (p.x - X (highHz())) < 5.0f) return high;
            }
            return none;
        }

        pro::ParamRef* refFor (int h) const
        {
            switch (h)
            {
                case down: return const_cast<pro::ParamRef*> (&thrDown);
                case up:   return const_cast<pro::ParamRef*> (&thrUp);
                case low:  return const_cast<pro::ParamRef*> (lo.plain() <= hi.plain() ? &lo : &hi);
                case high: return const_cast<pro::ParamRef*> (lo.plain() <= hi.plain() ? &hi : &lo);
                default:   return h >= node0 ? nodes[(size_t) (h - node0)].get() : nullptr;
            }
        }

        juce::AudioProcessorValueTreeState& params;
        SpectralDsp::Meter& meter;
        std::function<double()> sampleRate;
        pro::ParamRef thrDown, thrUp, lo, hi, view;
        std::vector<std::unique_ptr<pro::ParamRef>> nodes;   // sc1, eq1, sc2, eq2 ...
        pb::smooth::SmoothValues in { SpectralDsp::specPoints, -130.0f }, out { SpectralDsp::specPoints, -130.0f };
        std::array<float, SpectralDsp::maxBands> gain {};
        int bands = 32;
        unsigned lastFrames = 0, lastSpecFrames = 0;
        int hot = none, drag = none;
        float startValue = 0.0f;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, SpectralDsp::Meter& m, std::function<double()> rate, bool demo)
            : pro::Editor (p, pro::accentFor ("Spectral")), meter (m), display (p.params, m, std::move (rate)),
              view (p.params, "view", 22, 10, 11.0f),
              learn (p.params, {}, "label.learn"), solo (p.params, "solo", "label.solo"), delta (p.params, "delta", "label.delta"),
              thrDown (p.params, "thrDown"), ratioDown (p.params, "ratioDown", 54), depth (p.params, "depth", 54),
              thrUp (p.params, "thrUp", 60), ratioUp (p.params, "ratioUp", 54), range (p.params, "range", 54),
              attack (p.params, "attack", 74), release (p.params, "release", 74), knee (p.params, "knee", 74),
              tilt (p.params, "tilt", 74), mask (p.params, "mask", 74)
        {
            display.frozen = demo;
            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            c.addAndMakeVisible (captions);
            captions.setInterceptsMouseClicks (false, false);
            c.addAndMakeVisible (upBox);
            for (juce::Component* comp : std::initializer_list<juce::Component*> {
                     &view, &learn, &solo, &delta, &thrDown, &ratioDown, &depth, &attack, &release, &knee, &tilt, &mask })
                c.addAndMakeVisible (comp);
            for (juce::Component* comp : std::initializer_list<juce::Component*> { &thrUp, &ratioUp, &range })
                upBox.addAndMakeVisible (comp);

            thrDown.setCaptionKey ("label.threshold");
            ratioDown.setCaptionKey ("label.ratio");
            thrUp.setCaptionKey ("label.threshold");
            ratioUp.setCaptionKey ("label.ratio");
            tilt.setFormatter ([] (float v)
            {
                return (v > 0.5f ? "+" : v < -0.5f ? pro::fmt::realMinus ("-") : juce::String()) + juce::String (juce::roundToInt (std::abs (v))) + " %";
            });
            view.setTooltipKey ("tip.view");
            learn.setTooltip (pb::tr ("tip.learn"));
            solo.setTooltip (pb::tr ("tip.solo"));
            delta.setTooltip (pb::tr ("tip.delta"));
            learn.onClick = [this]
            {
                const bool running = meter.learn.load() == 1 || meter.learn.load() == 2;
                meter.learn.store (running ? 0 : 1);
                if (running)
                {
                    learn.forcedOn = false;
                    learn.extra = {};
                    display.status = {};
                }
            };

            setFooterItems ({ { "detect", {} }, { "stereo", {} }, { "bands", {} }, { "mix", {} }, { "output", {} } });
            setHintKey ("hint.drag");
            if (demo)
            {
                display.pull (true);
                display.pullSpectrum (0.0, true);
            }
            layoutContent();
            tick();
            clock = std::make_unique<pb::smooth::FrameClock> (display, [this] (double dt)
            {
                display.pullSpectrum (dt, false);
                display.repaint (0, 0, designW, 200);
            });
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 160 hoch am unteren Rand des Inhalts (Oberkante 360), Maße aus Spectral.dc.html
            constexpr int top = contentH - 160;
            display.setBounds (0, 0, designW, top + 2);
            shade.setBounds (0, top, designW, 160);
            upBox.setBounds (0, top, designW, 160);
            captions.setBounds (0, top, designW, 18);

            view.setBounds (14, 8, view.preferredSize().x, 22);
            int x = designW - 14;
            for (auto* t : { &delta, &solo, &learn })
            {
                const int w = t->preferredWidth();
                t->setBounds (x - w, 8, w, 22);
                x -= w + 6;
            }

            thrDown.setTopCentre (84, top + 8);
            const auto kn = [] (pro::Knob& k, int cx, int sz, int y0) { k.setTopCentre (cx, y0 + 66 - (sz + 12) / 2); };
            kn (ratioDown, 200, 54, top);
            kn (depth, 290, 54, top);
            kn (thrUp, 430, 60, 0);
            kn (ratioUp, 520, 54, 0);
            kn (range, 604, 54, 0);
            attack.setTopCentre (712, top + 8);
            release.setTopCentre (800, top + 8);
            knee.setTopCentre (888, top + 8);
            tilt.setTopCentre (756, top + 80);
            mask.setTopCentre (852, top + 80);
        }

        void tick() override
        {
            display.pull (false);
            upBox.sync (look(), upAccent());

            const int state = meter.learn.load();
            if (state == 3)
            {
                for (const auto& [id, v] : { std::pair<const char*, float> { "lo", meter.learnLow.load() }, { "hi", meter.learnHigh.load() } })
                    if (auto* prm = getProcessor().params.getParameter (id))
                    {
                        prm->beginChangeGesture();
                        prm->setValueNotifyingHost (prm->convertTo0to1 (v));
                        prm->endChangeGesture();
                    }
                meter.learn.store (0);
                learn.forcedOn = false;
                learn.extra = {};
            }
            else if (state == 1 || state == 2)
            {
                learn.forcedOn = true;
                learn.extra = juce::String (juce::roundToInt (100.0f * meter.learnProgress.load())) + " %";
            }
            const int lw = learn.preferredWidth();
            if (lw != learn.getWidth())
                learn.setBounds (learn.getRight() - lw, 8, lw, 22);
            learn.repaint();
            thrDown.setActivityDb (display.peakCut());
            display.repaint();
        }

    private:
        /** DOWNWARD / UPWARD über den Gruppen (links bündig wie im Mockup). */
        struct Captions : juce::Component
        {
            void paint (juce::Graphics& g) override
            {
                const auto& look = pro::lookOf (*this);
                const auto f = pro::font (9.5f, pro::Weight::bold, 0.16f);
                pro::drawText (g, pro::upper (pb::tr ("section.downward")), { 190.0f, 4.0f, 200.0f, 13.0f }, f, cutColour (look),
                               juce::Justification::centredLeft);
                pro::drawText (g, pro::upper (pb::tr ("section.upward")), { 430.0f, 4.0f, 200.0f, 13.0f }, f, upColour (look),
                               juce::Justification::centredLeft);
            }
        };

        SpectralDsp::Meter& meter;
        Display display;
        pro::ConsoleShade shade;
        AccentBox upBox;
        Captions captions;
        pro::Pills view;
        TopTag learn, solo, delta;
        pro::RingKnob thrDown;
        pro::Knob ratioDown, depth, thrUp, ratioUp, range;
        pro::ArcSlider attack, release, knee, tilt, mask;
        std::unique_ptr<pb::smooth::FrameClock> clock;   // zuletzt: wird zuerst gelöscht
    };
}
