#include "Internal.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
namespace cuboid::dee {
namespace {
struct Json {
    enum Type { Other, Number, Array, Object } type = Other;
    double number = 0;
    size_t begin = 0, end = 0; ///< where a number stands in the text
    std::vector<Json> items;
    std::map<std::string, Json> members;
    const Json& at(const std::string& key) const {
        auto it = members.find(key);
        if (it == members.end()) throw std::runtime_error("loudness manifest: missing \"" + key + "\"");
        return it->second;
    }
    double num(const char* what) const {
        if (type != Number) throw std::runtime_error(std::string("loudness manifest: ") + what + " is not a number");
        return number;
    }
};
// Just enough JSON for the manifest. String values are skipped, not kept.
class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}
    Json parse() {
        Json v = value(0);
        if (peek()) fail();
        return v;
    }
private:
    const std::string& s_;
    size_t p_ = 0;
    [[noreturn]] void fail() const { throw std::runtime_error("loudness manifest: invalid JSON at byte " + std::to_string(p_)); }
    char peek() {
        while (p_ < s_.size() && std::strchr(" \t\r\n", s_[p_])) ++p_;
        return p_ < s_.size() ? s_[p_] : '\0';
    }
    void expect(char c) { if (peek() != c) fail(); ++p_; }
    std::string string() {
        expect('"');
        const size_t start = p_;
        while (p_ < s_.size() && s_[p_] != '"') p_ += s_[p_] == '\\' ? 2 : 1;
        if (p_ >= s_.size()) fail();
        return s_.substr(start, p_++ - start);
    }
    Json value(int depth) {
        if (depth > 32) fail();
        Json v;
        const char c = peek();
        if (c == '{') {
            v.type = Json::Object; ++p_;
            if (peek() == '}') { ++p_; return v; }
            for (;; ++p_) {
                auto key = string();
                expect(':');
                v.members[key] = value(depth + 1);
                if (peek() != ',') break;
            }
            expect('}');
        } else if (c == '[') {
            v.type = Json::Array; ++p_;
            if (peek() == ']') { ++p_; return v; }
            for (;; ++p_) {
                v.items.push_back(value(depth + 1));
                if (peek() != ',') break;
            }
            expect(']');
        } else if (c == '"') {
            string();
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t end = std::min(s_.find_first_not_of("+-.0123456789eE", p_), s_.size());
            std::istringstream in(s_.substr(p_, end - p_));
            in.imbue(std::locale::classic()); // the host's locale may use a decimal comma
            if (!(in >> v.number) || in.peek() != std::istringstream::traits_type::eof()) fail();
            v.type = Json::Number; v.begin = p_; v.end = p_ = end;
        } else {
            for (const char* w : {"true", "false", "null"})
                if (s_.compare(p_, std::strlen(w), w) == 0) { p_ += std::strlen(w); return v; }
            fail();
        }
        return v;
    }
};
}

int dialnormFor(double integrated) noexcept {
    return int(std::round(std::clamp(integrated, -31.0, -1.0))); // -24.5 becomes -25, as DEE does
}

static const Json& multichannel(const Json& root) {
    const Json& tracks = root.at("loudness_manifest").at("tracks");
    if (tracks.items.empty()) throw std::runtime_error("loudness manifest: no tracks");
    return tracks.items[0].at("atmos_loudness").at("multichannel");
}

Loudness parseManifest(const std::string& json) {
    const Json root = Parser(json).parse();
    // The DD+ and TrueHD encoders take dialnorm from the multichannel figure, not the binaural one.
    const Json& m = multichannel(root);
    const Json& peaks = m.at("true_peaks");
    if (peaks.items.empty()) throw std::runtime_error("loudness manifest: no true peaks");
    Loudness l;
    l.integrated = m.at("integrated_loudness").num("integrated_loudness");
    l.truePeak = peaks.items[0].num("true peak");
    for (auto& p : peaks.items) l.truePeak = std::max(l.truePeak, p.num("true peak"));
    l.dialnorm = dialnormFor(l.integrated);
    l.seconds = m.at("duration").num("duration") / 48000;
    return l;
}

std::string withDialnorm(const std::string& json, int dialnorm) {
    const Json root = Parser(json).parse();
    const Json& v = multichannel(root).at("integrated_loudness");
    v.num("integrated_loudness");
    return json.substr(0, v.begin) + std::to_string(dialnorm) + ".0" + json.substr(v.end); // the encoder insists on a decimal
}
}
