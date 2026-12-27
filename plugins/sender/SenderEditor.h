#pragma once
#include "../common/CubeView.h"
#include "../common/Look.h"
#include "SenderProcessor.h"
namespace cuboid {
class SenderEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit SenderEditor(SenderProcessor&);
    ~SenderEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    CubeView& cube() { return cube_; }
    void refreshView();
private:
    void timerCallback() override { refreshView(); }
    void set(const char* id, double value);
    using APVTS = juce::AudioProcessorValueTreeState;
    struct Row { juce::Label label; juce::Slider slider; std::unique_ptr<APVTS::SliderAttachment> att; };
    struct Pick { juce::Label label; juce::ComboBox box; std::unique_ptr<APVTS::ComboBoxAttachment> att; };
    void pick(Pick&, const char* id, const char* name);
    Look look_;
    SenderProcessor& p_;
    juce::Label title_, nameLabel_, sessionLabel_, status_;
    juce::TextEditor name_, session_;
    juce::TextButton colour_;
    CubeView cube_;
    std::array<Row, 6> rows_;
    Pick binaural_, assign_, output_;
    juce::ToggleButton snap_{"Snap to nearest speaker"}, mono_{"Sum the input to one object"}, magnet_{"Magnet"};
    std::unique_ptr<APVTS::ButtonAttachment> snapAtt_;
    juce::Rectangle<int> side_;
};
}
