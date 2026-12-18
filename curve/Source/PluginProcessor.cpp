#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace kcv;

namespace
{
    constexpr int kSub = 32;            // coefficient update interval (samples)
    constexpr double kSmoothMs = 25.0;  // freq/gain/q glide
    constexpr double kFadeMs = 12.0;    // crossfade for on/off, type, slope and placement changes
}

CurveProcessor::CurveProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    for (int b = 0; b < kNumBands; ++b)
    {
        auto& p = bp[(size_t) b];
        p.used  = apvts.getRawParameterValue (bid (b, "used"));
        p.on    = apvts.getRawParameterValue (bid (b, "on"));
        p.type  = apvts.getRawParameterValue (bid (b, "type"));
        p.freq  = apvts.getRawParameterValue (bid (b, "freq"));
        p.gain  = apvts.getRawParameterValue (bid (b, "gain"));
        p.q     = apvts.getRawParameterValue (bid (b, "q"));
        p.slope = apvts.getRawParameterValue (bid (b, "slope"));
        p.place = apvts.getRawParameterValue (bid (b, "place"));
    }
    pOut    = apvts.getRawParameterValue (id::outGain);
    pScale  = apvts.getRawParameterValue (id::gainScale);
    pBypass = apvts.getRawParameterValue (id::bypass);

    uiState.setProperty ("analyzer", 3, nullptr);   // 0 off, 1 pre, 2 post, 3 pre+post
    uiState.setProperty ("range", 12, nullptr);     // dB shown on the curve: 3, 6, 12, 30
}

bool CurveProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    return in == out && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

BandSpec CurveProcessor::targetSpec (int b) const
{
    const auto& p = bp[(size_t) b];
    BandSpec s;
    s.type   = (BandType) juce::jlimit (0, 7, (int) p.type->load());
    s.place  = (Placement) juce::jlimit (0, 4, (int) p.place->load());
    s.order  = slopeOrder ((int) p.slope->load());
    s.freq   = p.freq->load();
    s.gainDb = p.gain->load();
    s.q      = p.q->load();
    return s;
}
bool CurveProcessor::bandUsed (int b) const { return bp[(size_t) b].used->load() > 0.5f; }
bool CurveProcessor::bandOn (int b) const   { return bp[(size_t) b].on->load() > 0.5f; }
float CurveProcessor::gainScale() const     { return pScale->load() * 0.01f; }

void CurveProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    sr = sampleRate;
    smoothCoef = (float) (1.0 - std::exp (-(double) kSub / (kSmoothMs * 0.001 * sr)));
    mixStep = (float) (1.0 / (kFadeMs * 0.001 * sr));
    outGain.reset (sr, 0.03);
    outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pOut->load()));
    bypassMix.reset (sr, 0.02);
    bypassMix.setCurrentAndTargetValue (pBypass->load() > 0.5f ? 0.f : 1.f);
    dryBuf.setSize (2, juce::jmax (1, samplesPerBlock), false, false, true);

    for (int b = 0; b < kNumBands; ++b)
    {
        auto& r = rt[(size_t) b];
        r.resetState();
        r.cur = targetSpec (b);
        r.cur.gainDb *= gainScale();
        r.curActive = bandUsed (b) && bandOn (b);
        r.mix = r.curActive ? 1.f : 0.f;
        r.d = design (r.cur, sr);
    }
    for (auto& s : listenState) s.reset();
    lastListen = -1;
}

void CurveProcessor::processEq (juce::AudioBuffer<float>& buf, int start, int n)
{
    const int numCh = buf.getNumChannels();
    float* L = buf.getWritePointer (0, start);
    float* R = numCh > 1 ? buf.getWritePointer (1, start) : nullptr;
    bool ms = false;
    const float scale = gainScale();

    auto toMS = [&] { for (int i = 0; i < n; ++i) { const float m = 0.5f * (L[i] + R[i]), s = 0.5f * (L[i] - R[i]); L[i] = m; R[i] = s; } };
    auto toLR = [&] { for (int i = 0; i < n; ++i) { const float l = L[i] + R[i], r = L[i] - R[i]; L[i] = l; R[i] = r; } };

    for (int b = 0; b < kNumBands; ++b)
    {
        auto& r = rt[(size_t) b];
        BandSpec t = targetSpec (b);
        t.gainDb *= scale;
        const bool want = bandUsed (b) && bandOn (b);

        if (! r.curActive && ! want) continue;

        const bool structOk = r.curActive && r.cur.sameStructure (t);
        if (r.mix <= 0.f && ! structOk)
        {
            if (! want) { r.curActive = false; continue; }
            r.cur = t; r.curActive = true; r.resetState();     // switch while silent
        }
        const float mixTarget = (want && r.cur.sameStructure (t)) ? 1.f : 0.f;

        if (r.cur.sameStructure (t))
        {
            const float c = smoothCoef;
            r.cur.freq   = std::exp (std::log (r.cur.freq) + c * (std::log (t.freq) - std::log (r.cur.freq)));
            r.cur.q      = std::exp (std::log (r.cur.q) + c * (std::log (t.q) - std::log (r.cur.q)));
            r.cur.gainDb = r.cur.gainDb + c * (t.gainDb - r.cur.gainDb);
            if (std::abs (r.cur.freq - t.freq) < 1.0e-3f * t.freq) r.cur.freq = t.freq;
            if (std::abs (r.cur.q - t.q) < 1.0e-4f * t.q) r.cur.q = t.q;
            if (std::abs (r.cur.gainDb - t.gainDb) < 1.0e-4f) r.cur.gainDb = t.gainDb;
        }
        r.d = design (r.cur, sr);

        // Which channels, in which domain.
        float* chans[2] = { nullptr, nullptr };
        int sIdx[2] = { 0, 1 };
        const auto pl = r.cur.place;
        if (R == nullptr)
        {
            if (pl == Placement::Right || pl == Placement::Side) continue;
            chans[0] = L;
        }
        else
        {
            const bool needMS = pl == Placement::Mid || pl == Placement::Side;
            if (needMS && ! ms) { toMS(); ms = true; }
            if (! needMS && ms) { toLR(); ms = false; }
            switch (pl)
            {
                case Placement::Stereo: chans[0] = L; chans[1] = R; break;
                case Placement::Left: case Placement::Mid:   chans[0] = L; break;
                case Placement::Right: case Placement::Side: chans[0] = R; sIdx[0] = 1; break;
            }
        }

        const float startMix = r.mix;
        for (int c = 0; c < 2; ++c)
        {
            float* x = chans[c];
            if (x == nullptr) continue;
            auto& st = r.st[(size_t) sIdx[c]];
            float m = startMix;
            for (int i = 0; i < n; ++i)
            {
                float y = x[i];
                for (int k = 0; k < r.d.n; ++k)
                    y = st[(size_t) k].process (r.d.s[(size_t) k], y);
                if (m != 1.f || mixTarget != 1.f)
                {
                    m = mixTarget > m ? juce::jmin (mixTarget, m + mixStep) : juce::jmax (mixTarget, m - mixStep);
                    y = x[i] + m * (y - x[i]);
                }
                x[i] = y;
            }
            r.mix = m;
        }
        if (r.mix <= 0.f && ! want) { r.curActive = false; r.resetState(); }
    }
    if (ms) toLR();
}

void CurveProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int numCh = juce::jmin (2, buffer.getNumChannels());
    for (int c = numCh; c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);
    if (n == 0 || numCh == 0) return;
    if (dryBuf.getNumSamples() < n) dryBuf.setSize (2, n, false, false, true);

    for (int c = 0; c < numCh; ++c) dryBuf.copyFrom (c, 0, buffer, c, 0, n);
    preTap.push (buffer.getReadPointer (0), numCh > 1 ? buffer.getReadPointer (1) : nullptr, n);

    for (int pos = 0; pos < n; pos += kSub)
        processEq (buffer, pos, juce::jmin (kSub, n - pos));

    // Listen (solo) the selected band: band pass of the dry input around the band.
    const int lb = listenBand.load();
    if (lb >= 0 && lb < kNumBands && bandUsed (lb))
    {
        if (lb != lastListen) for (auto& s : listenState) s.reset();
        const auto d = designListen (targetSpec (lb), sr);
        for (int c = 0; c < numCh; ++c)
        {
            const float* x = dryBuf.getReadPointer (c);
            float* y = buffer.getWritePointer (c);
            for (int i = 0; i < n; ++i) y[i] = listenState[(size_t) c].process (d.s[0], x[i]);
        }
    }
    lastListen = lb;

    outGain.setTargetValue (juce::Decibels::decibelsToGain (pOut->load()));
    bypassMix.setTargetValue (pBypass->load() > 0.5f ? 0.f : 1.f);
    float* ch[2] = { buffer.getWritePointer (0), numCh > 1 ? buffer.getWritePointer (1) : nullptr };
    if (! bypassMix.isSmoothing() && ! outGain.isSmoothing())
    {
        // Steady state: plain copy / gain, so a flat EQ is bit-exact (no FMA rounding).
        if (bypassMix.getTargetValue() < 0.5f)
            for (int c = 0; c < numCh; ++c) buffer.copyFrom (c, 0, dryBuf, c, 0, n);
        else if (outGain.getTargetValue() != 1.f)
            for (int c = 0; c < numCh; ++c) buffer.applyGain (c, 0, n, outGain.getTargetValue());
    }
    else for (int i = 0; i < n; ++i)
    {
        const float g = outGain.getNextValue(), bm = bypassMix.getNextValue();
        for (int c = 0; c < numCh; ++c)
        {
            const float dry = dryBuf.getSample (c, i);
            ch[c][i] = dry + bm * (ch[c][i] * g - dry);
        }
    }

    postTap.push (buffer.getReadPointer (0), numCh > 1 ? buffer.getReadPointer (1) : nullptr, n);
}

void CurveProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const int n = buffer.getNumSamples();
    if (n > 0 && buffer.getNumChannels() > 0)
    {
        preTap.push (buffer.getReadPointer (0), buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : nullptr, n);
        postTap.push (buffer.getReadPointer (0), buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : nullptr, n);
    }
}

void CurveProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.removeChild (state.getChildWithName ("UI"), nullptr);
    state.appendChild (uiState.createCopy(), nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void CurveProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
    {
        auto vt = juce::ValueTree::fromXml (*xml);
        if (! vt.hasType (apvts.state.getType())) return;
        auto ui = vt.getChildWithName ("UI");
        if (ui.isValid())
        {
            uiState.copyPropertiesFrom (ui, nullptr);
            vt.removeChild (ui, nullptr);
        }
        apvts.replaceState (vt);
    }
}

juce::AudioProcessorEditor* CurveProcessor::createEditor() { return new CurveEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new CurveProcessor(); }
