// Cleaning recordings that were made with faults: hitches (moments the
// computer missed, heard as crackles or jumps) and background hiss or hum.
// Applied to the kept recordings when the SoundFont is made; the recordings
// themselves are never changed.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace ms {

enum class CleanMode { Off = 0, Hitches = 1, All = 2 };
void setCleanMode(CleanMode m);
CleanMode cleanMode();

struct CleanReport {
  int hitches = 0;        // repaired
  int longGaps = 0;       // longer than a short repair can hide well
  int notes = 0;          // takes with at least one repair
  double noiseCutDb = 0;  // how much quieter the background became (summed; divide by takes)
  int takes = 0;
};

// rec: the whole recording of one note; start: where the note begins; note:
// its MIDI note (for the waveform's period); drums: a drum hit (no period).
// end: where the key came up (0: unknown); moved when a repair puts back the
// missing part of a wave before it
void cleanTake(juce::AudioBuffer<float>& rec, double sr, int start, int note, bool drums, CleanMode mode,
               CleanReport& report, int& end, bool mayGrow = true);

// Cleaned copies of files the player chooses: a SoundFont (.sf2) or a .wav.
// Writes "<name> (clean).<ext>" beside each and returns what it did, a line
// per file.
juce::StringArray cleanFiles(const juce::Array<juce::File>& files, CleanMode mode);
// One file (.sf2 or .wav) cleaned into `out`; a line saying what was done.
juce::String cleanFile(const juce::File& in, const juce::File& out, CleanMode mode);
// "name (clean).ext" beside the file.
juce::File cleanCopyOf(const juce::File& in);

// The hitches found in a recording, as [from, to) sample spans (for tests).
std::vector<std::pair<int, int>> findHitches(const juce::AudioBuffer<float>& rec, double sr, int start, bool drums,
                                             double f0 = 0.0, int end = 0);

}  // namespace ms
