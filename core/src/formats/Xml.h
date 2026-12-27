#pragma once
// Just enough XML to read ADM: elements, attributes and text. No DTDs, no validation.
#include <map>
#include <string>
#include <string_view>
#include <vector>
namespace cuboid::fmt {
struct XmlNode {
    std::string_view name;                 ///< without the namespace prefix
    std::string_view attributes, rawText;  ///< views into the parsed buffer
    std::vector<XmlNode> children;
    const XmlNode* child(std::string_view) const;
    std::string text() const;              ///< decoded and trimmed
    std::string attr(std::string_view) const; ///< empty if absent
};
/// The buffer must outlive the result. Returns a nameless root. Throws on malformed input.
XmlNode parseXml(std::string_view);
std::string xmlEscape(std::string_view);
}
