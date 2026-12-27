#pragma once
#include "Take.h"
namespace cuboid {
/// The "Encode" rows of the export panel: which formats, and the settings below them.
class EncodePanel : public juce::Component {
public:
    EncodePanel();
    std::function<void()> onChange;  ///< a setting changed; read it with store()
    std::function<void()> onExpand;  ///< height() changed
    int height() const { return expanded_ ? kRow * 5 - kGap : kRow - kGap; }
    bool expanded() const { return expanded_; }
    void setExpanded(bool);
    void load(const ExportOptions&);
    void store(ExportOptions&) const;
    /// Call now and then: looks for the tools and greys out what they cannot do.
    void refresh(bool busy, bool adm);
    void resized() override;
    void paint(juce::Graphics&) override;
private:
    static constexpr int kRow = 30, kGap = 4;
    void changed();
    void apply();
    juce::ComboBox& combo(juce::ComboBox&, const juce::StringArray&, const juce::String& tip);
    juce::ToggleButton& toggle(juce::ToggleButton&, const juce::String& text, const juce::String& tip);
    ExportOptions options_; ///< also keeps what a missing tool hides from view
    std::array<juce::ToggleButton, kDeeFormats> formats_;
    std::array<juce::ComboBox, kDeeFormats> rates_; ///< TrueHD's holds the number of elements
    juce::ToggleButton measure_, phase_, objects_, delayCut_, audio_, legacy_, log_, imsMusic_;
    juce::ComboBox content_, drc_, dialnorm_, warp_, shaping_;
    juce::TextEditor delay_;
    juce::TextButton settings_{"Settings"};
    std::vector<std::pair<juce::Rectangle<int>, juce::String>> captions_;
    bool expanded_ = false, busy_ = false, adm_ = true, shim_ = true;
    juce::uint32 looked_ = 0;
};
}
