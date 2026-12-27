#include "ComposerProcessor.h"
#include "ComposerEditor.h"
namespace cuboid {
using namespace juce;
using Set = AudioChannelSet;

static AudioProcessorValueTreeState::ParameterLayout layout() {
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"layout", 1}, "Monitoring",
        StringArray{"Binaural", "Stereo", "5.1", "7.1", "5.1.4", "7.1.4", "9.1.6"}, 0));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"level", 1}, "Monitor Level", NormalisableRange<float>(-60, 12), 0.0f,
        AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction([](float v, int) { return plainNumber(v, 1); })));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"input", 1}, "Hear Input", false));
    // For scripts and batch renders: the same as the Arm button. Goes back to off by itself; never saved as on.
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"arm", 1}, "Arm Export", false, AudioParameterBoolAttributes().withAutomatable(false)));
    return l;
}
/// Bus channel for each channel of a Renderer layout; -1 where the bus has none.
static std::array<int, 16> route(Layout l, const Set& bus) {
    std::vector<std::vector<Set::ChannelType>> want{{Set::left}, {Set::right}};
    if (l != Layout::Binaural && l != Layout::Stereo) {
        want.push_back({Set::centre});
        want.push_back({Set::LFE});
        want.push_back({Set::leftSurround, Set::leftSurroundSide});
        want.push_back({Set::rightSurround, Set::rightSurroundSide});
    }
    if (l == Layout::L7_1 || l == Layout::L7_1_4 || l == Layout::L9_1_6) { want.push_back({Set::leftSurroundRear}); want.push_back({Set::rightSurroundRear}); }
    if (l == Layout::L9_1_6) { want.push_back({Set::wideLeft}); want.push_back({Set::wideRight}); }
    if (l == Layout::L5_1_4 || l == Layout::L7_1_4 || l == Layout::L9_1_6) { want.push_back({Set::topFrontLeft}); want.push_back({Set::topFrontRight}); }
    if (l == Layout::L9_1_6) { want.push_back({Set::topSideLeft}); want.push_back({Set::topSideRight}); }
    if (l == Layout::L5_1_4 || l == Layout::L7_1_4 || l == Layout::L9_1_6) { want.push_back({Set::topRearLeft}); want.push_back({Set::topRearRight}); }
    std::array<int, 16> r; r.fill(-1);
    for (size_t i = 0; i < want.size(); ++i)
        for (auto t : want[i]) if (r[i] < 0) r[i] = bus.getChannelIndexForType(t);
    return r;
}
void ComposerProcessor::timerCallback() {
    refresh(false);
    auto* p = params.getParameter("arm");
    const bool on = p->getValue() > 0.5f;
    const auto t = takeStatus();
    const bool waiting = t && t->phase == Take::Phase::Armed;
    if (on && !armSeen_ && !waiting) {
        if (const auto why = arm(); why.isNotEmpty()) { const ScopedLock sl(lock_); status_ = why; }
    }
    armSeen_ = on;
    // Off again once the take has begun or could not.
    if (on) if (const auto now = takeStatus(); !now || now->phase != Take::Phase::Armed) { p->setValueNotifyingHost(0); armSeen_ = false; }
}
ComposerProcessor::ComposerProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", Set::stereo()).withOutput("Output", Set::stereo())),
      params(*this, nullptr, "CuboidComposer", layout()) {
    layout_ = params.getRawParameterValue("layout");
    level_ = params.getRawParameterValue("level");
    input_ = params.getRawParameterValue("input");
    startTimerHz(10);
}
ComposerProcessor::~ComposerProcessor() { stopTimer(); take_.set(nullptr); monitor_.set(nullptr); bus_.set(nullptr); }

bool ComposerProcessor::isBusesLayoutSupported(const BusesLayout& l) const {
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    bool ok = false;
    for (auto& s : {Set::stereo(), Set::create5point1(), Set::create7point1(), Set::create5point1point4(), Set::create7point1point4(), Set::create9point1point6()}) ok = ok || out == s;
    return ok && (in == out || in == Set::stereo() || in.isDisabled());
}
void ComposerProcessor::updateMonitor(bool force) {
    if (rate_ <= 0) return;
    const auto want = Layout(roundToInt(layout_->load()));
    const auto bus = getChannelLayoutOfBus(false, 0);
    if (auto* m = monitor_.get(); m && !force && m->wanted == want && m->bus == bus) return;
    auto m = std::make_unique<Monitor>();
    m->wanted = m->layout = want;
    m->bus = bus;
    m->dest = route(want, bus);
    m->channels = channelCount(want);
    for (int i = 0; i < m->channels; ++i)
        if (m->dest[size_t(i)] < 0) { m->layout = Layout::Binaural; m->channels = 2; m->dest = route(Layout::Binaural, bus); break; }
    m->renderer = makeRenderer(m->layout);
    m->renderer->prepare(rate_, maxBlock_);
    monitor_.set(std::move(m));
}
void ComposerProcessor::refresh(bool aboutToRun) {
    const ScopedLock sl(lock_);
    const auto now = std::chrono::steady_clock::now();
    if (opened_ != session_) { bus_.set(nullptr); sources_.clear(); }
    if (!bus_.get() && now >= retry_) {
        std::string error;
        auto b = openBus(session_.toStdString(), &error);
        status_ = b ? String() : error.empty() ? String("Could not open the session") : String(error);
        if (!b) retry_ = now + std::chrono::seconds(2);
        opened_ = session_;
        bus_.set(std::move(b));
    }
    sources_.clear();
    if (auto* b = bus_.get())
        for (int i = 0; i < kBusSlots; ++i)
            if (b->isLive(i))
                if (auto info = b->source(i)) sources_.push_back({i, *info, mix_[info->instanceId], {}, 0});
    bool anySolo = false;
    for (auto& s : sources_) anySolo = anySolo || s.mix.solo;
    std::array<bool, kBusSlots> live{};
    for (auto& s : sources_) {
        auto& o = slots_[size_t(s.slot)];
        o.id.store(s.info.instanceId);
        o.bed.store(jlimit(-1, kMaxBedChannels - 1, s.info.bedChannel));
        o.gain.store(s.mix.mute || s.mix.levelDb <= -60 ? 0.0f : Decibels::decibelsToGain(s.mix.levelDb));
        o.heard.store(!anySolo || s.mix.solo);
        live[size_t(s.slot)] = true;
    }
    for (size_t i = 0; i < live.size(); ++i) slots_[i].live.store(live[i]);
    updateMonitor(false);
    // Normally the next callback ends the pass; this is for a host that makes none.
    if (!offlineEnded_.load()) endedTicks_ = 0;
    else if (++endedTicks_ > 10 && offlineEnded_.exchange(false))
        if (auto* t = take_.get(); t && t->started()) t->stop();
    updateTake(aboutToRun);
}
TakePlan ComposerProcessor::planTake() const {
    TakePlan p;
    int used = 0;
    for (auto& s : sources_) if (s.info.bedChannel >= 0) used |= 1 << s.info.bedChannel;
    // Round up to a standard bed: 2.0, 3.0, 7.1 or 7.1.2. Channels nobody feeds are silent.
    const int size = used == 0 ? 0 : used < 1 << 2 ? 2 : used < 1 << 3 ? 3 : used < 1 << 8 ? 8 : 10;
    for (int i = 0; i < size; ++i) p.bed.push_back(BedChannel(i));
    for (auto& s : sources_) {
        const bool bed = s.info.bedChannel >= 0;
        p.sources.push_back({s.slot, s.info.instanceId, String::fromUTF8(s.info.name.c_str()), bed ? s.info.bedChannel : size + p.objects, bed});
        if (!bed) ++p.objects;
    }
    return p;
}
static bool samePlan(const TakePlan& a, const TakePlan& b) {
    return a.bed == b.bed && std::equal(a.sources.begin(), a.sources.end(), b.sources.begin(), b.sources.end(),
        [](auto& x, auto& y) { return x.slot == y.slot && x.id == y.id && x.channel == y.channel && x.name == y.name; });
}
void ComposerProcessor::updateTake(bool aboutToRun) {
    auto* t = take_.get();
    if (!t || !t->busy() || !t->wantsAudio()) return;
    if (!t->started()) {
        // Until the transport runs the plan follows the session. Never swap in the middle of a bounce.
        if (isNonRealtime() && !aboutToRun) return;
        const auto plan = planTake();
        if ((samePlan(plan, t->plan()) && t->sampleRate() == rate_) || plan.sources.empty()) return;
        const auto opt = t->options();
        take_.set(nullptr); // closes the files before they are opened again
        if (rate_ == 48000 || rate_ == 96000) take_.set(std::make_unique<Take>(plan, opt, rate_));
        else status_ = "Export needs a 48 or 96 kHz project; the take was disarmed.";
        return;
    }
    for (auto& s : sources_) {
        bool in = false;
        for (auto& q : t->plan().sources) in = in || q.id == s.info.instanceId;
        if (!in) t->warn(String::fromUTF8(s.info.name.c_str()) + " appeared after the take began and is not in it. Export again to include it.");
        for (auto& q : t->plan().sources)
            if (q.id == s.info.instanceId && (q.bed ? q.channel : -1) != s.info.bedChannel) t->warn(q.name + " changed its assignment; the take keeps the one it began with.");
    }
}
String ComposerProcessor::arm() {
    refresh(true);
    const ScopedLock sl(lock_);
    if (auto* t = take_.get(); t && t->busy()) return "An export is already running.";
    if (rate_ != 48000 && rate_ != 96000) return "Export needs a 48 or 96 kHz project.";
    if (sources_.empty()) return "No sources. Add Cuboid Sender to your tracks, in this session.";
    if (export_.file == File()) return "Choose a file first.";
    // hasWriteAccess() asks the parent when a folder does not exist.
    if (!export_.file.getParentDirectory().isDirectory()) return "No such folder: " + export_.file.getParentDirectory().getFullPathName();
    if (!export_.file.getParentDirectory().hasWriteAccess()) return "Cannot write to " + export_.file.getParentDirectory().getFullPathName();
    if (const auto why = encodeProblem(export_, rate_); why.isNotEmpty()) return why;
    const auto plan = planTake();
    if (plan.objects > kMaxObjects) return "A master holds at most " + String(kMaxObjects) + " objects; there are " + String(plan.objects) + ".";
    const double room = Take::recordableSeconds(export_.file, plan.channels(), rate_);
    if (room < 10) return "The disk is full: room for " + String(jmax(0.0, room), 1) + " s of this session.";
    offlineEnded_.store(false);
    take_.set(nullptr);
    take_.set(std::make_unique<Take>(plan, export_, rate_));
    return {};
}
void ComposerProcessor::stopTake() { const ScopedLock sl(lock_); if (auto* t = take_.get()) { if (t->started()) t->stop(); else t->cancel(); } }
void ComposerProcessor::cancelTake() { const ScopedLock sl(lock_); if (auto* t = take_.get()) t->cancel(); }
std::optional<ComposerProcessor::TakeStatus> ComposerProcessor::takeStatus() const {
    const ScopedLock sl(lock_);
    auto* t = take_.get();
    if (!t) return {};
    return TakeStatus{t->phase(), t->progress(), t->seconds(), t->overrunFrames(), t->plan().channels(), t->plan().objects, t->error(), t->warnings(), t->masterWritten(), t->options(), t->encodingIndex()};
}
void ComposerProcessor::prepareToPlay(double rate, int maxBlock) {
    const ScopedLock sl(lock_);
    if (offlineEnded_.exchange(false)) endPass(bus_.get(), take_.get(), false);
    wasPlaying_ = false;
    rate_ = rate;
    maxBlock_ = jmax(1, maxBlock);
    audio_.setSize(kBusSlots, maxBlock_);
    bed_.setSize(kMaxBedChannels, maxBlock_);
    recBed_.setSize(kMaxBedChannels, maxBlock_);
    out_.setSize(kMaxOut, maxBlock_);
    in_.setSize(kMaxOut, maxBlock_);
    for (auto& h : heard_) h = {};
    updateMonitor(true);
    if (auto* t = take_.get(); t && t->started() && t->sampleRate() != rate) t->stop();
    refresh(true);
    for (size_t i = 0; i < heard_.size(); ++i) { heard_[i].gain = slots_[i].gain.load(); heard_[i].solo = slots_[i].heard.load() ? 1.0f : 0.0f; }
}
void ComposerProcessor::releaseResources() {
    // An offline bounce often ends this way rather than with a stopped transport.
    const ScopedLock sl(lock_);
    offlineEnded_.store(false);
    endPass(bus_.get(), take_.get(), false);
    wasPlaying_ = false;
}
void ComposerProcessor::setNonRealtime(bool offline) noexcept {
    const bool ended = isNonRealtime() && !offline;
    AudioProcessor::setNonRealtime(offline);
    if (ended) offlineEnded_.store(true); // possibly the audio thread, so only a note
}
void ComposerProcessor::gather(BusReader* bus, int n, int64 at, bool playing) noexcept {
    using namespace std::chrono;
    // Offline, a source may still be on its way. All slots share one deadline, and one that missed it is not
    // waited for again until it delivers. Before the start of the pass there is nothing to wait for.
    const bool inPass = playing && at >= playStart_, patient = inPass && isNonRealtime();
    const auto deadline = patient ? steady_clock::now() + seconds(2) : steady_clock::time_point{};
    for (size_t i = 0; i < size_t(kBusSlots); ++i) {
        got_[i] = false;
        auto& s = slots_[i];
        auto& h = heard_[i];
        if (!bus || !s.live.load()) { h.known = h.stalled = false; h.gain = s.gain.load(); continue; }
        auto* d = audio_.getWritePointer(int(i));
        microseconds wait{};
        if (patient && !h.stalled) wait = jmax(microseconds(0), duration_cast<microseconds>(deadline - steady_clock::now()));
        ObjectState a, b;
        const bool ok = bus->read(int(i), at, playing, d, n, a, b, wait) == BusRead::Ok;
        if (ok) { begin_[i] = a; end_[i] = h.last = b; h.known = true; }
        else { FloatVectorOperations::clear(d, n); begin_[i] = end_[i] = h.last; }
        h.stalled = !ok && inPass;
        got_[i] = ok;
        const float g = s.gain.load();
        applyRamp(d, n, h.gain, g);
        h.gain = g;
        const auto range = FloatVectorOperations::findMinAndMax(d, n);
        peak_[i] = jmax(-range.getStart(), range.getEnd());
        s.peak.store(jmax(s.peak.load(std::memory_order_relaxed) * jmax(0.0f, 1.0f - float(n) / 6000.0f), peak_[i]), std::memory_order_relaxed);
        if (h.known) { s.x.store(float(h.last.pos.x)); s.y.store(float(h.last.pos.y)); s.z.store(float(h.last.pos.z)); s.size.store(float(h.last.size)); }
    }
}
void ComposerProcessor::record(Take& take, int n, int64 at) noexcept {
    if (!take.started()) takeOrigin_ = at;
    recBed_.clear();
    const auto& plan = take.plan();
    const int beds = int(plan.bed.size());
    for (int c = 0; c < beds; ++c) takeAudio_[size_t(c)] = recBed_.getReadPointer(int(plan.bed[size_t(c)]));
    for (size_t k = 0; k < plan.sources.size(); ++k) {
        const auto& src = plan.sources[k];
        const auto i = size_t(src.slot);
        const bool same = slots_[i].live.load() && slots_[i].id.load() == src.id;
        if (!same || !got_[i]) take.noteMissing(k, n);
        if (!same) FloatVectorOperations::clear(audio_.getWritePointer(src.slot), n);
        else take.notePeak(k, peak_[i]);
        if (src.bed) recBed_.addFrom(src.channel, 0, audio_, src.slot, 0, n);
        else {
            takeAudio_[size_t(src.channel)] = audio_.getReadPointer(src.slot);
            motion_[size_t(src.channel - beds)] = same ? Take::Motion{begin_[i], end_[i]} : Take::Motion{heard_[i].last, heard_[i].last};
        }
    }
    take.push(at, n, takeAudio_.data(), motion_.data(), isNonRealtime());
}
int ComposerProcessor::takeStep(const Take& take, int n, int64 at) const noexcept {
    // read() reports motion at the ends of a block only. A fine grid from the start of the take keeps the
    // senders' own block edges, where they reach a corner, even if they run with another block size.
    const auto rel = take.started() ? at - takeOrigin_ : 0;
    return jmin(n, int(kTakeGrid - ((rel % kTakeGrid) + kTakeGrid) % kTakeGrid));
}
void ComposerProcessor::endPass(BusReader* bus, Take* take, bool jumped) noexcept {
    if (!take || !take->started() || !take->wantsAudio()) return;
    // With lookahead the last stretch of the pass is on the bus but was not read yet.
    for (int n; readNext_ < expected_ && take->wantsAudio(); readNext_ += n) {
        n = takeStep(*take, int(jmin<int64>(maxBlock_, expected_ - readNext_)), readNext_);
        gather(bus, n, readNext_, true);
        record(*take, n, readNext_);
    }
    take->stop(jumped);
}
void ComposerProcessor::render(Monitor& mon, bool haveBus, int n) noexcept {
    bed_.clear();
    for (size_t i = 0; i < size_t(kBusSlots); ++i) {
        // An object keeps its index, the slot, because the renderer smooths per index.
        auto& o = objects_[i];
        o.audio = nullptr;
        auto& h = heard_[i];
        // Solo only changes what is heard, so it is applied after the take has its audio.
        const float solo = slots_[i].heard.load() ? 1.0f : 0.0f;
        const float from = std::exchange(h.solo, solo);
        if (!haveBus || !h.known) continue;
        const int bed = slots_[i].bed.load();
        if (bed >= 0) bed_.addFromWithRamp(bed, 0, audio_.getReadPointer(int(i)), n, from, solo);
        else {
            o = {audio_.getReadPointer(int(i)), begin_[i], end_[i]};
            if (from == 0) o.begin.gainDb = -100;
            if (solo == 0) o.end.gainDb = -100;
        }
    }
    BlockInput in;
    for (int c = 0; c < kMaxBedChannels; ++c) in.bed[c] = bed_.getReadPointer(c);
    in.objects = objects_;
    mon.renderer->process(in, out_.getArrayOfWritePointers(), n);
}
void ComposerProcessor::processBlock(AudioBuffer<float>& buf, MidiBuffer&) {
    ScopedNoDenormals nd;
    const int total = buf.getNumSamples();
    if (maxBlock_ == 0) { buf.clear(); return; }
    auto t = transportOf(getPlayHead(), getSampleRate());
    const float level = level_->load() <= -60 ? 0.0f : Decibels::decibelsToGain(level_->load());
    const float input = input_->load() > 0.5f ? 1.0f : 0.0f;
    const int ins = jmin(getMainBusNumInputChannels(), buf.getNumChannels(), kMaxOut), outs = jmin(getMainBusNumOutputChannels(), buf.getNumChannels());
    const int ahead = lookahead_.load();
    RtSwap<BusReader>::Use bus(bus_);
    RtSwap<Monitor>::Use mon(monitor_);
    RtSwap<Take>::Use take(take_);

    const bool goesOn = wasPlaying_ && t.playing && std::abs(t.sample - expected_) <= kPositionJitter;
    if (goesOn) t.sample = expected_;
    else {
        if (wasPlaying_) endPass(bus.get(), take.get(), t.playing);
        if (t.playing) playStart_ = t.sample;
    }
    if (offlineEnded_.exchange(false)) endPass(bus.get(), take.get(), false);
    wasPlaying_ = t.playing;
    expected_ = t.sample + total;

    for (int at = 0, n = 0; at < total; at += n) {
        n = jmin(maxBlock_, total - at);
        const int64 pos = t.sample + at - (t.playing ? ahead : 0);
        const bool taking = take && take->wantsAudio() && t.playing && pos >= playStart_;
        if (taking) n = takeStep(*take.get(), n, pos);
        else if (t.playing && pos < playStart_) n = int(jmin<int64>(n, playStart_ - pos));
        for (int c = 0; c < ins; ++c) in_.copyFrom(c, 0, buf, c, at, n);
        gather(bus.get(), n, pos, t.playing);
        if (taking) record(*take.get(), n, pos);
        readNext_ = pos + n;
        if (mon) render(*mon.get(), bool(bus), n);
        for (int c = 0; c < buf.getNumChannels(); ++c) buf.clear(c, at, n);
        if (mon)
            for (int c = 0; c < mon->channels; ++c)
                if (const int d = mon->dest[size_t(c)]; d >= 0 && d < outs) buf.copyFrom(d, at, out_, c, 0, n);
        if (input > 0 || lastInput_ > 0)
            for (int c = 0; c < jmin(ins, outs); ++c) buf.addFromWithRamp(c, at, in_.getReadPointer(c), n, lastInput_, input);
        for (int c = 0; c < outs; ++c) applyRamp(buf.getWritePointer(c, at), n, lastLevel_, level);
        lastInput_ = input;
        lastLevel_ = level;
    }
}
String ComposerProcessor::session() const { const ScopedLock sl(lock_); return session_; }
String ComposerProcessor::status() const { const ScopedLock sl(lock_); return status_; }
void ComposerProcessor::setSession(const String& s) {
    { const ScopedLock sl(lock_); session_ = s.trim().isEmpty() ? String("default") : s.trim(); retry_ = {}; }
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
std::vector<SourceView> ComposerProcessor::sources() {
    const ScopedLock sl(lock_);
    auto v = sources_;
    for (auto& s : v) {
        auto& o = slots_[size_t(s.slot)];
        s.state.pos = {o.x.load(), o.y.load(), o.z.load()};
        s.state.size = o.size.load();
        s.peak = o.peak.load();
    }
    return v;
}
void ComposerProcessor::setMix(uint64_t id, SourceMix m) {
    { const ScopedLock sl(lock_); mix_[id] = m; }
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
ExportOptions ComposerProcessor::exportOptions() const { const ScopedLock sl(lock_); return export_; }
void ComposerProcessor::setExportOptions(const ExportOptions& o) {
    { const ScopedLock sl(lock_); export_ = o; }
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
void ComposerProcessor::setLookahead(int samples) {
    { const ScopedLock sl(lock_); if (auto* t = take_.get(); t && t->busy() && t->started() && t->wantsAudio()) return; }
    lookahead_.store(jlimit(0, 8192, samples));
    setLatencySamples(lookahead_.load());
}
double ComposerProcessor::recordableSeconds() const {
    const ScopedLock sl(lock_);
    return export_.file == File() || rate_ <= 0 || sources_.empty() ? -1 : Take::recordableSeconds(export_.file, planTake().channels(), rate_, Take::kKeepFree, deeBytesPerSecond(deeOptions(export_)));
}
Layout ComposerProcessor::activeLayout() const { const ScopedLock sl(lock_); return monitor_.get() ? monitor_.get()->layout : Layout::Binaural; }
bool ComposerProcessor::layoutFellBack() const { const ScopedLock sl(lock_); return monitor_.get() && monitor_.get()->layout != monitor_.get()->wanted; }

static void writeEncoding(ValueTree& e, const ExportOptions& o) {
    const auto& d = o.dee;
    StringArray formats;
    for (size_t i = 0; i < o.formats.size(); ++i) {
        const String id(deeInfo(DeeFormat(i)).id);
        if (o.formats[i]) formats.add(id);
        if (o.rates[i]) e.setProperty("rate-" + id, o.rates[i], nullptr);
    }
    e.setProperty("formats", formats.joinIntoString(","), nullptr);
    e.setProperty("measure", o.measure, nullptr);
    e.setProperty("music", d.music, nullptr);
    e.setProperty("drc", String(d.drc), nullptr);
    e.setProperty("dialnorm", d.dialnorm, nullptr);
    e.setProperty("warp", String(d.warpMode), nullptr);
    e.setProperty("delay", d.delayMs, nullptr);
    e.setProperty("cutdelay", d.cutCodecDelay, nullptr);
    e.setProperty("phaseshift", d.phaseShift, nullptr);
    e.setProperty("objectsasis", d.objectsAsIs, nullptr);
    e.setProperty("elements", d.elements, nullptr);
    e.setProperty("legacy", d.legacyAuthoring, nullptr);
    e.setProperty("audioasis", d.audioAsIs, nullptr);
    if (d.noiseShaping) e.setProperty("shaping", *d.noiseShaping, nullptr);
    e.setProperty("keeplog", d.keepLog, nullptr);
    e.setProperty("imsmusic", d.imsMusic, nullptr);
}
static void readEncoding(const ValueTree& e, ExportOptions& o) {
    o.formats = {};
    o.rates = {};
    o.dee = {};
    auto& d = o.dee;
    if (e.hasProperty("formats")) {
        const auto ids = StringArray::fromTokens(e.getProperty("formats").toString(), ",", {});
        for (size_t i = 0; i < o.formats.size(); ++i) {
            const auto& info = deeInfo(DeeFormat(i));
            o.formats[i] = ids.contains(info.id);
            const int rate = e.getProperty("rate-" + String(info.id), 0);
            if (std::find(info.rates.begin(), info.rates.end(), rate) != info.rates.end()) o.rates[i] = rate;
        }
    } else { // saved when there was only streaming DD+
        o.formats[size_t(DeeFormat::DdpStreaming)] = e.getProperty("encode", false);
        o.rates[size_t(DeeFormat::DdpStreaming)] = e.getProperty("rate", 768);
    }
    o.measure = e.getProperty("measure", false);
    d.music = e.getProperty("music", true);
    d.drc = e.getProperty("drc", "none").toString().toStdString();
    d.dialnorm = jlimit(-31, 0, int(e.getProperty("dialnorm", 0)));
    d.warpMode = e.getProperty("warp").toString().toStdString();
    d.delayMs = jlimit(-60000.0, 60000.0, double(e.getProperty("delay", 0.0)));
    d.cutCodecDelay = e.getProperty("cutdelay", true);
    d.phaseShift = e.getProperty("phaseshift", true);
    d.objectsAsIs = e.getProperty("objectsasis", true);
    d.elements = e.getProperty("elements", 16);
    d.legacyAuthoring = e.getProperty("legacy", false);
    d.audioAsIs = e.getProperty("audioasis", true);
    if (e.hasProperty("shaping")) d.noiseShaping = bool(e.getProperty("shaping"));
    d.keepLog = e.getProperty("keeplog", false);
    d.imsMusic = e.getProperty("imsmusic", false);
}
void ComposerProcessor::getStateInformation(MemoryBlock& out) {
    auto s = params.copyState();
    {
        const ScopedLock sl(lock_);
        s.setProperty("session", session_, nullptr);
        s.setProperty("lookahead", lookahead_.load(), nullptr);
        ValueTree e("export"), m("mix");
        e.setProperty("file", export_.file.getFullPathName(), nullptr);
        e.setProperty("adm", export_.adm, nullptr);
        writeEncoding(e, export_);
        for (auto& [id, x] : mix_) {
            if (!x.mute && !x.solo && x.levelDb == 0) continue;
            ValueTree c("source");
            c.setProperty("id", int64(id), nullptr);
            c.setProperty("mute", x.mute, nullptr);
            c.setProperty("solo", x.solo, nullptr);
            c.setProperty("level", x.levelDb, nullptr);
            m.appendChild(c, nullptr);
        }
        for (auto* n : {"export", "mix"}) s.removeChild(s.getChildWithName(n), nullptr);
        s.appendChild(e, nullptr);
        s.appendChild(m, nullptr);
    }
    if (auto xml = s.createXml()) copyXmlToBinary(*xml, out);
}
void ComposerProcessor::setStateInformation(const void* data, int size) {
    auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName(params.state.getType())) return;
    auto s = ValueTree::fromXml(*xml);
    params.replaceState(s);
    params.getParameter("arm")->setValueNotifyingHost(0);
    setLookahead(s.getProperty("lookahead", 0));
    {
        const ScopedLock sl(lock_);
        session_ = s.getProperty("session", "default").toString();
        retry_ = {};
        if (auto e = s.getChildWithName("export"); e.isValid()) {
            const auto path = e.getProperty("file").toString();
            export_.file = File::isAbsolutePath(path) ? File(path) : File();
            export_.adm = e.getProperty("adm", true);
            readEncoding(e, export_);
        }
        mix_.clear();
        for (auto c : s.getChildWithName("mix"))
            mix_[uint64_t(int64(c.getProperty("id")))] = {bool(c.getProperty("mute")), bool(c.getProperty("solo")), float(c.getProperty("level"))};
    }
    refresh();
}
AudioProcessorEditor* ComposerProcessor::createEditor() { return new ComposerEditor(*this); }
}
