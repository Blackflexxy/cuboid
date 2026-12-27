#pragma once
// Private to core/src/import: an object's keyframes as straight segments, and automation lanes built from them.
#include "cuboid/Import.h"
#include <algorithm>
#include <cmath>
namespace cuboid::import {
/// One keyframe with the state it starts from. The state after `arrive` stays until the next segment.
struct Segment { int64_t start, arrive, end; ObjectState from, to; bool switchesOn = false; };
/// Contiguous over the whole master, the same path as stateAt().
std::vector<Segment> segments(const ObjectTrack&, int64_t length);
inline bool isOn(const ObjectState& s) { return s.active && s.gainDb > -100; }
ObjectState at(const Segment&, int64_t sample);

/// A stretch of time in which an object sounds.
struct Interval { int object; int64_t start, end; int pred = -1, succ = -1; };
std::vector<Interval> intervalsOf(int object, const std::vector<Segment>&);

/// Points of one parameter in time order.
class Lane {
public:
    void jump(int64_t at, double v);
    void line(int64_t a, double va, int64_t b, double vb);
    std::vector<ImportPoint> take(double tolerance, std::initializer_list<double> exact = {});
private:
    std::vector<ImportPoint> p_;
};
/// Drops points that lie within `tolerance` of the line between those kept. Points where the value reaches or
/// leaves one of `exact` are always kept.
std::vector<ImportPoint> thin(const std::vector<ImportPoint>&, double tolerance, std::initializer_list<double> exact = {});
double valueAt(const std::vector<ImportPoint>&, double sample);

/// The Sender's lanes for one track.
struct Lanes {
    Lane x, y, z, size, gain, snap, binaural; bool withGain = true;
    void add(const std::vector<Segment>&, int64_t from, int64_t to);
    void finish(ImportTrack&);
};
/// Linear gain relative to `from`, for items.
void itemGain(ImportItem&, const std::vector<Segment>&, int64_t from, int64_t to);

struct VoicePlan { std::vector<Interval> intervals; std::vector<std::vector<int>> chains, voices; int handovers = 0; };
VoicePlan planVoices(const std::vector<std::vector<Segment>>&, uint32_t sampleRate);
}
