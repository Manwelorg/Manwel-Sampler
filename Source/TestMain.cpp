// Runs a whole session against a pretend keyboard, or remakes the SoundFont,
// with no window: for testing the sampler on a machine with no keyboard.
//   manwel-sampler-test --fake organ|strings|piano|drums --name "Test" [--quality standard] [--bank B]
//   manwel-sampler-test --build [--bank B]
// MANWEL_SAMPLER_HOME chooses the folder everything is kept in.
#include "Engine.h"
#include <iostream>

int main(int argc, char** argv) {
  juce::ScopedJuceInitialiser_GUI init;
  juce::StringArray a;
  for (int i = 1; i < argc; ++i) a.add(juce::String::fromUTF8(argv[i]));
  auto opt = [&](const juce::String& k, const juce::String& d) {
    const int i = a.indexOf(k);
    return i >= 0 && i + 1 < a.size() ? a[i + 1] : d;
  };
  ms::Log log = [](const juce::String& s) { std::cout << s << std::endl; };
  ms::Settings s;
  s.bank = opt("--bank", "My SX Voices");
  if (a.contains("--build")) return ms::buildBank(s.bank, log).existsAsFile() ? 0 : 1;
  s.name = opt("--name", "Test");
  s.quality = opt("--quality", "standard");
  const bool drums = s.quality == "drums";
  s.low = ms::parseNote(opt("--low", drums ? "C#-1" : "C1"), 36);
  s.high = ms::parseNote(opt("--high", drums ? "G5" : "C6"), 96);
  ms::Session session(std::make_unique<ms::FakeRig>(opt("--fake", "organ")), s, ms::Session::Mode::Record, log);
  session.startThread();
  while (session.isThreadRunning()) juce::Thread::sleep(50);
  return session.succeeded() ? 0 : 1;
}
