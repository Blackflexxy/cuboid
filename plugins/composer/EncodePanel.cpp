#include "EncodePanel.h"
#include "../common/Look.h"
namespace cuboid {
using namespace juce;
static constexpr const char* kDrc[] = {"none", "music_light", "music_standard", "film_light", "film_standard", "speech"};
static constexpr const char* kWarp[] = {"", "normal", "warping", "prologiciix", "loro"};
static constexpr int kElements[] = {12, 14, 16};
static constexpr const char* kShort[] = {"DD+ 5.1", "DD+ 7.1", "DD+ Blu-ray", "TrueHD", "AC-4", "AC-4 IMS"};
static constexpr const char* kAbout[] = {
    "Dolby Digital Plus with Atmos, 5.1 core (.ec3). What streaming services use; plays on most devices.",
    "Dolby Digital Plus with Atmos, 7.1 core, E-AC-3 only (.ec3).",
    "Dolby Digital Plus with Atmos for Blu-ray, 7.1 with an AC-3 core (.eb3).",
    "Dolby TrueHD with Atmos, lossless (.thd).",
    "AC-4 with Atmos objects (.ac4).",
    "AC-4 immersive stereo, for headphones and TV speakers (.ac4). The objects are rendered."};
static constexpr int kThd = int(DeeFormat::TrueHd);
template <class A> static int indexOf(const A& a, const std::string& s) { for (int i = 0; i < int(std::size(a)); ++i) if (s == a[i]) return i; return 0; }

ComboBox& EncodePanel::combo(ComboBox& c, const StringArray& items, const String& tip) {
    c.addItemList(items, 1);
    c.setTooltip(tip);
    c.onChange = [this] { changed(); };
    addChildComponent(c);
    return c;
}
ToggleButton& EncodePanel::toggle(ToggleButton& b, const String& text, const String& tip) {
    b.setButtonText(text);
    b.setTooltip(tip);
    b.onClick = [this] { changed(); };
    addChildComponent(b);
    return b;
}
EncodePanel::EncodePanel() {
    for (int i = 0; i < kDeeFormats; ++i) {
        toggle(formats_[size_t(i)], kShort[i], kAbout[i]).setVisible(true);
        StringArray rates;
        for (int r : deeInfo(DeeFormat(i)).rates) rates.add(String(r) + " kbps");
        if (i == kThd) for (int n : kElements) rates.add(String(n) + " elements");
        combo(rates_[size_t(i)], rates, i == kThd ? "How many signals carry the bed and the objects. More is closer to the master, and larger." : String(kShort[i]) + " bitrate");
    }
    toggle(measure_, "Loudness", "Measure the loudness of the finished master. Encoding always does.").setVisible(true);
    combo(content_, {"Music", "Film"}, "Music: loudness of the whole programme. Film: loudness of the dialogue.");
    combo(drc_, {"None", "Music light", "Music standard", "Film light", "Film standard", "Speech"}, "Dynamic range compression profile, for every format");
    StringArray levels{"Measured"};
    for (int n = 1; n <= 31; ++n) levels.add("-" + String(n));
    combo(dialnorm_, levels, "Measured is right nearly always. A fixed value shifts the playback level. AC-4 always uses the measured one.");
    combo(warp_, {"From master", "Normal", "Warping", "Pro Logic IIx", "Lo/Ro"}, "How players fold the height and rear channels down");
    combo(shaping_, {"Shaping: auto", "Shaping: on", "Shaping: off"}, "TrueHD noise shaping to 20 bits. Auto: off with audio as is, otherwise on.");
    toggle(phase_, String::fromUTF8("DD+ surround 90\xc2\xb0 shift"), "Dolby's phase shift of the DD+ surrounds, for better stereo downmixes. The Atmos render is the same without it.");
    toggle(objects_, "Objects as authored", "DD+ and TrueHD: positions, sizes and jumps without smoothing");
    toggle(delayCut_, "Cut codec delay", "Keeps the decoded sound in sync with the source by dropping the first 5.3 ms (DD+) or 42.7 ms (AC-4). Turn it off if the take begins with sound: it then decodes that much late.");
    toggle(audio_, "Audio as is", "TrueHD: no noise shaping or filtering. The samples stay identical if the master has no bed but LFE and fewer objects than elements; otherwise DEE mixes some of them together.");
    toggle(legacy_, "Legacy authoring", "TrueHD for old disc authoring tools. Object positions lose precision.");
    toggle(log_, "Keep log", "Also write DEE's TrueHD log beside the file");
    toggle(imsMusic_, "IMS music mode", "AC-4 IMS without dialogue enhancement, always with the DRC profile Music light");
    delay_.setFont(FontOptions(13.0f));
    delay_.setIndents(6, 5);
    delay_.setInputRestrictions(10, "0123456789.-");
    delay_.setTooltip("Milliseconds. Positive adds silence before the start, negative cuts the start.");
    delay_.onReturnKey = delay_.onFocusLost = [this] { changed(); };
    addChildComponent(delay_);
    settings_.setTooltip("Bitrates, DRC, dialnorm and more");
    settings_.setClickingTogglesState(true);
    settings_.onClick = [this] { setExpanded(settings_.getToggleState()); };
    addAndMakeVisible(settings_);
    apply();
}
void EncodePanel::setExpanded(bool e) {
    expanded_ = e;
    settings_.setToggleState(e, dontSendNotification);
    for (auto& r : rates_) r.setVisible(e);
    for (Component* c : std::initializer_list<Component*>{&content_, &drc_, &dialnorm_, &warp_, &shaping_, &phase_, &objects_, &delayCut_, &audio_, &legacy_, &log_, &imsMusic_, &delay_}) c->setVisible(e);
    if (onExpand) onExpand();
}
void EncodePanel::load(const ExportOptions& o) { options_ = o; looked_ = 0; apply(); }
void EncodePanel::apply() {
    const auto& o = options_;
    const auto& d = o.dee;
    const auto tick = [](ToggleButton& b, bool on) { b.setToggleState(on, dontSendNotification); };
    const auto pick = [](ComboBox& c, int index) { c.setSelectedId(index + 1, dontSendNotification); };
    for (int i = 0; i < kDeeFormats; ++i) {
        const auto k = size_t(i);
        const auto& info = deeInfo(DeeFormat(i));
        tick(formats_[k], o.formats[k]);
        if (i == kThd) { pick(rates_[k], int(std::find(std::begin(kElements), std::end(kElements), d.elements) - std::begin(kElements))); continue; }
        const auto at = std::find(info.rates.begin(), info.rates.end(), o.rates[k] ? o.rates[k] : info.defaultRate);
        pick(rates_[k], int((at == info.rates.end() ? std::find(info.rates.begin(), info.rates.end(), info.defaultRate) : at) - info.rates.begin()));
    }
    tick(measure_, o.measure || o.encoding());
    pick(content_, d.music ? 0 : 1);
    pick(drc_, indexOf(kDrc, d.drc));
    pick(dialnorm_, -d.dialnorm);
    pick(warp_, adm_ ? 0 : indexOf(kWarp, d.warpMode));
    tick(phase_, d.phaseShift);
    // What needs dee_shim shows what really happens without it; the choice itself is kept.
    tick(objects_, d.objectsAsIs && shim_);
    tick(audio_, d.audioAsIs && shim_);
    pick(shaping_, !d.noiseShaping || !shim_ ? 0 : *d.noiseShaping ? 1 : 2);
    tick(delayCut_, d.cutCodecDelay);
    tick(legacy_, d.legacyAuthoring);
    tick(log_, d.keepLog);
    tick(imsMusic_, d.imsMusic);
    if (!delay_.hasKeyboardFocus(true)) delay_.setText(String(d.delayMs), false);
}
void EncodePanel::changed() {
    auto& o = options_;
    auto& d = o.dee;
    const bool had = o.encoding();
    for (int i = 0; i < kDeeFormats; ++i) {
        const auto k = size_t(i);
        o.formats[k] = formats_[k].getToggleState();
        const int at = jmax(0, rates_[k].getSelectedItemIndex());
        if (i == kThd) d.elements = kElements[jmin(at, 2)]; else o.rates[k] = deeInfo(DeeFormat(i)).rates[size_t(at)];
    }
    if (!had && !o.encoding()) o.measure = measure_.getToggleState();
    d.music = content_.getSelectedItemIndex() != 1;
    d.drc = kDrc[jlimit(0, 5, drc_.getSelectedItemIndex())];
    d.dialnorm = -jlimit(0, 31, dialnorm_.getSelectedItemIndex());
    if (!adm_) d.warpMode = kWarp[jlimit(0, 4, warp_.getSelectedItemIndex())];
    d.phaseShift = phase_.getToggleState();
    if (shim_) {
        d.objectsAsIs = objects_.getToggleState();
        d.audioAsIs = audio_.getToggleState();
        const int s = shaping_.getSelectedItemIndex();
        d.noiseShaping = s == 1 ? std::optional(true) : s == 2 ? std::optional(false) : std::nullopt;
    }
    d.cutCodecDelay = delayCut_.getToggleState();
    d.legacyAuthoring = legacy_.getToggleState();
    d.keepLog = log_.getToggleState();
    d.imsMusic = imsMusic_.getToggleState();
    d.delayMs = jlimit(-60000.0, 60000.0, delay_.getText().getDoubleValue());
    if (onChange) onChange();
    looked_ = 0; // a setting can change what is possible
    apply();
}
void EncodePanel::store(ExportOptions& o) const {
    o.formats = options_.formats;
    o.rates = options_.rates;
    o.measure = options_.measure;
    o.dee = options_.dee;
}
void EncodePanel::refresh(bool busy, bool adm) {
    const auto now = Time::getMillisecondCounter();
    if (looked_ != 0 && busy == busy_ && adm == adm_ && now - looked_ < 2000) return;
    looked_ = jmax(now, uint32(1));
    busy_ = busy;
    adm_ = adm;
    const auto tools = findDeeTools();
    shim_ = tools.empty() || !findDeeShim(tools).empty();
    apply();
    auto o = options_;
    o.adm = adm;
    const auto dee = deeOptions(o);
    bool any = false;
    for (int i = 0; i < kDeeFormats; ++i) {
        const auto k = size_t(i);
        const String why(deeProblem(dee, DeeFormat(i)));
        any = any || why.isEmpty();
        // A ticked format can always be unticked.
        formats_[k].setEnabled(!busy && (why.isEmpty() || options_.formats[k]));
        formats_[k].setTooltip(why.isEmpty() ? String(kAbout[i]) : why);
        rates_[k].setEnabled(!busy && options_.formats[k]);
    }
    const auto on = [&](DeeFormat f) { return options_.formats[size_t(f)]; };
    const bool ddp = on(DeeFormat::DdpStreaming) || on(DeeFormat::DdpStandard) || on(DeeFormat::DdpBluray), thd = on(DeeFormat::TrueHd), ac4 = on(DeeFormat::Ac4Atmos) || on(DeeFormat::Ac4Ims);
    const auto set = [&](Component& c, bool applies) { c.setEnabled(!busy && applies); };
    set(measure_, !options_.encoding() && (!tools.empty() || options_.measure));
    set(content_, options_.usesDee());
    set(drc_, !tools.empty()); // even with no format: without dee_shim a profile is what makes TrueHD possible
    set(dialnorm_, ddp || thd);
    set(warp_, options_.usesDee() && !adm);
    warp_.setTooltip(adm ? "Only a DAMF master (.atmos) can carry a warp mode" : "How players fold the height and rear channels down");
    set(delay_, options_.encoding());
    set(phase_, ddp && (shim_ || !options_.dee.phaseShift));
    set(objects_, (ddp || thd) && shim_);
    set(delayCut_, ddp || ac4);
    set(audio_, thd && shim_);
    set(shaping_, thd && shim_);
    set(legacy_, thd);
    set(log_, thd);
    set(imsMusic_, on(DeeFormat::Ac4Ims));
    settings_.setButtonText(shim_ ? "Settings" : "Settings *");
    settings_.setTooltip(tools.empty() ? "DEE was not found, so nothing can be encoded" : shim_ ? "Bitrates, DRC, dialnorm and more" : "dee_shim was not found, so some settings are off");
}
void EncodePanel::resized() {
    captions_.clear();
    auto r = getLocalBounds();
    const auto row = [&] { auto x = r.removeFromTop(kRow - kGap); r.removeFromTop(kGap); captions_.push_back({x.removeFromLeft(58).withTrimmedLeft(5), {}}); return x; };
    const auto caption = [&](Rectangle<int> where, const char* text) { captions_.push_back({where, text}); };
    auto x = row();
    captions_.back().second = "Encode";
    settings_.setBounds(x.removeFromRight(84));
    const int column = jmin(124, (x.getWidth() - 6) / (kDeeFormats + 1));
    auto y = row();
    for (int i = 0; i < kDeeFormats; ++i) {
        formats_[size_t(i)].setBounds(x.removeFromLeft(column));
        rates_[size_t(i)].setBounds(y.removeFromLeft(column).withTrimmedRight(6));
    }
    measure_.setBounds(x.removeFromLeft(column));
    content_.setBounds(y.removeFromLeft(column).withTrimmedRight(6));

    x = row();
    const int quarter = jmin(240, x.getWidth() / 4);
    for (auto [c, text, w] : {std::tuple<Component*, const char*, int>{&drc_, "DRC", 38}, {&dialnorm_, "Dialnorm", 66}, {&warp_, "Warp", 42}, {&delay_, "Delay, ms", 68}}) {
        auto cell = x.removeFromLeft(quarter);
        caption(cell.removeFromLeft(w), text);
        c->setBounds(cell.withTrimmedRight(12));
    }
    x = row();
    captions_.back().second = "Other";
    for (auto [c, w] : {std::pair<Component*, int>{&objects_, 160}, {&delayCut_, 164}, {&phase_, 188}, {&imsMusic_, 140}}) c->setBounds(x.removeFromLeft(w));
    x = row();
    captions_.back().second = "TrueHD";
    for (auto [c, w] : {std::pair<Component*, int>{&audio_, 160}, {&legacy_, 164}, {&shaping_, 140}}) c->setBounds(x.removeFromLeft(w));
    x.removeFromLeft(48);
    log_.setBounds(x.removeFromLeft(110));
}
void EncodePanel::paint(Graphics& g) {
    for (auto& [where, text] : captions_) {
        if (where.getBottom() > getHeight() || text.isEmpty()) continue;
        g.setColour(text == "Encode" ? theme::text : theme::dim);
        g.setFont(text == "Encode" ? FontOptions(13.5f, Font::bold) : FontOptions(13.0f));
        g.drawText(text, where, Justification::centredLeft, false);
    }
}
}
