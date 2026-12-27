#include "CubeView.h"
#include "Look.h"
namespace cuboid {
using juce::Colour; using juce::Graphics; using juce::Point; using juce::Rectangle;
static constexpr float kInset = 22, kPuck = 8, kMagnetPx = 8;

CubeView::CubeView() {
    for (auto* b : {&front_, &side_}) {
        b->setClickingTogglesState(false);
        addAndMakeVisible(b);
    }
    front_.setConnectedEdges(juce::Button::ConnectedOnRight);
    side_.setConnectedEdges(juce::Button::ConnectedOnLeft);
    front_.onClick = [this] { setSideView(false); if (onSideView) onSideView(false); };
    side_.onClick = [this] { setSideView(true); if (onSideView) onSideView(true); };
    setSideView(false);
}
void CubeView::setItems(std::vector<CubeItem> v) { items_ = std::move(v); repaint(); }
void CubeView::setSelected(int id) { if (selected_ != id) { selected_ = id; repaint(); } }
void CubeView::setSideView(bool s) {
    sideView_ = s;
    front_.setToggleState(!s, juce::dontSendNotification);
    side_.setToggleState(s, juce::dontSendNotification);
    repaint();
}
void CubeView::resized() {
    auto r = getLocalBounds().toFloat();
    const float gap = 10;
    if (r.getWidth() > r.getHeight() * 1.25f) {
        plan_ = r.removeFromLeft(juce::jmin(r.getHeight(), r.getWidth() * 0.64f));
        r.removeFromLeft(gap);
        elev_ = r.removeFromBottom(juce::jmin(r.getWidth() * 0.5f + 46, r.getHeight() * 0.5f));
        r.removeFromBottom(gap);
        wire_ = r;
    } else {
        auto low = r.removeFromBottom(juce::jmax(120.0f, r.getHeight() * 0.32f));
        r.removeFromBottom(gap);
        plan_ = r;
        elev_ = low.removeFromLeft(low.getWidth() * 0.55f);
        low.removeFromLeft(gap);
        wire_ = low;
    }
    auto tabs = elev_.toNearestInt().removeFromTop(24).removeFromRight(110).reduced(3);
    front_.setBounds(tabs.removeFromLeft(tabs.getWidth() / 2));
    side_.setBounds(tabs);
}
Rectangle<float> CubeView::room(Pane p) const {
    if (p == Plan) {
        auto r = plan_.reduced(kInset).withTrimmedTop(6);
        const float s = juce::jmin(r.getWidth(), r.getHeight());
        return r.withSizeKeepingCentre(s, s);
    }
    auto r = elev_.withTrimmedTop(24).reduced(kInset, 14);
    const float w = juce::jmin(r.getWidth(), r.getHeight() * 2);
    return r.withSizeKeepingCentre(w, w / 2); // the room is 2 x 2 x 1
}
Point<float> CubeView::toScreen(Pane p, Vec3 v) const {
    const auto r = room(p);
    const double h = p == Elevation && sideView_ ? -v.y : v.x; // side view: front wall on the left
    const double up = p == Plan ? (v.y + 1) / 2 : v.z;
    return {r.getX() + float((h + 1) / 2) * r.getWidth(), r.getBottom() - float(up) * r.getHeight()};
}
Point<float> CubeView::planPoint(Vec3 v) const { return toScreen(Plan, v); }
CubeView::Pane CubeView::paneAt(Point<float> p) const {
    return plan_.contains(p) ? Plan : elev_.contains(p) ? Elevation : wire_.contains(p) ? Wire : None;
}
const CubeItem* CubeView::find(int id) const {
    for (auto& i : items_) if (i.id == id) return &i;
    return nullptr;
}
int CubeView::hit(Pane pane, Point<float> p) const {
    if (pane == None) return -1;
    int best = -1; float bestD = 14;
    for (auto& i : items_) {
        float d = p.getDistanceFrom(pane == Wire ? project(i.pos) : toScreen(pane, i.pos));
        if (i.id == selected_) d -= 3; // prefer the selected one when they overlap
        if (d < bestD) { bestD = d; best = i.id; }
    }
    return best;
}
void CubeView::mouseMove(const juce::MouseEvent& e) {
    const auto p = paneAt(e.position);
    setMouseCursor(hit(p, e.position) >= 0 ? juce::MouseCursor::PointingHandCursor
                   : p == Wire             ? juce::MouseCursor::DraggingHandCursor
                                           : juce::MouseCursor::NormalCursor);
}
void CubeView::mouseDown(const juce::MouseEvent& e) {
    dragPane_ = paneAt(e.position);
    last_ = e.position;
    dragId_ = -1;
    int id = hit(dragPane_, e.position);
    // With a single source a click anywhere in the room picks it up.
    if (id < 0 && editable_ && (dragPane_ == Plan || dragPane_ == Elevation) && room(dragPane_).expanded(kInset).contains(e.position))
        id = selected_;
    if (id < 0) return;
    if (id != selected_) { setSelected(id); if (onSelect) onSelect(id); }
    if (!editable_ || dragPane_ == Wire) return;
    const auto* it = find(id);
    if (!it) return;
    dragId_ = id;
    virtual_ = toScreen(dragPane_, it->pos);
    if (onDragStart) onDragStart(id);
    if (virtual_.getDistanceFrom(e.position) > 14) { virtual_ = e.position; mouseDrag(e); }
}
void CubeView::mouseDrag(const juce::MouseEvent& e) {
    const auto delta = e.position - last_;
    last_ = e.position;
    if (dragPane_ == Wire) {
        yaw_ += delta.x * 0.01f;
        pitch_ = juce::jlimit(0.0f, 1.5f, pitch_ + delta.y * 0.01f);
        repaint(wire_.toNearestInt());
        return;
    }
    if (dragId_ < 0) return;
    const auto* it = find(dragId_);
    if (!it) return;
    const bool fine = e.mods.isShiftDown();
    virtual_ += fine ? delta * 0.1f : delta;
    const auto r = room(dragPane_);
    // Clamp what we act on but remember the overshoot, so the item stays under the pointer.
    auto axis = [&](float px, float lo, float len, std::initializer_list<double> stops) {
        double f = juce::jlimit(0.0, 1.0, double(px - lo) / len);
        if (magnet_ && !fine)
            for (double s : stops) if (std::abs(f - s) * len < kMagnetPx) f = s;
        return f;
    };
    const double h = axis(virtual_.x, r.getX(), r.getWidth(), {0.0, 0.5, 1.0}) * 2 - 1;
    const double v = axis(r.getBottom() - virtual_.y, 0, r.getHeight(), {0.0, 0.5, 1.0});
    Vec3 p = it->pos;
    CubeAxes a;
    if (dragPane_ == Plan) { p.x = h; p.y = v * 2 - 1; a = {true, true, false}; }
    else if (sideView_) { p.y = -h; p.z = v; a = {false, true, true}; }
    else { p.x = h; p.z = v; a = {true, false, true}; }
    if (onDrag) onDrag(dragId_, p, a);
}
void CubeView::mouseUp(const juce::MouseEvent&) {
    if (dragId_ >= 0 && onDragEnd) onDragEnd(dragId_);
    dragId_ = -1; dragPane_ = None;
}
void CubeView::mouseDoubleClick(const juce::MouseEvent& e) {
    const auto p = paneAt(e.position);
    if (p == Wire) { yaw_ = 0.5f; pitch_ = 0.42f; repaint(); return; }
    if (editable_ && selected_ >= 0 && onReset) onReset(selected_);
}
Point<float> CubeView::project(Vec3 v) const {
    const float s = juce::jmin(wire_.getWidth(), wire_.getHeight() * 1.15f) * 0.29f;
    const float x = float(v.x), y = float(v.y), z = float(v.z) - 0.5f;
    const float cx = std::cos(yaw_), sx = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const float rx = x * cx - y * sx, ry = x * sx + y * cx;
    const float depth = ry * cp - z * sp, up = ry * sp + z * cp;
    const float persp = 5.5f / (5.5f + depth);
    return {wire_.getCentreX() + rx * s * persp, wire_.getCentreY() + 6 - up * s * persp};
}
void CubeView::drawItem(Graphics& g, const CubeItem& i, Point<float> p, float scale, Rectangle<float> bounds) const {
    const auto c = i.dim ? i.colour.withMultipliedAlpha(0.35f) : i.colour;
    const bool sel = i.id == selected_;
    if (i.handle) {
        g.setColour(theme::text.withAlpha(0.6f));
        g.drawLine(p.x - 5, p.y, p.x + 5, p.y, 1.2f);
        g.drawLine(p.x, p.y - 5, p.x, p.y + 5, 1.2f);
        return;
    }
    const float r = kPuck * scale;
    const auto dot = Rectangle<float>(r * 2, r * 2).withCentre(p);
    g.setColour(c);
    g.fillEllipse(dot);
    if (sel) { g.setColour(theme::text); g.drawEllipse(dot.expanded(3), 1.5f); }
    if (i.label.isEmpty() || scale < 0.9f) return;
    // Beside the puck, on whichever side has room.
    g.setFont(juce::FontOptions(12.0f));
    const float w = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), i.label) + 4;
    const bool left = p.x + r + 5 + w > bounds.getRight();
    Rectangle<float> t(left ? p.x - r - 5 - w : p.x + r + 5, p.y - 8, w, 16);
    g.setColour(sel ? theme::text : theme::text.withAlpha(i.dim ? 0.35f : 0.75f));
    g.drawText(i.label, t.constrainedWithin(bounds), left ? juce::Justification::centredRight : juce::Justification::centredLeft, false);
}
void CubeView::drawPane(Graphics& g, Pane pane) const {
    const auto area = pane == Plan ? plan_ : elev_;
    const auto r = room(pane);
    g.setColour(theme::panel);
    g.fillRoundedRectangle(area, 5);
    g.setColour(theme::field);
    g.fillRect(r);
    g.setColour(theme::line.withAlpha(0.55f));
    for (int i = 1; i < 8; ++i) {
        const float x = r.getX() + r.getWidth() * float(i) / 8;
        g.drawVerticalLine(juce::roundToInt(x), r.getY(), r.getBottom());
        if (pane == Plan) g.drawHorizontalLine(juce::roundToInt(r.getY() + r.getHeight() * float(i) / 8), r.getX(), r.getRight());
        else if (i < 4) g.drawHorizontalLine(juce::roundToInt(r.getY() + r.getHeight() * float(i) / 4), r.getX(), r.getRight());
    }
    g.setColour(theme::lineStrong);
    g.drawVerticalLine(juce::roundToInt(r.getCentreX()), r.getY(), r.getBottom());
    if (pane == Plan) g.drawHorizontalLine(juce::roundToInt(r.getCentreY()), r.getX(), r.getRight());
    g.drawRect(r, 1.2f);
    g.setColour(theme::dim);
    g.setFont(juce::FontOptions(11.0f));
    auto text = [&](const char* s, Rectangle<float> b, juce::Justification j) { g.drawText(s, b, j, false); };
    if (pane == Plan) {
        text("FRONT", {r.getX(), r.getY() - 20, r.getWidth(), 14}, juce::Justification::centred);
        text("BACK", {r.getX(), r.getBottom() + 5, r.getWidth(), 14}, juce::Justification::centred);
        text("L", {r.getX() - 18, r.getCentreY() - 7, 14, 14}, juce::Justification::centred);
        text("R", {r.getRight() + 4, r.getCentreY() - 7, 14, 14}, juce::Justification::centred);
        text("TOP VIEW", {area.getX() + 8, area.getY() + 5, 100, 14}, juce::Justification::centredLeft);
        g.setColour(theme::line);
        const auto head = Rectangle<float>(20, 20).withCentre(r.getCentre());
        g.drawEllipse(head, 1.2f);
        g.drawLine(r.getCentreX(), head.getY() - 4, r.getCentreX(), head.getY(), 2);
    } else {
        text(sideView_ ? "SIDE VIEW" : "FRONT VIEW", {area.getX() + 8, area.getY() + 5, 90, 14}, juce::Justification::centredLeft);
        text(sideView_ ? "F" : "L", {r.getX() - 18, r.getCentreY() - 7, 14, 14}, juce::Justification::centred);
        text(sideView_ ? "B" : "R", {r.getRight() + 4, r.getCentreY() - 7, 14, 14}, juce::Justification::centred);
    }
    for (int pass = 0; pass < 2; ++pass) // selected item last, on top
        for (auto& i : items_) {
            if ((i.id == selected_) != (pass == 1)) continue;
            const auto p = toScreen(pane, i.pos);
            if (i.size > 0 && !i.handle) {
                const float s = float(i.size) * r.getWidth() * 0.5f;
                Graphics::ScopedSaveState save(g);
                g.reduceClipRegion(r.toNearestInt());
                g.setColour(i.colour.withAlpha(0.13f));
                g.fillRect(Rectangle<float>(s * 2, s * 2).withCentre(p));
                g.setColour(i.colour.withAlpha(0.35f));
                g.drawRect(Rectangle<float>(s * 2, s * 2).withCentre(p), 1.0f);
            }
            drawItem(g, i, p, pane == Plan ? 1.0f : 0.8f, area);
        }
}
void CubeView::drawWire(Graphics& g) const {
    g.setColour(theme::panel);
    g.fillRoundedRectangle(wire_, 5);
    Graphics::ScopedSaveState save(g);
    g.reduceClipRegion(wire_.toNearestInt());
    auto line = [&](Vec3 a, Vec3 b, Colour c, float w) { g.setColour(c); g.drawLine({project(a), project(b)}, w); };
    for (int i = 1; i < 4; ++i) {
        const double t = -1 + i * 0.5;
        line({t, -1, 0}, {t, 1, 0}, theme::line, 0.8f);
        line({-1, t, 0}, {1, t, 0}, theme::line, 0.8f);
    }
    for (double z : {0.0, 1.0}) {
        line({-1, -1, z}, {1, -1, z}, theme::lineStrong, 1.1f);
        line({-1, -1, z}, {-1, 1, z}, theme::lineStrong, 1.1f);
        line({1, -1, z}, {1, 1, z}, theme::lineStrong, 1.1f);
        line({-1, 1, z}, {1, 1, z}, theme::dim, 1.8f); // front wall reads as heavier
    }
    for (double x : {-1.0, 1.0}) for (double y : {-1.0, 1.0}) line({x, y, 0}, {x, y, 1}, y > 0 ? theme::dim : theme::lineStrong, y > 0 ? 1.8f : 1.1f);
    g.setColour(theme::dim);
    g.setFont(juce::FontOptions(11.0f));
    g.drawText("FRONT", Rectangle<float>(50, 14).withCentre(project({0, 1, 1}) - Point<float>(0, 10)), juce::Justification::centred, false);
    g.drawText("3D", wire_.withTrimmedLeft(8).withTrimmedTop(5).removeFromTop(14), juce::Justification::centredLeft, false);
    for (auto& i : items_) {
        if (i.handle) continue;
        const auto p = project(i.pos), floor = project({i.pos.x, i.pos.y, 0});
        g.setColour(i.colour.withAlpha(i.dim ? 0.2f : 0.5f));
        g.drawLine({floor, p}, 1.0f);
        g.drawEllipse(Rectangle<float>(6, 3).withCentre(floor), 1.0f);
        drawItem(g, i, p, 0.7f, wire_);
    }
}
void CubeView::paint(Graphics& g) { drawPane(g, Plan); drawPane(g, Elevation); drawWire(g); }
}
