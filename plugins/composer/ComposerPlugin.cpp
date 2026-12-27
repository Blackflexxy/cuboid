#include "ComposerProcessor.h"
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new cuboid::ComposerProcessor(); }
