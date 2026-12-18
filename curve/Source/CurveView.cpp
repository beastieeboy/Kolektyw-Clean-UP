#include "CurveView.h"
#include "Theme.h"

using namespace kcv;

namespace
{
    constexpr double kFMin = 10.0, kFMax = 30000.0;
    constexpr float kSpecTop = 6.f, kSpecBottom = -96.f;
    constexpr float kPointR = 7.f;

    juce::String fmtFreq (double f)
    {
        return f >= 1000.0 ? juce::String (f / 1000.0, f >= 10000.0 ? 1 : 2) + " kHz" : juce::String (f, f < 100.0 ? 1 : 0) + " Hz";
    }
}

CurveView::CurveView (CurveProcessor& p) : proc (p)
{
    window.resize ((size_t) kFftSize);
    for (int i = 0; i < kFftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) kFftSize);
    fftBuf.resize ((size_t) kFftSize * 2);
    setRepaintsOnMouseActivity (false);
    startTimerHz (30);
}

CurveView::~CurveView() { stopTimer(); proc.listenBand = -1; }

double CurveView::range() const { return (double) (int) proc.uiState.getProperty ("range", 12); }

juce::Rectangle<float> CurveView::plotArea() const
{
    return getLocalBounds().toFloat().reduced (0.f, 0.f).withTrimmedRight (34.f).withTrimmedBottom (18.f);
}
float CurveView::freqToX (double f) const
{
    const auto a = plotArea();
    return a.getX() + a.getWidth() * (float) (std::log (f / kFMin) / std::log (kFMax / kFMin));
}
double CurveView::xToFreq (float x) const
{
    const auto a = plotArea();
    return kFMin * std::pow (kFMax / kFMin, (double) ((x - a.getX()) / a.getWidth()));
}
float CurveView::dbToY (double db) const
{
    const auto a = plotArea();
    const double r = range() * 1.1;     // a little headroom above the scale
    return a.getCentreY() - (float) (db / r) * a.getHeight() * 0.5f;
}
double CurveView::yToDb (float y) const
{
    const auto a = plotArea();
    return (double) (a.getCentreY() - y) / (a.getHeight() * 0.5) * range() * 1.1;
}
float CurveView::specDbToY (float db) const
{
    const auto a = plotArea();
    return a.getY() + a.getHeight() * (kSpecTop - db) / (kSpecTop - kSpecBottom);
}

void CurveView::resized()
{
    const int w = juce::jmax (1, (int) plotArea().getWidth());
    specPre.assign ((size_t) w, kSpecBottom);
    specPost.assign ((size_t) w, kSpecBottom);
}

void CurveView::analyse (const AnalyzerTap& tap, std::vector<float>& out)
{
    tap.copyLatest (fftBuf.data(), kFftSize);
    for (int i = 0; i < kFftSize; ++i) fftBuf[(size_t) i] *= window[(size_t) i];
    std::fill (fftBuf.begin() + kFftSize, fftBuf.end(), 0.f);
    fft.performFrequencyOnlyForwardTransform (fftBuf.data(), true);

    const double fs = proc.currentSampleRate();
    const float norm = 2.f / (0.5f * (float) kFftSize);           // Hann coherent gain 0.5
    const int bins = kFftSize / 2;
    const auto a = plotArea();
    const int w = (int) out.size();
    for (int px = 0; px < w; ++px)
    {
        const double f0 = xToFreq (a.getX() + (float) px), f1 = xToFreq (a.getX() + (float) px + 1.f);
        const double b0 = f0 * kFftSize / fs, b1 = f1 * kFftSize / fs;
        float mag = 0.f;
        if (b0 >= bins) { out[(size_t) px] = kSpecBottom; continue; }
        if (b1 - b0 < 1.0)
        {
            const double bc = juce::jlimit (0.0, (double) bins - 1.001, 0.5 * (b0 + b1));
            const int i = (int) bc;
            const float t = (float) (bc - i);
            mag = fftBuf[(size_t) i] * (1.f - t) + fftBuf[(size_t) i + 1] * t;
        }
        else
            for (int i = (int) std::ceil (b0); i <= juce::jmin (bins - 1, (int) b1); ++i) mag = juce::jmax (mag, fftBuf[(size_t) i]);

        const double fc = std::sqrt (f0 * f1);
        float db = juce::Decibels::gainToDecibels (mag * norm, -140.f) + 4.5f * (float) std::log2 (fc / 1000.0);   // pink-flat tilt
        db = juce::jlimit (kSpecBottom, kSpecTop + 6.f, db);
        out[(size_t) px] = juce::jmax (db, out[(size_t) px] - 1.2f);          // fast attack, slow fall
    }
}

void CurveView::timerCallback()
{
    const int mode = (int) proc.uiState.getProperty ("analyzer", 3);
    if (mode == 1 || mode == 3) analyse (proc.preTap, specPre);
    if (mode == 2 || mode == 3) analyse (proc.postTap, specPost);
    repaint();
}

juce::Point<float> CurveView::bandPoint (int b) const
{
    const auto s = proc.targetSpec (b);
    const double fs = proc.currentSampleRate();
    const float x = freqToX (juce::jlimit (kFMin, kFMax, (double) s.freq));
    double db;
    if (typeHasGain (s.type))
        db = s.type == BandType::TiltShelf ? 0.0 : s.gainDb * proc.gainScale();
    else
        db = design (s, fs).magnitudeDb (s.freq, fs);
    return { x, juce::jlimit (plotArea().getY() + kPointR, plotArea().getBottom() - kPointR, dbToY (db)) };
}

int CurveView::hitTest (juce::Point<float> p) const
{
    int best = -1; float bestD = 12.f;
    for (int b = 0; b < kNumBands; ++b)
    {
        if (! proc.bandUsed (b)) continue;
        const float d = bandPoint (b).getDistanceFrom (p);
        if (d < bestD || (d <= bestD && b == selected)) { best = b; bestD = d; }
    }
    return best;
}

void CurveView::paint (juce::Graphics& g)
{
    const auto a = plotArea();
    const double fs = proc.currentSampleRate();
    g.fillAll (theme::plot);

    // ---- grid
    g.setFont (juce::FontOptions (11.f));
    for (double dec = 10.0; dec < kFMax; dec *= 10.0)
        for (int m = 1; m < 10; ++m)
        {
            const double f = dec * m;
            if (f < kFMin || f > kFMax) continue;
            const float x = freqToX (f);
            g.setColour (m == 1 ? theme::gridHi : theme::grid);
            g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
        }
    g.setColour (theme::textDim);
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        const auto t = f >= 1000.0 ? juce::String ((int) (f / 1000.0)) + "k" : juce::String ((int) f);
        g.drawText (t, juce::Rectangle<float> (freqToX (f) - 20.f, a.getBottom() + 2.f, 40.f, 14.f), juce::Justification::centred);
    }
    const double r = range();
    const double step = r <= 3 ? 1.0 : r <= 6 ? 2.0 : r <= 12 ? 3.0 : 6.0;
    for (double db = -r; db <= r + 1e-6; db += step)
    {
        const float y = dbToY (db);
        g.setColour (std::abs (db) < 1e-6 ? theme::gridHi.brighter (0.2f) : theme::grid);
        g.drawHorizontalLine ((int) y, a.getX(), a.getRight());
        g.setColour (theme::textDim);
        g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db), juce::Rectangle<float> (a.getRight() + 2.f, y - 7.f, 30.f, 14.f), juce::Justification::centredLeft);
    }

    // ---- analyzer
    const int mode = (int) proc.uiState.getProperty ("analyzer", 3);
    auto drawSpec = [&] (const std::vector<float>& s, juce::Colour c, bool line)
    {
        juce::Path p;
        p.startNewSubPath (a.getX(), a.getBottom());
        for (size_t i = 0; i < s.size(); ++i)
            p.lineTo (a.getX() + (float) i, juce::jmin (a.getBottom(), specDbToY (s[i])));
        p.lineTo (a.getRight(), a.getBottom());
        p.closeSubPath();
        g.setColour (c.withAlpha (line ? 0.14f : 0.22f));
        g.fillPath (p);
        if (line) { g.setColour (c.withAlpha (0.6f)); g.strokePath (p, juce::PathStrokeType (1.f)); }
    };
    g.saveState();
    g.reduceClipRegion (a.toNearestInt());
    if (mode == 1 || mode == 3) drawSpec (specPre, theme::preSpec, false);
    if (mode == 2 || mode == 3) drawSpec (specPost, theme::postSpec, true);

    // ---- band curves
    const int npts = (int) a.getWidth() / 2 + 1;
    std::vector<double> total ((size_t) npts, 0.0);
    std::vector<double> freqs ((size_t) npts);
    for (int i = 0; i < npts; ++i) freqs[(size_t) i] = xToFreq (a.getX() + 2.f * (float) i);
    const float y0 = dbToY (0.0);

    for (int b = 0; b < kNumBands; ++b)
    {
        if (! proc.bandUsed (b)) continue;
        const bool on = proc.bandOn (b);
        const auto d = design (proc.targetSpec (b), fs, proc.gainScale());
        juce::Path fill;
        fill.startNewSubPath (a.getX(), y0);
        for (int i = 0; i < npts; ++i)
        {
            const double f = freqs[(size_t) i];
            const double db = d.magnitudeDb (f, fs);   // clamps to just below Nyquist
            if (on) total[(size_t) i] += db;
            fill.lineTo (a.getX() + 2.f * (float) i, juce::jlimit (a.getY() - 50.f, a.getBottom() + 50.f, dbToY (db)));
        }
        fill.lineTo (a.getRight(), y0);
        fill.closeSubPath();
        const auto c = on ? theme::band (b) : theme::textDim;
        const bool sel = b == selected, hov = b == hover;
        g.setColour (c.withAlpha (sel ? 0.28f : hov ? 0.2f : 0.1f));
        g.fillPath (fill);
        if (sel || hov) { g.setColour (c.withAlpha (0.7f)); g.strokePath (fill, juce::PathStrokeType (1.f)); }
    }

    juce::Path tp;
    for (int i = 0; i < npts; ++i)
    {
        const float x = a.getX() + 2.f * (float) i, y = juce::jlimit (a.getY() - 50.f, a.getBottom() + 50.f, dbToY (total[(size_t) i]));
        if (i == 0) tp.startNewSubPath (x, y); else tp.lineTo (x, y);
    }
    g.setColour (theme::curve.withAlpha (proc.apvts.getRawParameterValue (id::bypass)->load() > 0.5f ? 0.3f : 0.95f));
    g.strokePath (tp, juce::PathStrokeType (2.f, juce::PathStrokeType::curved));
    g.restoreState();

    // ---- points
    for (int b = 0; b < kNumBands; ++b)
    {
        if (! proc.bandUsed (b)) continue;
        const auto pt = bandPoint (b);
        const bool on = proc.bandOn (b), sel = b == selected;
        const auto c = on ? theme::band (b) : theme::textDim;
        const float rr = sel ? kPointR + 2.f : kPointR;
        g.setColour (c.withAlpha (sel ? 1.f : 0.85f));
        g.fillEllipse (juce::Rectangle<float> (rr * 2, rr * 2).withCentre (pt));
        if (sel) { g.setColour (theme::text); g.drawEllipse (juce::Rectangle<float> (rr * 2 + 4, rr * 2 + 4).withCentre (pt), 1.5f); }
        g.setColour (theme::bg);
        g.setFont (juce::FontOptions (10.f, juce::Font::bold));
        g.drawText (juce::String (b + 1), juce::Rectangle<float> (rr * 2, rr * 2).withCentre (pt), juce::Justification::centred);
    }

    // ---- readout for the hovered / dragged band
    const int rb = dragBand >= 0 ? dragBand : hover;
    if (rb >= 0 && proc.bandUsed (rb))
    {
        const auto s = proc.targetSpec (rb);
        juce::String t = fmtFreq (s.freq);
        if (typeHasGain (s.type)) t << "   " << (s.gainDb > 0 ? "+" : "") << juce::String (s.gainDb, 1) << " dB";
        if (typeHasSlope (s.type)) t << "   " << slopeNames()[juce::jlimit (0, 7, (int) proc.apvts.getRawParameterValue (bid (rb, "slope"))->load())];
        t << "   Q " << juce::String (s.q, s.q < 1.f ? 2 : 1);
        if (s.place != Placement::Stereo) t << "   " << placementNames()[(int) s.place];
        const auto pt = bandPoint (rb);
        auto box = juce::Rectangle<float> (juce::jmax (150.f, (float) t.length() * 6.6f), 20.f).withCentre (pt.translated (0.f, pt.y > a.getCentreY() ? -24.f : 24.f));
        box = box.constrainedWithin (a.reduced (2.f));
        g.setColour (theme::panel.withAlpha (0.92f));
        g.fillRoundedRectangle (box, 4.f);
        g.setColour (theme::band (rb));
        g.drawRoundedRectangle (box, 4.f, 1.f);
        g.setColour (theme::text);
        g.setFont (juce::FontOptions (12.f));
        g.drawText (t, box, juce::Justification::centred);
    }
}

// ---------------------------------------------------------------- editing

void CurveView::setParam (int band, const char* what, float value)
{
    if (auto* p = proc.apvts.getParameter (bid (band, what)))
        p->setValueNotifyingHost (p->convertTo0to1 (value));
}
void CurveView::gesture (int band, const char* what, bool begin)
{
    if (auto* p = proc.apvts.getParameter (bid (band, what)))
        begin ? p->beginChangeGesture() : p->endChangeGesture();
}

void CurveView::setSelected (int band, bool notify)
{
    if (band == selected) return;
    selected = band;
    repaint();
    if (notify && onSelect) onSelect (selected);
}

int CurveView::addBand (float freq, float gainDb)
{
    for (int b = 0; b < kNumBands; ++b)
    {
        if (proc.bandUsed (b)) continue;
        BandType t = BandType::Bell;
        if (freq < 35.f) t = BandType::LowCut;
        else if (freq > 15000.f) t = BandType::HighCut;
        for (auto w : { "type", "freq", "gain", "q", "slope", "place", "on", "used" }) gesture (b, w, true);
        setParam (b, "type", (float) (int) t);
        setParam (b, "freq", freq);
        setParam (b, "gain", typeHasGain (t) ? juce::jlimit (-30.f, 30.f, gainDb) : 0.f);
        setParam (b, "q", typeHasSlope (t) ? 0.707f : 1.f);
        setParam (b, "slope", 3.f);
        setParam (b, "place", 0.f);
        setParam (b, "on", 1.f);
        setParam (b, "used", 1.f);
        for (auto w : { "type", "freq", "gain", "q", "slope", "place", "on", "used" }) gesture (b, w, false);
        setSelected (b);
        return b;
    }
    return -1;
}

void CurveView::deleteBand (int b)
{
    if (b < 0) return;
    gesture (b, "used", true); setParam (b, "used", 0.f); gesture (b, "used", false);
    if (selected == b) setSelected (-1);
    if (hover == b) hover = -1;
    repaint();
}

void CurveView::showBandMenu (int b)
{
    juce::PopupMenu m, types, slopes, places;
    const auto s = proc.targetSpec (b);
    for (int i = 0; i < typeNames().size(); ++i) types.addItem (100 + i, typeNames()[i], true, (int) s.type == i);
    const int slopeIdx = (int) proc.apvts.getRawParameterValue (bid (b, "slope"))->load();
    for (int i = 0; i < slopeNames().size(); ++i) slopes.addItem (200 + i, slopeNames()[i], true, slopeIdx == i);
    for (int i = 0; i < placementNames().size(); ++i) places.addItem (300 + i, placementNames()[i], true, (int) s.place == i);
    m.addSectionHeader ("Band " + juce::String (b + 1));
    m.addSubMenu ("Type", types);
    m.addSubMenu ("Slope", slopes, typeHasSlope (s.type));
    m.addSubMenu ("Stereo placement", places);
    m.addItem (1, proc.bandOn (b) ? "Bypass band" : "Enable band");
    m.addItem (2, "Reset gain to 0 dB", typeHasGain (s.type));
    m.addSeparator();
    m.addItem (3, "Delete band");

    juce::Component::SafePointer<CurveView> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe, b] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& v = *safe;
        auto set = [&] (const char* w, float val) { v.gesture (b, w, true); v.setParam (b, w, val); v.gesture (b, w, false); };
        if (r >= 300) set ("place", (float) (r - 300));
        else if (r >= 200) set ("slope", (float) (r - 200));
        else if (r >= 100)
        {
            const auto t = (BandType) (r - 100);
            set ("type", (float) (r - 100));
            if (typeHasSlope (t)) set ("q", 0.707f);
            else if (t == BandType::LowShelf || t == BandType::HighShelf || t == BandType::TiltShelf) set ("q", 0.707f);
        }
        else if (r == 1) set ("on", v.proc.bandOn (b) ? 0.f : 1.f);
        else if (r == 2) set ("gain", 0.f);
        else if (r == 3) v.deleteBand (b);
        if (v.onSelect) v.onSelect (v.selected);
        v.repaint();
    });
}

void CurveView::mouseMove (const juce::MouseEvent& e)
{
    const int h = hitTest (e.position);
    if (h != hover) { hover = h; repaint(); }
    setMouseCursor (h >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
}
void CurveView::mouseExit (const juce::MouseEvent&) { hover = -1; repaint(); }

void CurveView::mouseDown (const juce::MouseEvent& e)
{
    const int h = hitTest (e.position);
    if (h < 0) { setSelected (-1); return; }
    setSelected (h);
    if (e.mods.isPopupMenu()) { showBandMenu (h); return; }
    if (e.mods.isAltDown()) { deleteBand (h); return; }

    dragBand = h;
    dragStart = e.position;
    const auto s = proc.targetSpec (h);
    dragFreq0 = s.freq; dragGain0 = s.gainDb; dragQ0 = s.q;
    for (auto w : { "freq", "gain", "q" }) gesture (h, w, true);
}

void CurveView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragBand < 0) return;
    const float fine = e.mods.isShiftDown() ? 0.15f : 1.f;
    const auto d = (e.position - dragStart) * fine;
    const auto s = proc.targetSpec (dragBand);

    // Cmd/Ctrl locks frequency (vertical only).
    if (! e.mods.isCommandDown())
    {
        const double f = xToFreq (freqToX (dragFreq0) + d.x);
        setParam (dragBand, "freq", (float) juce::jlimit (kFMin, kFMax, f));
    }
    if (typeHasGain (s.type))
    {
        const double g0y = dbToY (dragGain0 * proc.gainScale());
        const double gs = juce::jmax (0.01f, proc.gainScale());
        setParam (dragBand, "gain", (float) juce::jlimit (-30.0, 30.0, yToDb ((float) g0y + d.y) / gs));
    }
    else
        setParam (dragBand, "q", juce::jlimit (0.025f, 40.f, dragQ0 * std::pow (2.f, -d.y / 40.f)));
}

void CurveView::mouseUp (const juce::MouseEvent&)
{
    if (dragBand >= 0)
        for (auto w : { "freq", "gain", "q" }) gesture (dragBand, w, false);
    dragBand = -1;
}

void CurveView::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int h = hitTest (e.position);
    if (h >= 0)
    {
        gesture (h, "on", true); setParam (h, "on", proc.bandOn (h) ? 0.f : 1.f); gesture (h, "on", false);
        return;
    }
    if (! plotArea().contains (e.position)) return;
    const double gs = juce::jmax (0.01f, proc.gainScale());
    addBand ((float) xToFreq (e.position.x), (float) (yToDb (e.position.y) / gs));
}

void CurveView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    int b = hitTest (e.position);
    if (b < 0) b = selected;
    if (b < 0 || ! proc.bandUsed (b)) return;
    const float q = proc.targetSpec (b).q * std::pow (2.f, w.deltaY * (e.mods.isShiftDown() ? 0.5f : 2.f));
    gesture (b, "q", true); setParam (b, "q", juce::jlimit (0.025f, 40.f, q)); gesture (b, "q", false);
}
