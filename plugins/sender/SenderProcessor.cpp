#include "SenderProcessor.h"
#include "SenderEditor.h"
#include "SenderVst3.h"
namespace cuboid {
using namespace juce;
static AudioProcessorValueTreeState::ParameterLayout layout() {
    AudioProcessorValueTreeState::ParameterLayout l;
    auto num = [&](const char* id, const char* name, float lo, float hi, float def, int decimals, const char* unit = "") {
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, NormalisableRange<float>(lo, hi), def,
            AudioParameterFloatAttributes().withLabel(unit).withStringFromValueFunction([decimals](float v, int) { return plainNumber(v, decimals); })));
    };
    num("x", "X", -1, 1, 0, 3);
    num("y", "Y", -1, 1, 1, 3);
    num("z", "Z", 0, 1, 0, 3);
    num("size", "Size", 0, 1, 0, 3);
    num("gain", "Gain", -60, 12, 0, 1, "dB");
    num("width", "Stereo Width", 0, 1, 1, 3);
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"snap", 1}, "Snap", false));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"binaural", 1}, "Binaural Mode", StringArray{"Not set", "Off", "Near", "Mid", "Far"}, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"assign", 1}, "Assignment", assignNames(), 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"output", 1}, "Track Output", StringArray{"Mute", "Pass through"}, 0));
    return l;
}
StereoPair spread(Vec3 c, double w) noexcept {
    auto place = [&](double x) {
        for (double wall : {-1.0, 0.0, 1.0}) if (std::abs(x - wall) < 1e-6) x = wall; // float rounding must not miss a wall
        return clampToRoom({x, c.y, c.z});
    };
    return {place(c.x - w), place(c.x + w)};
}
/// Low bit is free: it tells the right half of a stereo sender from the left.
static uint64_t newId() { return uint64_t(Random::getSystemRandom().nextInt64()) & ~uint64_t(1) & 0x7fffffffffffffffull; }

SenderProcessor::SenderProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo()).withOutput("Output", AudioChannelSet::stereo())),
      params(*this, nullptr, "CuboidSender", layout()), id_(newId()) {
    colour_ = kPalette[size_t(id_ >> 1) % kPalette.size()];
    auto p = [&](const char* id) { return params.getRawParameterValue(id); };
    x_ = p("x"); y_ = p("y"); z_ = p("z"); size_ = p("size"); gain_ = p("gain"); width_ = p("width");
    snap_ = p("snap"); binaural_ = p("binaural"); assign_ = p("assign"); output_ = p("output");
    vst3_ = recordHostAutomation(*this, automation_);
    startTimerHz(10);
}
SenderProcessor::~SenderProcessor() { stopTimer(); link_.set(nullptr); }

bool SenderProcessor::isBusesLayoutSupported(const BusesLayout& l) const {
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    const auto mono = AudioChannelSet::mono(), st = AudioChannelSet::stereo();
    return (in == mono || in == st) && (out == in || (in == mono && out == st));
}
static double tidy(double v) { return std::round(v * 1e6) / 1e6; } // 0.6f would otherwise reach the file as 0.6000000238
static double tidyGain(double db) { return std::round(db * 1e4) / 1e4; } // 0 dB comes back from the host a millionth off
ObjectState SenderProcessor::currentState() const noexcept {
    ObjectState s;
    s.pos = clampToRoom({tidy(x_->load()), tidy(y_->load()), tidy(z_->load())});
    s.size = tidy(size_->load());
    s.snap = snap_->load() > 0.5f;
    s.binaural = BinauralMode(roundToInt(binaural_->load()));
    return s;
}
std::array<SourceInfo, 2> SenderProcessor::wanted(int& count) const {
    const int bed = roundToInt(assign_->load()) - 1;
    // Stereo feeds both halves of a bed pair; C and LFE take one summed source.
    const bool single = bed == int(BedChannel::C) || bed == int(BedChannel::LFE);
    count = stereo() && !single ? 2 : 1;
    const auto base = name();
    std::array<SourceInfo, 2> r;
    for (int i = 0; i < 2; ++i) {
        r[size_t(i)].name = (count == 2 ? base + (i ? " R" : " L") : base).toStdString();
        r[size_t(i)].instanceId = id_ | uint64_t(i);
        r[size_t(i)].colour = colour();
        r[size_t(i)].bedChannel = bed < 0 ? -1 : count == 2 ? (bed & ~1) + i : bed;
    }
    return r;
}
void SenderProcessor::refresh() {
    const ScopedLock sl(lock_);
    int count = 0;
    auto want = wanted(count);
    auto* link = link_.get();
    if (link && joined_ == session_ && int(link->writers.size()) == count) {
        for (size_t i = 0; i < size_t(count); ++i) {
            const auto &a = want[i], &b = sent_[i];
            if (a.name != b.name || a.instanceId != b.instanceId || a.bedChannel != b.bedChannel || a.colour != b.colour)
                link->writers[i]->setInfo(a);
        }
        sent_ = want;
        return;
    }
    if (!link && std::chrono::steady_clock::now() < retry_) return;
    link_.set(nullptr); // release our slots first: a full bus must still allow a change of assignment
    auto next = std::make_unique<Link>();
    std::string error;
    for (int i = 0; i < count; ++i) {
        auto w = joinBus(session_.toStdString(), want[size_t(i)], &error);
        if (!w) {
            status_ = error.empty() ? String("Could not join the session") : String(error);
            retry_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            return;
        }
        next->writers.push_back(std::move(w));
    }
    status_ = {};
    joined_ = session_;
    sent_ = want;
    link_.set(std::move(next));
}
void SenderProcessor::prepareToPlay(double, int maxBlock) {
    scratch_.setSize(2, jmax(1, maxBlock));
    fresh_ = true;
    lastPass_ = output_->load() > 0.5f ? 1.0f : 0.0f;
    refresh();
}
SenderProcessor::Moment SenderProcessor::momentAt(int s, int n, const Moment& a, const Moment& b) const noexcept {
    using A = HostAutomation;
    Moment m = b;
    auto at = [&](A::Lane l, double from, double to) { const double v = automation_.at(l, s, n, from, to); return automation_.inside(l) ? tidy(v) : v; };
    m.state.pos = clampToRoom({at(A::X, a.state.pos.x, b.state.pos.x), at(A::Y, a.state.pos.y, b.state.pos.y), at(A::Z, a.state.pos.z, b.state.pos.z)});
    m.state.size = jlimit(0.0, 1.0, at(A::Size, a.state.size, b.state.size));
    m.state.snap = automation_.on(A::Snap, s, a.state.snap, b.state.snap);
    m.gainDb = tidyGain(at(A::Gain, a.gainDb, b.gainDb));
    m.width = at(A::Width, a.width, b.width);
    return m;
}
/// Straight in dB, as the parameter and the masters are. -60 dB is silence.
static void dbRamp(float* d, int n, double from, double to) noexcept {
    auto linear = [](double db) { return db <= -60 ? 0.0f : Decibels::decibelsToGain(float(db)); };
    if (from == to) { applyRamp(d, n, linear(to), linear(to)); return; }
    double g = std::pow(10.0, from / 20); const double step = std::pow(10.0, (to - from) / 20 / n);
    for (int i = 0; i < n; ++i) d[i] *= float(g *= step);
    if (to <= -60) d[n - 1] = 0;
}
void SenderProcessor::publish(Link& link, const AudioBuffer<float>& in, int start, int n, Transport t, const Moment& a, const Moment& b) noexcept {
    const auto ramp = [&](float* d) { dbRamp(d, n, a.gainDb, b.gainDb); };
    const int inputs = getMainBusNumInputChannels();
    auto begin = a.state; begin.snap = b.state.snap; begin.binaural = b.state.binaural; // switches count from the start
    // Gain is applied to the audio, so masters carry unity gain and automation stays sample smooth.
    if (link.writers.size() == 2 && inputs > 1) {
        const auto p0 = spread(a.state.pos, a.width), p1 = spread(b.state.pos, b.width);
        for (int c = 0; c < 2; ++c) {
            auto* d = scratch_.getWritePointer(c);
            FloatVectorOperations::copy(d, in.getReadPointer(c, start), n);
            ramp(d);
            auto s0 = begin, s1 = b.state;
            s0.pos = c ? p0.right : p0.left;
            s1.pos = c ? p1.right : p1.left;
            link.writers[size_t(c)]->publish(t.sample, t.playing, d, n, s0, s1);
        }
    } else if (!link.writers.empty()) {
        auto* d = scratch_.getWritePointer(0);
        FloatVectorOperations::copy(d, in.getReadPointer(0, start), n);
        if (inputs > 1) {
            FloatVectorOperations::add(d, in.getReadPointer(1, start), n);
            FloatVectorOperations::multiply(d, 0.5f, n);
        }
        ramp(d);
        link.writers[0]->publish(t.sample, t.playing, d, n, begin, b.state);
    }
}
void SenderProcessor::processBlock(AudioBuffer<float>& buf, MidiBuffer&) {
    ScopedNoDenormals nd;
    const int n = buf.getNumSamples(), chunk = scratch_.getNumSamples();
    if (n == 0 || chunk == 0) return;
    auto t = transportOf(getPlayHead(), getSampleRate());
    // After a jump the source is simply somewhere else; it did not travel there.
    if (t.playing != wasPlaying_ || (t.playing && std::abs(t.sample - expected_) > kPositionJitter)) fresh_ = true;
    else if (t.playing) t.sample = expected_;
    const Moment now{currentState(), tidyGain(gain_->load()), width_->load()};
    if (fresh_) { // where the points begin, if there are any
        using A = HostAutomation;
        last_ = now;
        auto first = [this](A::Lane l, double& v) { if (automation_.inside(l)) v = tidy(automation_.first(l)); };
        first(A::X, last_.state.pos.x); first(A::Y, last_.state.pos.y); first(A::Z, last_.state.pos.z);
        first(A::Size, last_.state.size); first(A::Gain, last_.gainDb); first(A::Width, last_.width);
        if (automation_.inside(A::Snap)) last_.state.snap = automation_.first(A::Snap) > 0.5;
    }
    {
        RtSwap<Link>::Use link(link_);
        const int cuts = automation_.cuts(n, cuts_);
        auto a = momentAt(0, n, last_, now);
        for (int i = 0, at = 0, sent = 0; link && i < cuts; ++i) {
            const int end = cuts_[size_t(i)];
            const auto b = momentAt(end, n, last_, now);
            if (i + 1 < cuts) { // leave out points on a straight line, and do not flood the bus
                const int next = cuts_[size_t(i) + 1];
                const auto c = momentAt(next, n, last_, now); const double f = double(end - at) / double(next - at);
                const auto s = lerpState(a.state, c.state, f);
                const bool straight = std::abs(s.pos.x - b.state.pos.x) < 2e-6 && std::abs(s.pos.y - b.state.pos.y) < 2e-6 && std::abs(s.pos.z - b.state.pos.z) < 2e-6
                    && std::abs(s.size - b.state.size) < 2e-6 && std::abs(lerp(a.gainDb, c.gainDb, f) - b.gainDb) < 1e-3
                    && std::abs(lerp(a.width, c.width, f) - b.width) < 2e-6 && a.state.snap == b.state.snap && b.state.snap == c.state.snap;
                if (straight || sent >= 48) continue;
            }
            const int whole = end - at; const auto from = a;
            for (int done = 0; done < whole; done += chunk) {
                const int m = jmin(chunk, whole - done);
                const double f0 = double(done) / whole, f1 = double(done + m) / whole;
                publish(*link.get(), buf, at + done, m, {t.sample + at + done, t.playing},
                    {lerpState(from.state, b.state, f0), lerp(from.gainDb, b.gainDb, f0), lerp(from.width, b.width, f0)},
                    {lerpState(from.state, b.state, f1), lerp(from.gainDb, b.gainDb, f1), lerp(from.width, b.width, f1)});
            }
            a = b; at = end; ++sent;
        }
        fresh_ = false;
        last_ = momentAt(n, n, last_, now);
        automation_.clear();
    }
    wasPlaying_ = t.playing;
    expected_ = t.sample + n;

    if (getMainBusNumInputChannels() == 1 && getMainBusNumOutputChannels() > 1) buf.copyFrom(1, 0, buf, 0, 0, n);
    const float pass = output_->load() > 0.5f ? 1.0f : 0.0f;
    if (pass == 0 && lastPass_ == 0) buf.clear();
    else if (pass != lastPass_) for (int c = 0; c < buf.getNumChannels(); ++c) buf.applyGainRamp(c, 0, n, lastPass_, pass);
    lastPass_ = pass;
}
String SenderProcessor::session() const { const ScopedLock sl(lock_); return session_; }
String SenderProcessor::name() const {
    const ScopedLock sl(lock_);
    return name_.isNotEmpty() ? name_ : trackName_.isNotEmpty() ? trackName_ : "Source " + String::toHexString(int64(id_ >> 1)).substring(0, 3).toUpperCase();
}
uint32 SenderProcessor::colour() const { const ScopedLock sl(lock_); return !customColour_ && trackColour_ ? trackColour_ : colour_; }
String SenderProcessor::status() const { const ScopedLock sl(lock_); return status_; }
int SenderProcessor::slotCount() const { const ScopedLock sl(lock_); return link_.get() ? int(link_.get()->writers.size()) : 0; }
void SenderProcessor::setSession(const String& s) {
    { const ScopedLock sl(lock_); session_ = s.trim().isEmpty() ? String("default") : s.trim(); retry_ = {}; }
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
void SenderProcessor::setName(const String& s) {
    { const ScopedLock sl(lock_); name_ = s.trim(); }
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
void SenderProcessor::setColour(uint32 c) {
    { const ScopedLock sl(lock_); colour_ = c; customColour_ = true; }
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
void SenderProcessor::setMono(bool m) {
    mono_.store(m);
    refresh(); updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}
void SenderProcessor::updateTrackProperties(const TrackProperties& p) {
    const ScopedLock sl(lock_);
    if (p.name) trackName_ = *p.name;
    if (p.colourARGB) trackColour_ = *p.colourARGB | 0xff000000u;
}
void SenderProcessor::getStateInformation(MemoryBlock& out) {
    auto s = params.copyState();
    {
        const ScopedLock sl(lock_);
        s.setProperty("session", session_, nullptr);
        s.setProperty("name", name_, nullptr);
        s.setProperty("colour", customColour_ ? int64(colour_) : int64(0), nullptr);
        s.setProperty("mono", mono(), nullptr);
        s.setProperty("id", int64(id_), nullptr);
    }
    if (auto xml = s.createXml()) copyXmlToBinary(*xml, out);
}
void SenderProcessor::setStateInformation(const void* data, int size) {
    auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName(params.state.getType())) return;
    auto s = ValueTree::fromXml(*xml);
    params.replaceState(s);
    const auto id = uint64_t(int64(s.getProperty("id", int64(0))));
    {
        const ScopedLock sl(lock_);
        session_ = s.getProperty("session", "default").toString();
        name_ = s.getProperty("name").toString();
        mono_.store(s.getProperty("mono", false));
        if (const auto c = int64(s.getProperty("colour", int64(0)))) { colour_ = uint32(c); customColour_ = true; }
        else customColour_ = false;
        // Keep the identity across reloads, but not when the host duplicated a track that is still here.
        bool taken = id == 0;
        if (!taken && id != id_)
            if (auto bus = openBus(session_.toStdString()))
                for (int i = 0; i < kBusSlots && !taken; ++i)
                    if (bus->isLive(i))
                        if (auto info = bus->source(i)) taken = (info->instanceId | 1) == (id | 1);
        if (!taken) id_ = id;
        retry_ = {};
    }
    refresh();
}
AudioProcessorEditor* SenderProcessor::createEditor() { return new SenderEditor(*this); }
}
