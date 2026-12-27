#include "Panner.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>
namespace cuboid::render {
namespace {
constexpr double pi = std::numbers::pi;
/// Integral of cos^2(pi t / 2) from 0 to u.
double cos2Integral(double u) noexcept { return u / 2 + std::sin(pi * u) / (2 * pi); }

/// Power share of each node (ascending) for a source spread evenly over [a, b]; the shares sum to 1.
void share(const double* node, int n, double a, double b, double* w) noexcept {
    std::fill_n(w, n, 0.0);
    if (n == 1) { w[0] = 1; return; }
    if (b - a < 1e-5) {
        const double p = (a + b) / 2;
        if (p <= node[0]) { w[0] = 1; return; }
        if (p >= node[n - 1]) { w[n - 1] = 1; return; }
        int i = 0;
        while (p >= node[i + 1]) ++i;
        const double c = std::cos(pi / 2 * (p - node[i]) / (node[i + 1] - node[i]));
        w[i] = c * c;
        w[i + 1] = 1 - c * c;
        return;
    }
    // Beyond the outermost speakers the outermost one plays alone.
    w[0] += std::max(0.0, std::min(b, node[0]) - a);
    w[n - 1] += std::max(0.0, b - std::max(a, node[n - 1]));
    for (int i = 0; i + 1 < n; ++i) {
        const double p = std::max(a, node[i]), q = std::min(b, node[i + 1]), h = node[i + 1] - node[i];
        if (q <= p) continue;
        const double c = h * (cos2Integral((q - node[i]) / h) - cos2Integral((p - node[i]) / h));
        w[i] += c;
        w[i + 1] += (q - p) - c;
    }
    for (int i = 0; i < n; ++i) w[i] = std::max(0.0, w[i] / (b - a));
}
double finite(double v, double fallback) noexcept { return std::isfinite(v) ? v : fallback; }
double sq(double v) noexcept { return v * v; }
}

Panner::Panner(std::span<const Vec3> s, int skip) : count(int(s.size())) {
    std::vector<int> order;
    for (int i = 0; i < count; ++i) if (i != skip) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const Vec3 &p = s[size_t(a)], &q = s[size_t(b)];
        return p.z != q.z ? p.z < q.z : p.y != q.y ? p.y < q.y : p.x < q.x;
    });
    for (int ch : order) {
        const Vec3& p = s[size_t(ch)];
        if (layers == 0 || z[layers - 1] != p.z) { assert(layers < 2); z[layers++] = p.z; }
        Layer& l = layer[layers - 1];
        if (l.n == 0 || l.y[l.n - 1] != p.y) { assert(l.n < 4); l.y[l.n++] = p.y; }
        Row& r = l.row[l.n - 1];
        assert(r.n < 4);
        r.x[r.n] = p.x;
        r.ch[r.n++] = ch;
    }
}

void Panner::gains(const Vec3& pos, double size, bool snap, float* out) const noexcept {
    std::fill_n(out, count, 0.0f);
    const Vec3 p = clampToRoom({finite(pos.x, 0), finite(pos.y, 1), finite(pos.z, 0)});
    size = std::clamp(finite(size, 0), 0.0, 1.0);
    if (snap) {
        // Distance to the area each layer covers, so a cube corner counts as "on" its corner speaker.
        double best = 1e9;
        int ch = -1;
        for (int l = 0; l < layers; ++l) {
            const Layer& L = layer[l];
            const double y = std::clamp(p.y, L.y[0], L.y[L.n - 1]), dz = layers > 1 ? sq(p.z - z[l]) : 0;
            for (int r = 0; r < L.n; ++r)
                for (int i = 0; i < L.row[r].n; ++i) {
                    const Row& R = L.row[r];
                    const double d = dz + sq(y - L.y[r]) + sq(std::clamp(p.x, R.x[0], R.x[R.n - 1]) - R.x[i]);
                    if (d < best - 1e-12) { best = d; ch = R.ch[i]; }
                }
        }
        if (ch >= 0) out[ch] = 1;
        return;
    }
    // Size spreads the source evenly over a box around it, cut off at the walls. The box law and the
    // level trim are simple fits to measurements of a reference renderer (see tests/render/oracle.py).
    const double w = size > 0 ? 2 * std::pow(size, 1.2) : 0, h = 0.9 * size;
    const double level = size > 0 ? std::pow(10.0, -1.2 * size / 20) : 1;
    double wz[2], wy[4], wx[4];
    share(z, layers, std::max(0.0, p.z - h), std::min(1.0, p.z + h), wz);
    for (int l = 0; l < layers; ++l) {
        if (wz[l] <= 0) continue;
        const Layer& L = layer[l];
        share(L.y, L.n, std::max(-1.0, p.y - w), std::min(1.0, p.y + w), wy);
        for (int r = 0; r < L.n; ++r) {
            if (wy[r] <= 0) continue;
            const Row& R = L.row[r];
            share(R.x, R.n, std::max(-1.0, p.x - w), std::min(1.0, p.x + w), wx);
            for (int i = 0; i < R.n; ++i) out[R.ch[i]] = float(level * std::sqrt(wz[l] * wy[r] * wx[i]));
        }
    }
}
}
