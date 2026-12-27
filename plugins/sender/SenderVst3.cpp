#include "SenderVst3.h"
#include "HostAutomation.h"
#include "cuboid/Scene.h"
JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wshadow-field-in-constructor", "-Wnon-virtual-dtor", "-Wpragma-pack", "-Wextra-semi")
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
JUCE_END_IGNORE_WARNINGS_GCC_LIKE
namespace cuboid {
namespace {
using namespace Steinberg;
constexpr struct { const char* id; double lo, hi; } kLanes[HostAutomation::Lanes] = {
    {"x", -1, 1}, {"y", -1, 1}, {"z", 0, 1}, {"size", 0, 1}, {"gain", -60, 12}, {"width", 0, 1}, {"snap", 0, 1}};

/// Stands in front of the wrapper's IAudioProcessor. JUCE asks us first for every interface the host queries.
class Front final : public Vst::IAudioProcessor {
public:
    Front(juce::AudioProcessor& p, HostAutomation& a) : p_(p), a_(a) {
        for (size_t i = 0; i < ids_.size(); ++i) ids_[i] = juce::VST3ClientExtensions::convertJuceParameterId(kLanes[i].id);
    }
    /// The wrapper object, which is also the plugin's play head. Null when that is not so; then nothing is intercepted.
    Vst::IAudioProcessor* wrapper() {
        if (!w_) w_ = dynamic_cast<Vst::IAudioProcessor*>(p_.getPlayHead());
        return w_;
    }
    tresult PLUGIN_API queryInterface(const TUID id, void** o) override { return w_->queryInterface(id, o); }
    uint32 PLUGIN_API addRef() override { return w_->addRef(); }
    uint32 PLUGIN_API release() override { return w_->release(); } // may delete this object
    tresult PLUGIN_API setBusArrangements(Vst::SpeakerArrangement* i, int32 ni, Vst::SpeakerArrangement* o, int32 no) override { return w_->setBusArrangements(i, ni, o, no); }
    tresult PLUGIN_API getBusArrangement(Vst::BusDirection d, int32 i, Vst::SpeakerArrangement& a) override { return w_->getBusArrangement(d, i, a); }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return w_->canProcessSampleSize(s); }
    uint32 PLUGIN_API getLatencySamples() override { return w_->getLatencySamples(); }
    tresult PLUGIN_API setupProcessing(Vst::ProcessSetup& s) override { return w_->setupProcessing(s); }
    tresult PLUGIN_API setProcessing(TBool s) override { return w_->setProcessing(s); }
    uint32 PLUGIN_API getTailSamples() override { return w_->getTailSamples(); }
    tresult PLUGIN_API process(Vst::ProcessData& d) override {
        a_.clear();
        if (auto* changes = d.inputParameterChanges)
            for (int32 i = 0, n = changes->getParameterCount(); i < n; ++i)
                if (auto* q = changes->getParameterData(i))
                    for (size_t k = 0; k < ids_.size(); ++k)
                        if (ids_[k] == q->getParameterId())
                            for (int32 j = 0, m = q->getPointCount(); j < m; ++j) {
                                int32 at = 0; Vst::ParamValue v = 0;
                                if (q->getPoint(j, at, v) == kResultTrue) a_.add(int(k), at, kLanes[k].lo + (kLanes[k].hi - kLanes[k].lo) * v);
                            }
        const auto r = w_->process(d);
        a_.clear();
        return r;
    }
private:
    juce::AudioProcessor& p_; HostAutomation& a_; Vst::IAudioProcessor* w_ = nullptr;
    std::array<uint32_t, HostAutomation::Lanes> ids_;
};
struct Extensions final : juce::VST3ClientExtensions {
    Front front;
    Extensions(juce::AudioProcessor& p, HostAutomation& a) : front(p, a) {}
    int32_t queryIAudioProcessor(const TUID id, void** o) override {
        *o = nullptr;
        if (!FUnknownPrivate::iidEqual(id, Vst::IAudioProcessor_iid) || !front.wrapper()) return kNoInterface;
        front.addRef();
        *o = static_cast<Vst::IAudioProcessor*>(&front);
        return kResultOk;
    }
};
}
std::unique_ptr<juce::VST3ClientExtensions> recordHostAutomation(juce::AudioProcessor& p, HostAutomation& a) { return std::make_unique<Extensions>(p, a); }
}
