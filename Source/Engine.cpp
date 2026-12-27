#include "Engine.h"
#include "Cleanup.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace ms {

static const char* kNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

juce::String noteName(int n) { return juce::String(kNames[((n % 12) + 12) % 12]) + juce::String(n / 12 - 2); }

int parseNote(const juce::String& text, int fallback) {
  const auto s = text.trim();
  if (s.isEmpty()) return fallback;
  if (s.containsOnly("0123456789")) return juce::jlimit(0, 127, s.getIntValue());
  const juce::String letters = "CDEFGAB";
  const int base[] = {0, 2, 4, 5, 7, 9, 11};
  const int li = letters.indexOfChar(juce::CharacterFunctions::toUpperCase(s[0]));
  if (li < 0) return fallback;
  int n = base[li], i = 1;
  if (s[i] == '#') { ++n; ++i; } else if (s[i] == 'b') { --n; ++i; }
  const auto oct = s.substring(i);
  if (oct.isEmpty() || !oct.retainCharacters("-0123456789").equalsIgnoreCase(oct)) return fallback;
  return juce::jlimit(0, 127, n + (oct.getIntValue() + 2) * 12);
}

const std::vector<Quality>& qualities() {
  static const std::vector<Quality> q = {
      {"quick", "Quick: every 4 notes, 1 velocity", 4, {100}},
      {"standard", "Standard: every 3 notes, 3 velocities", 3, {45, 85, 120}},
      {"fine", "Fine: every 2 notes, 4 velocities", 2, {35, 65, 95, 124}},
      {"best", "Best: every note, 5 velocities", 1, {30, 55, 80, 104, 127}},
      {"drums", "Drum kit: every key, its own sound", 1, {50, 90, 127}},
  };
  return q;
}

const Quality& qualityById(const juce::String& id) {
  for (const auto& q : qualities())
    if (q.id == id) return q;
  return qualities()[1];
}

// ------------------------------------------------------------------ analysis
juce::var Analysis::toVar() const {
  auto* o = new juce::DynamicObject();
  o->setProperty("silent", silent);
  o->setProperty("noise", noise);
  o->setProperty("peak", peak);
  if (!silent) {
    o->setProperty("start", start);
    o->setProperty("end", end);
    o->setProperty("latency_ms", latencyMs);
    o->setProperty("sustained", sustained);
    o->setProperty("decay_db", decayDb);
    o->setProperty("release", release);
    if (looped) {
      auto* l = new juce::DynamicObject();
      l->setProperty("start", loopStart);
      l->setProperty("end", loopEnd);
      l->setProperty("match", match);
      o->setProperty("loop", juce::var(l));
    }
  }
  return juce::var(o);
}

Analysis Analysis::fromVar(const juce::var& v) {
  Analysis a;
  a.silent = (bool)v.getProperty("silent", true);
  a.noise = (double)v.getProperty("noise", 0.0);
  a.peak = (double)v.getProperty("peak", 0.0);
  a.start = (int)v.getProperty("start", 0);
  a.end = (int)v.getProperty("end", 0);
  a.latencyMs = (double)v.getProperty("latency_ms", 0.0);
  a.sustained = (bool)v.getProperty("sustained", false);
  a.decayDb = (double)v.getProperty("decay_db", 0.0);
  a.release = (double)v.getProperty("release", 0.3);
  const auto l = v.getProperty("loop", juce::var());
  if (l.isObject()) {
    a.looped = true;
    a.loopStart = (int)l.getProperty("start", 0);
    a.loopEnd = (int)l.getProperty("end", 0);
    a.match = (double)l.getProperty("match", 0.0);
  }
  return a;
}

static std::vector<float> monoOf(const juce::AudioBuffer<float>& b) {
  std::vector<float> m((size_t)b.getNumSamples(), 0.0f);
  const float k = 1.0f / (float)juce::jmax(1, b.getNumChannels());
  for (int c = 0; c < b.getNumChannels(); ++c) {
    const float* p = b.getReadPointer(c);
    for (int i = 0; i < b.getNumSamples(); ++i) m[(size_t)i] += p[i] * k;
  }
  return m;
}

static std::vector<double> rmsWindows(const float* x, int n, int win) {
  std::vector<double> out;
  if (n <= 0) return {0.0};
  const int count = n / win;
  if (count == 0) {
    double s = 0;
    for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
    return {std::sqrt(s / n)};
  }
  out.reserve((size_t)count);
  for (int w = 0; w < count; ++w) {
    double s = 0;
    for (int i = 0; i < win; ++i) s += (double)x[w * win + i] * x[w * win + i];
    out.push_back(std::sqrt(s / win));
  }
  return out;
}

static double rmsOf(const float* x, int n) {
  if (n <= 0) return 0.0;
  double s = 0;
  for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
  return std::sqrt(s / n);
}

// A loop late in the held part, joined where the waves match.
static bool findLoop(const juce::AudioBuffer<float>& rec, int base, int n, double sr, int note, Analysis& a) {
  const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
  const double P = sr / f0;
  const int rEnd = n - (int)(0.06 * sr);
  const int rStart = juce::jmax((int)(0.4 * sr), (int)(n * 0.3));
  if (rEnd - rStart < (int)(0.2 * sr)) return false;
  const int L = (int)std::min<double>(rEnd - rStart, 2.0 * sr);
  const int W = 256;
  const int chs = rec.getNumChannels();
  std::vector<float> mono((size_t)n);
  for (int i = 0; i < n; ++i) {
    float s = 0;
    for (int c = 0; c < chs; ++c) s += rec.getSample(c, base + i);
    mono[(size_t)i] = s / (float)chs;
  }
  std::vector<int> zc;
  const int from = juce::jmax(1, rEnd - (int)(4 * P) - 2);
  for (int i = from; i < rEnd; ++i)
    if (mono[(size_t)i - 1] <= 0 && mono[(size_t)i] > 0) zc.push_back(i);
  if (zc.empty()) zc.push_back(rEnd);
  if (zc.size() > 5) zc.erase(zc.begin(), zc.end() - 5);
  const int span = (int)(2 * P) + 8;
  double bestNorm = 1e300;
  int bestS = -1, bestE = -1;
  for (const int e : zc) {
    if (e + W > n) continue;
    const int s0 = e - L;
    const int lo = juce::jmax(W + 1, s0 - span), hi = juce::jmin(e - (int)(0.15 * sr), s0 + span);
    if (hi <= lo) continue;
    double refEnergy = 0;
    for (int c = 0; c < chs; ++c) {
      const float* x = rec.getReadPointer(c, base);
      for (int k = -W; k < W; ++k) refEnergy += (double)x[e + k] * x[e + k];
    }
    for (int s = lo; s < hi; ++s) {
      double cost = 0;
      for (int c = 0; c < chs; ++c) {
        const float* x = rec.getReadPointer(c, base);
        for (int k = -W; k < W; ++k) {
          const double d = (double)x[s + k] - x[e + k];
          cost += d * d;
        }
      }
      const double norm = cost / (refEnergy + 1e-12 * 2 * W * chs);
      if (norm < bestNorm) { bestNorm = norm; bestS = s; bestE = e; }
    }
  }
  if (bestS < 0) return false;
  a.looped = true;
  a.loopStart = bestS;
  a.loopEnd = bestE;
  a.match = bestNorm;
  return true;
}

Analysis analyse(const juce::AudioBuffer<float>& rec, double sr, int on, int off, int note) {
  Analysis a;
  const int total = rec.getNumSamples();
  if (total <= 0) return a;
  const auto mono = monoOf(rec);
  const int preN = juce::jmax(1, juce::jmin(total, on - (int)(0.02 * sr)));
  a.noise = rmsOf(mono.data(), preN) + 1e-9;
  a.peak = 0;
  for (int c = 0; c < rec.getNumChannels(); ++c)
    a.peak = juce::jmax(a.peak, (double)rec.getMagnitude(c, 0, total));
  on = juce::jlimit(0, total - 1, on);
  const int w = juce::jmax(1, (int)(0.002 * sr));
  const auto env = rmsWindows(mono.data() + on, total - on, w);
  const double envMax = *std::max_element(env.begin(), env.end());
  const double thr = juce::jmax(a.noise * 4.0, envMax * 0.001);
  int hit = -1;
  for (size_t i = 0; i < env.size(); ++i)
    if (env[i] > thr) { hit = (int)i; break; }
  if (hit < 0) return a;
  a.silent = false;
  const int start = on + juce::jmax(0, hit * w - (int)(0.001 * sr));
  const int latency = start - on;
  const int end = juce::jmin(total, off + latency);
  a.start = start;
  a.end = juce::jmax(start + 1, end);
  a.latencyMs = latency * 1000.0 / sr;
  const int bodyN = a.end - a.start;
  const int w50 = (int)(0.05 * sr);
  const auto r = rmsWindows(mono.data() + a.start, bodyN, w50);
  const int earlyN = juce::jmax(1, juce::jmin((int)r.size(), (int)(0.6 * sr / w50)));
  const double early = *std::max_element(r.begin(), r.begin() + earlyN);
  const int lateN = juce::jmax(1, juce::jmin((int)r.size(), (int)(0.3 * sr / w50)));
  double late = 0;
  for (int i = (int)r.size() - lateN; i < (int)r.size(); ++i) late += r[(size_t)i];
  late /= lateN;
  a.decayDb = 20.0 * std::log10(juce::jmax(early, 1e-9) / juce::jmax(late, 1e-9));
  a.sustained = a.decayDb < 10.0;
  // release: time to fall 40 dB after the key, stretched to 60 dB
  const int w20 = (int)(0.02 * sr);
  const int lastN = juce::jmin(w20, bodyN);
  const double level0 = rmsOf(mono.data() + a.end - lastN, lastN) + 1e-12;
  const auto tr = rmsWindows(mono.data() + a.end, total - a.end, w20);
  size_t below = tr.size();
  for (size_t i = 0; i < tr.size(); ++i)
    if (tr[i] < juce::jmax(level0 * 0.01, a.noise * 2.0)) { below = i; break; }
  const double t40 = (double)below * w20 / sr;
  a.release = juce::jlimit(0.03, 10.0, t40 * 1.5);
  if (a.sustained && !findLoop(rec, a.start, bodyN, sr, note, a)) a.sustained = false;
  return a;
}

void makeDrumTake(const juce::AudioBuffer<float>& rec, double sr, Analysis& a) {
  const auto mono = monoOf(rec);
  const int w = (int)(0.02 * sr);
  const auto r = rmsWindows(mono.data() + a.start, rec.getNumSamples() - a.start, w);
  const double rmax = *std::max_element(r.begin(), r.end());
  int last = -1;
  for (int i = 0; i < (int)r.size(); ++i)
    if (r[(size_t)i] > juce::jmax(a.noise * 2.5, rmax * 0.0003)) last = i;
  const int end = a.start + (last >= 0 ? (last + 1) * w : (int)r.size() * w);
  a.end = juce::jmin(rec.getNumSamples(), end);
  a.sustained = false;
  a.looped = false;
  a.release = 0.0;
}

// ------------------------------------------------------------------ the real keyboard
LiveRig::LiveRig(juce::AudioDeviceManager& dm, int midiChannel) : dm_(dm), ch_(juce::jlimit(1, 16, midiChannel)) {
  midi_ = dm_.getDefaultMidiOutput();
  if (auto* d = dm_.getCurrentAudioDevice()) {
    sr_ = d->getCurrentSampleRate();
    // the input's own name (WASAPI names the device after its output)
    deviceName_ = dm_.getAudioDeviceSetup().inputDeviceName;
    if (deviceName_.isEmpty()) deviceName_ = d->getName();
    channels_ = juce::jlimit(1, 2, d->getActiveInputChannels().countNumberOfSetBits());
  }
  ring_.setSize(channels_, (int)(sr_ * 90.0));
  ring_.clear();
  dm_.addAudioCallback(this);
}

LiveRig::~LiveRig() {
  resetControllers();
  dm_.removeAudioCallback(this);
}

bool LiveRig::ready(juce::String& why) const {
  auto* d = dm_.getCurrentAudioDevice();
  if (d == nullptr) { why = "No recording device is open: choose where the keyboard's sound comes in."; return false; }
  if (d->getActiveInputChannels().countNumberOfSetBits() == 0) {
    why = "No input is switched on: tick the input channels the keyboard comes in on.";
    return false;
  }
  if (midi_ == nullptr) { why = "No MIDI output chosen: choose the keyboard as the MIDI output."; return false; }
  return true;
}

juce::String LiveRig::midiWarning() const {
  if (midi_ == nullptr) return {};
  const auto n = midi_->getName().toLowerCase();
  for (const char* w : {"focusrite", "scarlett", "behringer", "umc", "m-audio", "audient", "presonus", "steinberg", "motu"})
    if (n.contains(w))
      return "Note: the MIDI Output is \"" + midi_->getName() + "\", your audio interface's MIDI socket. The notes go "
             "out of its MIDI OUT socket, not to the keyboard. Choose the keyboard instead (connected to the PC by its "
             "own USB cable), unless a MIDI cable runs from that socket to the keyboard's MIDI IN.";
  return {};
}

juce::String LiveRig::describe() const {
  return (midi_ ? midi_->getName() : juce::String("no MIDI")) + " channel " + juce::String(ch_) + ", recording from " + deviceName_ + " at " +
         juce::String((int)sr_) + " Hz, " + (channels_ == 2 ? "stereo" : "mono");
}

void LiveRig::audioDeviceAboutToStart(juce::AudioIODevice* d) {
  juce::ignoreUnused(d);
}

void LiveRig::audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                               int n, const juce::AudioIODeviceCallbackContext&) {
  for (int c = 0; c < numOut; ++c)
    if (out[c]) juce::FloatVectorOperations::clear(out[c], n);
  const int size = ring_.getNumSamples();
  int64_t w = written_.load(std::memory_order_relaxed);
  for (int c = 0; c < channels_; ++c) {
    const float* src = numIn > 0 ? in[juce::jmin(c, numIn - 1)] : nullptr;
    float* dst = ring_.getWritePointer(c);
    int64_t p = w;
    for (int i = 0; i < n; ++i, ++p) dst[(int)(p % size)] = src ? src[i] : 0.0f;
  }
  written_.store(w + n, std::memory_order_release);
}

void LiveRig::send(const juce::MidiMessage& m) {
  if (midi_) midi_->sendMessageNow(m);
}

void LiveRig::resetControllers() {
  send(juce::MidiMessage::allNotesOff(ch_));
  send(juce::MidiMessage::controllerEvent(ch_, 64, 0));
  send(juce::MidiMessage::controllerEvent(ch_, 11, 127));
  send(juce::MidiMessage::controllerEvent(ch_, 1, 0));
  send(juce::MidiMessage::pitchWheel(ch_, 8192));
}

void LiveRig::selectVoice(int msb, int lsb, int program) {
  send(juce::MidiMessage::controllerEvent(ch_, 0, msb));
  send(juce::MidiMessage::controllerEvent(ch_, 32, lsb));
  send(juce::MidiMessage::programChange(ch_, juce::jlimit(0, 127, program - 1)));
  juce::Thread::sleep(300);
}

void LiveRig::copyOut(int64_t from, int64_t to, juce::AudioBuffer<float>& dst) const {
  const int size = ring_.getNumSamples();
  from = juce::jmax(from, to - size + 1);
  const int n = (int)(to - from);
  dst.setSize(channels_, juce::jmax(1, n));
  dst.clear();
  for (int c = 0; c < channels_; ++c) {
    const float* src = ring_.getReadPointer(c);
    float* d = dst.getWritePointer(c);
    for (int i = 0; i < n; ++i) d[i] = src[(int)((from + i) % size)];
  }
}

double LiveRig::levelOfLast(double seconds) const {
  const int64_t w = written_.load(std::memory_order_acquire);
  const int n = (int)(seconds * sr_);
  if (w < n) return 1.0;
  juce::AudioBuffer<float> b;
  copyOut(w - n, w, b);
  const auto m = monoOf(b);
  return rmsOf(m.data(), (int)m.size());
}

int LiveRig::xruns() const {
  auto* d = dm_.getCurrentAudioDevice();
  return d != nullptr ? d->getXRunCount() : -1;
}

bool LiveRig::play(int note, int velocity, double hold, double tailMax, double noise,
                   juce::AudioBuffer<float>& out, int& on, int& off, const std::function<bool()>& stopping) {
  dropout_ = false;
  const int xrunsBefore = xruns();
  auto wait = [&](double secs) {
    const auto until = juce::Time::getMillisecondCounterHiRes() + secs * 1000.0;
    while (juce::Time::getMillisecondCounterHiRes() < until) {
      if (stopping()) return false;
      juce::Thread::sleep(5);
    }
    return true;
  };
  const int64_t start = written_.load(std::memory_order_acquire);
  if (!wait(0.3)) return false;
  on = (int)(written_.load(std::memory_order_acquire) - start);
  send(juce::MidiMessage::noteOn(ch_, note, (juce::uint8)velocity));
  const bool held = wait(hold);
  const double heldLevel = levelOfLast(0.1);   // how loud the note was as the key came up
  off = (int)(written_.load(std::memory_order_acquire) - start);
  send(juce::MidiMessage::noteOff(ch_, note));
  if (!held) return false;
  // The release is kept until it is 60 dB below the held note, which the ear
  // hears as silence, or until it reaches the input's own hiss, whichever comes
  // first. Waiting for the hiss alone can take seconds a note for nothing.
  const double quietEnough = juce::jmax(noise * 2.0, heldLevel * 1.0e-3, 1e-5);
  const auto t0 = juce::Time::getMillisecondCounterHiRes();
  if (!wait(0.25)) return false;
  while (juce::Time::getMillisecondCounterHiRes() - t0 < tailMax * 1000.0) {
    if (levelOfLast(0.05) < quietEnough) break;
    if (!wait(0.05)) return false;
  }
  if (!wait(0.1)) return false;
  copyOut(start, written_.load(std::memory_order_acquire), out);
  const int xrunsAfter = xruns();
  dropout_ = xrunsBefore >= 0 && xrunsAfter > xrunsBefore;
  return true;
}

// ------------------------------------------------------------------ the pretend keyboard
// MS_FAKE_FAULTS=1: the faults a busy computer and a noisy line put in a
// recording: hiss, mains hum, and one missed piece (a hitch) in each note.
static void addFaults(juce::AudioBuffer<float>& out, int on, double sr, juce::Random& rnd) {
  const int n = out.getNumSamples();
  for (int c = 0; c < out.getNumChannels(); ++c)
    for (int i = 0; i < n; ++i)
      out.addSample(c, i, (float)((rnd.nextFloat() - 0.5) * 0.006 + 0.003 * std::sin(2 * juce::MathConstants<double>::pi * 50.0 * i / sr)));
  // a missed piece: 480 samples gone, the rest arriving early
  const int sound = n - on;
  if (sound > (int)(0.5 * sr)) {
    const int at = on + (int)(0.2 * sr) + rnd.nextInt(juce::jmax(1, (int)(sound * 0.5)));
    const int gap = 480;
    juce::AudioBuffer<float> cut(out.getNumChannels(), n - gap);
    for (int c = 0; c < out.getNumChannels(); ++c) {
      cut.copyFrom(c, 0, out, c, 0, at);
      cut.copyFrom(c, at, out, c, at + gap, n - at - gap);
    }
    out = cut;
  }
}

bool FakeRig::play(int note, int vel, double hold, double, double, juce::AudioBuffer<float>& out, int& on,
                   int& off, const std::function<bool()>& stopping) {
  const bool faults = juce::SystemStats::getEnvironmentVariable("MS_FAKE_FAULTS", {}).isNotEmpty();
  const bool ok = playClean(note, vel, hold, out, on, off, stopping);
  if (ok && faults && kind_ != "drums") addFaults(out, on, sr_, rnd_);
  return ok;
}

bool FakeRig::playClean(int note, int vel, double hold, juce::AudioBuffer<float>& out, int& on, int& off,
                        const std::function<bool()>& stopping) {
  if (stopping()) return false;
  const double lat = 0.012, pre = 0.3;
  const double sr = sr_;
  const double a = vel / 127.0;
  if (kind_ == "drums") {
    const int n = (int)((pre + hold + 2.0) * sr);
    out.setSize(2, n);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < n; ++i) out.setSample(c, i, (rnd_.nextFloat() - 0.5f) * 7e-5f);
    if (note % 5) {
      const int k = (int)((pre + lat) * sr);
      for (int i = k; i < n; ++i) {
        const double t = (i - k) / sr;
        const float h = (float)((rnd_.nextFloat() * 2 - 1) * 1.7 * std::exp(-t * (3 + note / 10.0)) * 0.12 * a);
        out.addSample(0, i, h);
        out.addSample(1, i, h * 0.8f);
      }
    }
    on = (int)(pre * sr);
    off = (int)((pre + hold) * sr);
    return true;
  }
  const double f = 440.0 * std::pow(2.0, (note - 69) / 12.0);
  const double rel = kind_ == "piano" ? 1.5 : 0.4;
  const int n = (int)((pre + lat + hold + rel + 0.3) * sr);
  out.setSize(2, n);
  double ph = 0;
  const double bright = 0.3 + 0.7 * a;
  for (int i = 0; i < n; ++i) {
    const double t = i / sr, tn = t - pre - lat;
    const double vib = kind_ == "strings" ? 1 + 0.004 * std::sin(2 * juce::MathConstants<double>::pi * 5.5 * tn) : 1.0;
    ph += 2 * juce::MathConstants<double>::pi * f * vib / sr;
    double sig = 0;
    for (int k = 1; k <= 8; ++k) sig += std::pow(bright, k - 1) / k * std::sin(k * ph + k);
    double env = 0;
    if (tn >= 0) {
      if (kind_ == "piano") env = std::exp(-tn * (0.6 + note / 60.0)) * (1 - std::exp(-tn * 800));
      else env = std::min(tn / (kind_ == "strings" ? 0.15 : 0.01), 1.0);
    }
    if (tn > hold) env *= std::exp(-(tn - hold) * 6.9 / rel);
    const double mono = 0.25 * a * sig * env;
    const double wob = 0.1 * std::sin(2 * juce::MathConstants<double>::pi * 0.7 * t);
    out.setSample(0, i, (float)(mono * (0.9 + wob) + (rnd_.nextFloat() - 0.5) * 7e-5));
    out.setSample(1, i, (float)(mono * (0.9 - wob) + (rnd_.nextFloat() - 0.5) * 7e-5));
  }
  on = (int)(pre * sr);
  off = (int)((pre + hold) * sr);
  return true;
}

// ------------------------------------------------------------------ folders and WAVs
juce::File homeFolder() {
#if JUCE_ANDROID || JUCE_IOS
  auto f = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Manwel Sampler");
#else
  auto f = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Manwel Sampler");
#endif
  if (auto env = juce::SystemStats::getEnvironmentVariable("MANWEL_SAMPLER_HOME", {}); env.isNotEmpty())
    f = juce::File(env);
  f.createDirectory();
  return f;
}

juce::File recordingsFolder() {
  auto f = homeFolder().getChildFile("Recordings");
  f.createDirectory();
  return f;
}

static juce::String safeName(const juce::String& s) {
  auto t = s.removeCharacters("\\/:*?\"<>|&#'").trim();
  return t.isEmpty() ? juce::String("Voice") : t;
}

juce::File bankFile(const juce::String& bank) { return homeFolder().getChildFile(safeName(bank) + ".sf2"); }

static bool writeWav24(const juce::File& f, const juce::AudioBuffer<float>& b, double sr) {
  juce::WavAudioFormat wav;
  f.deleteFile();
  auto* os = new juce::FileOutputStream(f);
  if (!os->openedOk()) { delete os; return false; }
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os, sr, (unsigned)b.getNumChannels(), 24, {}, 0));
  if (!w) { delete os; return false; }
  return w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

static bool readWav(const juce::File& f, juce::AudioBuffer<float>& b, double& sr) {
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::AudioFormatReader> r(wav.createReaderFor(new juce::FileInputStream(f), true));
  if (!r) return false;
  b.setSize((int)r->numChannels, (int)r->lengthInSamples);
  r->read(&b, 0, (int)r->lengthInSamples, 0, true, true);
  sr = r->sampleRate;
  return true;
}

static bool writeJson(const juce::File& f, const juce::var& v) {
  auto tmp = f.getSiblingFile(f.getFileName() + ".part");
  if (!tmp.replaceWithText(juce::JSON::toString(v))) return false;
  return tmp.moveFileTo(f);
}

// ------------------------------------------------------------------ the session
Session::Session(std::unique_ptr<Rig> rig, Settings s, Mode mode, Log log)
    : juce::Thread("Manwel Sampler session"), rig_(std::move(rig)), s_(std::move(s)), mode_(mode), log_(std::move(log)) {}

Session::~Session() { stopThread(15000); }

void Session::run() {
  rig_->resetControllers();
  if (s_.msb >= 0) rig_->selectVoice(s_.msb, s_.lsb, s_.program);
  double noise = 0;
  if (mode_ == Mode::TestLevel) {
    ok_ = levelCheck(noise);
  } else {
    ok_ = levelCheck(noise) && record();
  }
  rig_->resetControllers();
  progress_ = 1.0;
}

static double dB(double v) { return 20.0 * std::log10(juce::jmax(v, 1e-9)); }

bool Session::levelCheck(double& noise) {
  log_("Playing test notes, loud, low and high...");
  auto stopping = [this] { return threadShouldExit(); };
  double worst = 0, latency = 0;
  juce::StringArray heard, silent;
  // a drum kit is tested on its kick, snare and hi-hat: the ends of its range
  // are often keys with no sound at all
  std::vector<int> tests = {s_.low, (s_.low + s_.high) / 2, s_.high};
  if (s_.quality == "drums") {
    tests.clear();
    for (const int k : {36, 38, 42})
      if (k >= s_.low && k <= s_.high) tests.push_back(k);
    if (tests.empty()) tests.push_back((s_.low + s_.high) / 2);
    log_("Drum kit: testing on kick (C1), snare (D1) and hi-hat (F#1).");
  }
  for (const int n : tests) {
    juce::AudioBuffer<float> rec;
    int on = 0, off = 0;
    if (!rig_->play(n, 127, 1.5, 4.0, 0.0, rec, on, off, stopping)) { log_("Stopped."); return false; }
    const auto a = analyse(rec, rig_->sampleRate(), on, off, n);
    if (a.silent) {
      silent.add(noteName(n));
      log_("  " + noteName(n) + ": nothing came in (input level " + juce::String(dB(a.peak), 1) + " dB, hiss " +
           juce::String(dB(a.noise), 1) + " dB)");
      continue;
    }
    heard.add(noteName(n));
    log_("  " + noteName(n) + ": peak " + juce::String(dB(a.peak), 1) + " dB");
    worst = juce::jmax(worst, a.peak);
    latency = a.latencyMs;
    noise = a.noise;
  }
  if (heard.isEmpty()) {
    log_("Nothing came in on any test note. Check that the part (RIGHT 1) is on, that the MIDI channel " +
         juce::String("chosen below plays it, and that the recording input is the one the keyboard comes in on. "
                      "If you hear the notes on the keyboard but this still says nothing came in, the sound is not "
                      "reaching this program: in Windows Settings > Privacy > Microphone, allow desktop apps to use "
                      "the microphone, and close other programs using the Scarlett."));
    return false;
  }
  if (!silent.isEmpty() && s_.quality == "drums") {
    log_("The kit made no sound on " + silent.joinIntoString(" and ") + " (fine for some kits): the level is "
         "judged on " + heard.joinIntoString(" and ") + ".");
  } else if (!silent.isEmpty()) {
    log_("The voice made no sound on " + silent.joinIntoString(" and ") + ", but did on " +
         heard.joinIntoString(" and ") + ": it does not reach that far (its range, or an octave setting). Set the "
         "lowest and highest notes to where it sounds, then test again.");
    return false;
  }
  if (worst > 0.8) {
    log_("Too loud (peak " + juce::String(dB(worst), 1) + " dB): turn the Scarlett's gain, or the "
         "keyboard's master volume, down a little and test again.");
    return false;
  }
  if (worst < 0.08) {
    log_("Too quiet (peak " + juce::String(dB(worst), 1) + " dB): turn the gain up and test again.");
    return false;
  }
  log_("Level good: loudest peak " + juce::String(dB(worst), 1) + " dB. Delay through the keyboard: " +
       juce::String(latency, 0) + " ms.");
  return true;
}

bool Session::record() {
  auto stopping = [this] { return threadShouldExit(); };
  const auto& q = qualityById(s_.quality);
  const bool drums = q.id == "drums";
  const double sr = rig_->sampleRate();
  double hold = s_.hold, release = 1.0, noise = 0;
  if (drums) {
    hold = hold > 0 ? hold : 0.5;
    log_("Drum kit: every key from " + noteName(s_.low) + " to " + noteName(s_.high) +
         ", each its own sound; keys that make no sound are skipped.");
  } else {
    log_("Listening to how the voice behaves...");
    const int mid = (s_.low <= 60 && 60 <= s_.high) ? 60 : (s_.low + s_.high) / 2;
    juce::AudioBuffer<float> rec;
    int on = 0, off = 0;
    if (!rig_->play(mid, 100, 6.0, 4.0, 0.0, rec, on, off, stopping)) { log_("Stopped."); return false; }
    const auto a = analyse(rec, sr, on, off, mid);
    noise = a.noise;
    release = a.release;
    if (a.sustained) {
      hold = hold > 0 ? hold : 3.5;
      log_("The voice sustains: it will be looped. Release after the key: about " + juce::String(a.release, 1) + " s.");
    } else {
      hold = hold > 0 ? hold : 8.0;
      log_("The voice fades away: each note is recorded as it dies away. Release about " +
           juce::String(a.release, 1) + " s.");
    }
  }
  std::vector<int> notes;
  for (int n = s_.low; n <= s_.high; n += q.every) notes.push_back(n);
  if (notes.back() != s_.high) notes.push_back(s_.high);
  const int total = (int)(notes.size() * q.velocities.size());
  const double per = 0.3 + hold + juce::jmin(4.0, release) + 0.5;
  log_(juce::String(total) + " recordings (" + juce::String((int)notes.size()) + " notes x " +
       juce::String((int)q.velocities.size()) + " velocities), about " + juce::String(juce::roundToInt(total * per / 60.0)) +
       " minutes. Please keep the room quiet.");

  // never record over a voice kept already: a second "SX Voice" becomes "SX Voice 2"
  auto folder = recordingsFolder().getChildFile(safeName(s_.name));
  if (folder.getChildFile("voice.json").existsAsFile()) {
    const auto first = s_.name;
    for (int k = 2;; ++k) {
      const auto candidate = first + " " + juce::String(k);
      if (!recordingsFolder().getChildFile(safeName(candidate)).getChildFile("voice.json").existsAsFile()) {
        s_.name = candidate;
        break;
      }
    }
    folder = recordingsFolder().getChildFile(safeName(s_.name));
    log_("A voice named \"" + first + "\" is kept already: this one is saved as \"" + s_.name + "\".");
  }
  folder.createDirectory();
  folder.getChildFile("voice.json").deleteFile();   // unfinished until the end
  auto* meta = new juce::DynamicObject();
  juce::var metaVar(meta);
  meta->setProperty("name", s_.name);
  meta->setProperty("created", juce::Time::currentTimeMillis() / 1000.0);
  meta->setProperty("keyboard", rig_->describe());
  meta->setProperty("sample_rate", sr);
  meta->setProperty("hold", hold);
  meta->setProperty("kind", drums ? "drums" : "voice");
  meta->setProperty("bank", s_.bank);   // the SoundFont (group) it belongs to
  juce::Array<juce::var> takes;
  int done = 0, dropoutsTotal = 0;
  const auto t0 = juce::Time::getMillisecondCounterHiRes();
  // the time left, judged from the last notes: later notes can take longer
  // than the first (a longer release), so the pace since the start misleads
  std::vector<double> recent;   // seconds each of the last notes took
  double last = t0;
  for (const int n : notes) {
    for (const int v : q.velocities) {
      juce::AudioBuffer<float> rec;
      int on = 0, off = 0;
      Analysis an;
      for (int attempt = 0, dropouts = 0; attempt < 2 + dropouts; ++attempt) {
        if (!rig_->play(n, v, hold, 8.0, noise, rec, on, off, stopping)) {
          log_("Stopped: this voice was not finished, so it is left out of the SoundFont.");
          return false;
        }
        if (rig_->lastHadDropout() && dropouts < 4) {
          // the computer missed part of the sound: a crackle; record it again
          ++dropouts;
          ++dropoutsTotal;
          log_("  " + noteName(n) + " vel " + juce::String(v) + ": the computer missed part of the sound, recording it again");
          continue;
        }
        an = analyse(rec, sr, on, off, n);
        if (!an.silent) break;
      }
      ++done;
      progress_ = (double)done / total;
      if (an.silent) { log_("  " + noteName(n) + " vel " + juce::String(v) + ": silent, skipped"); continue; }
      if (an.peak > 0.99) {
        log_(noteName(n) + " at velocity " + juce::String(v) + " distorted (it hit the top of the recording "
             "range). Turn the gain down a little and record this voice again.");
        return false;
      }
      if (drums) makeDrumTake(rec, sr, an);
      juce::String nm = noteName(n).replace("#", "s");
      const auto fn = juce::String(n).paddedLeft('0', 3) + "_" + nm + "_v" + juce::String(v).paddedLeft('0', 3) + ".wav";
      if (!writeWav24(folder.getChildFile(fn), rec, sr)) { log_("Could not save " + fn); return false; }
      auto* t = new juce::DynamicObject();
      t->setProperty("note", n);
      t->setProperty("vel", v);
      t->setProperty("file", fn);
      t->setProperty("analysis", an.toVar());
      takes.add(juce::var(t));
      const double now = juce::Time::getMillisecondCounterHiRes();
      recent.push_back((now - last) / 1000.0);
      last = now;
      if (recent.size() > 6) recent.erase(recent.begin());
      double pace = 0;
      for (const double r : recent) pace += r;
      pace /= (double)recent.size();
      const double overall = (now - t0) / 1000.0 / done;
      const double left = juce::jmax(pace, overall) * (total - done);
      log_("  " + juce::String(done) + "/" + juce::String(total) + "  " + noteName(n) + " vel " + juce::String(v) +
           "  peak " + juce::String(dB(an.peak), 1) + " dB  " + (an.looped ? "loop" : "one-shot") + "  " +
           (left < 90 ? juce::String(juce::roundToInt(left)) + " s left"
                      : "~" + juce::String(juce::roundToInt(left / 60.0)) + " min left"));
    }
  }
  meta->setProperty("takes", takes);
  if (!writeJson(folder.getChildFile("voice.json"), metaVar)) { log_("Could not save voice.json"); return false; }
  log_("Voice recorded: " + s_.name);
  if (dropoutsTotal > 0)
    log_("(" + juce::String(dropoutsTotal) + " note(s) were recorded again after the computer missed part of the sound. "
         "If this happens often, close other programs while recording.)");
  const auto out = buildBank(s_.bank, log_);
  return out.existsAsFile();
}

// ------------------------------------------------------------------ the SoundFont
namespace {

struct Take {
  int note, vel;
  juce::File file;
  Analysis a;
};

struct Voice {
  juce::String name, kind;
  double created = 0;
  std::vector<Take> takes;
};

// The voices of one SoundFont: those recorded under its name. A voice kept
// from before SoundFonts had their own voices (no "bank" in its voice.json)
// joins the first SoundFont made after it, and is marked as that one's.
std::vector<Voice> voicesIn(const juce::File& recordings, const juce::String& bank) {
  std::vector<Voice> out;
  for (const auto& d : recordings.findChildFiles(juce::File::findDirectories, false)) {
    const auto j = d.getChildFile("voice.json");
    if (!j.existsAsFile()) continue;
    auto v = juce::JSON::parse(j);
    if (!v.isObject()) continue;
    const auto own = v.getProperty("bank", juce::var()).toString();
    if (own.isNotEmpty() && !own.equalsIgnoreCase(bank)) continue;
    if (own.isEmpty() && bank.isNotEmpty())
      if (auto* o = v.getDynamicObject()) {
        o->setProperty("bank", bank);
        writeJson(j, v);
      }
    Voice voice;
    voice.name = v.getProperty("name", d.getFileName()).toString();
    voice.kind = v.getProperty("kind", "voice").toString();
    voice.created = (double)v.getProperty("created", 0.0);
    if (auto* arr = v.getProperty("takes", juce::var()).getArray())
      for (const auto& t : *arr) {
        Take tk{(int)t.getProperty("note", 60), (int)t.getProperty("vel", 100),
                d.getChildFile(t.getProperty("file", "").toString()), Analysis::fromVar(t.getProperty("analysis", {}))};
        if (!tk.a.silent && tk.file.existsAsFile()) voice.takes.push_back(tk);
      }
    if (!voice.takes.empty()) out.push_back(std::move(voice));
  }
  std::sort(out.begin(), out.end(), [](const Voice& a, const Voice& b) { return a.created < b.created; });
  return out;
}

// The part of a take that goes into the SoundFont, loop blended in, raised by
// 127/velocity because the player scales its sound by velocity.
bool processTake(const Take& t, bool drums, juce::AudioBuffer<float>& body, double& sr, int& loopS, int& loopE,
                 double& release, CleanReport* clean = nullptr) {
  juce::AudioBuffer<float> rec;
  if (!readWav(t.file, rec, sr)) return false;
  // hitches and background noise taken out (the recording itself is kept as made)
  Analysis an = t.a;
  {
    CleanReport scratch;
    int cleanEnd = t.a.end;
    cleanTake(rec, sr, t.a.start, t.note, drums, cleanMode(), clean != nullptr ? *clean : scratch, cleanEnd);
    if (cleanEnd != t.a.end && !drums && t.a.looped) {
      // the repair put back part of a wave: the loop is found again on the repaired note
      Analysis again = analyse(rec, sr, t.a.start, cleanEnd, t.note);
      if (!again.silent) { again.release = an.release; an = again; }
      else an.end = cleanEnd;
    } else {
      an.end = cleanEnd;
    }
  }
  const int start = juce::jlimit(0, rec.getNumSamples() - 1, an.start);
  const int end = juce::jlimit(start + 1, rec.getNumSamples(), an.end);
  const int chs = rec.getNumChannels();
  loopS = loopE = -1;
  release = an.release;
  if (an.looped && !drums) {
    const int s = an.loopStart, e = an.loopEnd;
    if (s > 0 && e > s && e + 8 <= end - start + 8 && start + e <= rec.getNumSamples()) {
      const int xf = (int)std::min<double>({0.12 * sr, (double)(e - s) / 3, (double)s});
      body.setSize(chs, e + 8);
      for (int c = 0; c < chs; ++c) {
        const float* x = rec.getReadPointer(c, start);
        float* y = body.getWritePointer(c);
        for (int i = 0; i < e; ++i) y[i] = x[i];
        if (xf >= 16)
          for (int i = 0; i < xf; ++i) {
            const float k = (float)(i + 1) / (float)xf;
            y[e - xf + i] = x[e - xf + i] * (1 - k) + x[s - xf + i] * k;
          }
        for (int i = 0; i < 8; ++i) y[e + i] = x[s + i];
      }
      loopS = s;
      loopE = e;
    }
  }
  if (loopS < 0) {
    const int n = end - start;
    body.setSize(chs, n);
    for (int c = 0; c < chs; ++c) body.copyFrom(c, 0, rec, c, start, n);
    const int fade = juce::jmin(n / 4, (int)((drums ? 0.03 : 0.15) * sr));
    if (fade > 0)
      for (int c = 0; c < chs; ++c) body.applyGainRamp(c, n - fade, fade, 1.0f, 0.0f);
    if (drums) release = juce::jlimit(0.05, 20.0, n / sr);
  }
  body.applyGain((float)(127.0 / juce::jmax(1, t.vel)));
  return true;
}

void put16(juce::OutputStream& o, int v) { o.writeShort((short)v); }
void put32(juce::OutputStream& o, uint32_t v) { o.writeInt((int)v); }
void name20(juce::OutputStream& o, const juce::String& s) {
  char b[20] = {};
  const auto a = s.toStdString();
  for (size_t i = 0; i < 19 && i < a.size(); ++i) b[i] = (a[i] & 0x80) ? '?' : a[i];
  o.write(b, 20);
}
void chunk(juce::OutputStream& o, const char* tag, const juce::MemoryBlock& body) {
  o.write(tag, 4);
  put32(o, (uint32_t)body.getSize());
  o.write(body.getData(), body.getSize());
  if (body.getSize() & 1) o.writeByte(0);
}

struct Shdr {
  juce::String name;
  uint32_t start, end, ls, le, rate;
  int root, link, type;
};
struct Gen {
  int op, amount;
};

}  // namespace

bool writeBank(const juce::File& recordings, const juce::String& bank, const juce::File& out, const Log& log) {
  const auto voices = voicesIn(recordings, bank);
  if (voices.empty()) { log("No voices recorded under the SoundFont name \"" + bank + "\" yet."); return false; }
  auto tmp = out.getSiblingFile(out.getFileName() + ".part");
  tmp.deleteFile();
  // a stream of its own, closed before the file is renamed: Windows will not
  // rename a file that is still open
  auto stream = std::make_unique<juce::FileOutputStream>(tmp);
  auto& o = *stream;
  if (!o.openedOk()) { log("Could not write " + out.getFullPathName()); return false; }
  o.write("RIFF", 4); put32(o, 0); o.write("sfbk", 4);
  {
    juce::MemoryOutputStream info;
    info.write("INFO", 4);
    juce::MemoryOutputStream x;
    put16(x, 2); put16(x, 1); chunk(info, "ifil", x.getMemoryBlock()); x.reset();
    x.write("EMU8000", 8); chunk(info, "isng", x.getMemoryBlock()); x.reset();
    x.writeString(bank.substring(0, 250)); if (x.getDataSize() & 1) x.writeByte(0);
    chunk(info, "INAM", x.getMemoryBlock()); x.reset();
    x.writeString("Manwel Sampler"); if (x.getDataSize() & 1) x.writeByte(0);
    chunk(info, "ISFT", x.getMemoryBlock());
    chunk(o, "LIST", info.getMemoryBlock());
  }
  const auto sdtaAt = o.getPosition();
  o.write("LIST", 4); put32(o, 0); o.write("sdta", 4); o.write("smpl", 4); put32(o, 0);
  const auto smplStart = o.getPosition();
  uint32_t pos = 0;   // in samples

  std::vector<Shdr> shdr;
  std::vector<Gen> igen;
  std::vector<int> ibag;   // index into igen
  struct Inst { juce::String name; int bag; int bank = 0, program = 0; };
  int nextMelodic = 0, nextKit = 0;
  std::vector<Inst> inst;
  juce::StringArray report;

  for (const auto& v : voices) {
    const bool drums = v.kind == "drums";
    // first pass: the loudest moment, and whether left and right differ
    double top = 1e-9, diff = 0, all = 0;
    for (const auto& t : v.takes) {
      juce::AudioBuffer<float> b; double sr; int s, e; double rel;
      if (!processTake(t, drums, b, sr, s, e, rel)) continue;
      for (int c = 0; c < b.getNumChannels(); ++c) top = juce::jmax(top, (double)b.getMagnitude(c, 0, b.getNumSamples()));
      if (b.getNumChannels() == 2)
        for (int i = 0; i < b.getNumSamples(); ++i) {
          const double l = b.getSample(0, i), r = b.getSample(1, i);
          diff += (l - r) * (l - r);
          all += l * l + r * r;
        }
    }
    const bool stereo = all > 0 && std::sqrt(diff / (all / 2 + 1e-30)) > 0.01;
    const float gain = (float)(0.89 / top);   // 1 dB below full scale
    std::set<int> noteSet, velSet;
    for (const auto& t : v.takes) { noteSet.insert(t.note); velSet.insert(t.vel); }
    const std::vector<int> notes(noteSet.begin(), noteSet.end()), vels(velSet.begin(), velSet.end());
    // a drum kit is a real kit in the SoundFont (bank 128), as players expect;
    // voices are numbered from 0 in bank 0
    inst.push_back({v.name, (int)ibag.size(), drums ? 128 : 0, drums ? nextKit++ : nextMelodic++});
    CleanReport cleaned;
    bool anyLoop = false;
    for (const auto& t : v.takes) {
      juce::AudioBuffer<float> b; double sr; int s, e; double rel;
      if (!processTake(t, drums, b, sr, s, e, rel, &cleaned)) { log("  could not read " + t.file.getFileName()); continue; }
      anyLoop = anyLoop || s >= 0;
      const size_t i = (size_t)(std::find(notes.begin(), notes.end(), t.note) - notes.begin());
      const size_t j = (size_t)(std::find(vels.begin(), vels.end(), t.vel) - vels.begin());
      int lo = i == 0 ? 0 : (notes[i - 1] + t.note) / 2 + 1;
      int hi = i == notes.size() - 1 ? 127 : (t.note + notes[i + 1]) / 2;
      if (drums) lo = hi = t.note;
      const int vlo = j == 0 ? 1 : (vels[j - 1] + t.vel) / 2 + 1;
      const int vhi = j == vels.size() - 1 ? 127 : (t.vel + vels[j + 1]) / 2;
      const int n = b.getNumSamples();
      std::vector<std::vector<int16_t>> sides;
      if (stereo) {
        for (int c = 0; c < 2; ++c) {
          std::vector<int16_t> p((size_t)n);
          for (int k = 0; k < n; ++k)
            p[(size_t)k] = (int16_t)juce::jlimit(-32767, 32767, juce::roundToInt(b.getSample(c, k) * gain * 32767.0f));
          sides.push_back(std::move(p));
        }
      } else {
        std::vector<int16_t> p((size_t)n);
        const int chs = b.getNumChannels();
        for (int k = 0; k < n; ++k) {
          float m = 0;
          for (int c = 0; c < chs; ++c) m += b.getSample(c, k);
          p[(size_t)k] = (int16_t)juce::jlimit(-32767, 32767, juce::roundToInt(m / chs * gain * 32767.0f));
        }
        sides.push_back(std::move(p));
      }
      const int first = (int)shdr.size();
      for (size_t side = 0; side < sides.size(); ++side) {
        o.write(sides[side].data(), sides[side].size() * 2);
        const int16_t zeros[46] = {};
        o.write(zeros, sizeof(zeros));
        Shdr h;
        h.name = v.name.substring(0, 11) + " " + juce::String(t.note) + (sides.size() == 2 ? (side ? "R" : "L") : "") +
                 juce::String(t.vel);
        h.start = pos;
        h.end = pos + (uint32_t)n;
        h.ls = s >= 0 ? pos + (uint32_t)s : pos + 1;
        h.le = s >= 0 ? pos + (uint32_t)e : juce::jmax(pos + 2, h.end - 1);
        h.rate = (uint32_t)juce::roundToInt(sr);
        h.root = t.note;
        h.link = 0;
        h.type = sides.size() == 2 ? (side == 0 ? 4 : 2) : 1;
        shdr.push_back(h);
        pos += (uint32_t)n + 46;
      }
      if (sides.size() == 2) { shdr[(size_t)first].link = first + 1; shdr[(size_t)first + 1].link = first; }
      for (size_t side = 0; side < sides.size(); ++side) {
        ibag.push_back((int)igen.size());
        igen.push_back({43, lo | hi << 8});
        igen.push_back({44, vlo | vhi << 8});
        if (sides.size() == 2) igen.push_back({17, side == 0 ? -500 : 500});
        igen.push_back({38, juce::roundToInt(1200.0 * std::log2(juce::jmax(0.001, rel)))});
        igen.push_back({54, s >= 0 ? 1 : 0});
        igen.push_back({58, t.note});
        igen.push_back({53, first + (int)side});
      }
    }
    report.add("  " + v.name + ": " +
               (drums ? "drum kit, " + juce::String((int)notes.size()) + " keys x " + juce::String((int)vels.size()) + " velocities"
                      : juce::String((int)notes.size()) + " notes x " + juce::String((int)vels.size()) + " velocities, " +
                            (stereo ? "stereo" : "mono") + ", " + (anyLoop ? "looped" : "played through")));
    if (cleanMode() != CleanMode::Off && cleaned.takes > 0) {
      juce::String c = "    cleaned: ";
      c << (cleaned.hitches > 0 ? juce::String(cleaned.hitches) + " hitch(es) repaired in " + juce::String(cleaned.notes) + " note(s)"
                                : juce::String("no hitches found"));
      if (cleanMode() == CleanMode::All) c << ", background noise " << juce::String(cleaned.noiseCutDb / cleaned.takes, 1) << " dB lower";
      if (cleaned.longGaps > 0) c << " (" << cleaned.longGaps << " long gap(s): listen to those notes)";
      report.add(c);
    }
  }
  const auto smplEnd = o.getPosition();
  if ((smplEnd - smplStart) & 1) o.writeByte(0);
  const auto pdtaAt = o.getPosition();

  juce::MemoryOutputStream pd;
  pd.write("pdta", 4);
  juce::MemoryOutputStream x;
  for (size_t p = 0; p < inst.size(); ++p) {
    name20(x, inst[p].name); put16(x, inst[p].program); put16(x, inst[p].bank); put16(x, (int)p); put32(x, 0); put32(x, 0); put32(x, 0);
  }
  name20(x, "EOP"); put16(x, 0); put16(x, 0); put16(x, (int)inst.size()); put32(x, 0); put32(x, 0); put32(x, 0);
  chunk(pd, "phdr", x.getMemoryBlock()); x.reset();
  for (size_t p = 0; p <= inst.size(); ++p) { put16(x, (int)p); put16(x, 0); }
  chunk(pd, "pbag", x.getMemoryBlock()); x.reset();
  for (int k = 0; k < 10; ++k) x.writeByte(0);
  chunk(pd, "pmod", x.getMemoryBlock()); x.reset();
  for (size_t p = 0; p < inst.size(); ++p) { put16(x, 41); put16(x, (int)p); }
  put16(x, 0); put16(x, 0);
  chunk(pd, "pgen", x.getMemoryBlock()); x.reset();
  for (const auto& in : inst) { name20(x, in.name); put16(x, in.bag); }
  name20(x, "EOI"); put16(x, (int)ibag.size());
  chunk(pd, "inst", x.getMemoryBlock()); x.reset();
  for (const int b : ibag) { put16(x, b); put16(x, 0); }
  put16(x, (int)igen.size()); put16(x, 0);
  chunk(pd, "ibag", x.getMemoryBlock()); x.reset();
  for (int k = 0; k < 10; ++k) x.writeByte(0);
  chunk(pd, "imod", x.getMemoryBlock()); x.reset();
  for (const auto& g : igen) { put16(x, g.op); put16(x, g.amount); }
  put16(x, 0); put16(x, 0);
  chunk(pd, "igen", x.getMemoryBlock()); x.reset();
  for (const auto& h : shdr) {
    name20(x, h.name); put32(x, h.start); put32(x, h.end); put32(x, h.ls); put32(x, h.le); put32(x, h.rate);
    x.writeByte((char)h.root); x.writeByte(0); put16(x, h.link); put16(x, h.type);
  }
  name20(x, "EOS"); for (int k = 0; k < 26; ++k) x.writeByte(0);
  chunk(pd, "shdr", x.getMemoryBlock());
  chunk(o, "LIST", pd.getMemoryBlock());
  const auto fileEnd = o.getPosition();
  // the sizes left open
  o.setPosition(4); put32(o, (uint32_t)(fileEnd - 8));
  o.setPosition(sdtaAt + 4); put32(o, (uint32_t)(pdtaAt - sdtaAt - 8));
  o.setPosition(smplStart - 4); put32(o, (uint32_t)(smplEnd - smplStart));
  o.flush();
  const bool ok = o.getStatus().wasOk();
  const auto why = o.getStatus().getErrorMessage();
  stream.reset();   // closed: now it can be renamed
  if (!ok) { log("Could not write the SoundFont: " + why); tmp.deleteFile(); return false; }
  // Windows may hold a new file for a moment (the antivirus scans it): try
  // for up to 15 seconds, then copy it instead of renaming it.
  bool placed = false;
  for (int attempt = 0; attempt < 60 && !placed; ++attempt) {
    if (attempt > 0) juce::Thread::sleep(250);
    if (out.existsAsFile() && !out.deleteFile()) continue;
    placed = tmp.moveFileTo(out);
  }
  if (!placed && !out.existsAsFile() && tmp.copyFileTo(out)) {
    placed = true;
    tmp.deleteFile();
  }
  if (!placed) {
    log("Could not save " + out.getFullPathName() + (out.existsAsFile()
        ? juce::String(": the old one is open in another program (Manwel Organ?). Close it there and press Make "
                       "SoundFont again.")
        : ". The finished SoundFont is in " + tmp.getFileName() + " in the same folder: rename it to " +
              out.getFileName() + ", or press Make SoundFont again."));
    return false;
  }
  log("SoundFont made: " + out.getFullPathName() + "  (" + juce::String(out.getSize() / 1.0e6, 1) + " MB)");
  for (const auto& r : report) log(r);
  return true;
}

juce::File buildBank(const juce::String& bank, const Log& log, juce::File out) {
  if (out == juce::File()) out = bankFile(bank);
  return writeBank(recordingsFolder(), bank, out, log) ? out : juce::File();
}

}  // namespace ms
