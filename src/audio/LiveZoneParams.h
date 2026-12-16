#pragma once
//  LiveZoneParams.h
//  Per-MIDI-note table of Multisampler zone parameters that are applied by the playback engine
//  IN REAL TIME (level, pan, tune, filter, 3-band EQ) instead of being baked into the sfizz render.
//
//  Writer: message thread (MultisamplerEditor).  Reader: audio thread (VoicePool).
//  Plain relaxed atomics; `serial` is bumped last (release) so the reader only has to compare one
//  number per voice per block to know whether anything changed.
#include <array>
#include <atomic>
#include <cstdint>

struct LiveZoneNote
{
    std::atomic<bool>     valid   { false };
    std::atomic<float>    gainDb  { 0.0f };
    std::atomic<float>    pan     { 0.0f };      // -1..+1
    std::atomic<float>    tuneCents { 0.0f };
    std::atomic<float>    cutoffHz { 20000.0f };
    std::atomic<float>    res     { 0.0f };      // 0..1
    std::atomic<float>    eqFreq[3] { { 100.0f }, { 1000.0f }, { 8000.0f } };
    std::atomic<float>    eqGain[3] { { 0.0f }, { 0.0f }, { 0.0f } };
    std::atomic<float>    eqBw[3]   { { 1.0f }, { 1.0f }, { 1.0f } };   // octaves
    std::atomic<uint32_t> serial  { 0 };
};

struct LiveZoneTable
{
    std::array<LiveZoneNote, 128> notes;
};
