// Manwel Sampler: the window. Choose where the keyboard's notes go and where its
// sound comes back, name the voice, and record. The result is a SoundFont the
// player adds to Manwel Organ (VOICES & MEMORY > Add voices...).
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Cleanup.h"
#include "Engine.h"

namespace {

const juce::Colour kBack(0xff1d1712), kPanel(0xff2a211a), kGold(0xffd9b25f), kPale(0xfff3e6cc), kDim(0xffb59f80);

class Look : public juce::LookAndFeel_V4 {
public:
  Look() {
    setColourScheme({0xff2a211a, 0xff1d1712, 0xff3a2e24, 0xff7a6650, 0xfff3e6cc, 0xff3a2e24, 0xff1d1712,
                     0xffd9b25f, 0xfff3e6cc});
    setColour(juce::TextButton::buttonColourId, juce::Colour(0xff4a3a2a));
    setColour(juce::TextButton::textColourOffId, kPale);
    setColour(juce::ProgressBar::foregroundColourId, kGold);
  }
};

const char* kSetupText =
    "BEFORE RECORDING, ON THE KEYBOARD\n"
    "- Select the voice on RIGHT 1 (or on RIGHT 2 or 3, with the MIDI channel below set to the channel that part "
    "receives on). Turn the other parts off.\n"
    "- Stop the style, ACMP off, sustain pedal up.\n"
    "- Reverb down or off (Manwel Organ adds its own room).\n"
    "- Make MIDI channel 1 play RIGHT 1: choose the \"Keyboard\" MIDI template, or set Receive channel 1 to "
    "Right1 (names vary a little between models).\n"
    "- Close any other music program: only one program can use the keyboard's MIDI at a time.\n\n"
    "CONNECTING (two ways)\n"
    "Always: the USB (printer) cable from the keyboard's USB TO HOST port. It carries the notes. Choose the "
    "keyboard as the MIDI output below.\n"
    "1. With the Scarlett (every PSR-SX, the SX920 included: their USB carries notes only): the keyboard's OUTPUT L "
    "and R into Scarlett inputs 1 and 2 (set to LINE). Choose the Scarlett as the input device. One cable into "
    "input 1 gives mono.\n"
    "2. Without a sound card, only on keyboards whose USB also carries sound (DGX-670, for example): switch on "
    "\"USB Audio Interface\" in the keyboard's settings and choose the keyboard as the input device.\n"
    "On a phone: a USB-C to USB-B cable (or an OTG adapter on the printer cable); the Scarlett works the same "
    "way through a USB-C adapter.";

class Content : public juce::Component, private juce::Timer {
public:
  explicit Content(juce::AudioDeviceManager& dm)
      : dm_(dm), devices_(dm, 1, 2, 0, 2, false, true, true, false) {
    title_.setText("MANWEL SAMPLER", juce::dontSendNotification);
    title_.setFont(juce::FontOptions(26.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kGold);
    subtitle_.setText("Records your own keyboard's voices into a SoundFont for Manwel Organ",
                      juce::dontSendNotification);
    subtitle_.setColour(juce::Label::textColourId, kDim);
    help_.setMultiLine(true);
    help_.setReadOnly(true);
    help_.setText(kSetupText);
    help_.setColour(juce::TextEditor::backgroundColourId, kPanel);
    help_.setColour(juce::TextEditor::textColourId, kPale);
    for (auto* c : std::initializer_list<juce::Component*>{&title_, &subtitle_, &help_, &devices_, &nameL_, &name_,
                                                            &bankL_, &bank_, &qualityL_, &quality_, &rangeL_, &low_,
                                                            &high_, &voiceNoL_, &msb_, &lsb_, &prog_, &channelL_, &channel_, &cleanL_, &clean_, &cleanFiles_, &test_,
                                                            &record_, &stop_, &rebuild_, &save_, &open_, &progressBar_,
                                                            &log_})
      addAndMakeVisible(c);
    devices_.setItemHeight(30);
    label(nameL_, "Voice name: the single sound (as Manwel Organ will list it)");
    label(bankL_, "SoundFont name: the group (file) this voice goes into");
    label(qualityL_, "Quality");
    label(rangeL_, "Lowest and highest note (middle C is C3)");
    label(voiceNoL_, "Voice number, optional (bank MSB, LSB, program)");
    label(channelL_, "MIDI channel the keyboard part listens on");
    for (int c = 1; c <= 16; ++c) channel_.addItem("Channel " + juce::String(c) + (c == 1 ? "  (RIGHT 1)" : ""), c);
    channel_.setSelectedId(1);
    label(cleanL_, "Clean up when the SoundFont is made (hitches, hiss, hum)");
    clean_.addItem("Clean up: hitches and background noise", 3);
    clean_.addItem("Clean up: hitches only", 2);
    clean_.addItem("Clean up: off (as recorded)", 1);
    {
      const auto saved = ms::homeFolder().getChildFile("cleanup.txt").loadFileAsString().trim();
      clean_.setSelectedId(saved == "off" ? 1 : saved == "hitches" ? 2 : 3, juce::dontSendNotification);
    }
    auto applyClean = [this] {
      const int id = clean_.getSelectedId();
      ms::setCleanMode(id == 1 ? ms::CleanMode::Off : id == 2 ? ms::CleanMode::Hitches : ms::CleanMode::All);
      ms::homeFolder().getChildFile("cleanup.txt").replaceWithText(id == 1 ? "off" : id == 2 ? "hitches" : "all");
    };
    applyClean();
    clean_.onChange = applyClean;
    cleanFiles_.setButtonText("Clean up files...");
    cleanFiles_.setTooltip("Cleaned copies of SoundFonts (.sf2) or .wav files, saved beside them as \"(clean)\"");
    cleanFiles_.onClick = [this] { chooseFilesToClean(); };
    name_.setText("SX Voice");
    bank_.setText("My SX Voices");
    int id = 1;
    for (const auto& q : ms::qualities()) quality_.addItem(q.label, id++);
    quality_.setSelectedId(2);
    quality_.onChange = [this] {
      const bool drums = ms::qualities()[(size_t)quality_.getSelectedId() - 1].id == "drums";
      low_.setText(drums ? "C#-1" : "C1");
      high_.setText(drums ? "G5" : "C6");
    };
    low_.setText("C1");
    high_.setText("C6");
    msb_.setTextToShowWhenEmpty("MSB", kDim);
    lsb_.setTextToShowWhenEmpty("LSB", kDim);
    prog_.setTextToShowWhenEmpty("program", kDim);
    for (auto* e : {&msb_, &lsb_, &prog_}) e->setInputRestrictions(3, "0123456789");
    for (auto* e : {&name_, &bank_, &low_, &high_, &msb_, &lsb_, &prog_}) {
      e->setJustification(juce::Justification::centredLeft);
      e->setFont(juce::FontOptions(16.0f));
      e->setIndents(8, 0);
    }
    test_.setButtonText("Test level");
    record_.setButtonText("Record this voice");
    stop_.setButtonText("Stop");
    rebuild_.setButtonText("Make SoundFont again");
    save_.setButtonText("Save SoundFont as...");
    open_.setButtonText("Show folder");
#if JUCE_ANDROID || JUCE_IOS
    open_.setVisible(false);
#endif
    test_.onClick = [this] { start(ms::Session::Mode::TestLevel); };
    record_.onClick = [this] { start(ms::Session::Mode::Record); };
    stop_.onClick = [this] {
      if (session_) session_->signalThreadShouldExit();
    };
    rebuild_.onClick = [this] {
      const auto f = ms::buildBank(bank_.getText(), [this](const juce::String& s) { addLine(s); });
      juce::ignoreUnused(f);
    };
    save_.onClick = [this] { saveAs(); };
    open_.onClick = [] { ms::homeFolder().revealToUser(); };
    log_.setMultiLine(true);
    log_.setReadOnly(true);
    log_.setScrollbarsShown(true);
    log_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 14.0f, juce::Font::plain));
    log_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff120e0b));
    addLine("Recordings and SoundFonts are kept in: " + ms::homeFolder().getFullPathName());
    refresh();
    startTimer(150);
  }

  ~Content() override {
    stopTimer();
    session_.reset();
    cleaner_.reset();
  }

  int preferredHeight(int width) const { return width < 760 ? 2050 : 1150; }

  void paint(juce::Graphics& g) override { g.fillAll(kBack); }

  void resized() override {
    auto r = getLocalBounds().reduced(14);
    const bool narrow = getWidth() < 760;
    title_.setBounds(r.removeFromTop(34));
    subtitle_.setBounds(r.removeFromTop(24));
    r.removeFromTop(8);
    auto top = r.removeFromTop(narrow ? 360 + 300 : 360);
    if (narrow) {
      help_.setBounds(top.removeFromTop(350));
      top.removeFromTop(10);
      devices_.setBounds(top);
    } else {
      help_.setBounds(top.removeFromLeft(top.getWidth() / 2 - 6));
      top.removeFromLeft(12);
      devices_.setBounds(top);
    }
    r.removeFromTop(12);
    // the choices: two columns on a wide screen, one on a phone
    auto fields = r.removeFromTop(narrow ? 7 * 64 : 4 * 64);
    juce::Rectangle<int> colA = fields, colB = fields;
    if (!narrow) {
      colA = fields.removeFromLeft(fields.getWidth() / 2 - 6);
      fields.removeFromLeft(12);
      colB = fields;
    }
    auto row = [](juce::Rectangle<int>& col, juce::Label& l) {
      l.setBounds(col.removeFromTop(22));
      auto a = col.removeFromTop(36);
      col.removeFromTop(6);
      return a;
    };
    auto a = row(colA, nameL_);
    name_.setBounds(a.removeFromLeft(juce::jmin(460, a.getWidth())));
    a = row(colA, bankL_);
    bank_.setBounds(a.removeFromLeft(juce::jmin(460, a.getWidth())));
    auto& c2 = narrow ? colA : colB;
    a = row(c2, qualityL_);
    quality_.setBounds(a.removeFromLeft(juce::jmin(460, a.getWidth())));
    a = row(c2, rangeL_);
    low_.setBounds(a.removeFromLeft(100));
    a.removeFromLeft(10);
    high_.setBounds(a.removeFromLeft(100));
    a = row(c2, channelL_);
    channel_.setBounds(a.removeFromLeft(juce::jmin(260, a.getWidth())));
    a = row(narrow ? colA : colB, cleanL_);
    clean_.setBounds(a.removeFromLeft(juce::jmin(330, a.getWidth())));
    a.removeFromLeft(8);
    cleanFiles_.setBounds(a.removeFromLeft(juce::jmin(160, a.getWidth())));
    a = row(colA, voiceNoL_);
    msb_.setBounds(a.removeFromLeft(80));
    a.removeFromLeft(8);
    lsb_.setBounds(a.removeFromLeft(80));
    a.removeFromLeft(8);
    prog_.setBounds(a.removeFromLeft(100));
    r.removeFromTop(10);
    auto buttons = r.removeFromTop(narrow ? 2 * 44 + 8 : 44);
    std::vector<juce::Button*> bs = {&test_, &record_, &stop_, &rebuild_, &save_};
    if (open_.isVisible()) bs.push_back(&open_);
    const int perRow = narrow ? 3 : (int)bs.size();
    const int bw = (buttons.getWidth() - (perRow - 1) * 8) / perRow;
    for (size_t i = 0; i < bs.size(); ++i) {
      const int rr = (int)i / perRow, cc = (int)i % perRow;
      bs[i]->setBounds(buttons.getX() + cc * (bw + 8), buttons.getY() + rr * 52, bw, 44);
    }
    r.removeFromTop(10);
    progressBar_.setBounds(r.removeFromTop(22));
    r.removeFromTop(8);
    log_.setBounds(r);
  }

private:
  void label(juce::Label& l, const juce::String& t) {
    l.setText(t, juce::dontSendNotification);
    l.setColour(juce::Label::textColourId, kDim);
  }

  void addLine(const juce::String& s) {
    const juce::ScopedLock sl(lock_);
    pending_.add(s);
  }

  ms::Settings settings() const {
    ms::Settings s;
    s.name = name_.getText().trim().isEmpty() ? juce::String("SX Voice") : name_.getText().trim();
    s.bank = bank_.getText().trim().isEmpty() ? juce::String("My SX Voices") : bank_.getText().trim();
    s.quality = ms::qualities()[(size_t)juce::jmax(1, quality_.getSelectedId()) - 1].id;
    s.low = ms::parseNote(low_.getText(), 36);
    s.high = ms::parseNote(high_.getText(), 96);
    if (s.low > s.high) std::swap(s.low, s.high);
    if (msb_.getText().isNotEmpty() && prog_.getText().isNotEmpty()) {
      s.msb = juce::jlimit(0, 127, msb_.getText().getIntValue());
      s.lsb = juce::jlimit(0, 127, lsb_.getText().getIntValue());
      s.program = juce::jlimit(1, 128, prog_.getText().getIntValue());
    }
    return s;
  }

  void start(ms::Session::Mode mode) {
    if (session_ && session_->isThreadRunning()) return;
    session_.reset();
    safeBuffer();
    auto rig = std::make_unique<ms::LiveRig>(dm_, juce::jmax(1, channel_.getSelectedId()));
    juce::String why;
    if (!rig->ready(why)) { addLine(why); return; }
    addLine(juce::String(mode == ms::Session::Mode::Record ? "Recording: " : "Testing: ") + rig->describe());
    if (const auto w = rig->midiWarning(); w.isNotEmpty()) addLine(w);
    session_ = std::make_unique<ms::Session>(std::move(rig), settings(), mode,
                                             [this](const juce::String& s) { addLine(s); });
    session_->startThread();
    refresh();
  }

  // Recording needs no quick response, only an unbroken stream: a larger audio
  // buffer (about 40 ms) gives the computer room, so busy moments do not cut
  // holes in the sound (heard as crackles).
  void safeBuffer() {
    auto* d = dm_.getCurrentAudioDevice();
    if (d == nullptr) return;
    auto setup = dm_.getAudioDeviceSetup();
    const int target = juce::roundToInt(d->getCurrentSampleRate() * 0.04);
    int best = setup.bufferSize;
    for (const int b : d->getAvailableBufferSizes())
      if (b > best && b <= juce::jmax(target, 512)) best = b;
    if (best > setup.bufferSize) {
      setup.bufferSize = best;
      if (dm_.setAudioDeviceSetup(setup, true).isEmpty())
        addLine("Audio buffer set to " + juce::String(best) + " samples for unbroken recording.");
    }
  }

  // Files the player chooses, cleaned on a thread of their own: copies beside
  // them, "(clean)" in the name; the originals are never changed.
  void chooseFilesToClean() {
    if (cleaner_ && cleaner_->isThreadRunning()) { addLine("Still cleaning the files chosen before."); return; }
    chooser_ = std::make_unique<juce::FileChooser>("Choose SoundFonts (.sf2) or .wav files to clean", ms::homeFolder(), "*.sf2;*.wav");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::canSelectMultipleItems,
                          [this](const juce::FileChooser& fc) {
                            juce::Array<juce::File> files;
                            for (const auto& u : fc.getURLResults())
                              if (u.isLocalFile()) files.add(u.getLocalFile());
                            if (files.isEmpty()) return;
                            addLine("Cleaning " + juce::String(files.size()) + " file(s)...");
                            const auto mode = ms::cleanMode();
                            cleaner_ = std::make_unique<CleanThread>(files, mode == ms::CleanMode::Off ? ms::CleanMode::All : mode,
                                                                     [this](const juce::String& s) { addLine(s); });
                            cleaner_->startThread();
                          });
  }

  struct CleanThread : juce::Thread {
    CleanThread(juce::Array<juce::File> f, ms::CleanMode m, ms::Log l)
        : juce::Thread("Manwel Sampler cleaning"), files(std::move(f)), mode(m), log(std::move(l)) {}
    ~CleanThread() override { stopThread(60000); }
    void run() override {
      for (const auto& line : ms::cleanFiles(files, mode)) log(line);
      log("Cleaning done. Load the \"(clean)\" copies in Manwel Organ in place of the originals.");
    }
    juce::Array<juce::File> files;
    ms::CleanMode mode;
    ms::Log log;
  };

  void saveAs() {
    const auto f = ms::bankFile(bank_.getText().trim().isEmpty() ? "My SX Voices" : bank_.getText().trim());
    if (!f.existsAsFile()) { addLine("No SoundFont yet: record a voice first, or press Make SoundFont again."); return; }
    chooser_ = std::make_unique<juce::FileChooser>("Save the SoundFont", juce::File::getSpecialLocation(
                                                       juce::File::userDocumentsDirectory).getChildFile(f.getFileName()),
                                                   "*.sf2");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, f](const juce::FileChooser& fc) {
                            const auto url = fc.getURLResult();
                            if (url.isEmpty()) return;
                            std::unique_ptr<juce::OutputStream> os;
                            if (url.isLocalFile()) {
                              auto dest = url.getLocalFile();
                              dest.deleteFile();
                              os = std::make_unique<juce::FileOutputStream>(dest);
                            } else {
                              os = url.createOutputStream();
                            }
                            juce::FileInputStream in(f);
                            if (os == nullptr || !in.openedOk()) { addLine("Could not save there."); return; }
                            os->writeFromInputStream(in, -1);
                            os->flush();
                            addLine("Saved: " + (url.isLocalFile() ? url.getLocalFile().getFullPathName() : url.toString(false)));
                          });
  }

  void refresh() {
    const bool busy = session_ && session_->isThreadRunning();
    test_.setEnabled(!busy);
    record_.setEnabled(!busy);
    rebuild_.setEnabled(!busy);
    save_.setEnabled(!busy);
    stop_.setEnabled(busy);
    for (auto* c : std::initializer_list<juce::Component*>{&name_, &bank_, &quality_, &low_, &high_, &msb_, &lsb_, &prog_, &channel_, &devices_})
      c->setEnabled(!busy);
  }

  void timerCallback() override {
    juce::StringArray lines;
    {
      const juce::ScopedLock sl(lock_);
      lines.swapWith(pending_);
    }
    for (const auto& l : lines) {
      log_.moveCaretToEnd();
      log_.insertTextAtCaret(l + "\n");
    }
    progress_ = session_ ? session_->progress() : 0.0;
    const bool busy = session_ && session_->isThreadRunning();
    if (busy != wasBusy_) {
      wasBusy_ = busy;
      if (!busy && session_) addLine(session_->succeeded() ? "Done." : "Not finished.");
      refresh();
    }
  }

  juce::AudioDeviceManager& dm_;
  juce::Label title_, subtitle_;
  juce::TextEditor help_;
  juce::AudioDeviceSelectorComponent devices_;
  juce::Label nameL_, bankL_, qualityL_, rangeL_, voiceNoL_, channelL_, cleanL_;
  juce::ComboBox channel_, clean_;
  juce::TextButton cleanFiles_;
  std::unique_ptr<juce::Thread> cleaner_;
  juce::TextEditor name_, bank_, low_, high_, msb_, lsb_, prog_;
  juce::ComboBox quality_;
  juce::TextButton test_, record_, stop_, rebuild_, save_, open_;
  double progress_ = 0;
  juce::ProgressBar progressBar_{progress_};
  juce::TextEditor log_;
  juce::CriticalSection lock_;
  juce::StringArray pending_;
  std::unique_ptr<ms::Session> session_;
  std::unique_ptr<juce::FileChooser> chooser_;
  bool wasBusy_ = false;
};

// The content scrolls on a phone.
class Main : public juce::Component {
public:
  explicit Main(juce::AudioDeviceManager& dm) : content_(dm) {
    view_.setViewedComponent(&content_, false);
    view_.setScrollBarsShown(true, false);
    addAndMakeVisible(view_);
    setSize(1100, 860);
  }
  void resized() override {
    view_.setBounds(getLocalBounds());
    const int w = view_.getMaximumVisibleWidth();
    content_.setSize(w, juce::jmax(getHeight(), content_.preferredHeight(w)));
  }

private:
  juce::Viewport view_;
  Content content_;
};

juce::File deviceStateFile() { return ms::homeFolder().getChildFile("devices.xml"); }
juce::File windowStateFile() { return ms::homeFolder().getChildFile("window.txt"); }

class Window : public juce::DocumentWindow {
public:
  Window() : juce::DocumentWindow("Manwel Sampler", kBack, juce::DocumentWindow::allButtons) {
    setUsingNativeTitleBar(true);
    std::unique_ptr<juce::XmlElement> saved(juce::XmlDocument::parse(deviceStateFile()));
    dm_.initialise(2, 2, saved.get(), true);
    setContentOwned(new Main(dm_), true);
#if JUCE_ANDROID || JUCE_IOS
    setFullScreen(true);
#else
    // Fit the screen it opens on (Windows' display scaling makes screens
    // shorter than they look), so the title bar with minimise, maximise and
    // close is always in view; the contents scroll in a smaller window.
    setResizable(true, false);
    setResizeLimits(520, 420, 16384, 16384);
    const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
    const int w = juce::jmin(1100, area.getWidth() - 40), h = juce::jmin(860, area.getHeight() - 80);
    centreWithSize(w, h);
    const auto lastPlace = windowStateFile().loadFileAsString();
    if (lastPlace.isNotEmpty() && restoreWindowStateFromString(lastPlace)) {
      // a window last left on a screen that is gone, or larger than this one
      const bool onScreen = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getBounds()) != nullptr;
      if (!onScreen || getHeight() > area.getHeight() || getY() < area.getY()) centreWithSize(w, h);
    }
#endif
    setVisible(true);
  }
  ~Window() override {
#if !(JUCE_ANDROID || JUCE_IOS)
    windowStateFile().replaceWithText(getWindowStateAsString());
#endif
    if (auto xml = dm_.createStateXml()) xml->writeTo(deviceStateFile());
    clearContentComponent();
  }
  void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

private:
  juce::AudioDeviceManager dm_;
};

class App : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Manwel Sampler"; }
  const juce::String getApplicationVersion() override { return MS_VERSION; }
  bool moreThanOneInstanceAllowed() override { return false; }
  void initialise(const juce::String&) override {
    juce::LookAndFeel::setDefaultLookAndFeel(&look_);
    if (juce::RuntimePermissions::isRequired(juce::RuntimePermissions::recordAudio) &&
        !juce::RuntimePermissions::isGranted(juce::RuntimePermissions::recordAudio)) {
      juce::RuntimePermissions::request(juce::RuntimePermissions::recordAudio, [this](bool) {
        window_ = std::make_unique<Window>();
      });
      return;
    }
    window_ = std::make_unique<Window>();
  }
  void shutdown() override {
    window_.reset();
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
  }

private:
  Look look_;
  std::unique_ptr<Window> window_;
};

}  // namespace

START_JUCE_APPLICATION(App)
