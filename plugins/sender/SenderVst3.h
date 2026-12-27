#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
namespace cuboid {
class HostAutomation;
/// Records every automation point the host sends into `target`, then lets JUCE's wrapper do its normal work.
std::unique_ptr<juce::VST3ClientExtensions> recordHostAutomation(juce::AudioProcessor&, HostAutomation& target);
}
