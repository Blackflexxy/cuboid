#include "Xml.h"
#include "Internal.h"
namespace cuboid::fmt {
namespace {
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
std::string decode(std::string_view s) {
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        const auto end = s[i] == '&' ? s.find(';', i) : s.npos;
        if (end == s.npos) { r += s[i]; continue; }
        const auto e = s.substr(i + 1, end - i - 1);
        if (e == "amp") r += '&'; else if (e == "lt") r += '<'; else if (e == "gt") r += '>';
        else if (e == "quot") r += '"'; else if (e == "apos") r += '\'';
        else if (e.size() > 1 && e[0] == '#') {
            const bool hex = e[1] == 'x'; uint32_t c = 0;
            for (char d : e.substr(hex ? 2 : 1)) {
                const int v = d >= '0' && d <= '9' ? d - '0' : (d | 32) >= 'a' && (d | 32) <= 'f' ? (d | 32) - 'a' + 10 : 99;
                if (v >= (hex ? 16 : 10) || c > 0x10ffff) fail("bad character reference in XML");
                c = c * (hex ? 16 : 10) + uint32_t(v);
            }
            if (c < 0x80) r += char(c);
            else if (c < 0x800) { r += char(0xc0 | c >> 6); r += char(0x80 | (c & 63)); }
            else if (c < 0x10000) { r += char(0xe0 | c >> 12); r += char(0x80 | (c >> 6 & 63)); r += char(0x80 | (c & 63)); }
            else { r += char(0xf0 | c >> 18); r += char(0x80 | (c >> 12 & 63)); r += char(0x80 | (c >> 6 & 63)); r += char(0x80 | (c & 63)); }
        } else { r += s[i]; continue; }
        i = end;
    }
    return r;
}
}
const XmlNode* XmlNode::child(std::string_view n) const {
    for (auto& c : children) if (c.name == n) return &c;
    return nullptr;
}
std::string XmlNode::text() const { return decode(rawText); }
std::string XmlNode::attr(std::string_view n) const {
    for (size_t p = 0; p < attributes.size();) {
        while (p < attributes.size() && space(attributes[p])) ++p;
        const auto eq = attributes.find('=', p);
        if (eq == attributes.npos) break;
        auto name = attributes.substr(p, eq - p);
        while (!name.empty() && space(name.back())) name.remove_suffix(1);
        const auto q = attributes.find_first_of("\"'", eq);
        const auto end = q == attributes.npos ? q : attributes.find(attributes[q], q + 1);
        if (end == attributes.npos) break;
        if (name == n) return decode(attributes.substr(q + 1, end - q - 1));
        p = end + 1;
    }
    return {};
}
XmlNode parseXml(std::string_view s) {
    XmlNode root; std::vector<XmlNode> stack(1); // open elements; each moves into its parent when it closes
    std::vector<size_t> textStart(1);
    for (size_t p = 0; (p = s.find('<', p)) != s.npos;) {
        auto skip = [&](std::string_view open, std::string_view close) {
            if (!s.substr(p).starts_with(open)) return false;
            const auto e = s.find(close, p + open.size());
            if (e == s.npos) fail("malformed XML");
            p = e + close.size(); return true;
        };
        if (skip("<!--", "-->") || skip("<?", "?>") || skip("<![CDATA[", "]]>") || skip("<!", ">")) continue;
        size_t e = p + 1; char quote = 0; // '>' may appear inside an attribute
        for (; e < s.size() && (quote || s[e] != '>'); ++e) {
            if (quote) { if (s[e] == quote) quote = 0; } else if (s[e] == '"' || s[e] == '\'') quote = s[e];
        }
        if (e >= s.size()) fail("malformed XML");
        auto tag = s.substr(p + 1, e - p - 1);
        const bool closing = tag.starts_with('/'), empty = tag.ends_with('/');
        if (closing) tag.remove_prefix(1);
        if (empty) tag.remove_suffix(1);
        size_t n = 0; while (n < tag.size() && !space(tag[n])) ++n;
        auto name = tag.substr(0, n);
        if (const auto c = name.find(':'); c != name.npos) name.remove_prefix(c + 1);
        if (closing) {
            if (stack.size() < 2 || stack.back().name != name) fail("malformed XML: unexpected </" + std::string(name) + ">");
            auto done = std::move(stack.back()); stack.pop_back();
            if (done.children.empty()) done.rawText = s.substr(textStart.back(), p - textStart.back());
            textStart.pop_back();
            stack.back().children.push_back(std::move(done));
        } else {
            if (stack.size() > 100) fail("malformed XML: too deep");
            XmlNode x; x.name = name; x.attributes = tag.substr(n);
            if (empty) stack.back().children.push_back(std::move(x));
            else { stack.push_back(std::move(x)); textStart.push_back(e + 1); }
        }
        p = e + 1;
    }
    if (stack.size() != 1) fail("malformed XML: <" + std::string(stack.back().name) + "> is not closed");
    return std::move(stack[0]);
}
std::string xmlEscape(std::string_view s) {
    std::string r;
    for (char c : s) {
        if (c == '&') r += "&amp;"; else if (c == '<') r += "&lt;"; else if (c == '>') r += "&gt;";
        else if (c == '"') r += "&quot;"; else if (uint8_t(c) < 0x20) r += ' '; else r += c;
    }
    return r;
}
}
