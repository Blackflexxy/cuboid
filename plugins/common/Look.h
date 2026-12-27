#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
namespace cuboid {
namespace theme {
inline const juce::Colour background{0xff17191c}, panel{0xff1f2226}, field{0xff191b1f}, line{0xff33383f},
    lineStrong{0xff4a515a}, text{0xffe4e6e8}, dim{0xff949ba4}, accent{0xffd08c4a}, bad{0xffd96a5f}, good{0xff7fae74};
}
struct Look : juce::LookAndFeel_V4 {
    Look();
    void drawLinearSlider(juce::Graphics&, int x, int y, int w, int h, float pos, float lo, float hi, juce::Slider::SliderStyle, juce::Slider&) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;
    juce::Label* createSliderTextBox(juce::Slider&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return juce::FontOptions(12.5f); }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return juce::FontOptions(13.0f); }
};
}
