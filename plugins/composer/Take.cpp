#include "Take.h"
namespace cuboid {
using namespace juce;
static constexpr double kQueueSeconds = 4;
static constexpr int kSegments = 4096;

Take::Take(TakePlan plan, ExportOptions opt, double rate, int64 keepFree)
    : Thread("Cuboid export"), plan_(std::move(plan)), opt_(std::move(opt)), rate_(rate), keepFree_(keepFree),
      ring_(plan_.channels(), int(rate * kQueueSeconds)), audio_(ring_.getNumSamples()),
      segments_(kSegments), motion_(size_t(kSegments) * size_t(jmax(1, plan_.objects))), segs_(kSegments),
      missing_(new std::atomic<int64>[plan_.sources.size()]()), peaks_(new std::atomic<float>[plan_.sources.size()]()), keys_(size_t(plan_.objects)) {
    ring_.clear();
    startThread(Thread::Priority::high);
}
Take::~Take() {
    quit_.store(true);
    stop_.store(true);
    if (!started_.load() || phase() >= Phase::Measuring) cancel_.store(true);
    stopThread(-1);
}
double Take::recordableSeconds(const File& f, int channels, double rate, int64 keepFree, double extra) {
    return double(f.getParentDirectory().getBytesFreeOnVolume() - keepFree) / (channels * 3.0 * rate + extra);
}
void Take::push(int64 timeline, int frames, const float* const* ch, const Motion* motion, bool offline) noexcept {
    started_.store(true);
    // A host block can be longer than the queue only in theory, but do not hang on it.
    const int most = ring_.getNumSamples() / 2;
    for (int at = 0; at < frames;) {
        const int n = jmin(most, frames - at);
        while (audio_.getFreeSpace() < n || segs_.getFreeSpace() < 1) {
            if (dead_.load() || cancel_.load()) return;
            if (!offline) { overrun_.fetch_add(frames - at, std::memory_order_relaxed); return; }
            Thread::sleep(1);
        }
        {
            const auto w = audio_.write(n);
            for (int c = 0; c < ring_.getNumChannels(); ++c) {
                if (w.blockSize1) FloatVectorOperations::copy(ring_.getWritePointer(c, w.startIndex1), ch[c] + at, w.blockSize1);
                if (w.blockSize2) FloatVectorOperations::copy(ring_.getWritePointer(c, w.startIndex2), ch[c] + at + w.blockSize1, w.blockSize2);
            }
        }
        {
            const auto w = segs_.write(1);
            const auto i = size_t(w.blockSize1 ? w.startIndex1 : w.startIndex2);
            segments_[i] = {timeline + at, n};
            auto* m = motion_.data() + i * size_t(plan_.objects);
            for (int o = 0; o < plan_.objects; ++o)
                m[o] = {lerpState(motion[o].begin, motion[o].end, double(at) / frames), lerpState(motion[o].begin, motion[o].end, double(at + n) / frames)};
        }
        at += n;
    }
}
void Take::writeSilence(MasterWriter& w, int64 frames) {
    AudioBuffer<float> quiet(plan_.channels(), 4096);
    quiet.clear();
    while (frames > 0) {
        const int n = int(jmin<int64>(frames, 4096));
        w.write(quiet.getArrayOfReadPointers(), n);
        written_.fetch_add(n);
        frames -= n;
    }
}
void Take::drain(MasterWriter& w) {
    std::vector<const float*> ptr(size_t(plan_.channels()));
    while (segs_.getNumReady() > 0 && !cancel_.load()) {
        const auto r = segs_.read(1);
        const auto i = size_t(r.blockSize1 ? r.startIndex1 : r.startIndex2);
        const auto seg = segments_[i];
        if (written_.load() == 0) origin_ = seg.timeline;
        // Frames the audio thread could not queue keep their place as silence.
        const int64 hole = seg.timeline - origin_ - written_.load();
        if (hole > 0) {
            for (auto& k : keys_) k.hold(written_.load(), hole);
            writeSilence(w, hole);
        }
        const auto a = audio_.read(seg.frames);
        for (auto [start, n] : {std::pair{a.startIndex1, a.blockSize1}, std::pair{a.startIndex2, a.blockSize2}}) {
            if (n == 0) continue;
            for (int c = 0; c < ring_.getNumChannels(); ++c) {
                auto* p = ptr[size_t(c)] = ring_.getReadPointer(c, start);
                const auto range = FloatVectorOperations::findMinAndMax(p, n);
                if (range.getStart() < -1.0f || range.getEnd() > 1.0f)
                    for (int s = 0; s < n; ++s) clipped_ += std::abs(p[s]) > 1.0f;
            }
            w.write(ptr.data(), n);
        }
        const auto* m = motion_.data() + i * size_t(plan_.objects);
        for (size_t o = 0; o < keys_.size(); ++o) keys_[o].add(written_.load(), seg.frames, m[o].begin, m[o].end);
        written_.fetch_add(seg.frames);
    }
}
void Take::run() {
    std::unique_ptr<MasterWriter> writer;
    try {
        writer = opt_.adm ? makeAdmWriter() : makeDamfWriter();
        writer->open(opt_.file.getFullPathName().toStdString(), uint32_t(rate_), plan_.channels());
        bool full = false;
        for (int64 checked = -1; !cancel_.load();) {
            // Once per recorded second. Stopping early leaves room to finish the file properly.
            if (const auto second = int64(seconds()); second != checked && !full) {
                checked = second;
                if (recordableSeconds(opt_.file, plan_.channels(), rate_, keepFree_) < kQueueSeconds) { full = true; stop_.store(true); }
            }
            const bool last = stop_.load(); // read before draining, so nothing pushed earlier is missed
            drain(*writer);
            if (started_.load()) phase_.store(last ? Phase::Finishing : Phase::Recording);
            if (last) break;
            Thread::sleep(3);
        }
        dead_.store(true);
        if (cancel_.load() || written_.load() == 0) {
            writer->abort();
            phase_.store(Phase::Cancelled);
            return;
        }
        Scene scene;
        scene.name = opt_.file.getFileNameWithoutExtension().toStdString();
        scene.sampleRate = uint32_t(rate_);
        scene.lengthSamples = written_.load();
        scene.bed = plan_.bed;
        scene.objects.resize(size_t(plan_.objects));
        for (auto& s : plan_.sources)
            if (!s.bed) scene.objects[size_t(s.channel) - plan_.bed.size()].name = s.name.toStdString();
        for (size_t o = 0; o < keys_.size(); ++o) scene.objects[o].keys = keys_[o].finish(scene.lengthSamples);
        writer->finish(std::move(scene));
        writer.reset();
        masterWritten_.store(true);
        if (jumped_.load()) warn("The transport jumped or looped, so the take ends there.");
        auto secs = [this](int64 f) { return String(double(f) / rate_, 2) + " s"; };
        if (const auto n = overrun_.load()) warn("Disk could not keep up: " + secs(n) + " lost and written as silence. Bounce offline instead.");
        const auto report = sourceReport();
        for (auto& w : report) warn(w);
        if (clipped_ && !report.joinIntoString("").contains("dBFS")) warn("Sources sharing a bed channel add up to more than 0 dBFS: " + String(clipped_) + " samples clipped in the file.");
        if (full) throw std::runtime_error("The disk ran full after " + secs(written_.load()).toStdString() + ". The master is complete up to there.");
        if (opt_.usesDee() && !quit_.load()) {
            try { encode(); }
            catch (const std::exception& e) { throw std::runtime_error(std::string("The master was written, but encoding failed. ") + e.what()); }
        }
        phase_.store(cancel_.load() ? Phase::Cancelled : Phase::Done);
    } catch (const std::exception& e) {
        dead_.store(true);
        if (writer) writer->abort();
        { const ScopedLock sl(text_); error_ = String::fromUTF8(e.what()); }
        phase_.store(cancel_.load() ? Phase::Cancelled : Phase::Failed);
    }
}
void Take::encode() {
    const auto d = deeOptions(opt_);
    phase_.store(Phase::Measuring);
    const auto r = deeRun(d, [this](DeeProgress p) {
        progress_.store(p.fraction);
        output_.store(p.output);
        phase_.store(p.stage == DeeProgress::Measure ? Phase::Measuring : Phase::Encoding);
    }, &cancel_);
    if (cancel_.load()) return;
    auto& l = r.loudness;
    warn("Loudness " + String(l.integrated, 1) + " LKFS, true peak " + String(l.truePeak, 1) + " dBTP, dialnorm " + String(l.dialnorm) + (d.dialnorm ? " (fixed at " + String(d.dialnorm) + ")" : String()));
    if (!r.failed.empty()) {
        std::string all;
        for (auto& f : r.failed) all += (all.empty() ? "" : "\n") + f;
        throw std::runtime_error(all);
    }
}
DeeOptions deeOptions(const ExportOptions& o) {
    auto d = o.dee;
    if (const auto tools = findDeeTools(); findDeeShim(tools).empty()) d = withoutShimExtras(d);
    if (o.adm) d.warpMode.clear();
    const auto path = [](const File& f) { return std::filesystem::path(f.getFullPathName().toStdString()); };
    d.input = path(o.file);
    std::vector<DeeFormat> formats;
    for (size_t i = 0; i < o.formats.size(); ++i) if (o.formats[i]) formats.push_back(DeeFormat(i));
    d.outputs.clear();
    for (size_t i = 0; i < formats.size(); ++i) d.outputs.push_back({formats[i], deeOutputPath(path(o.file.withFileExtension("")), formats, i), o.rates[size_t(formats[i])]});
    return d;
}
String encodeProblem(const ExportOptions& o, double sampleRate) {
    if (!o.usesDee()) return {};
    if (sampleRate != 48000) return "Dolby's encoders take 48 kHz masters only. Untick the formats to export this project at " + String(sampleRate / 1000) + " kHz.";
    if (findDeeTools().empty()) return "DEE was not found, so nothing can be measured or encoded. Untick the formats, or set CUBOID_DEE_DIR to the folder of the DEE 6.7 tools.";
    const auto d = deeOptions(o);
    for (auto& out : d.outputs)
        if (const auto why = deeProblem(d, out.format); !why.empty()) return String(deeInfo(out.format).name) + ": " + String::fromUTF8(why.c_str());
    return {};
}
String Take::error() const { const ScopedLock sl(text_); return error_; }
StringArray Take::warnings() const {
    StringArray w;
    { const ScopedLock sl(text_); w = warnings_; }
    if (phase() == Phase::Recording) w.addArray(sourceReport());
    return w;
}
StringArray Take::sourceReport() const {
    StringArray r;
    const auto total = written_.load();
    int silent = 0;
    for (size_t i = 0; i < plan_.sources.size(); ++i) {
        const auto& name = plan_.sources[i].name;
        if (const float p = peaks_[i].load(); p > 1.0f) r.add(name + " peaks at +" + String(Decibels::gainToDecibels(p), 1) + " dBFS and clips in the 24-bit file. Lower its level.");
        if (const auto n = missing_[i].load()) {
            r.add(name + " sent nothing for " + String(double(n) / rate_, 2) + " s; silence was written there.");
            silent += n * 2 > total;
        }
    }
    if (silent == int(plan_.sources.size()) && total > 0) r.add("No source arrived in time. If the tracks do play, the host runs the Composer first: raise Lookahead.");
    return r;
}
void Take::warn(const String& s) { const ScopedLock sl(text_); warnings_.addIfNotAlreadyThere(s); }
}
