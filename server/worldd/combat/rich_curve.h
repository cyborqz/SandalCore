// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/rich_curve.h
//
//  A float curve of the design data (a CurveFloat's keys), evaluated as the game does: constant and linear segments as they are, and a cubic segment as a Bezier through its keys' tangents.
//  A cubic segment whose keys carry weighted tangents (a weight mode of Arrive, Leave or Both) is the game's two-key weighted evaluation: the handles' lengths are the weights and their
//  directions the tangents' angles, so the curve in time is a Bezier too, and the value at a time is the one at the parameter that puts the curve's time there (the game solves a cubic for it
//  and takes the greatest root in 0..1).  An unweighted side of such a segment has the length the plain cubic has: a third of the segment's width along the tangent.
//
//  Before the first key and after the last the curve holds that key's value (the data's extrapolation is constant; the table reader holds anything else).  Header only.
// ============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace aoc::worldd::combat {

struct RichCurveKey {
    enum Interp : int { Linear = 0, Constant = 1, Cubic = 2 };
    enum Weight : int { None = 0, Arrive = 1, Leave = 2, Both = 3 };
    double time = 0, value = 0;
    int    interp = Linear;
    double arrive = 0, leave = 0;               // the tangents (slopes)
    double arrive_weight = 0, leave_weight = 0; // the weights (lengths of the handles), used by the sides the weight mode names
    int    weight_mode = None;
};

namespace rich_curve_detail {

inline double lerp(double a, double b, double x) { return a + x * (b - a); }

/// The Bezier of four control values at `x` in 0..1, by three levels of linear interpolation (the game's BezierInterp).
inline double bezier(double p0, double p1, double p2, double p3, double x) {
    const double p01 = lerp(p0, p1, x), p12 = lerp(p1, p2, x), p23 = lerp(p2, p3, x);
    return lerp(lerp(p01, p12, x), lerp(p12, p23, x), x);
}

/// The real roots of c[0] + c[1] x + c[2] x^2 + c[3] x^3 = 0 (the game's SolveCubic: one root when the polynomial has one real root, else the three).
inline int solve_cubic(const double c[4], double out[3]) {
    constexpr double kEps = 1e-12;
    const double pi = 3.14159265358979323846;
    if (std::fabs(c[3]) < kEps) {
        // a quadratic, a line, or nothing
        if (std::fabs(c[2]) < kEps) {
            if (std::fabs(c[1]) < kEps) return 0;
            out[0] = -c[0] / c[1];
            return 1;
        }
        const double d = c[1] * c[1] - 4.0 * c[2] * c[0];
        if (d < 0) return 0;
        const double s = std::sqrt(d);
        out[0] = (-c[1] + s) / (2.0 * c[2]);
        out[1] = (-c[1] - s) / (2.0 * c[2]);
        return d == 0 ? 1 : 2;
    }
    const double a = c[2] / c[3], b = c[1] / c[3], cc = c[0] / c[3];
    const double q = (a * a - 3.0 * b) / 9.0;
    const double r = (2.0 * a * a * a - 9.0 * a * b + 27.0 * cc) / 54.0;
    const double q3 = q * q * q;
    if (r * r < q3) {
        const double theta = std::acos(std::clamp(r / std::sqrt(q3), -1.0, 1.0));
        const double m = -2.0 * std::sqrt(q);
        out[0] = m * std::cos(theta / 3.0) - a / 3.0;
        out[1] = m * std::cos((theta + 2.0 * pi) / 3.0) - a / 3.0;
        out[2] = m * std::cos((theta - 2.0 * pi) / 3.0) - a / 3.0;
        return 3;
    }
    double e = std::cbrt(std::fabs(r) + std::sqrt(r * r - q3));
    if (r > 0) e = -e;
    const double f = e == 0 ? 0.0 : q / e;
    out[0] = e + f - a / 3.0;
    return 1;
}

/// The value at `t` of the cubic segment from `k0` to `k1` with weighted handles.
inline double weighted_segment(const RichCurveKey& k0, const RichCurveKey& k1, double t) {
    const double diff = k1.time - k0.time;
    const double third = 1.0 / 3.0;
    // the leaving handle of the first key and the arriving handle of the second: a weighted side has the weight's length, an unweighted one a third of the plain cubic's tangent vector
    const double leave_angle = std::atan(k0.leave), arrive_angle = std::atan(k1.arrive);
    const bool leave_weighted = k0.weight_mode == RichCurveKey::Leave || k0.weight_mode == RichCurveKey::Both;
    const bool arrive_weighted = k1.weight_mode == RichCurveKey::Arrive || k1.weight_mode == RichCurveKey::Both;
    const double leave_len = leave_weighted ? k0.leave_weight : std::sqrt(diff * k0.leave * diff * k0.leave + diff * diff) * third;
    const double arrive_len = arrive_weighted ? k1.arrive_weight : std::sqrt(diff * k1.arrive * diff * k1.arrive + diff * diff) * third;
    const double cp0x = k0.time + std::cos(leave_angle) * leave_len, cp0y = k0.value + std::sin(leave_angle) * leave_len;
    const double cp1x = k1.time - std::cos(arrive_angle) * arrive_len, cp1y = k1.value - std::sin(arrive_angle) * arrive_len;
    // the curve in time, as a Bezier of the four times scaled to 0..1: its parameter at `t`
    const double x1 = (cp0x - k0.time) / diff, x2 = (cp1x - k0.time) / diff;
    const double a = (t - k0.time) / diff;
    // B(s) = 3 x1 s (1-s)^2 + 3 x2 s^2 (1-s) + s^3, so the cubic is  -a + 3 x1 s + (3 x2 - 6 x1) s^2 + (1 - 3 x2 + 3 x1) s^3
    double coeff[4] = {-a, 3.0 * x1, 3.0 * x2 - 6.0 * x1, 1.0 - 3.0 * x2 + 3.0 * x1};
    double roots[3] = {0, 0, 0};
    const int n = solve_cubic(coeff, roots);
    double s = a;
    if (n == 1) {
        s = roots[0];
    } else if (n > 1) {
        double best = -1e308;
        for (int i = 0; i < n; ++i) {
            const double r = roots[i];
            if ((r > 0.0 || std::fabs(r) <= 1e-8) && (r < 1.0 || std::fabs(r - 1.0) <= 1e-8) && (best < 0.0 || r > best)) best = r;
        }
        if (best > -1e307) s = best;
    }
    return bezier(k0.value, cp0y, cp1y, k1.value, s);
}

}  // namespace rich_curve_detail

/// The curve's value at `t` (0 for a curve with no key).
inline double eval_rich_curve(const std::vector<RichCurveKey>& keys, double t) {
    if (keys.empty()) return 0.0;
    if (keys.size() < 2 || t <= keys.front().time) return keys.front().value;
    if (t >= keys.back().time) return keys.back().value;
    size_t next = 1;
    while (next < keys.size() - 1 && t >= keys[next].time) ++next;   // (the first key after t)
    const RichCurveKey& k0 = keys[next - 1];
    const RichCurveKey& k1 = keys[next];
    if (k0.interp == RichCurveKey::Constant) return k0.value;
    const double diff = k1.time - k0.time;
    if (k0.interp == RichCurveKey::Linear) return k0.value + (t - k0.time) / diff * (k1.value - k0.value);
    if (!(diff > 0)) return k0.value;
    const bool weighted = k0.weight_mode != RichCurveKey::None || k1.weight_mode != RichCurveKey::None;
    if (weighted) return rich_curve_detail::weighted_segment(k0, k1, t);
    const double alpha = (t - k0.time) / diff;
    const double third = 1.0 / 3.0;
    return rich_curve_detail::bezier(k0.value, k0.value + k0.leave * diff * third, k1.value - k1.arrive * diff * third, k1.value, alpha);
}

}  // namespace aoc::worldd::combat
