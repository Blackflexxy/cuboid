#pragma once
// Private to the dee module and its tests.
#include "cuboid/Dee.h"
#include <string>
#include <vector>
namespace cuboid::dee {
using Args = std::vector<std::string>;
struct Command { std::filesystem::path exe; Args args; /* without argv[0] */ };
Command measureCommand(const DeeOptions&, const std::filesystem::path& tools, const std::filesystem::path& input, const std::filesystem::path& manifest);
/// `work` is the folder for everything temporary. `dialnorm` is only used for TrueHD; the others read the manifest.
Command encodeCommand(const DeeOptions&, const DeeOutput&, const std::filesystem::path& tools, const std::filesystem::path& shim, const std::filesystem::path& input,
                      const std::filesystem::path& manifest, int dialnorm, const std::filesystem::path& work, const std::filesystem::path& output);
bool needsShim(const DeeOptions&, DeeFormat);
/// Reads the first track of a loudness manifest.
Loudness parseManifest(const std::string& json);
/// The manifest with another multichannel loudness, which is where the DD+ encoder takes dialnorm from.
std::string withDialnorm(const std::string& json, int dialnorm);
/// What the encoder writes for a manifest's integrated loudness.
int dialnormFor(double integrated) noexcept;
/// The same master under a plain name in `folder`, by links. With a warp mode (.atmos only) the header says that one.
std::filesystem::path linkMaster(const std::filesystem::path& master, const std::string& warpMode, const std::filesystem::path& folder);

/// Follows the text a DEE tool prints: progress, error lines and its own exit code.
class Output {
public:
    /// Returns true when `fraction` moved forward.
    bool feed(const char* data, size_t size);
    void finish() { endLine(); }
    double fraction = 0;
    int reportedExit = -1; ///< from "Exit code: N", -1 if not seen
    Args warnings;
    std::string errors() const; ///< ERROR lines without duplicates, else the last lines printed
private:
    bool endLine();
    std::string line_;
    Args errors_, tail_;
    int step_ = 1, steps_ = 1;
};

/// Runs a tool to completion and returns its warnings. Throws on failure or cancel; when this returns or throws, the
/// child and everything it started (dee_shim runs DEE as its own child) are gone.
Args runTool(const Command&, const std::string& what, const std::function<void(double)>& progress, const std::atomic<bool>* cancel);
}
