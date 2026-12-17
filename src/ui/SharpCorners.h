#pragma once
//  SharpCorners.h — XIVA's square-corner look. Every panel, button, label, field and popup is drawn through
//  these wrappers, which keep the old rounded-rectangle call signatures but draw plain rectangles.
//  Set kSharpCorners to false to bring the rounded look back everywhere.
#include <juce_graphics/juce_graphics.h>

namespace xivaSharp
{
    static constexpr bool kSharpCorners = true;

    template <typename T>
    inline void fill (juce::Graphics& g, juce::Rectangle<T> r, float corner)
    {
        if (kSharpCorners) g.fillRect (r.toFloat()); else g.fillRoundedRectangle (r.toFloat(), corner);
    }
    inline void fill (juce::Graphics& g, float x, float y, float w, float h, float corner)
    {
        if (kSharpCorners) g.fillRect (x, y, w, h); else g.fillRoundedRectangle (x, y, w, h, corner);
    }

    template <typename T>
    inline void draw (juce::Graphics& g, juce::Rectangle<T> r, float corner, float thickness)
    {
        if (kSharpCorners) g.drawRect (r.toFloat(), thickness); else g.drawRoundedRectangle (r.toFloat(), corner, thickness);
    }
    inline void draw (juce::Graphics& g, float x, float y, float w, float h, float corner, float thickness)
    {
        if (kSharpCorners) g.drawRect (juce::Rectangle<float> (x, y, w, h), thickness);
        else               g.drawRoundedRectangle (x, y, w, h, corner, thickness);
    }

    template <typename T>
    inline void addRect (juce::Path& p, juce::Rectangle<T> r, float corner)
    {
        if (kSharpCorners) p.addRectangle (r.toFloat()); else p.addRoundedRectangle (r.toFloat(), corner);
    }
    inline void addRect (juce::Path& p, float x, float y, float w, float h, float corner)
    {
        if (kSharpCorners) p.addRectangle (x, y, w, h); else p.addRoundedRectangle (x, y, w, h, corner);
    }
    inline void addRect (juce::Path& p, float x, float y, float w, float h, float cx, float cy)
    {
        if (kSharpCorners) p.addRectangle (x, y, w, h); else p.addRoundedRectangle (x, y, w, h, cx, cy);
    }
    inline void addRect (juce::Path& p, float x, float y, float w, float h, float cx, float cy,
                         bool tl, bool tr, bool bl, bool br)
    {
        if (kSharpCorners) p.addRectangle (x, y, w, h); else p.addRoundedRectangle (x, y, w, h, cx, cy, tl, tr, bl, br);
    }
}
