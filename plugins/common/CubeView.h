#pragma once
#include "Common.h"
#include <functional>
#include <vector>
namespace cuboid {
struct CubeItem {
    int id = 0; juce::String label; juce::Colour colour; Vec3 pos; double size = 0;
    bool dim = false, handle = false; ///< handle: small cross that moves a group
};
struct CubeAxes { bool x = false, y = false, z = false; };
/// Plan view (x/y), elevation (x/z or y/z) and a wireframe of the room. A true cube: every edge and
/// corner is reachable, in every pane.
class CubeView : public juce::Component {
public:
    CubeView();
    void setItems(std::vector<CubeItem>);
    void setSelected(int id);
    int selected() const { return selected_; }
    void setEditable(bool e) { editable_ = e; }
    void setMagnet(bool m) { magnet_ = m; }
    void setSideView(bool side);
    std::function<void(int id)> onSelect, onDragStart, onDragEnd;
    std::function<void(int id, Vec3 pos, CubeAxes axes)> onDrag;
    std::function<void(int id)> onReset;
    std::function<void(bool side)> onSideView;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    /// Screen position of an item in the plan view; used by the tests.
    juce::Point<float> planPoint(Vec3) const;
private:
    enum Pane { None, Plan, Elevation, Wire };
    juce::Rectangle<float> room(Pane) const; ///< the area positions map onto
    juce::Point<float> toScreen(Pane, Vec3) const;
    Pane paneAt(juce::Point<float>) const;
    int hit(Pane, juce::Point<float>) const;
    const CubeItem* find(int id) const;
    juce::Point<float> project(Vec3) const;
    void drawPane(juce::Graphics&, Pane) const;
    void drawWire(juce::Graphics&) const;
    void drawItem(juce::Graphics&, const CubeItem&, juce::Point<float>, float scale, juce::Rectangle<float> bounds) const;
    std::vector<CubeItem> items_;
    juce::Rectangle<float> plan_, elev_, wire_;
    juce::TextButton front_{"Front"}, side_{"Side"};
    int selected_ = -1, dragId_ = -1;
    Pane dragPane_ = None;
    juce::Point<float> last_, virtual_; ///< unclamped pointer position, scaled down while fine dragging
    float yaw_ = 0.5f, pitch_ = 0.42f;
    bool editable_ = true, magnet_ = true, sideView_ = false;
};
}
