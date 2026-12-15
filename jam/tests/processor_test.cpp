// Wormhole Jam's processor, driven as a host drives it, with no host: the
// sound passes through untouched, the features come out frame by frame to the
// sender's ring, nothing goes out of a MIDI output it does not have, the band's
// part one track a DAW, and the state a DAW saves is JamState's lines alone.
// Wormhole Show's is show/tests/show_processor_test.cpp.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "JamProcessor.h"

using namespace wormhole::jam;

namespace {

int failures = 0;

void check(const char* label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label, detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

}  // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI juce;  // the message manager JUCE's classes expect

  // The key store for this run: a band key kept for a show on a port nothing answers on,
  // so the link holds a secret the saved state must never carry (JamLink.h).
  const auto keys = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("wormhole-jam-processor-test.json");
  const std::string secret = "0123456789abcdef0123456789abcdef";
  {
    KeyStore store;
    store.current = "ws://127.0.0.1:9";
    store.setRoom(store.current, "processor-test");
    store.setKey(store.current, {"abcdef01", "Ola", secret, false});
    store.save(keys.getFullPathName().toStdString());
  }
#if JUCE_WINDOWS
  _putenv_s("WORMHOLE_JAM_KEYS", keys.getFullPathName().toRawUTF8());
#else
  setenv("WORMHOLE_JAM_KEYS", keys.getFullPathName().toRawUTF8(), 1);
#endif
  const double rate = 48000;
  const int block = 512, blocks = 94;    // 48,128 samples: 50 whole frames of 960

  JamProcessor p;
  p.setPlayConfigDetails(2, 2, rate, block);
  p.prepareToPlay(rate, block);

  juce::AudioBuffer<float> buffer(2, block);
  juce::MidiBuffer midi;
  bool untouched = true, midiSilent = true;
  int n = 0;
  for (int b = 0; b < blocks; ++b) {
    for (int i = 0; i < block; ++i, ++n) {
      const float x = 0.5f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * static_cast<float>(n) / static_cast<float>(rate));
      buffer.setSample(0, i, x);
      buffer.setSample(1, i, x);
    }
    juce::AudioBuffer<float> before(buffer);
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.5f), 0);
    p.processBlock(buffer, midi);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < block; ++i) untouched = untouched && buffer.getSample(c, i) == before.getSample(c, i);
    midiSilent = midiSilent && midi.isEmpty();
  }
  check("the sound passes through untouched", untouched);
  check("the MIDI in: a player's notes taken, not passed on", midiSilent);
  check("Jam takes MIDI and makes none: the notes out are Wormhole Show's", p.acceptsMidi() && !p.producesMidi());
  check("50 frames of 20 ms from 48,128 samples", p.features().framesDone() == 50, std::to_string(p.features().framesDone()));

  // A 0.5 sine is -9.03 dBFS RMS: (72 - 9.03) / 72 * 255 = 223.
  const FeatureFrame last = p.features().latestFrame();
  check("the level is a 0.5 sine's, -9 dBFS", std::abs(last.level - 223) <= 1, std::to_string(last.level));
  check("440 Hz lands in the 150 to 600 band, above the others", last.bands[1] > last.bands[0] && last.bands[1] > last.bands[2] && last.bands[1] > last.bands[3]);

  std::vector<FeatureFrame> taken(64);
  const int got = p.features().takeFrames(taken.data(), 64);
  check("the sender's ring hands over every frame, in order", got == 50 && taken[49].level == last.level, std::to_string(got));
  check("and is empty after", p.features().takeFrames(taken.data(), 64) == 0);
  check("one hit: the sine starting from silence", p.features().hitsDone() == 1, std::to_string(p.features().hitsDone()));

  JamState s;
  s.track = "Keyboardist";
  s.sendFeatures = false;
  p.setState(s);
  juce::MemoryBlock saved;
  p.getStateInformation(saved);
  const std::string text(static_cast<const char*>(saved.getData()), saved.getSize());
  check("the saved state is JamState's lines alone", text == s.write(), text);
  JamProcessor q;
  q.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  check("and reads back into a new instance", q.state() == s);

  const std::string smuggled = "wormhole-jam 1\ntrack=Drums\nbandKey=secret-123\n";
  q.setStateInformation(smuggled.data(), static_cast<int>(smuggled.size()));
  q.getStateInformation(saved);
  const std::string resaved(static_cast<const char*>(saved.getData()), saved.getSize());
  check("a key in a loaded state is never saved again", resaved.find("secret") == std::string::npos, resaved);

  // The show: one link for every instance, its key from the store, never in the state.
  check("every instance shares the one link", &p.link() == &q.link());
  check("its key store is the one named for the run", JamLink::keyFile() == keys);
  check("the kept key is the link's", p.link().status().keyName == "Ola", p.link().status().words);
  p.getStateInformation(saved);
  const std::string withKey(static_cast<const char*>(saved.getData()), saved.getSize());
  check("and the saved state holds none of it", withKey.find(secret) == std::string::npos && withKey.find("Ola") == std::string::npos && withKey.find("processor-test") == std::string::npos, withKey);
  check("a code typed wrong is said at once", !p.link().join("0123-4567-89AB0").empty());

  const auto before = p.features().framesDone();
  p.processBlock(buffer, midi);
  check("with sending off, nothing is computed", p.features().framesDone() == before);

  // The band's part: one instance a DAW, off until chosen in a DAW, never a key in the state.
  check("in a DAW the band is off until chosen", p.bandPart() == JamProcessor::BandPart::Off && !p.link().bandTaken());
  JamState inBand = p.state();
  inBand.band = true;
  p.setState(inBand);
  check("chosen, this track holds the band's part", p.bandPart() == JamProcessor::BandPart::Holds);
  q.prepareToPlay(rate, block);
  JamState alsoBand = q.state();
  alsoBand.band = true;
  q.setState(alsoBand);
  check("a second track wanting it is told another holds it", q.bandPart() == JamProcessor::BandPart::Taken);
  {
    // Joined to no show, nobody is heard: the sound still passes through untouched.
    bool same = true;
    for (int b = 0; b < 8; ++b) {
      juce::AudioBuffer<float> before(buffer);
      p.processBlock(buffer, midi);
      q.processBlock(buffer, midi);
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < block; ++i) same = same && buffer.getSample(c, i) == before.getSample(c, i);
    }
    check("in the band with nobody else, the sound passes through untouched", same);
  }
  inBand.band = false;
  p.setState(inBand);
  q.setState(alsoBand);
  check("let go, the other track takes it", p.bandPart() == JamProcessor::BandPart::Off && q.bandPart() == JamProcessor::BandPart::Holds);
  q.getStateInformation(saved);
  const std::string bandSaved(static_cast<const char*>(saved.getData()), saved.getSize());
  check("the band's choice is saved, and still no key", bandSaved.find("band=1") != std::string::npos && bandSaved.find(secret) == std::string::npos, bandSaved);

  // A set saved before the split, this instance sending Live's sound: it says so, does nothing of it, saves none of it.
  const std::string old = "wormhole-jam 1\ntrack=Master\nsendFeatures=1\nband=0\nhearBand=1\nnotes=all\nsendToHost=1\n";
  JamProcessor r;
  r.setStateInformation(old.data(), static_cast<int>(old.size()));
  r.getStateInformation(saved);
  const std::string oldSaved(static_cast<const char*>(saved.getData()), saved.getSize());
  check("a state from before the split, sending Live's sound, says it moved to Wormhole Show", r.state().movedToShow);
  check("and saves only Jam's lines", oldSaved == "wormhole-jam 2\ntrack=Master\nsendFeatures=1\nband=0\nhearBand=1\n", oldSaved);

  keys.deleteFile();
  std::printf("\n%s\n", failures ? (std::to_string(failures) + " failed").c_str() : "All passed.");
  return failures ? 1 : 0;
}
