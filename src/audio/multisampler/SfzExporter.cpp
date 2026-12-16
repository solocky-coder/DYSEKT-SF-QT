#include "SfzExporter.h"

namespace
{
    juce::String samplePathFor (const SampleZone& z, const juce::File& destinationFile, bool relative)
    {
        if (z.sampleFile == juce::File())
            return {};

        if (relative && destinationFile != juce::File())
        {
            const auto rel = z.sampleFile.getRelativePathFrom (destinationFile.getParentDirectory());
            return rel.replaceCharacter ('\\', '/');
        }
        return z.sampleFile.getFullPathName().replaceCharacter ('\\', '/');
    }

    void appendRegion (juce::String& out, const SampleZone& z, const juce::File& destinationFile,
                        const SfzExporter::Options& opts, int transposeSemitones, float extraGainDb,
                        float extraTuneCents)
    {
        out << "<region>\n";

        const auto samplePath = samplePathFor (z, destinationFile, opts.useRelativeSamplePaths);
        if (samplePath.isNotEmpty())
            // NOTE: intentionally unquoted. The SFZ format has no quoting
            // syntax for opcode values -- sfizz's real parser does not strip
            // surrounding quote characters, it takes the value literally.
            // sample= is always emitted alone on its own line, so a path
            // containing spaces is unambiguous without quoting. A previous
            // regression wrapped paths containing a space in `"..."` via a
            // quoteIfNeeded() helper -- XIVA's own importer (SfzImporter.cpp)
            // happily parses that back out, masking the bug in-app, but
            // sfizz treats the quote characters as literal filename bytes,
            // fails to resolve the sample, and drops the region entirely
            // (sfizz_get_num_regions() == 0 for the whole file). Do not
            // reintroduce quoting here.
            out << "sample=" << samplePath << "\n";

        out << "lokey=" << z.lowKey << " hikey=" << z.highKey
            << " pitch_keycenter=" << z.rootKey << "\n";
        out << "lovel=" << z.lowVelocity << " hivel=" << z.highVelocity << "\n";

        // Instrument-level transpose/gain are baked into each region here —
        // see SfzExporter.h for why the model doesn't try to express a
        // separate global scope in the generated file.
        const bool live = opts.omitLiveZoneParams;
        const float tune = (live ? 0.0f : z.tuneCents) + extraTuneCents;
        if (tune != 0.0f)
            out << "tune=" << juce::String (tune, 2) << "\n";
        if (transposeSemitones != 0)
            out << "transpose=" << transposeSemitones << "\n";

        const float volume = juce::jlimit (-60.0f, 12.0f, (live ? 0.0f : z.gainDb) + extraGainDb);
        if (volume != 0.0f)
            out << "volume=" << juce::String (volume, 2) << "\n";
        if (! live && z.pan != 0.0f)
            out << "pan=" << juce::String (z.pan * 100.0f, 1) << "\n";

        // Native [start, end) -> SFZ inclusive end; see SfzImporter.cpp's
        // matching +1 on the way back in for why this conversion exists.
        if (z.sampleStart != 0)
            out << "offset=" << (juce::int64) z.sampleStart << "\n";
        if (z.sampleEnd >= 0)
            out << "end=" << (juce::int64) juce::jmax ((juce::int64) 0, z.sampleEnd - 1) << "\n";

        // Reverse playback — real sfz `direction` opcode, sfizz-native (see
        // SampleZone::reverse's doc comment). Omitted for forward (the
        // default) so a plain zone doesn't clutter the file.
        if (z.reverse)
            out << "direction=reverse\n";

        out << "loop_mode=" << loopModeToOpcodeValue (z.loopMode) << "\n";
        if (z.loopMode != LoopMode::noLoop && z.loopStart >= 0 && z.loopEnd >= 0)
            out << "loop_start=" << (juce::int64) z.loopStart
                << " loop_end=" << (juce::int64) juce::jmax ((juce::int64) 0, z.loopEnd - 1)
                << (z.loopCrossfade > 0.0f ? " loop_crossfade=" + juce::String (z.loopCrossfade, 4) : juce::String())
                << (z.loopOnly ? " xiva_loop_only=1" : "") << (z.loopPingPong ? " xiva_pingpong=1" : "") << "\n";

        if (z.envelopeOn)
            out << "ampeg_attack=" << juce::String (z.attackSeconds, 4)
                << " ampeg_decay=" << juce::String (z.decaySeconds, 4)
                << " ampeg_sustain=" << juce::String (z.sustainLevel * 100.0f, 2)
                << " ampeg_release=" << juce::String (z.releaseSeconds, 4) << "\n";
        else
            out << "ampeg_attack=0 ampeg_decay=0 ampeg_sustain=100 ampeg_release=0.005\n"
                << "xiva_envelope_off=1\n";

        if (! live && z.filterCutoffHz < 20000.0f)
            out << "cutoff=" << juce::String (z.filterCutoffHz, 1) << "\n";
        if (! live && z.filterResonance > 0.0f)
            out << "resonance=" << juce::String (z.filterResonance * 40.0f, 2) << "\n";

        // Per-zone 3-band EQ — see SampleZone::eq1Freq's doc comment. Each
        // band is only written when it differs from its struct default, same
        // "don't clutter a plain zone's region" reasoning as cutoff/resonance
        // above.
        if (! live && (z.eq1Freq != 100.0f || z.eq1Gain != 0.0f || z.eq1Bw != 1.0f))
            out << "eq1_freq=" << juce::String (z.eq1Freq, 1)
                << " eq1_gain=" << juce::String (z.eq1Gain, 2)
                << " eq1_bw=" << juce::String (z.eq1Bw, 2) << "\n";
        if (! live && (z.eq2Freq != 1000.0f || z.eq2Gain != 0.0f || z.eq2Bw != 1.0f))
            out << "eq2_freq=" << juce::String (z.eq2Freq, 1)
                << " eq2_gain=" << juce::String (z.eq2Gain, 2)
                << " eq2_bw=" << juce::String (z.eq2Bw, 2) << "\n";
        if (! live && (z.eq3Freq != 8000.0f || z.eq3Gain != 0.0f || z.eq3Bw != 1.0f))
            out << "eq3_freq=" << juce::String (z.eq3Freq, 1)
                << " eq3_gain=" << juce::String (z.eq3Gain, 2)
                << " eq3_bw=" << juce::String (z.eq3Bw, 2) << "\n";

        if (z.group != 0)      out << "group=" << z.group << "\n";
        if (z.offBy != 0)      out << "off_by=" << z.offBy << "\n";
        if (z.sequenceLength > 1)
            out << "seq_position=" << z.sequencePosition << " seq_length=" << z.sequenceLength << "\n";

        // Custom colour override — written as juce::Colour::toString()
        // (an 8-digit ARGB hex string) via the xiva_zone_color custom
        // opcode; see SfzImporter for the read side. Omitted entirely when unset
        // so a zone with no override doesn't pick up a colour on reload
        // that the user never actually chose.
        if (z.hasCustomColour)
            out << "xiva_zone_color=" << juce::Colour (z.customColourArgb).toString() << "\n";
        if (z.name.isNotEmpty())
            out << "xiva_name=" << juce::URL::addEscapeChars (z.name, false) << "\n";

        // Output-bus override — see SfzImporter for the read side. Omitted
        // for bus 0 (Main) so unrouted zones don't clutter the file, same
        // reasoning as the colour override above.
        if (z.outputBus != 0)
            out << "xiva_output_bus=" << z.outputBus << "\n";

        // Manual mixer-pin override — see SampleZone::showInMixer's doc
        // comment. Omitted when false so a plain Main-bus zone doesn't pick
        // up a mixer row it never asked for on reload.
        if (z.showInMixer)
            out << "xiva_show_in_mixer=1\n";

        for (const auto& [k, v] : z.extraOpcodes)
            out << k << "=" << v << "\n";

        out << "\n";
    }
}

juce::String SfzExporter::render (const MultisamplerInstrument& instrument,
                                   const juce::File& destinationFile,
                                   Options options)
{
    juce::String out;
    // ASCII-only header comment. The previous version of this line used a
    // literal em-dash (U+2014), which, embedded in a narrow string literal
    // and compiled without an explicit UTF-8 source-charset flag on MSVC,
    // can get mangled into an invalid byte sequence -- corrupting the very
    // first line of every generated .sfz file and causing sfizz_load_file()
    // to see regions=0 (or fail outright) on every MULTISAMPLER load. Same
    // failure class already fixed once elsewhere in this file (see the
    // em-dash/Windows-1252 SFZ-header fix); this line was added afterward
    // and reintroduced it. Plain hyphen avoids the whole risk regardless of
    // compiler/source-encoding settings.
    out << "// Generated by METRO-UI Multisampler - do not edit by hand;\n"
        << "// re-export after editing " << instrument.name << " instead.\n\n";

    // Drum-kit flag — see MultisamplerInstrument::drumKit. Carried as a custom
    // opcode (same pattern as xiva_output_bus / xiva_zone_color) in a
    // leading <global> block so it reads back as instrument-level state.
    // sfizz ignores unknown opcodes, and the cache-SFZ scanners only look at
    // <region> chunks, so this is inert for playback.
    if (instrument.drumKit)
        out << "<global>\nxiva_drum_kit=1\n\n";

    for (const auto& z : instrument.zones)
        if (z.enabled)
            appendRegion (out, z, destinationFile, options,
                          instrument.transposeSemitones, instrument.masterGainDb,
                          instrument.fineTuneCents);

    // Re-emit <curve>/<effect>/<master>/<midi> (etc.) content captured
    // verbatim on import — see MultisamplerInstrument::rawExtraHeaders and
    // SfzImporter's extractRawHeaderBlocks(). Appended after the regions so
    // a file that round-trips through MULTISAMPLER doesn't lose this
    // content, even though nothing here can edit it.
    for (const auto& block : instrument.rawExtraHeaders)
        out << block << "\n\n";

    return out;
}

bool SfzExporter::exportToFile (const MultisamplerInstrument& instrument,
                                 const juce::File& destinationFile,
                                 Options options)
{
    const auto text = render (instrument, destinationFile, options);
    return destinationFile.replaceWithText (text);
}
