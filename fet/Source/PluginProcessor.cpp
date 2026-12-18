#include "PluginProcessor.h"
#include "PluginEditor.h"

FetProcessor::FetProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    const char* ids[] = { pid::input, pid::output, pid::attack, pid::release, pid::ratio,
                          pid::mix, pid::schpf, pid::link, pid::meter };
    for (int i = 0; i < 9; ++i) p[i] = apvts.getRawParameterValue (ids[i]);
}

bool FetProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return out == l.getMainInputChannelSet();
}

void FetProcessor::prepareToPlay (double sr, int block)
{
    const int nch = juce::jmax (1, getTotalNumOutputChannels());
    os = std::make_unique<juce::dsp::Oversampling<float>> ((size_t) nch, 1,
            juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
    os->initProcessing ((size_t) block);
    setLatencySamples ((int) std::round (os->getLatencyInSamples()));
    engine.prepare (sr * 2.0);
    inG.reset (sr * 2.0, 0.03);  outG.reset (sr * 2.0, 0.03);
    inG.setCurrentAndTargetValue (fet::dbToLin (p[0]->load()));
    outG.setCurrentAndTargetValue (fet::dbToLin (p[1]->load()));
}

void FetProcessor::processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals nd;
    const int nIn = getTotalNumInputChannels(), nOut = getTotalNumOutputChannels();
    for (int c = nIn; c < nOut; ++c) buf.clear (c, 0, buf.getNumSamples());
    const int nch = juce::jmin (2, nOut);
    if (nch == 0 || os == nullptr) return;

    fet::Settings s;
    s.inputDb = p[0]->load(); s.outputDb = p[1]->load();
    s.attack = p[2]->load(); s.release = p[3]->load();
    s.ratio = (int) p[4]->load(); s.mix = p[5]->load() * 0.01f;
    s.scHpf = p[6]->load() > 0.5f; s.link = p[7]->load() > 0.5f;
    engine.setSettings (s);
    inG.setTargetValue (fet::dbToLin (s.inputDb));
    outG.setTargetValue (fet::dbToLin (s.outputDb));

    juce::dsp::AudioBlock<float> block (buf.getArrayOfWritePointers(), (size_t) nch, (size_t) buf.getNumSamples());
    auto up = os->processSamplesUp (block);
    const int n = (int) up.getNumSamples();
    float* d0 = up.getChannelPointer (0);
    float* d1 = nch > 1 ? up.getChannelPointer (1) : nullptr;
    float pk = 0.f;
    for (int i = 0; i < n; ++i)
    {
        float x[2] = { d0[i], d1 ? d1[i] : 0.f };
        engine.processSample (x, nch, inG.getNextValue(), outG.getNextValue());
        d0[i] = x[0]; if (d1) d1[i] = x[1];
        pk = std::max (pk, std::max (std::abs (x[0]), std::abs (x[1])));
    }
    os->processSamplesDown (block);

    grDb.store (engine.takeGrPeak());
    outDb.store (fet::linToDb (pk));
}

juce::AudioProcessorEditor* FetProcessor::createEditor() { return new FetEditor (*this); }

void FetProcessor::getStateInformation (juce::MemoryBlock& mb)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, mb);
}
void FetProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType())) apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

#ifndef FET_TEST_BUILD
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new FetProcessor(); }
#endif
