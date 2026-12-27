// Manwel Cleaner: takes away hitches (dropouts, tape-like jumps, clicks) and
// background noise (hiss, hum) from sounds already recorded. The originals are
// never changed: cleaned copies are saved beside them.
//
//  1. Voices recorded with Manwel Sampler: each SoundFont is made again from
//     the original recordings, cleaned, as "<group> (clean).sf2". This is the
//     best way, because the quiet before each note tells the cleaner what the
//     noise sounds like, and a lost bit of wave can be put back.
//  2. Any other .wav or .sf2 files, or whole folders of them.
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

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

// The groups (SoundFont names) of the voices kept in Manwel Sampler's Recordings.
juce::StringArray findGroups() {
  juce::StringArray groups;
  for (const auto& j : ms::recordingsFolder().findChildFiles(juce::File::findFiles, true, "voice.json")) {
    const auto v = juce::JSON::parse(j);
    const auto b = v.getProperty("bank", {}).toString().trim();
    if (b.isNotEmpty()) groups.addIfNotAlreadyThere(b);
  }
  // SoundFonts already made, for voices recorded before groups had names
  for (const auto& f : ms::homeFolder().findChildFiles(juce::File::findFiles, false, "*.sf2")) {
    const auto n = f.getFileNameWithoutExtension();
    if (!n.endsWith("(clean)")) groups.addIfNotAlreadyThere(n);
  }
  return groups;
}

bool isAudio(const juce::File& f) { return f.hasFileExtension("wav") || f.hasFileExtension("sf2"); }

// One job: a list of (from, to) files, or groups to make again.
struct Job {
  juce::Array<juce::File> from, to;
  juce::StringArray groups;
  juce::Array<juce::File> copies[2];   // other files (voice.json) carried into a cleaned folder
};

class Worker : public juce::Thread {
public:
  Worker(Job j, ms::CleanMode m, ms::Log l) : juce::Thread("Manwel Cleaner"), job(std::move(j)), mode(m), log(std::move(l)) {}
  ~Worker() override { stopThread(120000); }
  void run() override {
    ms::setCleanMode(mode);
    const int total = job.groups.size() + job.from.size();
    int done = 0, failed = 0;
    for (const auto& g : job.groups) {
      if (threadShouldExit()) break;
      log("Cleaning the voices of \"" + g + "\" from their recordings...");
      const auto out = ms::homeFolder().getChildFile(juce::File::createLegalFileName(g) + " (clean).sf2");
      const auto made = ms::buildBank(g, log, out);
      if (made == juce::File() || !made.existsAsFile()) ++failed;
      progress = (double)++done / juce::jmax(1, total);
    }
    for (int i = 0; i < job.copies[0].size(); ++i) {
      job.copies[1][i].getParentDirectory().createDirectory();
      job.copies[0][i].copyFileTo(job.copies[1][i]);
    }
    for (int i = 0; i < job.from.size(); ++i) {
      if (threadShouldExit()) break;
      const auto line = ms::cleanFile(job.from[i], job.to[i], mode);
      if (line.contains("could not")) ++failed;
      log(line);
      progress = (double)++done / juce::jmax(1, total);
    }
    if (threadShouldExit()) log("Stopped. What was cleaned so far is saved.");
    else log(failed == 0 ? juce::String("All done. The originals are unchanged; the cleaned copies have \"(clean)\" in their names.")
                         : juce::String(failed) + " item(s) could not be cleaned (see above). The rest are done.");
    progress = 1.0;
    finished = true;
  }
  Job job;
  ms::CleanMode mode;
  ms::Log log;
  std::atomic<double> progress{0};
  std::atomic<bool> finished{false};
};

class Content : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer {
public:
  Content() {
    title_.setText("MANWEL CLEANER", juce::dontSendNotification);
    title_.setFont(juce::FontOptions(26.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kGold);
    sub_.setText("Takes scratches, hitches, clicks, hiss and hum out of sounds you have already recorded. "
                 "Your original files are never changed: cleaned copies are saved with \"(clean)\" in their names.",
                 juce::dontSendNotification);
    sub_.setColour(juce::Label::textColourId, kDim);

    head1_.setText("1. Voices you recorded with Manwel Sampler (best result)", juce::dontSendNotification);
    head2_.setText("2. Any other recorded files: .wav or SoundFont (.sf2)", juce::dontSendNotification);
    for (auto* h : {&head1_, &head2_}) {
      h->setFont(juce::FontOptions(17.0f, juce::Font::bold));
      h->setColour(juce::Label::textColourId, kPale);
    }
    groupsInfo_.setColour(juce::Label::textColourId, kDim);
    groupsInfo_.setJustificationType(juce::Justification::topLeft);
    cleanVoices_.setButtonText("Clean all my voices");
    cleanVoices_.onClick = [this] { cleanMyVoices(); };

    addFiles_.setButtonText("Add files...");
    addFiles_.onClick = [this] { choose(false); };
    addFolder_.setButtonText("Add a folder...");
    addFolder_.onClick = [this] { choose(true); };
    clear_.setButtonText("Clear list");
    clear_.onClick = [this] { chosen_.clear(); showChosen(); };
    cleanFiles_.setButtonText("Clean these files");
    cleanFiles_.onClick = [this] { cleanChosen(); };

    modeL_.setText("What to clean", juce::dontSendNotification);
    modeL_.setColour(juce::Label::textColourId, kDim);
    mode_.addItem("Hitches, clicks and background noise (hiss, hum)", 3);
    mode_.addItem("Hitches and clicks only", 2);
    mode_.setSelectedId(3);

    stop_.setButtonText("Stop");
    stop_.setEnabled(false);
    stop_.onClick = [this] { if (worker_) worker_->signalThreadShouldExit(); };
    show_.setButtonText("Show cleaned files");
    show_.onClick = [this] { (lastPlace_.exists() ? lastPlace_ : ms::homeFolder()).revealToUser(); };

    for (auto* e : {&list_, &log_}) {
      e->setMultiLine(true);
      e->setReadOnly(true);
      e->setScrollbarsShown(true);
      e->setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff120e0b));
      e->setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain));
    }
    for (auto* c : std::initializer_list<juce::Component*>{&title_, &sub_, &head1_, &groupsInfo_, &cleanVoices_, &head2_,
                                                           &addFiles_, &addFolder_, &clear_, &list_, &cleanFiles_,
                                                           &modeL_, &mode_, &stop_, &show_, &bar_, &log_})
      addAndMakeVisible(c);
    refreshGroups();
    showChosen();
    addLine("Manwel Sampler's folder: " + ms::homeFolder().getFullPathName());
    setSize(940, 760);
    startTimerHz(10);
  }
  ~Content() override { worker_.reset(); }

  void paint(juce::Graphics& g) override {
    g.fillAll(kBack);
    g.setColour(kPanel);
    g.fillRoundedRectangle(box1_.toFloat(), 8.0f);
    g.fillRoundedRectangle(box2_.toFloat(), 8.0f);
    if (dragging_) {
      g.setColour(kGold);
      g.drawRoundedRectangle(box2_.toFloat().reduced(2), 8.0f, 3.0f);
    }
  }

  void resized() override {
    auto r = getLocalBounds().reduced(16);
    title_.setBounds(r.removeFromTop(34));
    sub_.setBounds(r.removeFromTop(40));
    r.removeFromTop(8);
    auto bottom = r.removeFromBottom(190);
    box1_ = r.removeFromTop(130);
    r.removeFromTop(10);
    box2_ = r;

    auto a = box1_.reduced(12);
    head1_.setBounds(a.removeFromTop(24));
    auto row = a.removeFromBottom(36);
    cleanVoices_.setBounds(row.removeFromLeft(220));
    groupsInfo_.setBounds(a);

    a = box2_.reduced(12);
    head2_.setBounds(a.removeFromTop(24));
    row = a.removeFromTop(36);
    addFiles_.setBounds(row.removeFromLeft(140));
    row.removeFromLeft(8);
    addFolder_.setBounds(row.removeFromLeft(150));
    row.removeFromLeft(8);
    clear_.setBounds(row.removeFromLeft(110));
    row.removeFromLeft(8);
    cleanFiles_.setBounds(row.removeFromRight(200));
    a.removeFromTop(8);
    list_.setBounds(a);

    row = bottom.removeFromTop(30);
    modeL_.setBounds(row.removeFromLeft(110));
    mode_.setBounds(row.removeFromLeft(juce::jmin(400, row.getWidth() - 300)));
    show_.setBounds(row.removeFromRight(170));
    row.removeFromRight(8);
    stop_.setBounds(row.removeFromRight(90));
    bottom.removeFromTop(6);
    bar_.setBounds(bottom.removeFromTop(18));
    bottom.removeFromTop(6);
    log_.setBounds(bottom);
  }

  // Drag and drop files or folders onto the window
  bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
  void fileDragEnter(const juce::StringArray&, int, int) override { dragging_ = true; repaint(); }
  void fileDragExit(const juce::StringArray&) override { dragging_ = false; repaint(); }
  void filesDropped(const juce::StringArray& files, int, int) override {
    dragging_ = false;
    for (const auto& f : files) add(juce::File(f));
    showChosen();
    repaint();
  }

private:
  void addLine(const juce::String& s) {
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Content>(this), s] {
      if (safe == nullptr) return;
      safe->log_.moveCaretToEnd();
      safe->log_.insertTextAtCaret(s + "\n");
    });
  }

  void refreshGroups() {
    groups_ = findGroups();
    if (groups_.isEmpty()) {
      groupsInfo_.setText("No voices from Manwel Sampler were found in " + ms::homeFolder().getFullPathName() +
                              ". Use part 2 for your files.",
                          juce::dontSendNotification);
      cleanVoices_.setEnabled(false);
    } else {
      groupsInfo_.setText("Found " + juce::String(groups_.size()) + " SoundFont group(s): " + groups_.joinIntoString(", ") +
                              ".\nEach is made again from its original recordings, cleaned, as \"<name> (clean).sf2\" "
                              "in the Manwel Sampler folder. Load those in Manwel Organ.",
                          juce::dontSendNotification);
      cleanVoices_.setEnabled(true);
    }
  }

  void add(const juce::File& f) {
    if (f.isDirectory() || (f.existsAsFile() && isAudio(f))) chosen_.addIfNotAlreadyThere(f);
    else addLine(f.getFileName() + ": not a .wav or .sf2 file, left out");
  }

  void showChosen() {
    if (chosen_.isEmpty()) {
      list_.setText("Drag recorded files or folders here, or press Add files... / Add a folder...\n\n"
                    "A file is cleaned into \"<name> (clean)\" beside it.\n"
                    "A folder (with its sub-folders) is cleaned into a new folder \"<name> - cleaned\" beside it, "
                    "with the same layout.");
      cleanFiles_.setEnabled(false);
      return;
    }
    juce::String t;
    for (const auto& f : chosen_) {
      if (f.isDirectory()) {
        const int n = f.findChildFiles(juce::File::findFiles, true, "*.wav;*.sf2").size();
        t << "[folder] " << f.getFullPathName() << "  (" << n << " sound file(s))\n";
      } else {
        t << f.getFullPathName() << "\n";
      }
    }
    list_.setText(t);
    cleanFiles_.setEnabled(true);
  }

  void choose(bool folder) {
    chooser_ = std::make_unique<juce::FileChooser>(folder ? "Choose a folder of recordings" : "Choose .wav or .sf2 files",
                                                   ms::homeFolder(), folder ? "" : "*.wav;*.sf2");
    const int flags = juce::FileBrowserComponent::openMode |
                      (folder ? juce::FileBrowserComponent::canSelectDirectories
                              : juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems);
    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc) {
      for (const auto& f : fc.getResults()) add(f);
      showChosen();
    });
  }

  ms::CleanMode mode() const { return mode_.getSelectedId() == 2 ? ms::CleanMode::Hitches : ms::CleanMode::All; }

  bool busy() const { return worker_ != nullptr && !worker_->finished; }

  void start(Job job) {
    if (busy()) return;
    worker_.reset();
    worker_ = std::make_unique<Worker>(std::move(job), mode(), [this](const juce::String& s) { addLine(s); });
    worker_->startThread();
    setBusy(true);
  }

  void cleanMyVoices() {
    refreshGroups();
    if (groups_.isEmpty()) return;
    Job j;
    j.groups = groups_;
    lastPlace_ = ms::homeFolder();
    start(std::move(j));
  }

  void cleanChosen() {
    Job j;
    for (const auto& f : chosen_) {
      if (f.isDirectory()) {
        const auto dest = f.getSiblingFile(f.getFileName() + " - cleaned");
        for (const auto& x : f.findChildFiles(juce::File::findFiles, true, "*")) {
          const auto rel = x.getRelativePathFrom(f);
          if (isAudio(x)) {
            j.from.add(x);
            j.to.add(dest.getChildFile(rel));
          } else if (!x.getFileName().startsWithChar('.')) {
            j.copies[0].add(x);   // voice.json and the like go along unchanged
            j.copies[1].add(dest.getChildFile(rel));
          }
        }
        lastPlace_ = dest;
      } else {
        j.from.add(f);
        j.to.add(ms::cleanCopyOf(f));
        lastPlace_ = f.getParentDirectory();
      }
    }
    addLine("Cleaning " + juce::String(j.from.size()) + " file(s)...");
    start(std::move(j));
  }

  void setBusy(bool b) {
    for (auto* c : std::initializer_list<juce::Component*>{&cleanVoices_, &cleanFiles_, &addFiles_, &addFolder_, &clear_, &mode_})
      c->setEnabled(!b);
    stop_.setEnabled(b);
    if (!b) { showChosen(); refreshGroups(); }
  }

  void timerCallback() override {
    progress_ = worker_ ? worker_->progress.load() : 0.0;
    if (worker_ && worker_->finished && stop_.isEnabled()) setBusy(false);
  }

  juce::Label title_, sub_, head1_, head2_, groupsInfo_, modeL_;
  juce::TextButton cleanVoices_, addFiles_, addFolder_, clear_, cleanFiles_, stop_, show_;
  juce::ComboBox mode_;
  juce::TextEditor list_, log_;
  double progress_ = 0;
  juce::ProgressBar bar_{progress_};
  juce::Rectangle<int> box1_, box2_;
  bool dragging_ = false;
  juce::StringArray groups_;
  juce::Array<juce::File> chosen_;
  juce::File lastPlace_;
  std::unique_ptr<juce::FileChooser> chooser_;
  std::unique_ptr<Worker> worker_;
};

class Window : public juce::DocumentWindow {
public:
  Window() : juce::DocumentWindow("Manwel Cleaner", kBack, juce::DocumentWindow::allButtons) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(), true);
    setResizable(true, true);
    setResizeLimits(640, 600, 4000, 4000);
    if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) {
      const auto area = d->userArea.reduced(20);
      setBounds(area.withSizeKeepingCentre(juce::jmin(940, area.getWidth()), juce::jmin(780, area.getHeight())));
    } else {
      centreWithSize(940, 760);
    }
    setVisible(true);
  }
  void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class App : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Manwel Cleaner"; }
  const juce::String getApplicationVersion() override { return MS_VERSION; }
  bool moreThanOneInstanceAllowed() override { return true; }
  void initialise(const juce::String&) override {
    juce::LookAndFeel::setDefaultLookAndFeel(&look_);
    window_ = std::make_unique<Window>();
  }
  void shutdown() override {
    window_.reset();
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
  }
  void systemRequestedQuit() override { quit(); }

private:
  Look look_;
  std::unique_ptr<Window> window_;
};

}  // namespace

START_JUCE_APPLICATION(App)
