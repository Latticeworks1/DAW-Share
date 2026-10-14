#include "PluginProcessor.h"
#include "PluginEditor.h"

ShareProcessor::ShareProcessor() : AudioProcessor(BusesProperties()
    .withInput("Input", juce::AudioChannelSet::stereo(), true)
    .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}

bool ShareProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    auto channels = layout.getMainOutputChannelSet();
    return (channels == juce::AudioChannelSet::mono() || channels == juce::AudioChannelSet::stereo())
        && channels == layout.getMainInputChannelSet();
}

void ShareProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals guard;
    for (int channel = getTotalNumInputChannels(); channel < buffer.getNumChannels(); ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());
    midi.clear();
    // Audio passes through; browser, disk and network work never run here.
}

void ShareProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    destination.reset(); // No credentials or local paths in DAW project state.
}

juce::AudioProcessorEditor* ShareProcessor::createEditor() { return new ShareEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ShareProcessor(); }
