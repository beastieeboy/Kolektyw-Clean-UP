#include "PluginProcessor.h"
#include "PluginEditor.h"

KolektywCleanProcessor::KolektywCleanProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", kc::params::createLayout())
{
    amountParam  = apvts.getRawParameterValue (kc::params::amount);
    fftParam     = apvts.getRawParameterValue (kc::params::fft);
    releaseParam = apvts.getRawParameterValue (kc::params::release);
    brutalParam  = apvts.getRawParameterValue (kc::params::brutal);
    lookParam    = apvts.getRawParameterValue (kc::params::look);
    styleParam   = apvts.getRawParameterValue (kc::params::style);
    bypassParam  = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (kc::params::bypass));
}

bool KolektywCleanProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void KolektywCleanProcessor::prepareToPlay (double sampleRate, int)
{
    fs = sampleRate;
    engine.setAmount (amountParam->load() * 0.01f);
    engine.setFftMode (fftParam->load() > 0.5f);
    engine.setRelease (releaseParam->load() * 0.01f);
    engine.setBrutal (brutalParam->load() > 0.5f);
    engine.setLookaheadMs ((int) std::lround (lookParam->load()));
    engine.setStyle ((int) std::lround (styleParam->load()));
    engine.prepare (sampleRate, juce::jmax (1, getTotalNumOutputChannels()), ! isNonRealtime());
    setLatencySamples (engine.latencySamples());
}

void KolektywCleanProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto t0 = juce::Time::getHighResolutionTicks();

    const int numIn = getTotalNumInputChannels(), numOut = getTotalNumOutputChannels();
    for (int c = numIn; c < numOut; ++c) buffer.clear (c, 0, buffer.getNumSamples());

    const bool bypassed = bypassParam != nullptr && bypassParam->get();
    engine.setAmount (bypassed ? 0.0f : amountParam->load() * 0.01f);
    engine.setFftMode (fftParam->load() > 0.5f);
    engine.setRelease (releaseParam->load() * 0.01f);
    engine.setBrutal (brutalParam->load() > 0.5f);
    engine.setLookaheadMs ((int) std::lround (lookParam->load()));
    engine.setStyle ((int) std::lround (styleParam->load()));
    if (engine.latencySamples() != getLatencySamples()) setLatencySamples (engine.latencySamples());
    engine.process (buffer.getArrayOfWritePointers(), numOut, buffer.getNumSamples());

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
    const int numIn = getTotalNumInputChannels(), numOut = getTotalNumOutputChannels();
    for (int c = numIn; c < numOut; ++c) buffer.clear (c, 0, buffer.getNumSamples());
    engine.setAmount (0.0f);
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
