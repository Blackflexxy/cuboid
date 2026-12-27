#include "Look.h"
namespace cuboid {
using namespace juce;
Look::Look() {
    setColour(ResizableWindow::backgroundColourId, theme::background);
    setColour(Label::textColourId, theme::text);
    setColour(TextEditor::backgroundColourId, theme::field);
    setColour(TextEditor::textColourId, theme::text);
    setColour(TextEditor::outlineColourId, theme::line);
    setColour(TextEditor::focusedOutlineColourId, theme::accent);
    setColour(TextEditor::highlightColourId, theme::accent.withAlpha(0.35f));
    setColour(ComboBox::backgroundColourId, theme::field);
    setColour(ComboBox::textColourId, theme::text);
    setColour(ComboBox::outlineColourId, theme::line);
    setColour(ComboBox::arrowColourId, theme::dim);
    setColour(PopupMenu::backgroundColourId, theme::panel);
    setColour(PopupMenu::textColourId, theme::text);
    setColour(PopupMenu::highlightedBackgroundColourId, theme::accent.withAlpha(0.3f));
    setColour(PopupMenu::highlightedTextColourId, theme::text);
    setColour(TextButton::buttonColourId, Colour(0xff292d32));
    setColour(TextButton::buttonOnColourId, theme::accent);
    setColour(TextButton::textColourOffId, theme::text);
    setColour(TextButton::textColourOnId, Colour(0xff17191c));
    setColour(Slider::textBoxTextColourId, theme::text);
    setColour(Slider::textBoxOutlineColourId, theme::line);
    setColour(Slider::textBoxBackgroundColourId, theme::field);
    setColour(Slider::trackColourId, theme::accent);
    setColour(Slider::thumbColourId, theme::text);
    setColour(Slider::backgroundColourId, theme::line);
    setColour(ToggleButton::textColourId, theme::text);
    setColour(ListBox::backgroundColourId, theme::panel);
    setColour(ScrollBar::thumbColourId, theme::lineStrong);
    setColour(ProgressBar::backgroundColourId, theme::field);
    setColour(ProgressBar::foregroundColourId, theme::accent);
    setColour(CaretComponent::caretColourId, theme::accent);
}
void Look::drawLinearSlider(Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider::SliderStyle, Slider& s) {
    const float cy = float(y) + float(h) * 0.5f;
    const auto alpha = s.isEnabled() ? 1.0f : 0.35f;
    g.setColour(s.findColour(Slider::backgroundColourId).withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(float(x), cy - 1.5f, float(w), 3, 1.5f);
    // Bipolar values fill from the centre.
    const float zero = s.getMinimum() < 0 && s.getMaximum() == -s.getMinimum() ? float(x) + float(w) * 0.5f : float(x);
    g.setColour(s.findColour(Slider::trackColourId).withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(jmin(zero, pos), cy - 1.5f, std::abs(pos - zero), 3, 1.5f);
    g.setColour(s.findColour(Slider::thumbColourId).withMultipliedAlpha(alpha));
    g.fillEllipse(Rectangle<float>(11, 11).withCentre({pos, cy}));
}
void Look::drawToggleButton(Graphics& g, ToggleButton& b, bool over, bool) {
    auto r = b.getLocalBounds().toFloat();
    const auto box = r.removeFromLeft(16).withSizeKeepingCentre(14, 14);
    const auto alpha = b.isEnabled() ? 1.0f : 0.4f;
    g.setColour(b.getToggleState() ? theme::accent.withAlpha(alpha) : theme::field);
    g.fillRoundedRectangle(box, 3);
    g.setColour((over ? theme::dim : theme::lineStrong).withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(box, 3, 1);
    if (b.getToggleState()) {
        Path p;
        p.startNewSubPath(box.getX() + 3.5f, box.getCentreY());
        p.lineTo(box.getX() + 6, box.getBottom() - 4);
        p.lineTo(box.getRight() - 3, box.getY() + 4);
        g.setColour(theme::background);
        g.strokePath(p, PathStrokeType(1.8f));
    }
    g.setColour(theme::text.withMultipliedAlpha(alpha));
    g.setFont(FontOptions(13.0f));
    g.drawText(b.getButtonText(), r.withTrimmedLeft(6), Justification::centredLeft, true);
}
Label* Look::createSliderTextBox(Slider& s) {
    auto* l = LookAndFeel_V4::createSliderTextBox(s);
    l->setFont(FontOptions(12.5f));
    l->setJustificationType(Justification::centred);
    return l;
}
}
