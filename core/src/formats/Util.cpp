#include "Internal.h"
#include <algorithm>
#include <cmath>
namespace cuboid::fmt {
std::string utf8(const fs::path& p) { const auto s = p.u8string(); return {s.begin(), s.end()}; }
fs::path fromUtf8(std::string_view s) { return fs::path(std::u8string(s.begin(), s.end())); }
fs::path withSuffix(const fs::path& p, const char* suffix) { fs::path r = p; r += suffix; return r; }
void fail(const std::string& m) { throw std::runtime_error(m); }

static double pow10(int n) { double r = 1; while (n-- > 0) r *= 10; return r; } // exact up to 1e22
std::string fixed(double v, int decimals) {
    if (!std::isfinite(v) || std::abs(v) > 1e6) fail("number out of range");
    const auto scale = int64_t(pow10(decimals));
    const auto n = std::llround(std::abs(v) * double(scale));
    std::string s = (v < 0 && n ? "-" : "") + std::to_string(n / scale);
    if (decimals > 0) {
        const auto frac = std::to_string(n % scale);
        s += '.' + std::string(size_t(decimals) - frac.size(), '0') + frac;
    }
    return s;
}
std::string compact(double v, int decimals) {
    auto s = fixed(v, decimals);
    if (s.find('.') != s.npos) { s.erase(s.find_last_not_of('0') + 1); if (s.back() == '.') s.pop_back(); }
    return s;
}
double number(std::string_view t) {
    const auto whole = t;
    auto bad = [&] { fail("bad number '" + std::string(whole) + "'"); };
    while (!t.empty() && std::strchr(" \t\r\n", t.front())) t.remove_prefix(1);
    while (!t.empty() && std::strchr(" \t\r\n", t.back())) t.remove_suffix(1);
    bool neg = false;
    if (!t.empty() && (t[0] == '-' || t[0] == '+')) { neg = t[0] == '-'; t.remove_prefix(1); }
    if (t == "inf" || t == ".inf" || t == ".Inf" || t == ".INF") return neg ? -INFINITY : INFINITY;
    int64_t mant = 0; int exp = 0; bool dot = false, digits = false; size_t i = 0;
    for (; i < t.size(); ++i) {
        if (t[i] == '.' && !dot) { dot = true; continue; }
        if (t[i] < '0' || t[i] > '9') break;
        digits = true;
        if (mant < 100'000'000'000'000'000) { mant = mant * 10 + (t[i] - '0'); exp -= dot; }
        else exp += !dot;
    }
    if (!digits) bad();
    if (i < t.size()) {
        if (t[i] != 'e' && t[i] != 'E') bad();
        const bool eneg = i + 1 < t.size() && t[i + 1] == '-';
        i += 1 + (i + 1 < t.size() && (t[i + 1] == '-' || t[i + 1] == '+'));
        if (i >= t.size()) bad();
        int e = 0;
        for (; i < t.size(); ++i) { if (t[i] < '0' || t[i] > '9' || e > 999) bad(); e = e * 10 + (t[i] - '0'); }
        exp += eneg ? -e : e;
    }
    const double v = exp < 0 ? double(mant) / pow10(std::min(-exp, 300)) : double(mant) * pow10(std::min(exp, 300));
    return neg ? -v : v;
}
uint64_t getLe(const char* p, int n) noexcept { uint64_t v = 0; while (n--) v = v << 8 | uint8_t(p[n]); return v; }
uint64_t getBe(const char* p, int n) noexcept { uint64_t v = 0; for (int i = 0; i < n; ++i) v = v << 8 | uint8_t(p[i]); return v; }

void OutFile::open(const fs::path& final) {
    discard();
    final_ = final; part_ = withSuffix(final, ".part"); size_ = 0;
    f_.clear(); f_.open(part_, std::ios::binary | std::ios::trunc);
    if (!f_) { const auto p = utf8(part_); part_.clear(); fail("cannot create " + p); }
}
void OutFile::write(std::string_view s) {
    if (!f_.write(s.data(), std::streamsize(s.size()))) fail("cannot write " + utf8(part_) + " (disk full?)");
    size_ += s.size();
}
void OutFile::overwrite(uint64_t pos, std::string_view s) {
    f_.seekp(std::streamoff(pos)); f_.write(s.data(), std::streamsize(s.size())); f_.seekp(0, std::ios::end);
    if (!f_) fail("cannot write " + utf8(part_));
}
void OutFile::close() { f_.close(); if (!f_) fail("cannot write " + utf8(part_) + " (disk full?)"); }
void OutFile::commit() { fs::rename(part_, final_); part_.clear(); }
void OutFile::discard() noexcept {
    if (f_.is_open()) f_.close();
    std::error_code e;
    if (!part_.empty()) fs::remove(part_, e);
    part_.clear();
}

void pack24(const float* const* in, int channels, int frames, std::string& out) {
    out.resize(size_t(channels) * size_t(frames) * 3);
    for (int c = 0; c < channels; ++c) {
        char* p = out.data() + c * 3;
        for (int i = 0; i < frames; ++i, p += channels * 3) {
            const double x = double(in[c][i]) * 8388608.0;
            const auto v = std::isnan(x) ? 0 : int32_t(std::lrint(std::clamp(x, -8388608.0, 8388607.0)));
            p[0] = char(v); p[1] = char(v >> 8); p[2] = char(v >> 16);
        }
    }
}

void PcmSource::open(const fs::path& p, PcmLayout l, std::vector<int> map) {
    if (l.channels < 1 || !(l.isFloat ? l.bits == 32 : l.bits == 16 || l.bits == 24 || l.bits == 32))
        fail(utf8(p) + ": unsupported sample format");
    l_ = l; map_ = std::move(map);
    f_.open(p, std::ios::binary);
    if (!f_) fail("cannot open " + utf8(p));
}
int PcmSource::read(int64_t start, float* const* out, int frames) {
    if (start < 0) fail("negative read position");
    const int n = int(std::clamp<int64_t>(l_.frames - start, 0, std::max(frames, 0)));
    if (!n) return 0;
    const int fb = l_.frameBytes(), sb = l_.bits / 8;
    buf_.resize(size_t(n) * size_t(fb));
    f_.clear(); f_.seekg(std::streamoff(l_.offset + uint64_t(start) * uint64_t(fb)));
    if (!f_.read(buf_.data(), std::streamsize(buf_.size()))) fail("audio is truncated or unreadable");
    const float scale = 1.0f / 2147483648.0f;
    for (size_t c = 0; c < map_.size(); ++c) {
        const char* p = buf_.data() + map_[c] * sb;
        for (int i = 0; i < n; ++i, p += fb) {
            const auto raw = uint32_t(l_.bigEndian ? getBe(p, sb) : getLe(p, sb));
            if (l_.isFloat) std::memcpy(&out[c][i], &raw, 4);
            else out[c][i] = float(int32_t(raw << (32 - l_.bits))) * scale;
        }
    }
    return n;
}
}
