// Both plugins in one process, driven like a host would. No window server or audio device needed.
// usage: cuboid_plugin_test <work dir> [--dee]
#include "../composer/ComposerEditor.h"
#include "../sender/SenderEditor.h"
#include <iostream>
#include <set>
#include <thread>
using namespace cuboid;
using namespace juce;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; std::cout << "  FAIL line " << __LINE__ << ": " #x "\n"; } } while (0)

static void setEnv(const char* name, const String& value) {
#if JUCE_WINDOWS
    _wputenv_s(String(name).toWideCharPointer(), value.toWideCharPointer());
#else
    if (value.isEmpty()) ::unsetenv(name); else ::setenv(name, value.toRawUTF8(), 1);
#endif
}

struct Head : AudioPlayHead {
    int64 pos = 0; bool playing = false;
    Optional<PositionInfo> getPosition() const override { PositionInfo p; p.setTimeInSamples(pos); p.setIsPlaying(playing); return p; }
};
static constexpr int kBlock = 512; static constexpr double kRate = 48000;
static const String session = "test-" + String::toHexString(Random::getSystemRandom().nextInt());
static void set(AudioProcessor& p, AudioProcessorValueTreeState& s, const char* id, double v) { ignoreUnused(p); auto* q = s.getParameter(id); q->setValueNotifyingHost(q->convertTo0to1(float(v))); }

struct Src {
    SenderProcessor p; AudioBuffer<float> buf; float level;
    Src(Head& h, const char* name, int ch, float lv) : buf(ch, kBlock), level(lv) {
        AudioProcessor::BusesLayout l;
        l.inputBuses.add(AudioChannelSet::canonicalChannelSet(ch)); l.outputBuses = l.inputBuses;
        CHECK(p.setBusesLayout(l));
        p.setPlayHead(&h); p.setSession(session); p.setName(name);
        p.setRateAndBufferSizeDetails(kRate, kBlock); p.prepareToPlay(kRate, kBlock);
    }
    void at(Vec3 v) { set(p, p.params, "x", v.x); set(p, p.params, "y", v.y); set(p, p.params, "z", v.z); }
    void run(int n = kBlock) {
        AudioBuffer<float> b(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        for (int c = 0; c < b.getNumChannels(); ++c) for (int i = 0; i < n; ++i) b.setSample(c, i, level * (c ? -1.0f : 1.0f));
        MidiBuffer m; p.processBlock(b, m);
    }
};
struct Comp {
    ComposerProcessor p; AudioBuffer<float> buf;
    explicit Comp(Head& h, AudioChannelSet set = AudioChannelSet::stereo()) : buf(set.size(), kBlock) {
        AudioProcessor::BusesLayout l; l.inputBuses.add(set); l.outputBuses.add(set);
        CHECK(p.setBusesLayout(l));
        p.setPlayHead(&h); p.setSession(session);
        p.setRateAndBufferSizeDetails(kRate, kBlock); p.prepareToPlay(kRate, kBlock);
    }
    float run(int n = kBlock) {
        AudioBuffer<float> b(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        b.clear(); MidiBuffer m; p.processBlock(b, m); return b.getMagnitude(0, n);
    }
    bool waitDone(int ms = 20000) { for (int i = 0; i < ms / 5; ++i) { auto t = p.takeStatus(); if (t && t->phase >= Take::Phase::Done) return true; Thread::sleep(5); } return false; }
    void offline(bool on) { p.releaseResources(); p.setNonRealtime(on); p.prepareToPlay(kRate, kBlock); }
};
static const Vec3 corners[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}, {-1, 1, 1}, {1, 1, 1}, {1, -1, 1}, {-1, -1, 1}};
static Vec3 mix(Vec3 a, Vec3 b, double f) { return {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f}; }

/// The ADM writer smooths every arrival over 250 samples as Dolby does. The position itself must be exact.
static bool reaches(const ObjectTrack& t, int64 at, Vec3 v) {
    for (int64 d : {0, 1, -1, 251}) if (stateAt(t, at + d).pos == v) return true;
    const auto p = stateAt(t, at).pos; std::cout << "  at " << at << ": " << p.x << " " << p.y << " " << p.z << "\n"; return false;
}
static void keyframes() {
    std::cout << "keyframes\n";
    auto st = [](double x, double y = 0.5) { ObjectState s; s.pos = {x, y, 0}; return s; };
    { KeyframeBuilder k; for (int i = 0; i < 1000; ++i) k.add(i * 64, 64, st(0.3), st(0.3)); CHECK(k.finish(64000).size() == 1); }
    { // still, one long straight move that ends on a wall, still
        KeyframeBuilder k; auto x = [](int i) { return i < 100 ? 0.0 : i >= 300 ? 1.0 : (i - 100) / 200.0; };
        for (int i = 0; i < 500; ++i) k.add(i * 64, 64, st(x(i)), st(x(i + 1)));
        const auto keys = k.finish(500 * 64);
        CHECK(keys.size() <= 4); CHECK(keys.back().state.pos.x == 1.0);
        CHECK(keys.back().sample + keys.back().ramp == 300 * 64);
    }
    { // brushing a wall for one block must keep the exact wall
        KeyframeBuilder k; double x[] = {0.9990, 0.9995, 1.0, 0.9995, 0.9990};
        for (int i = 0; i < 4; ++i) k.add(i * 64, 64, st(x[i]), st(x[i + 1]));
        ObjectTrack t{"", k.finish(256)}; CHECK(stateAt(t, 128).pos.x == 1.0);
    }
    { // curved motion stays within tolerance
        KeyframeBuilder k; auto f = [&](int i) { return st(0.9 * std::sin(i * 0.01), 0.9 * std::cos(i * 0.013)); };
        for (int i = 0; i < 2000; ++i) k.add(i * 64, 64, f(i), f(i + 1));
        ObjectTrack t{"", k.finish(2000 * 64)}; double worst = 0;
        for (int i = 0; i < 2000; ++i) { auto a = stateAt(t, i * 64).pos, b = f(i).pos; worst = jmax(worst, std::abs(a.x - b.x), std::abs(a.y - b.y)); }
        std::cout << "  curve: 2000 blocks -> " << t.keys.size() << " keys, worst error " << worst << "\n";
        CHECK(worst <= 0.0021); CHECK(t.keys.size() < 500);
    }
    { // jumps and switches keep samples ascending
        KeyframeBuilder k; auto b = st(-1); b.snap = true;
        k.add(0, 64, st(0), st(0.5)); k.add(64, 64, st(1), st(-1)); k.add(128, 64, b, b); k.add(192, 1, st(0), st(1)); k.add(193, 64, st(1), st(0));
        Scene s; s.lengthSamples = 257; s.objects.push_back({"o", k.finish(257)}); validate(s);
        CHECK(stateAt(s.objects[0], 130).snap); CHECK(stateAt(s.objects[0], 130).pos.x == -1);
    }
}
static void live(Head& h, Src& a, Src& b, Comp& c) {
    std::cout << "live positions\n";
    h.playing = true; h.pos = 1000;
    c.p.refresh();
    CHECK(c.p.sources().size() == 3);
    for (auto corner : corners) {
        a.at(corner);
        for (int i = 0; i < 3; ++i) { a.run(); b.run(); c.run(); h.pos += kBlock; }
        auto s = c.p.sources();
        CHECK(s.size() == 3 && s[0].state.pos == corner);
    }
    auto s = c.p.sources();
    if (s.size() == 3) { CHECK((s[1].state.pos == Vec3{-1, 1, 0})); CHECK((s[2].state.pos == Vec3{1, 1, 0})); CHECK(std::abs(s[0].peak - 0.25f) < 0.01f); }
    CHECK(a.buf.getMagnitude(0, kBlock) == 0); // muted by default
    float loud = 0; for (int i = 0; i < 20; ++i) { a.run(); b.run(); loud = c.run(); h.pos += kBlock; }
    CHECK(loud > 0.01f);
    c.p.setMix(s[0].info.instanceId, {true, false, 0}); c.p.setMix(s[1].info.instanceId, {true, false, 0}); c.p.setMix(s[2].info.instanceId, {true, false, 0});
    for (int i = 0; i < 60; ++i) { a.run(); b.run(); loud = c.run(); h.pos += kBlock; }
    CHECK(loud < 1e-4f);
    for (auto& x : s) c.p.setMix(x.info.instanceId, {});
    h.playing = false;
    for (int i = 0; i < 40; ++i) { a.run(); b.run(); loud = c.run(); }
    CHECK(loud > 0.01f); // stopped transport still auditions
}
static void take(Head& h, Src& a, Src& b, Src& bed, Comp& c, const File& dir, bool adm, bool dee) {
    std::cout << "offline take, " << (adm ? "ADM" : "DAMF") << "\n";
    a.at(corners[0]); set(b.p, b.p.params, "width", 0.5); set(bed.p, bed.p.params, "assign", 4); bed.p.refresh();
    c.offline(true);
    ExportOptions o; o.adm = adm; if (dee) { o.formats[0] = o.formats[size_t(DeeFormat::TrueHd)] = o.formats[size_t(DeeFormat::Ac4Ims)] = true; } o.file = dir.getChildFile(adm ? "take.wav" : "take.atmos");
    c.p.setExportOptions(o);
    const auto refused = c.p.arm();
    CHECK(refused.isEmpty()); if (refused.isNotEmpty()) { std::cout << refused << "\n"; return; }
    // Pre-roll: the transport is not running yet.
    h.playing = false; for (int i = 0; i < 3; ++i) { a.run(); b.run(); bed.run(); c.run(); }
    h.playing = true; h.pos = 96000;
    constexpr int leg = 40; const int blocks = leg * 7 + 40;
    // The senders run on their own thread and late, so the Composer has to wait for them.
    const int64 origin = h.pos;
    Head sendHead; sendHead.playing = true; sendHead.pos = origin;
    for (auto* s : {&a, &b, &bed}) s->p.setPlayHead(&sendHead);
    std::thread senders([&] {
        for (int i = 0; i < blocks; ++i) {
            const int l = jmin(i / leg, 7); const double f = double(i % leg) / leg;
            a.at(l >= 7 ? corners[7] : mix(corners[l], corners[l + 1], f));
            if (i % 50 == 7) Thread::sleep(30);
            a.run(); b.run(); if (i < 100 || i >= 120) bed.run(); // one source falls silent for 20 blocks
            sendHead.pos += kBlock;
            while (sendHead.pos - h.pos > 48000) Thread::sleep(1);
        }
    });
    // Another block size than the senders.
    const int64 end = origin + int64(blocks) * kBlock;
    while (h.pos < end) { const int n = int(jmin<int64>(320, end - h.pos)); c.run(n); h.pos += n; }
    senders.join();
    for (auto* s : {&a, &b, &bed}) s->p.setPlayHead(&h);
    c.offline(false); // ends the take, as a host does after a bounce
    CHECK(c.waitDone(dee ? 120000 : 20000));
    const auto t = *c.p.takeStatus();
    std::cout << "  " << t.seconds << " s; " << t.error << t.warnings.joinIntoString(" | ") << "\n";
    CHECK(t.phase == Take::Phase::Done); CHECK(t.overrun == 0);
    if (t.phase != Take::Phase::Done) return;
    auto r = openMaster(toPath(o.file));
    const auto& s = r->scene();
    CHECK(s.lengthSamples == int64(blocks) * kBlock); CHECK(s.bed.size() == 8); CHECK(s.objects.size() == 3);
    CHECK(s.sampleRate == 48000);
    size_t keys = 0; for (auto& q : s.objects) keys += q.keys.size();
    std::cout << "  " << s.objects[0].keys.size() << " stored keys for the moving object, " << keys << " in all\n";
    CHECK(s.objects[1].keys.size() == 1);
    for (int i = 0; i < 8; ++i) {
        // A block carries the source to its target, so corner i is reached at the end of block i * leg.
        CHECK(reaches(s.objects[0], int64(i * leg + 1) * kBlock, corners[i]));
    }
    CHECK((stateAt(s.objects[1], 1000).pos == Vec3{-0.5, 1, 0})); CHECK((stateAt(s.objects[2], 1000).pos == Vec3{0.5, 1, 0}));
    AudioBuffer<float> x(s.channelCount(), blocks * kBlock); x.clear();
    CHECK(r->read(0, x.getArrayOfWritePointers(), x.getNumSamples()) == x.getNumSamples());
    auto all = [&](int ch, int from, int n, float v) { auto m = FloatVectorOperations::findMinAndMax(x.getReadPointer(ch, from), n); return std::abs(m.getStart() - v) < 1e-5f && std::abs(m.getEnd() - v) < 1e-5f; };
    CHECK(all(8, 0, x.getNumSamples(), 0.25f)); CHECK(all(9, 0, x.getNumSamples(), 0.125f)); CHECK(all(10, 0, x.getNumSamples(), -0.125f));
    CHECK(all(3, 0, 100 * kBlock, 0.2f)); CHECK(all(3, 121 * kBlock, 40 * kBlock, 0.2f)); CHECK(all(3, 101 * kBlock, 18 * kBlock, 0)); CHECK(all(0, 0, x.getNumSamples(), 0));
    CHECK(t.warnings.joinIntoString(" ").contains("sent nothing"));
    if (dee) for (auto* ext : {"ec3", "thd", "ac4"}) { const auto bytes = o.file.withFileExtension(ext).getSize(); CHECK(bytes > 1000); std::cout << "  " << ext << " bytes: " << bytes << "\n"; }
}
static void edges(Head& h, Src& a, Comp& c, const File& dir) {
    std::cout << "realtime take, loop, late source, cancel\n";
    c.p.refresh();
    ExportOptions o; o.file = dir.getChildFile("loop.wav"); c.p.setExportOptions(o);
    CHECK(c.p.arm().isEmpty());
    h.playing = true; h.pos = 0;
    for (int i = 0; i < 50; ++i) { a.run(); c.run(); h.pos += kBlock; Thread::sleep(1); }
    Src late(h, "Late", 1, 0.1f); c.p.refresh();
    CHECK(c.p.takeStatus()->warnings.joinIntoString(" ").contains("Late appeared"));
    h.pos = 0; a.run(); c.run(); // loop
    CHECK(c.waitDone()); auto t = *c.p.takeStatus();
    CHECK(t.phase == Take::Phase::Done && t.warnings.joinIntoString(" ").contains("jumped"));
    CHECK(openMaster(toPath(o.file))->scene().lengthSamples == 50 * kBlock);
    o.file = dir.getChildFile("cancelled.wav"); c.p.setExportOptions(o);
    CHECK(c.p.arm().isEmpty()); a.run(); c.run(); c.p.cancelTake(); CHECK(c.waitDone());
    CHECK(c.p.takeStatus()->phase == Take::Phase::Cancelled && !o.file.exists());
    o.file = File("/nonexistent/x.wav"); c.p.setExportOptions(o); CHECK(c.p.arm().isNotEmpty());
    h.playing = false;
}
static void ahead(Head& h, Src& a, Comp& c, const File& dir) {
    std::cout << "composer first, lookahead, clipping, full disk\n";
    c.p.setLookahead(1024); CHECK(c.p.getLatencySamples() == 1024);
    for (auto& s : c.p.sources()) c.p.setMix(s.info.instanceId, {false, false, s.info.name == "Lead vocal" ? 12.0f : 0.0f});
    ExportOptions o; o.file = dir.getChildFile("ahead.wav"); c.p.setExportOptions(o);
    CHECK(c.p.arm().isEmpty()); a.at({-1, -1, 0});
    h.playing = true; h.pos = 4800;
    for (int i = 0; i < 30; ++i) {
        a.level = i == 10 ? 0.5f : 0.1f; if (i == 20) a.at({1, 1, 1});
        c.run(); a.run(); h.pos += kBlock + (i % 3 == 1) - (i % 3 == 2); // composer first, and a host that rounds
    }
    h.playing = false; c.run(); a.run();
    CHECK(c.waitDone()); auto t = *c.p.takeStatus(); std::cout << "  " << t.error << t.warnings.joinIntoString(" | ") << "\n";
    CHECK(t.phase == Take::Phase::Done && t.warnings.joinIntoString(" ").contains("Lead vocal peaks at +6.0 dBFS")); CHECK(t.warnings.size() == 3); // the stereo sender is not run here, and is reported
    auto r = openMaster(toPath(o.file));
    CHECK(r->scene().lengthSamples == 30 * kBlock);
    AudioBuffer<float> x(r->scene().channelCount(), 30 * kBlock); r->read(0, x.getArrayOfWritePointers(), 30 * kBlock);
    const float g = Decibels::decibelsToGain(12.0f) * 0.1f;
    CHECK(std::abs(x.getSample(0, 10 * kBlock - 1) - g) < 1e-4f); CHECK(x.getSample(0, 10 * kBlock) > 0.99f); CHECK(std::abs(x.getSample(0, 11 * kBlock) - g) < 1e-4f);
    CHECK((stateAt(r->scene().objects[0], 20 * kBlock).pos == Vec3{-1, -1, 0})); CHECK(reaches(r->scene().objects[0], 21 * kBlock, {1, 1, 1}));
    c.p.setLookahead(0); a.level = 0.25f; for (auto& s : c.p.sources()) c.p.setMix(s.info.instanceId, {});
    TakePlan p; p.objects = 1; p.sources.push_back({0, 2, "x", 0, false}); o.file = dir.getChildFile("full.wav");
    Take k(p, o, kRate, std::numeric_limits<int64>::max() / 2); // pretend that nothing is free
    std::vector<float> q(kBlock); const float* ch[] = {q.data()}; Take::Motion m; k.push(0, kBlock, ch, &m, true);
    for (int i = 0; i < 1000 && k.busy(); ++i) Thread::sleep(5);
    CHECK(k.phase() == Take::Phase::Failed && k.masterWritten() && k.error().contains("disk")); CHECK(openMaster(toPath(o.file))->scene().lengthSamples == kBlock);
}
static void state(Head& h, Src& a, Comp& c) {
    std::cout << "state\n";
    a.at({-1, -1, 1}); set(a.p, a.p.params, "gain", -6); set(a.p, a.p.params, "snap", 1); set(a.p, a.p.params, "binaural", 3); a.p.setColour(0xff123456);
    MemoryBlock m; a.p.getStateInformation(m);
    SenderProcessor q; q.setStateInformation(m.getData(), int(m.getSize()));
    CHECK((q.currentState().pos == Vec3{-1, -1, 1})); CHECK(q.currentState().snap); CHECK(q.currentState().binaural == BinauralMode::Mid);
    CHECK(q.session() == session); CHECK(q.name() == a.p.name()); CHECK(q.colour() == 0xff123456u); CHECK(std::abs(q.params.getRawParameterValue("gain")->load() + 6) < 0.001f);
    auto id = [&](const String& n) { std::vector<uint64_t> v; for (auto& s : c.p.sources()) if (String(s.info.name) == n) v.push_back(s.info.instanceId); return v; };
    q.prepareToPlay(kRate, kBlock); c.p.refresh();
    // Two copies are alive, so they must differ.
    std::set<uint64_t> ids; size_t n = 0; for (auto& s : c.p.sources()) { ids.insert(s.info.instanceId); ++n; }
    CHECK(ids.size() == n); ignoreUnused(id);
    c.p.setMix(1234, {true, true, -3}); c.p.setLookahead(512); set(c.p, c.p.params, "layout", 5); MemoryBlock k; c.p.getStateInformation(k);
    ComposerProcessor d; d.setStateInformation(k.getData(), int(k.getSize()));
    CHECK(d.session() == session); CHECK(d.params.getRawParameterValue("layout")->load() == 5);
    MemoryBlock k2; d.getStateInformation(k2); CHECK(k == k2); CHECK(d.lookahead() == 512 && d.getLatencySamples() == 512); c.p.setLookahead(0);
    set(c.p, c.p.params, "layout", 0); c.p.setMix(1234, {}); ignoreUnused(h);
}
static void encodeState() {
    std::cout << "encode settings\n";
    ComposerProcessor a;
    auto o = a.exportOptions(); CHECK(!o.usesDee() && o.dee == DeeOptions() && encodeProblem(o, 96000).isEmpty());
    o.file = File("/x/y.atmos"); o.adm = false; o.measure = true; o.formats = {true, true, false, true, false, true}; o.rates = {768, 0, 1664, 0, 256, 64};
    auto& d = o.dee; d.drc = "speech"; d.music = false; d.dialnorm = -20; d.warpMode = "loro"; d.delayMs = -12.5; d.cutCodecDelay = d.phaseShift = d.objectsAsIs = d.audioAsIs = false;
    d.elements = 12; d.legacyAuthoring = d.keepLog = d.imsMusic = true; d.noiseShaping = false;
    a.setExportOptions(o); MemoryBlock m; a.getStateInformation(m);
    ComposerProcessor b; b.setStateInformation(m.getData(), int(m.getSize())); CHECK(b.exportOptions() == o);
    CHECK(encodeProblem(o, 96000).contains("48 kHz"));
    const auto run = deeOptions(o); CHECK(run.outputs.size() == 4); if (run.outputs.size() == 4) { CHECK(run.outputs[1].file == toPath(File("/x/y.ddp71.ec3"))); CHECK(run.outputs[3].file == toPath(File("/x/y.ac4"))); CHECK(run.outputs[0].dataRate == 768); }
    // State from before there were several formats.
    ValueTree old("CuboidComposer"), e("export"); e.setProperty("file", "/x/old.wav", nullptr); e.setProperty("adm", true, nullptr); e.setProperty("encode", true, nullptr);
    e.setProperty("music", false, nullptr); e.setProperty("drc", "film_light", nullptr); e.setProperty("rate", 640, nullptr); old.appendChild(e, nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), m); b.setStateInformation(m.getData(), int(m.getSize())); const auto n = b.exportOptions();
    CHECK(n.formats == (std::array<bool, kDeeFormats>{true}) && n.rates[0] == 640 && n.dee.drc == "film_light" && !n.dee.music && n.dee.objectsAsIs && n.dee.elements == 16);
}
static void layouts(Head& h, Src& a) {
    std::cout << "speaker layouts\n";
    // Bed-free check of the routing: an object in each front corner must come out of L and R of every layout.
    const std::pair<AudioChannelSet, int> sets[] = {{AudioChannelSet::stereo(), 1}, {AudioChannelSet::create5point1(), 2}, {AudioChannelSet::create7point1(), 3},
        {AudioChannelSet::create5point1point4(), 4}, {AudioChannelSet::create7point1point4(), 5}, {AudioChannelSet::create9point1point6(), 6}};
    using S = AudioChannelSet;
    for (auto& [set_, choice] : sets) {
        Comp c(h, set_); set(c.p, c.p.params, "layout", choice); c.p.refresh();
        CHECK(!c.p.layoutFellBack());
        const auto info = c.p.sources();
        for (auto& s : info) c.p.setMix(s.info.instanceId, {String(s.info.name) != a.p.name(), false, 0});
        const bool tops = choice >= 4, rears = choice == 3 || choice >= 5;
        std::vector<std::pair<Vec3, S::ChannelType>> want{{{-1, 1, 0}, S::left}, {{1, 1, 0}, S::right}};
        if (rears) { want.push_back({{-1, -1, 0}, S::leftSurroundRear}); want.push_back({{1, -1, 0}, S::rightSurroundRear}); }
        if (tops) for (auto& [y, z] : {std::pair{1, 0}, std::pair{-1, 1}}) { want.push_back({{-1, double(y), 1}, z ? S::topRearLeft : S::topFrontLeft}); want.push_back({{1, double(y), 1}, z ? S::topRearRight : S::topFrontRight}); }
        h.playing = true;
        for (auto& [pos, type] : want) {
            a.at(pos);
            for (int i = 0; i < 40; ++i) { a.run(); c.run(); h.pos += kBlock; }
            int best = 0; for (int ch = 1; ch < c.buf.getNumChannels(); ++ch) if (c.buf.getMagnitude(ch, 0, kBlock) > c.buf.getMagnitude(best, 0, kBlock)) best = ch;
            if (best != set_.getChannelIndexForType(type)) std::cout << "  " << set_.getDescription() << " " << S::getAbbreviatedChannelTypeName(type) << " came out of " << S::getAbbreviatedChannelTypeName(set_.getTypeOfChannel(best)) << "\n";
            CHECK(best == set_.getChannelIndexForType(type));
        }
        h.playing = false;
    }
    Comp c(h); set(c.p, c.p.params, "layout", 6); c.p.refresh(); CHECK(c.p.layoutFellBack() && c.p.activeLayout() == Layout::Binaural);
}
static MouseEvent mouse(Component& c, Point<float> p, Point<float> down, ModifierKeys k = ModifierKeys::leftButtonModifier) {
    return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, k, 0, 0, 0, 0, 0, &c, &c, Time::getCurrentTime(), down, Time::getCurrentTime(), 1, true);
}
static void png(Component& c, const File& f) {
    f.deleteFile(); FileOutputStream s(f); PNGImageFormat().writeImageToStream(c.createComponentSnapshot(c.getLocalBounds(), true, 2.0f), s); std::cout << "  " << f.getFullPathName() << "\n";
}
static void editors(Head& h, Src& a, Src& b, Src& bed, Comp& c, const File& dir) {
    std::cout << "editors\n";
    set(a.p, a.p.params, "size", 0.2); a.at({0, 0, 0});
    {
        SenderEditor e(a.p); auto& v = e.cube();
        auto drag = [&](Vec3 from, Point<float> to) { auto d = v.planPoint(from); v.mouseDown(mouse(v, d, d)); v.mouseDrag(mouse(v, to, d)); v.mouseUp(mouse(v, to, d)); };
        for (bool magnet : {true, false})
            for (auto k : {Vec3{-1, -1, 0}, Vec3{1, -1, 0}, Vec3{-1, 1, 0}, Vec3{1, 1, 0}}) {
                a.at({0.2, 0.1, 0}); e.refreshView(); v.setMagnet(magnet);
                // Near the corner with the magnet, a little past it without.
                const float off = magnet ? -5.0f : 5.0f; drag({0.2, 0.1, 0}, v.planPoint(k) + Point<float>(float(k.x) * off, float(-k.y) * off));
                CHECK(a.p.currentState().pos == k);
            }
        a.at({0.35, 0.4, 0.5}); e.refreshView(); png(e, dir.getChildFile("sender-mono.png"));
        e.setSize(660, 440); png(e, dir.getChildFile("sender-min.png"));
    }
    { set(b.p, b.p.params, "width", 0.6); b.at({0.1, -0.3, 0.6}); SenderEditor e(b.p); e.refreshView(); png(e, dir.getChildFile("sender-stereo.png")); e.setSize(1300, 850); png(e, dir.getChildFile("sender-large.png")); }
    Src d(h, "Pad with quite a long track name", 1, 0.5f), f(h, "Choir", 1, 0.05f); d.at({-1, -1, 1}); f.at({1, -1, 0});
    c.p.refresh(); h.playing = true;
    for (int i = 0; i < 5; ++i) { for (auto* s : {&a, &b, &bed, &d, &f}) s->run(); c.run(); h.pos += kBlock; }
    { ComposerEditor e(c.p); e.refreshView(); png(e, dir.getChildFile("composer.png")); e.setSize(900, 560); set(c.p, c.p.params, "layout", 5); c.p.refresh(); e.refreshView(); png(e, dir.getChildFile("composer-min.png")); set(c.p, c.p.params, "layout", 0); }
    {
        const auto before = c.p.exportOptions(); auto o = before; o.adm = false; o.file = dir.getChildFile("Night drive.atmos"); o.formats = {true, false, true, true, false, true}; c.p.setExportOptions(o);
        c.p.ui().setProperty("encoding", true, nullptr); c.p.refresh();
        { ComposerEditor e(c.p); e.setSize(1080, 700); e.refreshView(); png(e, dir.getChildFile("encode.png")); e.setSize(900, 560); e.refreshView(); png(e, dir.getChildFile("encode-min.png")); }
        // Tools without dee_shim.
        for (auto* t : {"dee_measure_loudness", "dee_ddpjoc_encoder", "dee_dthd_encoder", "dee_ac4ajoc_encoder", "dee_ac4ims_encoder"}) { auto tool = dir.getChildFile("bare/tools").getChildFile(String(t) + (SystemStats::getOperatingSystemType() & SystemStats::Windows ? ".exe" : "")); tool.create(); tool.setExecutePermission(true); }
        setEnv("CUBOID_DEE_DIR", dir.getChildFile("bare/tools").getFullPathName());
        CHECK(encodeProblem(o, 48000).contains("dee_shim")); o.formats = {true}; c.p.setExportOptions(o); CHECK(encodeProblem(o, 48000).isEmpty());
        { ComposerEditor e(c.p); e.setSize(1080, 700); e.refreshView(); png(e, dir.getChildFile("encode-no-shim.png")); }
        setEnv("CUBOID_DEE_DIR", {}); c.p.ui().setProperty("encoding", false, nullptr); c.p.setExportOptions(before);
    }
    { ComposerProcessor empty; ComposerEditor e(empty); png(e, dir.getChildFile("composer-empty.png")); }
    h.playing = false;
}
int main(int argc, char** argv) {
    if (argc < 2) { std::cout << "usage: cuboid_plugin_test <work dir> [--dee]\n"; return 2; }
    std::cout << std::unitbuf; // keep what was printed before a crash
    ScopedJuceInitialiser_GUI gui;
    const File dir = File::getCurrentWorkingDirectory().getChildFile(argv[1]); dir.createDirectory();
    keyframes();
    Head h;
    try {
        Src a(h, "Lead vocal", 1, 0.25f), b(h, "Guitars", 2, 0.125f); Comp c(h);
        live(h, a, b, c);
        {
            Src bed(h, "Sub", 1, 0.2f);
            take(h, a, b, bed, c, dir, true, false);
            take(h, a, b, bed, c, dir, false, argc > 2);
            editors(h, a, b, bed, c, dir);
        }
        edges(h, a, c, dir); ahead(h, a, c, dir); state(h, a, c); encodeState(); layouts(h, a);
    } catch (const std::exception& e) { ++failures; std::cout << "EXCEPTION " << e.what() << "\n"; }
    std::cout << (failures ? "FAILED " + std::to_string(failures) : std::string("all passed")) << "\n";
    return failures != 0;
}
