#include "PluginProcessor.h"
#include "PluginEditor.h"

KolektywCleanProcessor::KolektywCleanProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          // 2.15: 3/4 = band without the vocal (analysis only, optional)
                          .withInput  ("Sidechain 3/4", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", kc::params::createLayout())
{
    amountParam  = apvts.getRawParameterValue (kc::params::amount);
    fftParam     = apvts.getRawParameterValue (kc::params::fft);
    releaseParam = apvts.getRawParameterValue (kc::params::release);
    brutalParam  = apvts.getRawParameterValue (kc::params::brutal);
    lowParam     = apvts.getRawParameterValue (kc::params::lowkeep);
    topParam     = apvts.getRawParameterValue (kc::params::toptame);
    outParam     = apvts.getRawParameterValue (kc::params::output);
    clampParam   = apvts.getRawParameterValue (kc::params::clamp);
    lookParam    = apvts.getRawParameterValue (kc::params::look);
    styleParam   = apvts.getRawParameterValue (kc::params::style);
    bypassParam  = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (kc::params::bypass));
}

bool KolektywCleanProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    if (layouts.getMainInputChannelSet() != out) return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.getChannelSet (true, 1);
        if (! sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo()) return false;
    }
    return true;
}

void KolektywCleanProcessor::prepareToPlay (double sampleRate, int)
{
    outGain.reset (sampleRate, 0.02);
    outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (outParam->load()));
    fs = sampleRate;
    engine.setAmount (amountParam->load() * 0.01f);
    engine.setFftMode (fftParam->load() > 0.5f);
    engine.setRelease (releaseParam->load() * 0.01f);
    engine.setBrutal (brutalParam->load() > 0.5f);
    engine.lowKeepHz = lowParam->load() > 0.5f ? 120.0f : 0.0f;
    engine.topTame = topParam->load() > 0.5f;
    engine.safeClamp = clampParam->load() > 0.5f;
    engine.setLookaheadMs ((int) std::lround (lookParam->load()));
    engine.setStyle ((int) std::lround (styleParam->load()));
    engine.prepare (sampleRate, juce::jmax (1, getMainBusNumOutputChannels()), ! isNonRealtime());
    setLatencySamples (engine.latencySamples());
}

void KolektywCleanProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto t0 = juce::Time::getHighResolutionTicks();

    const int numOut = getMainBusNumOutputChannels();
    const int numMainIn = getMainBusNumInputChannels();
    for (int c = numMainIn; c < numOut; ++c) buffer.clear (c, 0, buffer.getNumSamples());

    // 2.15: side-chain 3/4 (second input bus), read before anything is written
    const float* refPtrs[2] = { nullptr, nullptr };
    int refCh = 0;
    if (getBusCount (true) > 1)
    {
        if (auto* b = getBus (true, 1); b != nullptr && b->isEnabled())
        {
            const auto scBuf = getBusBuffer (buffer, true, 1);
            refCh = juce::jmin (2, scBuf.getNumChannels());
            for (int c = 0; c < refCh; ++c) refPtrs[c] = scBuf.getReadPointer (c);
        }
    }

    const bool bypassed = bypassParam != nullptr && bypassParam->get();
    engine.setAmount (bypassed ? 0.0f : amountParam->load() * 0.01f);
    engine.bypassed.store (bypassed, std::memory_order_relaxed);
    engine.setFftMode (fftParam->load() > 0.5f);
    engine.setRelease (releaseParam->load() * 0.01f);
    engine.setBrutal (brutalParam->load() > 0.5f);
    engine.lowKeepHz = lowParam->load() > 0.5f ? 120.0f : 0.0f;
    engine.topTame = topParam->load() > 0.5f;
    engine.setLookaheadMs ((int) std::lround (lookParam->load()));
    engine.setStyle ((int) std::lround (styleParam->load()));
    if (engine.latencySamples() != getLatencySamples()) setLatencySamples (engine.latencySamples());
    engine.process (buffer.getArrayOfWritePointers(), numOut, buffer.getNumSamples(), -1, refPtrs, refCh);

    // 2.18: OUTPUT gain (+-12 dB), smoothed 20 ms; not applied in bypass
    outGain.setTargetValue (bypassed ? 1.0f : juce::Decibels::decibelsToGain (outParam->load()));
    if (outGain.isSmoothing() || std::abs (outGain.getCurrentValue() - 1.0f) > 1.0e-6f)
    {
        const float g0 = outGain.getCurrentValue();
        const float g1 = outGain.skip (buffer.getNumSamples());
        for (int c = 0; c < numOut; ++c) buffer.applyGainRamp (c, 0, buffer.getNumSamples(), g0, g1);
    }

    lastProcessMs.store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
    const double secs = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
    const double blockSecs = buffer.getNumSamples() / fs;
    if (blockSecs > 0)
    {
        const float load = (float) (secs / blockSecs);
        cpuLoad.store (cpuLoad.load() * 0.95f + load * 0.05f, std::memory_order_relaxed);
    }
}

void KolektywCleanProcessor::releaseResources() { engine.release(); }

void KolektywCleanProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // host bypass: glide the reduction to 0 dB (click-free), keep the engine running
    juce::ScopedNoDenormals noDenormals;
    const int numOut = getMainBusNumOutputChannels();
    const int numMainIn = getMainBusNumInputChannels();
    for (int c = numMainIn; c < numOut; ++c) buffer.clear (c, 0, buffer.getNumSamples());
    engine.setAmount (0.0f);
    engine.bypassed.store (true, std::memory_order_relaxed);
    engine.process (buffer.getArrayOfWritePointers(), numOut, buffer.getNumSamples());
}

juce::AudioProcessorEditor* KolektywCleanProcessor::createEditor() { return new KolektywCleanEditor (*this); }

void KolektywCleanProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, dest);
}

void KolektywCleanProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new KolektywCleanProcessor(); }
