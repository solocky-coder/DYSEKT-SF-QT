#pragma once
//  GranularPresets.h — factory + user presets for the granular player.
//  A preset stores the grain character (not the source position / volume / pan / channel).
#include <juce_core/juce_core.h>
#include <vector>

struct GranularPreset
{
    juce::String name;
    float jitter = 0.05f, grainMs = 80.0f, density = 20.0f, tune = 0.0f, spread = 0.0f, stereo = 0.3f;
    float attackMs = 10.0f, releaseMs = 250.0f;
    float scan = 0.0f;
    float wx[3] { 0.4f, 0.5f, 0.6f };
    float wy[3] { 1.0f, 1.0f, 1.0f };
};

namespace granular_presets
{
    inline std::vector<GranularPreset> factory()
    {
        auto mk = [] (const char* n, float jit, float ms, float dens, float tune, float spread, float stereo,
                      float atk, float rel, std::initializer_list<float> x, std::initializer_list<float> y)
        {
            GranularPreset p;
            p.name = n; p.jitter = jit; p.grainMs = ms; p.density = dens; p.tune = tune; p.spread = spread;
            p.stereo = stereo; p.attackMs = atk; p.releaseMs = rel;
            int i = 0; for (float v : x) p.wx[i++] = v;
            i = 0;     for (float v : y) p.wy[i++] = v;
            return p;
        };
        const auto smoothX = { 0.25f, 0.5f, 0.75f };  const auto smoothY = { 0.5f, 1.0f, 0.5f };
        const auto hardX   = { 0.05f, 0.5f, 0.95f };  const auto hardY   = { 1.0f, 1.0f, 1.0f };

        std::vector<GranularPreset> v;
        v.push_back (mk ("Smooth Cloud",  0.30f, 200, 40, 0,   0.4f, 0.7f,  60, 800, smoothX, smoothY));
        v.push_back (mk ("Frozen Moment", 0.02f, 120, 60, 0,   0.0f, 0.5f, 400, 1500, smoothX, smoothY));
        v.push_back (mk ("Stutter Gate",  0.00f,  40, 12, 0,   0.0f, 0.2f,   2, 120, hardX, hardY));
        v.push_back (mk ("Dust",          0.80f,  15,  8, 0,   0.8f, 1.0f,   5, 200, { 0.1f, 0.5f, 0.9f }, { 0.9f, 1.0f, 0.9f }));
        v.push_back (mk ("Reverse Swell", 0.10f, 150, 25, 0,   0.1f, 0.5f,  30, 400, { 0.4f, 0.8f, 0.97f }, { 0.2f, 0.9f, 1.0f }));
        v.push_back (mk ("Pluck Machine", 0.05f,  60, 30, 0,   0.0f, 0.3f,   2, 150, { 0.03f, 0.15f, 0.5f }, { 1.0f, 0.6f, 0.15f }));
        v.push_back (mk ("Shimmer",       0.20f,  90, 50, 12,  0.3f, 0.8f, 120, 1200, smoothX, smoothY));
        v.push_back (mk ("Sub Drone",     0.05f, 300, 15, -12, 0.1f, 0.6f, 500, 3000, smoothX, smoothY));
        auto set = [&v] (const char* n, float sc) { for (auto& p : v) if (p.name == n) p.scan = sc; };
        set ("Smooth Cloud", 0.25f);  set ("Reverse Swell", -0.5f);  set ("Shimmer", 0.15f);  set ("Dust", 0.1f);
        return v;
    }

    inline juce::File userFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("DunSoft").getChildFile ("XIVA").getChildFile ("granular_presets.xml");
    }

    inline std::vector<GranularPreset> loadUser()
    {
        std::vector<GranularPreset> out;
        if (auto xml = juce::XmlDocument::parse (userFile()))
            for (auto* e : xml->getChildWithTagNameIterator ("PRESET"))
            {
                GranularPreset p;
                p.name     = e->getStringAttribute ("name");
                p.jitter   = (float) e->getDoubleAttribute ("jitter",  p.jitter);
                p.grainMs  = (float) e->getDoubleAttribute ("grainMs", p.grainMs);
                p.density  = (float) e->getDoubleAttribute ("density", p.density);
                p.tune     = (float) e->getDoubleAttribute ("tune",    p.tune);
                p.spread   = (float) e->getDoubleAttribute ("spread",  p.spread);
                p.stereo   = (float) e->getDoubleAttribute ("stereo",  p.stereo);
                p.attackMs = (float) e->getDoubleAttribute ("attackMs",  p.attackMs);
                p.releaseMs = (float) e->getDoubleAttribute ("releaseMs", p.releaseMs);
                p.scan      = (float) e->getDoubleAttribute ("scan", 0.0);
                for (int i = 0; i < 3; ++i)
                {
                    p.wx[i] = (float) e->getDoubleAttribute ("wx" + juce::String (i), p.wx[i]);
                    p.wy[i] = (float) e->getDoubleAttribute ("wy" + juce::String (i), p.wy[i]);
                }
                if (p.name.isNotEmpty()) out.push_back (p);
            }
        return out;
    }

    /** Adds (or replaces, by name) a user preset and writes the file. */
    inline void saveUser (const GranularPreset& preset)
    {
        auto all = loadUser();
        bool replaced = false;
        for (auto& p : all) if (p.name == preset.name) { p = preset; replaced = true; }
        if (! replaced) all.push_back (preset);

        juce::XmlElement root ("GRANULAR_PRESETS");
        for (const auto& p : all)
        {
            auto* e = root.createNewChildElement ("PRESET");
            e->setAttribute ("name", p.name);
            e->setAttribute ("jitter", p.jitter);   e->setAttribute ("grainMs", p.grainMs);
            e->setAttribute ("density", p.density); e->setAttribute ("tune", p.tune);
            e->setAttribute ("spread", p.spread);   e->setAttribute ("stereo", p.stereo);
            e->setAttribute ("attackMs", p.attackMs); e->setAttribute ("releaseMs", p.releaseMs);
            e->setAttribute ("scan", p.scan);
            for (int i = 0; i < 3; ++i)
            {
                e->setAttribute ("wx" + juce::String (i), p.wx[i]);
                e->setAttribute ("wy" + juce::String (i), p.wy[i]);
            }
        }
        const auto f = userFile();
        f.getParentDirectory().createDirectory();
        root.writeTo (f);
    }
}
