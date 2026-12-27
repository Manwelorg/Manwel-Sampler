MANWEL SAMPLER
Records the voices and drum kits of your own keyboard (Yamaha PSR-SX
series or newer PSR, or any keyboard that takes MIDI) into a SoundFont
(.sf2) for Manwel Organ, or any program that plays SoundFonts.

=====================================================================
RUN THIS
=====================================================================
  Windows:  run manwel-sampler-windows-setup.exe once, then open
            "Manwel Sampler" from the desktop or the Start menu.
            (Portable: unzip manwel-sampler-windows-portable.zip and
            double-click "Manwel Sampler.exe".)
  Android:  install manwel-sampler-android.apk, open Manwel Sampler,
            and allow it to record audio when it asks.
  Download: https://github.com/Manwelorg/Manwel-Sampler/releases/tag/latest-build

  Building it yourself (any computer with CMake and a C++ compiler):
      cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
      cmake --build build --target ManwelSampler
=====================================================================

CONNECTING (two ways)
  Always: the USB (printer) cable from the keyboard's USB TO HOST port. It
  carries the notes. In the app, choose the keyboard as the MIDI Output.

  1. With a Focusrite Scarlett (or any audio interface): the keyboard's
     OUTPUT L and R into inputs 1 and 2, set to LINE. Choose the Scarlett
     as the Input and tick both channels. One cable into input 1: mono.
     This is the way for every PSR-SX, the SX920 included: their USB port
     carries notes only, no sound.
  2. Without a sound card, only on keyboards whose USB port also carries
     sound (the DGX-670, for example): switch on "USB Audio Interface" in
     the keyboard's settings and choose the keyboard as the Input.

  On a phone: a USB-C to USB-B cable (or a USB-C OTG adapter on the printer
  cable). The Scarlett works the same way through a USB-C adapter.

CRACKLES OR HITCHES IN A RECORDING
  These come from the computer missing moments of the incoming sound. With
  the Scarlett, choose "ASIO" as Audio device type and "Focusrite USB ASIO"
  as the device: its own driver is the steadiest. Close other programs while
  recording. The sampler also uses a larger audio buffer while recording,
  and records again any note during which Windows reports a missed moment.

ON THE KEYBOARD
  - Select the voice on RIGHT 1; RIGHT 2, RIGHT 3 and LEFT off. (A voice
    on RIGHT 2 or 3 works too: set the MIDI channel in the app to the
    channel that part receives on, in the keyboard's MIDI Receive page.)
  - Style stopped, ACMP off, sustain pedal up, reverb down or off.
  - MIDI channel 1 plays RIGHT 1: choose the "Keyboard" MIDI template, or
    set Receive channel 1 to Right1 (names vary a little between models).
  - Close other music programs (Manwel Organ too) while recording.

USING IT
  1. Choose the Input and the MIDI Output.
  2. Press "Test level". It plays loud low, middle and high notes and says
     whether the level is good, too loud or too quiet. Adjust the Scarlett's
     gain (or the keyboard's volume) until it says good. Then leave it.
  3. Type the voice's name, choose the quality, press "Record this voice".
  4. When it finishes, the SoundFont is made: "My SX Voices.sf2" holds
     every voice recorded so far. "Save SoundFont as..." copies it wherever
     you like (on a phone: Downloads, Google Drive, and so on).

QUALITY
  Quick      every 4 notes, 1 velocity          ~5 minutes a voice
  Standard   every 3 notes, 3 velocities        ~10-20 minutes
  Fine       every 2 notes, 4 velocities        ~20-40 minutes
  Best       every note, 5 velocities           ~1-2 hours
  Drum kit   every key C#-1 to G5, each its own sound, 3 velocities
  Held voices (organ, strings, pads) are looped without clicks; fading
  voices (piano, guitar) are kept whole as they die away.

IN MANWEL ORGAN
  VOICES & MEMORY > Add voices..., and choose the .sf2. Every voice in it
  is listed by the name you gave. Drum kits and recorded bass, guitar and
  pad voices can be chosen for the styles.

WHERE THINGS ARE KEPT
  Windows: Documents\Manwel Sampler    Android: the app's own folder
  Recordings\<voice>\  the original 24-bit recordings and voice.json; the
  SoundFont can be remade from them with "Make SoundFont again". Delete a
  voice's folder and remake to drop it. Recordings made by the Python
  auto-sampler (Manwel-Auto-Sampler.zip) use the same layout: copy their
  folders into Recordings and press "Make SoundFont again".

OPTIONAL: VOICE NUMBER
  Instead of choosing the voice on the keyboard by hand, type its bank
  select MSB, LSB and program number from your keyboard's Data List.

SIGNING THE ANDROID APP (once, optional)
  Without a key of your own, each Android build is signed with a passing
  debug key: it installs, but a newer one only installs after the old one
  is uninstalled. To sign every build with one key of your own:
  1. On a PC with Java (Android Studio includes it), in a Command Prompt:
       keytool -genkeypair -keystore manwel-sampler.jks -alias manwel-sampler -keyalg RSA -keysize 2048 -validity 10000
     It asks for a password and a few details. Keep the file and the
     password safe: never put them in the repository.
  2. In PowerShell, in the same folder, copy the key as text:
       [Convert]::ToBase64String([IO.File]::ReadAllBytes("manwel-sampler.jks")) | Set-Clipboard
  3. On GitHub: Manwel-Sampler > Settings > Secrets and variables > Actions
     > New repository secret:
       ANDROID_KEYSTORE_BASE64    paste the text from step 2
       ANDROID_KEYSTORE_PASSWORD  the password from step 1
  The next build is signed with it.

LICENCE
  Manwel Sampler is free software under the GNU General Public License,
  version 3 or later (LICENSE). It is built on the JUCE framework, used
  under the AGPLv3 (https://juce.com).

## Manwel Cleaner (cleans sounds already recorded)

Installed together with Manwel Sampler, with its own desktop icon **Manwel Cleaner**
(or download manwel-cleaner-windows.zip alone and run "Manwel Cleaner.exe").

1. **Clean all my voices**: every SoundFont group you recorded with Manwel Sampler is made again from the
   original recordings, cleaned, as "<group> (clean).sf2" in Documents\Manwel Sampler. Load those in Manwel Organ.
2. **Any other files**: drag .wav or .sf2 files, or whole folders, onto the window (or use Add files... /
   Add a folder...), then press **Clean these files**. A file gets a "(clean)" copy beside it; a folder gets a
   new folder "<name> - cleaned" beside it with the same layout.

Nothing you recorded is changed or deleted.

## Cleaning scratches, hitches and hiss

Your own recordings: choose **Clean up: hitches and background noise** (the default), then press
**Make SoundFont again** with each group's SoundFont name. The cleaned SoundFont replaces the old one.
The original .wav recordings are never changed.

Other files: press **Clean up files...**, choose one or more .sf2 or .wav files (hold Ctrl to choose
several). A cleaned copy is saved beside each one with "(clean)" in its name; the original stays as it was.

Cleaning from your recordings works best, because the silence before each note tells the cleaner what
the hiss sounds like, and a hitch can be repaired by putting back the missing part of the wave.
A finished SoundFont has no silence to learn from and its samples must keep their length, so there
hitches are smoothed over rather than put back.
