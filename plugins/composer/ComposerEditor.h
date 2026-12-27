#pragma once
#include "../common/CubeView.h"
#include "../common/Look.h"
#include "ComposerProcessor.h"
#include "EncodePanel.h"
namespace cuboid {
class ComposerEditor : public juce::AudioProcessorEditor, private juce::Timer, private juce::ListBoxModel {
public:
    explicit ComposerEditor(ComposerProcessor&);
    ~ComposerEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void refreshView();
    void select(int slot);
private:
    class Row;
    using APVTS = juce::AudioProcessorValueTreeState;
    void timerCallback() override { refreshView(); }
    int getNumRows() override { return int(sources_.size()); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int, bool, juce::Component*) override;
    void showTake();
    void saveOptions();
    void chooseFile();
    juce::File withType(juce::File) const;
    Look look_;
    ComposerProcessor& p_;
    std::vector<SourceView> sources_;
    juce::Label title_, sessionLabel_, layoutLabel_, levelLabel_, status_, empty_, exportTitle_, message_, layoutNote_, aheadLabel_;
    juce::TextEditor session_;
    juce::ComboBox layout_, format_, ahead_;
    juce::Slider level_;
    juce::ToggleButton input_{"Hear input"};
    EncodePanel encode_;
    std::unique_ptr<APVTS::ComboBoxAttachment> layoutAtt_;
    std::unique_ptr<APVTS::SliderAttachment> levelAtt_;
    std::unique_ptr<APVTS::ButtonAttachment> inputAtt_;
    juce::ListBox list_;
    CubeView cube_;
    ImportButton import_{p_, p_.reaper()};
    juce::TextButton file_{"Choose file..."}, arm_{"Arm"}, cancel_{"Cancel"};
    double progress_ = 0;
    juce::ProgressBar bar_{progress_};
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::TooltipWindow tips_{this};
    juce::Rectangle<int> exportArea_;
    juce::String armError_;
    int selected_ = -1;
};
}
