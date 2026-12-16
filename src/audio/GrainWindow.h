#pragma once
//  GrainWindow.h — the editable grain window: a smooth curve through five points.
//  P0 = (0,0) and P4 = (1,0) are fixed; the three inner points (x,y) are user-editable.
//  Monotone cubic (PCHIP) interpolation: smooth, never overshoots, always a function of x.
#include <algorithm>
#include <cmath>

namespace grainwin
{
    static constexpr int kInner = 3;

    /** xs/ys: the three inner points. Returns the window value 0..1 at t in 0..1. */
    inline float curveAt (float t, const float* xi, const float* yi) noexcept
    {
        float x[5], y[5];
        x[0] = 0.0f; y[0] = 0.0f;
        for (int i = 0; i < 3; ++i) { x[i + 1] = xi[i]; y[i + 1] = yi[i]; }
        x[4] = 1.0f; y[4] = 0.0f;
        for (int i = 1; i < 5; ++i) x[i] = std::max (x[i], x[i - 1] + 1.0e-3f);   // keep strictly increasing
        if (t <= 0.0f) return 0.0f;
        if (t >= x[4]) return 0.0f;

        float h[4], d[4], m[5];
        for (int i = 0; i < 4; ++i) { h[i] = x[i + 1] - x[i]; d[i] = (y[i + 1] - y[i]) / h[i]; }

        auto sgn = [] (float v) { return v > 0.0f ? 1 : (v < 0.0f ? -1 : 0); };
        for (int i = 1; i < 4; ++i)
        {
            if (d[i - 1] * d[i] <= 0.0f) m[i] = 0.0f;
            else
            {
                const float w1 = 2.0f * h[i] + h[i - 1], w2 = h[i] + 2.0f * h[i - 1];
                m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
            }
        }
        auto endSlope = [&] (float h0, float h1, float d0, float d1)
        {
            float s = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (sgn (s) != sgn (d0)) s = 0.0f;
            else if (sgn (d0) != sgn (d1) && std::abs (s) > 3.0f * std::abs (d0)) s = 3.0f * d0;
            return s;
        };
        m[0] = endSlope (h[0], h[1], d[0], d[1]);
        m[4] = endSlope (h[3], h[2], d[3], d[2]);

        int k = 0;
        while (k < 3 && t > x[k + 1]) ++k;
        const float s  = (t - x[k]) / h[k];
        const float s2 = s * s, s3 = s2 * s;
        const float v  = (2 * s3 - 3 * s2 + 1) * y[k] + (s3 - 2 * s2 + s) * h[k] * m[k]
                       + (-2 * s3 + 3 * s2) * y[k + 1] + (s3 - s2) * h[k] * m[k + 1];
        return std::min (1.0f, std::max (0.0f, v));
    }

    /** The SHAPE knob as a starting point for the curve: 0 = smooth (Hann-like), 1 = nearly rectangular. */
    inline void fromShapeKnob (float shape, float* xi, float* yi) noexcept
    {
        const float alpha = 1.0f + (0.08f - 1.0f) * std::min (1.0f, std::max (0.0f, shape));
        const float h = std::min (0.4f, alpha * 0.5f);
        xi[0] = h;  xi[1] = 0.5f;  xi[2] = 1.0f - h;
        yi[0] = 1.0f; yi[1] = 1.0f; yi[2] = 1.0f;
    }
}
