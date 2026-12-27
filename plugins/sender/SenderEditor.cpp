#include "SenderEditor.h"
namespace cuboid {
using namespace juce;
static constexpr const char* kIds[] = {"x", "y", "z", "size", "width", "gain"};
static constexpr const char* kNames[] = {"X", "Y", "Z", "Size", "Width", "Gain"};
enum { kLeft, kRight, kCentre };

SenderEditor::SenderEditor(SenderProcessor& p) : AudioProcessorEditor(p), p_(p) {
    setLookAndFeel(&look_);
    title_.setText("Cuboid Sender", dontSendNotification);
    title_.setFont(FontOptions(15.0f, Font::bold));
    nameLabel_.setText("Name", dontSendNotification);
    sessionLabel_.setText("Session", dontSendNotification);
    for (auto* l : {&nameLabel_, &sessionLabel_}) { l->setColour(Label::textColourId, theme::dim); l->setFont(FontOptions(12.5f)); l->setJustificationType(Justification::centredRight); }
    for (auto* l : {&title_, &nameLabel_, &sessionLabel_, &status_}) addAndMakeVisible(l);
    status_.setFont(FontOptions(12.0f));
    status_.setJustificationType(Justification::centredLeft);
    auto edit = [this](TextEditor& e, std::function<void(String)> commit) {
        e.setFont(FontOptions(13.0f));
        e.setIndents(6, 5);
        e.setSelectAllWhenFocused(true);
        e.onReturnKey = [&e, commit] { commit(e.getText()); unfocusAllComponents(); };
        e.onFocusLost = [&e, commit] { commit(e.getText()); };
        addAndMakeVisible(e);
    };
    edit(name_, [this](const String& s) { if (s != p_.name()) p_.setName(s); name_.setText(p_.name(), false); });
    edit(session_, [this](const String& s) { if (s != p_.session()) p_.setSession(s); session_.setText(p_.session(), false); });
    name_.setText(p_.name(), false);
    session_.setText(p_.session(), false);
    session_.setTooltip("Senders and the Composer find each other by session name");
    colour_.setTooltip("Colour");
    colour_.onClick = [this] {
        size_t i = 0;
        while (i < kPalette.size() && kPalette[i] != p_.colour()) ++i;
        p_.setColour(kPalette[i >= kPalette.size() ? 0 : (i + 1) % kPalette.size()]);
        refreshView();
    };
    addAndMakeVisible(colour_);

    for (size_t i = 0; i < rows_.size(); ++i) {
        auto& r = rows_[i];
        r.label.setText(kNames[i], dontSendNotification);
        r.label.setColour(Label::textColourId, theme::dim);
        r.label.setFont(FontOptions(13.0f));
        r.slider.setSliderStyle(Slider::LinearHorizontal);
        r.slider.setTextBoxStyle(Slider::TextBoxRight, false, 62, 22);
        r.slider.setVelocityModeParameters(0.35, 1, 0, true, ModifierKeys::shiftModifier);
        if (i == 5) r.slider.setTextValueSuffix(" dB");
        r.att = std::make_unique<APVTS::SliderAttachment>(p_.params, kIds[i], r.slider);
        addAndMakeVisible(r.label);
        addAndMakeVisible(r.slider);
    }
    pick(assign_, "assign", "Send as");
    pick(binaural_, "binaural", "Binaural");
    pick(output_, "output", "Track output");
    snapAtt_ = std::make_unique<APVTS::ButtonAttachment>(p_.params, "snap", snap_);
    addAndMakeVisible(snap_);
    mono_.setTooltip("For mono sounds on a host whose tracks always have two channels, such as REAPER");
    mono_.onClick = [this] { p_.setMono(mono_.getToggleState()); refreshView(); };
    addAndMakeVisible(mono_);
    magnet_.setTooltip("Dragging sticks to corners, walls and the centre");
    magnet_.setToggleState(p_.ui().getProperty("magnet", true), dontSendNotification);
    magnet_.onClick = [this] { p_.ui().setProperty("magnet", magnet_.getToggleState(), nullptr); cube_.setMagnet(magnet_.getToggleState()); };
    addAndMakeVisible(magnet_);

    addAndMakeVisible(cube_);
    cube_.setMagnet(magnet_.getToggleState());
    cube_.setSideView(p_.ui().getProperty("side", false));
    cube_.onSideView = [this](bool s) { p_.ui().setProperty("side", s, nullptr); };
    cube_.setSelected(p_.stereo() ? kCentre : kLeft);
    cube_.onDragStart = [this](int) { for (auto* id : {"x", "y", "z"}) p_.params.getParameter(id)->beginChangeGesture(); };
    cube_.onDragEnd = [this](int) { for (auto* id : {"x", "y", "z"}) p_.params.getParameter(id)->endChangeGesture(); };
    cube_.onDrag = [this](int id, Vec3 v, CubeAxes a) {
        const double w = p_.stereo() ? double(p_.params.getRawParameterValue("width")->load()) : 0.0;
        if (a.x) set("x", id == kCentre || !p_.stereo() ? v.x : id == kLeft ? v.x + w : v.x - w);
        if (a.y) set("y", v.y);
        if (a.z) set("z", v.z);
        refreshView();
    };
    cube_.onReset = [this](int) {
        for (auto* id : {"x", "y", "z"}) {
            auto* q = p_.params.getParameter(id);
            q->beginChangeGesture(); q->setValueNotifyingHost(q->getDefaultValue()); q->endChangeGesture();
        }
        refreshView();
    };
    refreshView();
    setResizable(true, true);
    setResizeLimits(660, 440, 1600, 1100);
    setSize(p_.ui().getProperty("w", 840), p_.ui().getProperty("h", 540));
    startTimerHz(30);
}
SenderEditor::~SenderEditor() { stopTimer(); setLookAndFeel(nullptr); }
void SenderEditor::set(const char* id, double v) {
    auto* q = p_.params.getParameter(id);
    q->setValueNotifyingHost(q->convertTo0to1(float(v)));
}
void SenderEditor::pick(Pick& k, const char* id, const char* name) {
    k.label.setText(name, dontSendNotification);
    k.label.setColour(Label::textColourId, theme::dim);
    k.label.setFont(FontOptions(13.0f));
    k.box.addItemList(dynamic_cast<AudioParameterChoice*>(p_.params.getParameter(id))->choices, 1);
    k.att = std::make_unique<APVTS::ComboBoxAttachment>(p_.params, id, k.box);
    addAndMakeVisible(k.label);
    addAndMakeVisible(k.box);
}
void SenderEditor::refreshView() {
    const auto s = p_.currentState();
    const auto c = Colour(p_.colour());
    const int bed = assign_.box.getSelectedItemIndex() - 1;
    std::vector<CubeItem> v;
    if (p_.stereo()) {
        const auto q = spread(s.pos, p_.params.getRawParameterValue("width")->load());
        v = {{kLeft, "L", c, q.left, s.size, bed >= 0}, {kRight, "R", c, q.right, s.size, bed >= 0}, {kCentre, {}, c, s.pos, 0, false, true}};
    } else {
        v = {{kLeft, p_.name(), c, s.pos, s.size, bed >= 0}};
        cube_.setSelected(kLeft);
    }
    cube_.setItems(std::move(v));
    colour_.setColour(TextButton::buttonColourId, c);
    rows_[4].slider.setEnabled(p_.stereo());
    mono_.setToggleState(p_.mono(), dontSendNotification);
    mono_.setEnabled(p_.getMainBusNumInputChannels() > 1);
    if (!name_.hasKeyboardFocus(true) && name_.getText() != p_.name()) name_.setText(p_.name(), false);
    if (!session_.hasKeyboardFocus(true) && session_.getText() != p_.session()) session_.setText(p_.session(), false);
    const auto err = p_.status();
    const int n = p_.slotCount();
    status_.setColour(Label::textColourId, err.isNotEmpty() ? theme::bad : n ? theme::good : theme::dim);
    status_.setText(err.isNotEmpty() ? err : n == 0 ? String("Not connected") : bed >= 0 ? "Connected. Bed channels ignore the position." : n == 2 ? "Connected as 2 objects" : "Connected as 1 object", dontSendNotification);
}
void SenderEditor::paint(Graphics& g) {
    g.fillAll(theme::background);
    g.setColour(theme::panel);
    g.fillRoundedRectangle(side_.toFloat(), 5);
}
void SenderEditor::resized() {
    p_.ui().setProperty("w", getWidth(), nullptr);
    p_.ui().setProperty("h", getHeight(), nullptr);
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(28);
    title_.setBounds(top.removeFromLeft(122));
    session_.setBounds(top.removeFromRight(130));
    sessionLabel_.setBounds(top.removeFromRight(62));
    nameLabel_.setBounds(top.removeFromLeft(48));
    colour_.setBounds(top.removeFromLeft(28).reduced(3));
    name_.setBounds(top.removeFromLeft(jmin(220, top.getWidth())));
    r.removeFromTop(10);
    auto foot = r.removeFromBottom(22);
    magnet_.setBounds(foot.removeFromLeft(86));
    status_.setBounds(foot);
    r.removeFromBottom(8);
    side_ = r.removeFromRight(250);
    r.removeFromRight(10);
    cube_.setBounds(r);
    auto s = side_.reduced(12, 10);
    const int h = jlimit(24, 34, s.getHeight() / 12);
    for (auto& row : rows_) {
        auto line = s.removeFromTop(h);
        row.label.setBounds(line.removeFromLeft(46));
        row.slider.setBounds(line);
    }
    s.removeFromTop(8);
    for (auto* k : {&assign_, &binaural_, &output_}) {
        auto line = s.removeFromTop(h).reduced(0, 2);
        k->label.setBounds(line.removeFromLeft(88));
        k->box.setBounds(line);
    }
    s.removeFromTop(4);
    snap_.setBounds(s.removeFromTop(h));
    mono_.setBounds(s.removeFromTop(h));
}
}
