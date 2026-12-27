// Manwel Sampler: records the voices of the player's own keyboard note by
// note and makes them into a SoundFont (.sf2). Stand-alone: it shares no code
// with Manwel Organ, which only reads the SoundFont it makes.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace ms {

juce::String noteName(int note);   // Yamaha's names: middle C (60) is C3
int parseNote(const juce::String& s, int fallback);

struct Quality {
  juce::String id, label;
  int every;
  std::vector<int> velocities;
};
const std::vector<Quality>& qualities();
const Quality& qualityById(const juce::String& id);

// What one recorded note holds.
struct Analysis {
  bool silent = true;
  double noise = 0, peak = 0;
  int start = 0, end = 0;
  double latencyMs = 0;
  bool sustained = false;
  double decayDb = 0, release = 0.3;
  bool looped = false;
  int loopStart = 0, loopEnd = 0;
  double match = 0;

  juce::var toVar() const;
  static Analysis fromVar(const juce::var& v);
};

Analysis analyse(const juce::AudioBuffer<float>& rec, double sr, int on, int off, int note);
void makeDrumTake(const juce::AudioBuffer<float>& rec, double sr, Analysis& a);

// Plays one note and records it.
class Rig {
public:
  virtual ~Rig() = default;
  virtual double sampleRate() const = 0;
  virtual juce::String describe() const = 0;
  virtual void resetControllers() = 0;
  virtual void selectVoice(int msb, int lsb, int program) = 0;
  // false when stopped; `on` and `off` are where the key went down and up
  virtual bool play(int note, int velocity, double hold, double tailMax, double noise,
                    juce::AudioBuffer<float>& out, int& on, int& off,
                    const std::function<bool()>& stopping) = 0;
  // true when the computer missed part of the sound during the last play (a
  // dropout: heard as a crackle), so the note should be recorded again
  virtual bool lastHadDropout() const { return false; }
};

// The real keyboard: MIDI out, and the recording input of the device manager.
class LiveRig : public Rig, private juce::AudioIODeviceCallback {
public:
  LiveRig(juce::AudioDeviceManager& dm, int midiChannel);
  ~LiveRig() override;
  bool ready(juce::String& why) const;
  double sampleRate() const override { return sr_; }
  juce::String describe() const override;
  juce::String midiWarning() const;   // the MIDI Output looks like an audio interface's
  bool lastHadDropout() const override { return dropout_; }
  void resetControllers() override;
  void selectVoice(int msb, int lsb, int program) override;
  bool play(int note, int velocity, double hold, double tailMax, double noise,
            juce::AudioBuffer<float>& out, int& on, int& off,
            const std::function<bool()>& stopping) override;

private:
  void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                        int n, const juce::AudioIODeviceCallbackContext&) override;
  void audioDeviceAboutToStart(juce::AudioIODevice* d) override;
  void audioDeviceStopped() override {}
  void send(const juce::MidiMessage& m);
  void copyOut(int64_t from, int64_t to, juce::AudioBuffer<float>& dst) const;
  double levelOfLast(double seconds) const;

  juce::AudioDeviceManager& dm_;
  int ch_;
  juce::MidiOutput* midi_ = nullptr;
  double sr_ = 48000;
  int channels_ = 2;
  std::vector<int> inputs_;   // which input channels are recorded
  juce::AudioBuffer<float> ring_;
  std::atomic<int64_t> written_{0};
  juce::String deviceName_;
  bool dropout_ = false;
  int xruns() const;
};

// A pretend keyboard for testing: organ, strings, piano or drums.
class FakeRig : public Rig {
public:
  explicit FakeRig(juce::String kind, double sr = 48000) : kind_(std::move(kind)), sr_(sr) {}
  double sampleRate() const override { return sr_; }
  juce::String describe() const override { return "pretend " + kind_; }
  void resetControllers() override {}
  void selectVoice(int, int, int) override {}
  bool play(int note, int velocity, double hold, double tailMax, double noise,
            juce::AudioBuffer<float>& out, int& on, int& off,
            const std::function<bool()>& stopping) override;

private:
  bool playClean(int note, int velocity, double hold, juce::AudioBuffer<float>& out, int& on, int& off,
                 const std::function<bool()>& stopping);
  juce::String kind_;
  double sr_;
  juce::Random rnd_{1};
};

// One session's choices.
struct Settings {
  juce::String name = "SX Voice";
  juce::String quality = "standard";
  int low = 36, high = 96;
  double hold = 0;   // 0: decided by listening to the voice
  int msb = -1, lsb = 0, program = 1;
  juce::String bank = "My SX Voices";
};

// The folders everything is kept in.
juce::File homeFolder();          // Documents/Manwel Sampler (the app's own folder on a phone)
juce::File recordingsFolder();
juce::File bankFile(const juce::String& bank);

using Log = std::function<void(const juce::String&)>;

// Tests the level, or records a voice, on its own thread.
class Session : public juce::Thread {
public:
  enum class Mode { TestLevel, Record };
  Session(std::unique_ptr<Rig> rig, Settings s, Mode mode, Log log);
  ~Session() override;
  void run() override;
  double progress() const { return progress_.load(); }
  bool succeeded() const { return ok_.load(); }

private:
  bool levelCheck(double& noise);
  bool record();
  std::unique_ptr<Rig> rig_;
  Settings s_;
  Mode mode_;
  Log log_;
  std::atomic<double> progress_{0};
  std::atomic<bool> ok_{false};
};

// Makes the SoundFont from every voice kept in Recordings.
juce::File buildBank(const juce::String& bank, const Log& log, juce::File out = {});

// Writes the voices kept in `recordings` into `out`; for the tests.
bool writeBank(const juce::File& recordings, const juce::String& bank, const juce::File& out, const Log& log);

}  // namespace ms
