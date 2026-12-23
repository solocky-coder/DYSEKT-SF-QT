#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

/** Automatic seamless-loop detection (off the audio thread).
    Candidate loop points are positive-going zero crossings of the L+R mix inside a start region and an
    end region. Each candidate is ranked by how close its local level is to the sustained level, the best
    few are kept, and every start/end pair is scored by the normalised squared difference of the waveform
    around both points on all channels (a window after AND before each point, so the seam is continuous).
    The caller applies a short equal-power crossfade on top. */
namespace LoopFinder
{
    struct Result
    {
        bool  found = false;
        int64_t start = 0, end = 0;   ///< frame offsets inside the analysed buffer
        float quality = 0.0f;         ///< 0 (poor) .. 1 (near-identical either side of the seam)
    };

    inline Result find (const juce::AudioBuffer<float>& buf, int maxCandidates = 60)
    {
        Result best;
        const int n  = buf.getNumSamples();
        const int nc = buf.getNumChannels();
        constexpr int half = 256;                 // window reaches half frames either side of a point
        if (n < 4096 || nc < 1) return best;

        auto mixAt = [&] (int i)
        {
            float s = 0.0f;
            for (int c = 0; c < nc; ++c) s += buf.getSample (c, i);
            return s / (float) nc;
        };

        const int s0 = juce::jmax (half + 1, (int) (n * 0.20)), s1 = (int) (n * 0.40);
        const int e0 = (int) (n * 0.70),                         e1 = juce::jmin (n - half - 1, (int) (n * 0.95));
        if (s1 <= s0 || e1 <= e0) return best;

        // Sustained level: RMS of the middle-to-late body of the sample.
        double acc = 0.0; int cnt = 0;
        for (int i = (int) (n * 0.30); i < (int) (n * 0.90); ++i) { const float m = mixAt (i); acc += (double) m * m; ++cnt; }
        const float bodyRms = cnt > 0 ? (float) std::sqrt (acc / cnt) : 0.0f;
        if (bodyRms < 1.0e-4f) return best;       // silence

        auto localRms = [&] (int i)
        {
            double a = 0.0;
            for (int k = -half; k < half; ++k) { const float m = mixAt (i + k); a += (double) m * m; }
            return (float) std::sqrt (a / (2 * half));
        };

        auto gather = [&] (int from, int to)
        {
            std::vector<std::pair<float, int>> cand;
            float prev = mixAt (from - 1);
            for (int i = from; i < to; ++i)
            {
                const float cur = mixAt (i);
                if (prev <= 0.0f && cur > 0.0f)
                    cand.emplace_back (std::abs (localRms (i) - bodyRms), i);
                prev = cur;
            }
            std::sort (cand.begin(), cand.end());
            if ((int) cand.size() > maxCandidates) cand.resize ((size_t) maxCandidates);
            std::vector<int> out;
            for (auto& c : cand) out.push_back (c.second);
            return out;
        };

        const auto starts = gather (s0, s1);
        const auto ends   = gather (e0, e1);
        if (starts.empty() || ends.empty()) return best;

        float lowest = std::numeric_limits<float>::max();
        for (int s : starts)
        {
            for (int e : ends)
            {
                double err = 0.0, energy = 1.0e-9;
                for (int c = 0; c < nc; ++c)
                {
                    const float* d = buf.getReadPointer (c);
                    for (int k = -half; k < half; ++k)
                    {
                        const float a = d[s + k], b = d[e + k];
                        const float df = a - b;
                        err += (double) df * df;
                        energy += (double) a * a + (double) b * b;
                    }
                }
                const float score = (float) (err / energy);   // 0 identical .. ~2 uncorrelated
                if (score < lowest) { lowest = score; best.start = s; best.end = e; }
            }
        }

        best.quality = juce::jlimit (0.0f, 1.0f, 1.0f - lowest);
        best.found   = lowest < 0.35f;   // worse than this = no clean loop in this material
        return best;
    }
}
