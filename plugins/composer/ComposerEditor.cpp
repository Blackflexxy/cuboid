#include "ComposerEditor.h"
namespace cuboid {
using namespace juce;
static String assignText(int bed) { return bed < 0 ? String("Obj") : String(damfName(BedChannel(bed))); }

class ComposerEditor::Row : public Component {
public:
    explicit Row(ComposerEditor& e) : e_(e) {
        for (auto* b : {&mute_, &solo_}) { b->setClickingTogglesState(true); b->onClick = [this] { commit(); }; addAndMakeVisible(b); }
        mute_.setColour(TextButton::buttonOnColourId, theme::bad);
        mute_.setTooltip("Mute, also in the export");
        solo_.setTooltip("Solo, for listening only");
        level_.setSliderStyle(Slider::LinearHorizontal);
        level_.setTextBoxStyle(Slider::TextBoxRight, false, 46, 18);
        level_.setRange(-60, 12, 0.1);
        level_.setDoubleClickReturnValue(true, 0);
        level_.setNumDecimalPlacesToDisplay(1);
        level_.setVelocityModeParameters(0.35, 1, 0, true, ModifierKeys::shiftModifier);
        level_.setTooltip("Level in dB, also in the export");
        level_.onValueChange = [this] { commit(); };
        addAndMakeVisible(level_);
    }
    void update(const SourceView& s, bool selected) {
        s_ = s; selected_ = selected;
        mute_.setToggleState(s.mix.mute, dontSendNotification);
        solo_.setToggleState(s.mix.solo, dontSendNotification);
        if (!level_.isMouseButtonDown()) level_.setValue(s.mix.levelDb, dontSendNotification);
        repaint();
    }
    void mouseDown(const MouseEvent&) override { e_.select(s_.slot); }
    void resized() override {
        auto r = getLocalBounds().reduced(8, 5);
        auto top = r.removeFromTop(20);
        solo_.setBounds(top.removeFromRight(24));
        top.removeFromRight(3);
        mute_.setBounds(top.removeFromRight(24));
        name_ = top.withTrimmedLeft(16).withTrimmedRight(4);
        r.removeFromTop(2);
        level_.setBounds(r.removeFromTop(18).withTrimmedLeft(46));
    }
    void paint(Graphics& g) override {
        auto b = getLocalBounds();
        if (selected_) { g.setColour(Colour(0xff2b3036)); g.fillRect(b); g.setColour(theme::accent); g.fillRect(b.removeFromLeft(2)); }
        g.setColour(theme::line.withAlpha(0.6f));
        g.drawHorizontalLine(getHeight() - 1, 0, float(getWidth()));
        g.setColour(Colour(s_.info.colour));
        g.fillEllipse(Rectangle<float>(9, 9).withCentre({float(name_.getX()) - 11, float(name_.getCentreY())}));
        g.setColour(theme::text.withAlpha(s_.mix.mute ? 0.45f : 1.0f));
        g.setFont(FontOptions(13.5f));
        g.drawText(String::fromUTF8(s_.info.name.c_str()), name_, Justification::centredLeft, true);
        g.setColour(theme::dim);
        g.setFont(FontOptions(11.5f));
        g.drawText(assignText(s_.info.bedChannel), 9, level_.getY(), 40, level_.getHeight(), Justification::centredLeft, false);
        const float db = Decibels::gainToDecibels(s_.peak, -60.0f);
        auto m = Rectangle<float>(9, float(getHeight()) - 6, float(getWidth()) - 18, 2);
        g.setColour(theme::line);
        g.fillRect(m);
        g.setColour(db > 0 ? theme::bad : theme::good);
        g.fillRect(m.withWidth(m.getWidth() * jlimit(0.0f, 1.0f, (db + 60) / 60)));
    }
private:
    void commit() { e_.p_.setMix(s_.info.instanceId, {mute_.getToggleState(), solo_.getToggleState(), float(level_.getValue())}); }
    ComposerEditor& e_;
    SourceView s_;
    TextButton mute_{"M"}, solo_{"S"};
    Slider level_;
    Rectangle<int> name_;
    bool selected_ = false;
};

ComposerEditor::ComposerEditor(ComposerProcessor& p) : AudioProcessorEditor(p), p_(p) {
    setLookAndFeel(&look_);
    auto label = [this](Label& l, const char* text, bool dim, float size = 13.0f) {
        l.setText(text, dontSendNotification);
        l.setFont(FontOptions(size));
        if (dim) l.setColour(Label::textColourId, theme::dim);
        addAndMakeVisible(l);
    };
    label(title_, "Cuboid Composer", false);
    title_.setFont(FontOptions(15.0f, Font::bold));
    label(sessionLabel_, "Session", true);
    label(layoutLabel_, "Monitor", true);
    label(levelLabel_, "Level", true);
    for (auto* l : {&sessionLabel_, &layoutLabel_, &levelLabel_}) l->setJustificationType(Justification::centredRight);
    label(status_, "", true, 12.0f);
    label(layoutNote_, "", true, 12.0f);
    layoutNote_.setJustificationType(Justification::centredRight);
    label(exportTitle_, "Export", false);
    exportTitle_.setFont(FontOptions(13.5f, Font::bold));
    label(message_, "", true, 12.5f);
    message_.setJustificationType(Justification::topLeft);
    message_.setMinimumHorizontalScale(1);

    session_.setFont(FontOptions(13.0f));
    session_.setIndents(6, 5);
    session_.setTooltip("Senders and the Composer find each other by session name");
    session_.onReturnKey = [this] { p_.setSession(session_.getText()); unfocusAllComponents(); };
    session_.onFocusLost = [this] { if (session_.getText() != p_.session()) p_.setSession(session_.getText()); };
    addAndMakeVisible(session_);
    layout_.addItemList(dynamic_cast<AudioParameterChoice*>(p_.params.getParameter("layout"))->choices, 1);
    layoutAtt_ = std::make_unique<APVTS::ComboBoxAttachment>(p_.params, "layout", layout_);
    addAndMakeVisible(layout_);
    level_.setSliderStyle(Slider::LinearHorizontal);
    level_.setTextBoxStyle(Slider::TextBoxRight, false, 62, 22);
    level_.setTextValueSuffix(" dB");
    level_.setTooltip("Listening level; the export is not affected");
    levelAtt_ = std::make_unique<APVTS::SliderAttachment>(p_.params, "level", level_);
    addAndMakeVisible(level_);
    input_.setTooltip("Also play what arrives at this insert. It is never part of the export.");
    inputAtt_ = std::make_unique<APVTS::ButtonAttachment>(p_.params, "input", input_);
    addAndMakeVisible(input_);

    label(aheadLabel_, "Lookahead", true, 12.0f);
    aheadLabel_.setJustificationType(Justification::centredRight);
    ahead_.addItem("Off", 1);
    for (int n : {256, 512, 1024, 2048, 4096}) ahead_.addItem(String(n) + " samples", n + 1);
    ahead_.setTooltip("Raise this only if sources stay silent while playing: some hosts run the master before the tracks. Adds this much latency.");
    ahead_.onChange = [this] { p_.setLookahead(ahead_.getSelectedId() - 1); };
    addAndMakeVisible(ahead_);
    addAndMakeVisible(import_);

    list_.setModel(this);
    list_.setRowHeight(54);
    addAndMakeVisible(list_);
    label(empty_, "No sources yet.\nInsert Cuboid Sender on your tracks.", true);
    empty_.setJustificationType(Justification::centred);
    empty_.setInterceptsMouseClicks(false, false);
    cube_.setEditable(false);
    cube_.setSideView(p_.ui().getProperty("side", false));
    cube_.onSideView = [this](bool s) { p_.ui().setProperty("side", s, nullptr); };
    cube_.onSelect = [this](int slot) { select(slot); };
    addAndMakeVisible(cube_);

    format_.addItemList({"ADM BWF (.wav)", "DAMF (.atmos)"}, 1);
    const auto o = p_.exportOptions();
    format_.setSelectedId(o.adm ? 1 : 2, dontSendNotification);
    format_.onChange = [this] { saveOptions(); };
    addAndMakeVisible(format_);
    encode_.load(o);
    encode_.setExpanded(p_.ui().getProperty("encoding", false));
    encode_.onChange = [this] { saveOptions(); };
    encode_.onExpand = [this] { p_.ui().setProperty("encoding", encode_.expanded(), nullptr); resized(); repaint(); };
    file_.onClick = [this] { chooseFile(); };
    arm_.setColour(TextButton::buttonColourId, theme::accent);
    arm_.setColour(TextButton::textColourOffId, theme::background);
    arm_.onClick = [this] {
        const auto t = p_.takeStatus();
        if (t && t->phase <= Take::Phase::Recording) p_.stopTake(); else armError_ = p_.arm();
        refreshView();
    };
    cancel_.onClick = [this] { p_.cancelTake(); };
    bar_.setPercentageDisplay(false);
    for (Component* c : std::initializer_list<Component*>{&encode_, &file_, &arm_, &cancel_}) addAndMakeVisible(c);
    addChildComponent(bar_);

    refreshView();
    setResizable(true, true);
    setResizeLimits(900, 560, 2200, 1500);
    setSize(p_.ui().getProperty("w", 1080), p_.ui().getProperty("h", 700));
    startTimerHz(30);
}
ComposerEditor::~ComposerEditor() { stopTimer(); setLookAndFeel(nullptr); }
Component* ComposerEditor::refreshComponentForRow(int row, bool, Component* old) {
    if (row >= int(sources_.size())) { delete old; return nullptr; }
    auto* r = old ? static_cast<Row*>(old) : new Row(*this);
    r->update(sources_[size_t(row)], sources_[size_t(row)].slot == selected_);
    return r;
}
void ComposerEditor::select(int slot) {
    selected_ = slot;
    cube_.setSelected(slot);
    for (size_t i = 0; i < sources_.size(); ++i) if (sources_[i].slot == slot) list_.scrollToEnsureRowIsOnscreen(int(i));
    refreshView();
}
File ComposerEditor::withType(File f) const {
    if (f == File()) return f;
    return f.withFileExtension(format_.getSelectedId() == 1 ? "wav" : "atmos");
}
void ComposerEditor::saveOptions() {
    auto o = p_.exportOptions();
    o.adm = format_.getSelectedId() == 1;
    encode_.store(o);
    o.file = withType(o.file);
    p_.setExportOptions(o);
}
void ComposerEditor::chooseFile() {
    auto start = p_.exportOptions().file;
    if (start == File()) start = withType(File::getSpecialLocation(File::userMusicDirectory).getChildFile("Untitled"));
    chooser_ = std::make_unique<FileChooser>("Save master as", start, format_.getSelectedId() == 1 ? "*.wav" : "*.atmos");
    chooser_->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [this](const FileChooser& c) {
            if (c.getResult() == File()) return;
            auto o = p_.exportOptions();
            o.file = withType(c.getResult());
            p_.setExportOptions(o);
            armError_ = {};
        });
}
void ComposerEditor::showTake() {
    using P = Take::Phase;
    const auto t = p_.takeStatus();
    const bool busy = t && t->phase < P::Done;
    const auto o = p_.exportOptions();
    for (Component* c : std::initializer_list<Component*>{&format_, &file_}) c->setEnabled(!busy);
    encode_.refresh(busy, o.adm);
    ahead_.setEnabled(!busy);
    file_.setButtonText(o.file == File() ? String("Choose file...") : o.file.getFileName());
    file_.setTooltip(o.file.getFullPathName());
    arm_.setButtonText(!busy ? "Arm" : t->phase == P::Armed ? "Disarm" : "Finish");
    arm_.setEnabled(!busy || t->phase <= P::Recording);
    cancel_.setEnabled(busy);
    const bool encoding = t && (t->phase == P::Measuring || t->phase == P::Encoding);
    bar_.setVisible(encoding);
    if (encoding) progress_ = t->progress;
    String m;
    auto colour = theme::dim;
    auto time = [](double s) { return String(int(s) / 60) + ":" + String(int(s) % 60).paddedLeft('0', 2) + "." + String(int(s * 10) % 10); };
    auto room = [this] {
        const double s = p_.recordableSeconds();
        if (s < 0) return String();
        return "\nFree disk space holds " + (s >= 7200 ? String(int(s / 3600)) + " hours." : s >= 120 ? String(int(s / 60)) + " minutes." : String(int(s)) + " seconds.");
    };
    if (armError_.isNotEmpty() && !busy) { m = armError_; colour = theme::bad; }
    else if (!t) m = "Arm, then play or bounce offline. The take starts with the transport and ends when it stops." + room();
    else {
        switch (t->phase) {
        case P::Armed: m = "Armed: " + String(t->channels - t->objects) + " bed channels, " + String(t->objects) + " objects. Play or bounce to begin." + room(); colour = theme::accent; break;
        case P::Recording: m = "Recording " + time(t->seconds); colour = theme::text; break;
        case P::Finishing: m = "Writing the master..."; break;
        case P::Measuring: m = "Measuring loudness"; break;
        case P::Encoding:
            if (const auto d = deeOptions(t->options); t->encoding < int(d.outputs.size()))
                m = "Encoding " + String(deeInfo(d.outputs[size_t(t->encoding)].format).name) + (d.outputs.size() > 1 ? ", " + String(t->encoding + 1) + " of " + String(d.outputs.size()) : String());
            break;
        case P::Done:
            m = "Done, " + time(t->seconds) + ": " + t->options.file.getFullPathName();
            for (auto& out : deeOptions(t->options).outputs) m << ", " << String::fromUTF8(utf8(out.file.filename()).c_str());
            colour = t->warnings.isEmpty() ? theme::good : theme::text; break;
        case P::Cancelled: m = t->masterWritten ? "Encoding cancelled. The master and the finished files were kept: " + t->options.file.getFullPathName() : String("Cancelled. Nothing was written."); break;
        case P::Failed: m = (t->masterWritten ? "" : "Export failed. ") + t->error; colour = theme::bad; break;
        }
        if (t->overrun > 0 && t->phase == P::Recording) { m << "\nThe disk cannot keep up. Bounce offline instead."; colour = theme::bad; }
        for (auto& w : t->warnings) m << "\n" << w;
    }
    message_.setColour(Label::textColourId, colour);
    message_.setText(m, dontSendNotification);
    message_.setTooltip(m);
}
void ComposerEditor::refreshView() {
    auto now = p_.sources();
    const bool same = now.size() == sources_.size();
    sources_ = std::move(now);
    if (!same) list_.updateContent();
    std::vector<CubeItem> items;
    bool any = false;
    for (auto& s : sources_) {
        any = any || s.slot == selected_;
        if (s.info.bedChannel >= 0) continue; // beds have no position
        items.push_back({s.slot, String::fromUTF8(s.info.name.c_str()), Colour(s.info.colour), s.state.pos, s.state.size, s.mix.mute});
    }
    if (!any) { selected_ = sources_.empty() ? -1 : sources_.front().slot; cube_.setSelected(selected_); }
    for (size_t i = 0; i < sources_.size(); ++i)
        if (auto* r = static_cast<Row*>(list_.getComponentForRowNumber(int(i)))) r->update(sources_[i], sources_[i].slot == selected_);
    cube_.setItems(std::move(items));
    empty_.setVisible(sources_.empty());
    if (!session_.hasKeyboardFocus(true) && session_.getText() != p_.session()) session_.setText(p_.session(), false);
    const auto err = p_.status();
    status_.setColour(Label::textColourId, err.isNotEmpty() ? theme::bad : theme::dim);
    status_.setText(err.isNotEmpty() ? err : String(sources_.size()) + (sources_.size() == 1 ? " source" : " sources"), dontSendNotification);
    if (!ahead_.isPopupActive()) ahead_.setSelectedId(p_.lookahead() + 1, dontSendNotification);
    const bool fell = p_.layoutFellBack();
    layoutNote_.setColour(Label::textColourId, theme::accent);
    layoutNote_.setText(fell ? layout_.getText() + " needs more channels than this track has. Playing binaural." : String(), dontSendNotification);
    showTake();
}
void ComposerEditor::paint(Graphics& g) {
    g.fillAll(theme::background);
    g.setColour(theme::panel);
    g.fillRoundedRectangle(exportArea_.toFloat(), 5);
}
void ComposerEditor::resized() {
    p_.ui().setProperty("w", getWidth(), nullptr);
    p_.ui().setProperty("h", getHeight(), nullptr);
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(28);
    title_.setBounds(top.removeFromLeft(142));
    input_.setBounds(top.removeFromRight(92));
    top.removeFromRight(12);
    level_.setBounds(top.removeFromRight(jlimit(150, 230, top.getWidth() / 4)));
    levelLabel_.setBounds(top.removeFromRight(46));
    layout_.setBounds(top.removeFromRight(110).reduced(0, 2));
    layoutLabel_.setBounds(top.removeFromRight(60));
    sessionLabel_.setBounds(top.removeFromLeft(62));
    session_.setBounds(top.removeFromLeft(jmin(160, top.getWidth())));
    r.removeFromTop(4);
    auto info = r.removeFromTop(22);
    status_.setBounds(info.removeFromLeft(260));
    ahead_.setBounds(info.removeFromRight(118));
    aheadLabel_.setBounds(info.removeFromRight(70));
    info.removeFromRight(8);
    import_.setBounds(info.removeFromRight(118));
    info.removeFromRight(8);
    layoutNote_.setBounds(info);
    r.removeFromTop(4);
    exportArea_ = r.removeFromBottom(120 + encode_.height());
    r.removeFromBottom(10);
    list_.setBounds(r.removeFromLeft(260));
    empty_.setBounds(list_.getBounds().reduced(10));
    r.removeFromLeft(10);
    cube_.setBounds(r);

    auto e = exportArea_.reduced(12, 10);
    auto row = e.removeFromTop(26);
    exportTitle_.setBounds(row.removeFromLeft(58));
    cancel_.setBounds(row.removeFromRight(72));
    row.removeFromRight(6);
    arm_.setBounds(row.removeFromRight(84));
    row.removeFromRight(14);
    format_.setBounds(row.removeFromLeft(138));
    row.removeFromLeft(6);
    file_.setBounds(row);
    e.removeFromTop(6);
    encode_.setBounds(e.removeFromTop(encode_.height()));
    e.removeFromTop(6);
    bar_.setBounds(e.removeFromRight(240).removeFromTop(18));
    e.removeFromRight(10);
    message_.setBounds(e);
}
}
