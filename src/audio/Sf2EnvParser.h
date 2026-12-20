#pragma once
// Reads the AUTHORED volume-envelope (attack / decay / sustain / release) of every preset
// straight from an SF2 file's pdta chunks, so the SF2 player's envelope knobs can show and
// edit real seconds. FluidSynth only lets us add offsets to the authored generators and
// does not expose their values, hence this small standalone reader.
//
// For each preset the representative zone is the first instrument zone that covers middle C
// (or the first zone with a sample). Generators sum like the SF2 spec: instrument-level
// value (global zone overridden by the local zone) + preset-level offset.
#include <juce_core/juce_core.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace sf2env
{
    struct Authored
    {
        float attackSec  { 0.001f };
        float decaySec   { 0.001f };
        float sustainPct { 100.0f };   // level 0..100 % (100 = no attenuation)
        float releaseSec { 0.001f };
    };

    inline uint32_t key (int bank, int preset) noexcept { return ((uint32_t) bank << 16) | (uint32_t) (preset & 0xFFFF); }

    namespace detail
    {
        inline int u16 (const uint8_t* p) noexcept { return p[0] | (p[1] << 8); }
        inline int i16 (const uint8_t* p) noexcept { return (int16_t) (p[0] | (p[1] << 8)); }
        inline uint32_t u32 (const uint8_t* p) noexcept { return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24); }

        struct Chunk { const uint8_t* p { nullptr }; size_t size { 0 }; };

        struct Zone
        {
            int lo { 0 }, hi { 127 };
            int ref { -1 };           // instrument index (preset zones) / sampleID (instrument zones) via isSample
            bool isSample { false };
            bool has[4] { false, false, false, false };   // attack(34) decay(36) sustain(37) release(38)
            int  val[4] { 0, 0, 0, 0 };
        };

        inline Zone readZone (const Chunk& gen, int g0, int g1)
        {
            Zone z;
            for (int g = g0; g < g1 && (size_t) (g + 1) * 4 <= gen.size; ++g)
            {
                const uint8_t* p = gen.p + (size_t) g * 4;
                const int op = u16 (p);
                switch (op)
                {
                    case 43: z.lo = p[2]; z.hi = p[3]; break;
                    case 41: z.ref = u16 (p + 2); break;
                    case 53: z.ref = u16 (p + 2); z.isSample = true; break;
                    case 34: z.has[0] = true; z.val[0] = i16 (p + 2); break;
                    case 36: z.has[1] = true; z.val[1] = i16 (p + 2); break;
                    case 37: z.has[2] = true; z.val[2] = i16 (p + 2); break;
                    case 38: z.has[3] = true; z.val[3] = i16 (p + 2); break;
                    default: break;
                }
            }
            return z;
        }

        // Pick the zone covering middle C, else the first one.
        inline int pickZone (const std::vector<Zone>& zones)
        {
            for (size_t i = 0; i < zones.size(); ++i)
                if (zones[i].lo <= 60 && 60 <= zones[i].hi) return (int) i;
            return zones.empty() ? -1 : 0;
        }
    }

    inline std::map<uint32_t, Authored> parse (const juce::File& file)
    {
        using namespace detail;
        std::map<uint32_t, Authored> out;

        juce::FileInputStream in (file);
        if (! in.openedOk()) return out;

        char hdr[12];
        if (in.read (hdr, 12) != 12 || std::memcmp (hdr, "RIFF", 4) != 0 || std::memcmp (hdr + 8, "sfbk", 4) != 0)
            return out;

        juce::MemoryBlock pdta;
        while (! in.isExhausted())
        {
            char id[4];
            if (in.read (id, 4) != 4) break;
            const uint32_t sz = (uint32_t) in.readInt();
            const juce::int64 next = in.getPosition() + (juce::int64) sz + (sz & 1u);
            if (std::memcmp (id, "LIST", 4) == 0 && sz >= 4)
            {
                char type[4];
                if (in.read (type, 4) != 4) break;
                if (std::memcmp (type, "pdta", 4) == 0)
                {
                    pdta.setSize (sz - 4);
                    if (in.read (pdta.getData(), (int) (sz - 4)) != (int) (sz - 4)) return out;
                    break;
                }
            }
            if (! in.setPosition (next)) break;
        }
        if (pdta.getSize() == 0) return out;

        Chunk phdr, pbag, pgen, inst, ibag, igen;
        {
            const auto* base = (const uint8_t*) pdta.getData();
            size_t pos = 0;
            while (pos + 8 <= pdta.getSize())
            {
                const uint8_t* h = base + pos;
                const size_t sz = u32 (h + 4);
                if (pos + 8 + sz > pdta.getSize()) break;
                Chunk c { h + 8, sz };
                if      (std::memcmp (h, "phdr", 4) == 0) phdr = c;
                else if (std::memcmp (h, "pbag", 4) == 0) pbag = c;
                else if (std::memcmp (h, "pgen", 4) == 0) pgen = c;
                else if (std::memcmp (h, "inst", 4) == 0) inst = c;
                else if (std::memcmp (h, "ibag", 4) == 0) ibag = c;
                else if (std::memcmp (h, "igen", 4) == 0) igen = c;
                pos += 8 + sz + (sz & 1u);
            }
        }
        if (! phdr.p || ! pbag.p || ! pgen.p || ! inst.p || ! ibag.p || ! igen.p) return out;

        const int numPresets = (int) (phdr.size / 38) - 1;
        const int numBagsP   = (int) (pbag.size / 4);
        const int numInst    = (int) (inst.size / 22) - 1;
        const int numBagsI   = (int) (ibag.size / 4);

        auto zonesOf = [] (const Chunk& bag, int numBags, const Chunk& gen, int b0, int b1)
        {
            std::vector<Zone> zs;
            juce::ignoreUnused (numBags);
            for (int b = b0; b < b1; ++b)
            {
                if ((size_t) (b + 1) * 4 + 2 > bag.size) break;
                const int g0 = u16 (bag.p + (size_t) b * 4);
                const int g1 = u16 (bag.p + (size_t) (b + 1) * 4);
                zs.push_back (readZone (gen, g0, g1));
            }
            return zs;
        };

        for (int pi = 0; pi < numPresets; ++pi)
        {
            const uint8_t* ph = phdr.p + (size_t) pi * 38;
            const int preset = u16 (ph + 20), bank = u16 (ph + 22);
            const int pb0 = u16 (ph + 24), pb1 = u16 (ph + 38 + 24);
            if (pb0 < 0 || pb1 > numBagsP - 0 || pb1 <= pb0) continue;

            auto pz = zonesOf (pbag, numBagsP, pgen, pb0, pb1);
            Zone pGlobal; bool hasPGlobal = false;
            std::vector<Zone> pLocal;
            for (auto& z : pz) { if (z.ref >= 0) pLocal.push_back (z); else if (! hasPGlobal) { pGlobal = z; hasPGlobal = true; } }
            const int pk = pickZone (pLocal);
            if (pk < 0) continue;
            const Zone& pzone = pLocal[(size_t) pk];

            const int instIdx = pzone.ref;
            if (instIdx < 0 || instIdx >= numInst) continue;
            const uint8_t* ih = inst.p + (size_t) instIdx * 22;
            const int ib0 = u16 (ih + 20), ib1 = u16 (ih + 22 + 20);
            if (ib0 < 0 || ib1 > numBagsI || ib1 <= ib0) continue;

            auto iz = zonesOf (ibag, numBagsI, igen, ib0, ib1);
            Zone iGlobal; bool hasIGlobal = false;
            std::vector<Zone> iLocal;
            for (auto& z : iz) { if (z.isSample) iLocal.push_back (z); else if (! hasIGlobal) { iGlobal = z; hasIGlobal = true; } }
            const int ik = pickZone (iLocal);
            if (ik < 0) continue;
            const Zone& izone = iLocal[(size_t) ik];

            int tot[4];
            static const int kDefault[4] = { -12000, -12000, 0, -12000 };
            for (int k = 0; k < 4; ++k)
            {
                int iv = kDefault[k];
                if (hasIGlobal && iGlobal.has[k]) iv = iGlobal.val[k];
                if (izone.has[k]) iv = izone.val[k];
                int pv = 0;
                if (hasPGlobal && pGlobal.has[k]) pv = pGlobal.val[k];
                if (pzone.has[k]) pv = pzone.val[k];
                tot[k] = iv + pv;
            }

            Authored a;
            auto sec = [] (int tc) { return juce::jlimit (0.001f, 100.0f, std::pow (2.0f, (float) juce::jlimit (-12000, 8000, tc) / 1200.0f)); };
            a.attackSec  = sec (tot[0]);
            a.decaySec   = sec (tot[1]);
            a.releaseSec = sec (tot[3]);
            a.sustainPct = 100.0f * std::pow (10.0f, -(float) juce::jlimit (0, 1440, tot[2]) / 200.0f);
            out[key (bank, preset)] = a;
        }
        return out;
    }
}
