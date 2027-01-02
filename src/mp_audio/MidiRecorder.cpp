#include "MidiRecorder.h"

#include <algorithm>
#include <cmath>

namespace mp {

MidiRecorder::MidiRecorder() {
  // The keys playback holds down: a handful at a time, and the room for them
  // is there from the start, so the audio thread never has to look for it.
  held_.reserve(128);
}

void MidiRecorder::prepare(double sampleRate) {
  const double was = sampleRate_;
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  if (sampleRate_ == was) return;
  const auto moved = [by = sampleRate_ / was](int64_t at) {
    return static_cast<int64_t>(std::llround(static_cast<double>(at) * by));
  };
  for (auto& e : events_) e.samplePos = moved(e.samplePos);
  writePos_ = moved(writePos_);
  blockStart_ = moved(blockStart_);
  playPos_ = moved(playPos_);
}

void MidiRecorder::startRecording(Take take) {
  if (take == Take::Replace) {
    events_.clear();
    // Reserve enough that a few minutes of playing never allocates on the audio
    // thread. A busy organist produces perhaps 50 events a second.
    events_.reserve(16384);
    writePos_ = 0;
    registration_ = false;
    registrationEvents_ = 0;
  } else {
    // The same room after the take that is kept: a take read from a file
    // holds exactly what it needs, and the audio thread must not grow it.
    events_.reserve(events_.size() + 16384);
  }
  // Append keeps the take and the write head where they are: the new events
  // land after the old ones on the same clock, so the take plays back as one
  // performance with no gap in it.
  saved_ = false;
  state_ = State::Recording;
}

void MidiRecorder::stopRecording() {
  if (state_ == State::Recording) state_ = State::Idle;
}

void MidiRecorder::startPlayback() {
  if (events_.empty()) return;
  playPos_ = 0;
  playIndex_ = 0;
  restarted_ = state_ == State::Playing;
  state_ = State::Playing;
}

void MidiRecorder::stopPlayback() {
  if (state_ == State::Playing) state_ = State::Idle;
}

void MidiRecorder::clear() {
  events_.clear();
  state_ = State::Idle;
  saved_ = false;
  writePos_ = playPos_ = 0;
  playIndex_ = 0;
  // What playback holds stays listed: the next block lets go of it.
  registration_ = false;
  registrationEvents_ = 0;
  organ_.clear();
}

void MidiRecorder::takeOver(MidiRecorder& other) {
  other.prepare(sampleRate_);
  state_ = State::Idle;
  events_.swap(other.events_);
  saved_ = other.saved_;
  writePos_ = other.writePos_;
  playPos_ = 0;
  playIndex_ = 0;
  registration_ = other.registration_;
  registrationEvents_ = other.registrationEvents_;
  organ_.swap(other.organ_);
}

void MidiRecorder::captureRegistration(uint32_t switchId, bool engaged) {
  if (state_ != State::Recording) return;
  saved_ = false;
  events_.push_back({writePos_, registrationEvent(switchId, engaged), 0});
  registration_ = true;
  ++registrationEvents_;
}

void MidiRecorder::dropRegistration() {
  uint32_t id = 0;
  bool on = false;
  events_.erase(std::remove_if(events_.begin(), events_.end(),
                               [&](const Event& e) { return readRegistration(e.message, id, on); }),
                events_.end());
  registration_ = false;
  registrationEvents_ = 0;
  playIndex_ = std::min(playIndex_, events_.size());
}

namespace {
// The bytes after FF 7F and the length: the non-commercial ID 7D, then "MP".
constexpr uint8_t kTag[3] = {0x7D, 0x4D, 0x50};
constexpr uint8_t kSwitch = 0x01, kOrgan = 0x02;

juce::MidiMessage metaOf(const std::vector<uint8_t>& data) {
  // One length byte: every event here is shorter than 128 bytes.
  std::vector<uint8_t> raw{0xFF, 0x7F, static_cast<uint8_t>(data.size())};
  raw.insert(raw.end(), data.begin(), data.end());
  return juce::MidiMessage(raw.data(), static_cast<int>(raw.size()));
}

// The data of one of these events, kind first, or nullptr.
const uint8_t* ownData(const juce::MidiMessage& m, int& size) {
  if (!m.isMetaEvent() || m.getMetaEventType() != 0x7F) return nullptr;
  size = m.getMetaEventLength();
  const uint8_t* d = m.getMetaEventData();
  if (size < 4 || d[0] != kTag[0] || d[1] != kTag[1] || d[2] != kTag[2]) return nullptr;
  return d + 3;
}
}  // namespace

juce::MidiMessage MidiRecorder::registrationEvent(uint32_t switchId, bool engaged) {
  return metaOf({kTag[0], kTag[1], kTag[2], kSwitch, static_cast<uint8_t>(switchId >> 24),
                 static_cast<uint8_t>(switchId >> 16), static_cast<uint8_t>(switchId >> 8),
                 static_cast<uint8_t>(switchId), static_cast<uint8_t>(engaged ? 1 : 0)});
}

bool MidiRecorder::readRegistration(const juce::MidiMessage& m, uint32_t& switchId, bool& engaged) {
  int size = 0;
  const uint8_t* d = ownData(m, size);
  if (d == nullptr || d[0] != kSwitch || size != 9) return false;
  switchId = static_cast<uint32_t>(d[1]) << 24 | static_cast<uint32_t>(d[2]) << 16 |
             static_cast<uint32_t>(d[3]) << 8 | d[4];
  engaged = d[5] != 0;
  return true;
}

juce::MidiMessage MidiRecorder::organEvent(const std::string& name) {
  std::vector<uint8_t> data{kTag[0], kTag[1], kTag[2], kOrgan};
  data.insert(data.end(), name.begin(), name.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(name.size(), 120)));
  return metaOf(data);
}

bool MidiRecorder::readOrgan(const juce::MidiMessage& m, std::string& name) {
  int size = 0;
  const uint8_t* d = ownData(m, size);
  if (d == nullptr || d[0] != kOrgan) return false;
  name.assign(reinterpret_cast<const char*>(d + 1), static_cast<size_t>(size - 4));
  return true;
}

double MidiRecorder::lengthSeconds() const {
  if (events_.empty()) return 0.0;
  return static_cast<double>(events_.back().samplePos) / sampleRate_;
}

double MidiRecorder::positionSeconds() const {
  const int64_t pos = state_ == State::Playing ? playPos_ : writePos_;
  return static_cast<double>(pos) / sampleRate_;
}

void MidiRecorder::captureLive(const juce::MidiMessage& message, int deviceId) {
  if (state_ != State::Recording) return;
  // In time order: after everything at or before the start of this block.
  const auto at = std::upper_bound(
      events_.begin(), events_.end(), blockStart_,
      [](int64_t pos, const Event& e) { return pos < e.samplePos; });
  events_.insert(at, Event{blockStart_, message, deviceId});
  saved_ = false;
}

void MidiRecorder::releaseHeld(std::vector<Playback>& out) {
  for (const auto& h : held_)
    out.push_back({h.deviceId, juce::MidiMessage::noteOff(h.channel, h.note), 0});
  held_.clear();
}

void MidiRecorder::process(juce::MidiBuffer& midi, int numSamples,
                           std::vector<Playback>& out) {
  out.clear();
  if (numSamples <= 0) return;

  // Playback that has ended, begun again from the top, or given way to a
  // recording lets go of the keys it left down. As note-offs in this block,
  // so each pipe gets its release; `out` is never captured, so they stay out
  // of the take.
  if (restarted_ || state_ != State::Playing) releaseHeld(out);
  letGo_ = restarted_ || (played_ && state_ != State::Playing);
  restarted_ = false;
  played_ = state_ == State::Playing;

  if (state_ == State::Recording) {
    blockStart_ = writePos_;
    for (const auto meta : midi) {
      // events_ may grow here, which allocates. Recording is a deliberate act
      // and the reserve above covers a long session; a reallocation costs one
      // late block rather than a fault, which is the right trade for a feature
      // the player switches on knowingly.
      events_.push_back({writePos_ + meta.samplePosition, meta.getMessage(), 0});
      saved_ = false;
    }
    writePos_ += numSamples;
    return;
  }

  if (state_ == State::Playing) {
    const int64_t blockEnd = playPos_ + numSamples;
    while (playIndex_ < events_.size() &&
           events_[playIndex_].samplePos < blockEnd) {
      const auto& e = events_[playIndex_];
      const int offset =
          static_cast<int>(juce::jlimit<int64_t>(0, numSamples - 1,
                                                 e.samplePos - playPos_));
      // The console it came from goes with it: it is what says which manual
      // the note plays, and a take that lost it would play on the manual the
      // channel means in the organ's own assignment.
      out.push_back({e.deviceId, e.message, offset});
      if (e.message.isNoteOnOrOff()) {
        const int channel = e.message.getChannel();
        const int note = e.message.getNoteNumber();
        // The key let go: it is no longer held by playback.
        for (size_t i = 0; i < held_.size(); ++i)
          if (held_[i].deviceId == e.deviceId && held_[i].channel == channel && held_[i].note == note) {
            held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
          }
        // A key struck again: the one held down is the same key.
        if (e.message.isNoteOn())
          held_.push_back({e.deviceId, channel, note});
      }
      ++playIndex_;
    }
    playPos_ = blockEnd;

    // Stop at the end rather than looping: a recording that silently repeats
    // is confusing, and looping is a transport feature, not a default.
    if (playIndex_ >= events_.size()) state_ = State::Idle;
  }
}

std::vector<MidiRecorder::TakeEvent> MidiRecorder::takeEvents() const {
  std::vector<TakeEvent> out;
  out.reserve(events_.size());
  for (const auto& e : events_)
    out.push_back({static_cast<double>(e.samplePos) / sampleRate_, e.message, e.deviceId});
  return out;
}

bool MidiRecorder::writeTake(const juce::File& file, const std::vector<TakeEvent>& events,
                             const DeviceName& nameOf, const std::string& organ) {
  if (events.empty()) return false;
  juce::MidiFile mf;
  // Ticks per quarter note; with a 1 second = 1 quarter mapping below this
  // gives millisecond resolution, which is finer than any console sends.
  const short ticksPerQuarter = 960;
  mf.setTicksPerQuarterNote(ticksPerQuarter);

  // A quarter lasts a second, said in the file: with no tempo event every
  // reader takes 120 bpm, and a take played back at half its length.
  juce::MidiMessageSequence tempo;
  tempo.addEvent(juce::MidiMessage::tempoMetaEvent(1000000), 0.0);
  if (!organ.empty()) tempo.addEvent(organEvent(organ), 0.0);
  mf.addTrack(tempo);

  // A track per console, the one of no console first.
  std::vector<int> devices;
  for (const auto& e : events)
    if (std::find(devices.begin(), devices.end(), e.deviceId) == devices.end()) devices.push_back(e.deviceId);
  std::sort(devices.begin(), devices.end());
  for (const int device : devices) {
    juce::MidiMessageSequence track;
    const std::string name = device != 0 && nameOf ? nameOf(device) : std::string();
    if (!name.empty()) track.addEvent(juce::MidiMessage::textMetaEvent(9, juce::String::fromUTF8(name.c_str())), 0.0);
    for (const auto& e : events)
      if (e.deviceId == device) {
        juce::MidiMessage m = e.message;
        m.setTimeStamp(e.seconds * ticksPerQuarter);
        track.addEvent(m);
      }
    track.updateMatchedPairs();
    mf.addTrack(track);
  }

  return writeMidi(file, mf);
}

bool MidiRecorder::writeMidi(const juce::File& file, const juce::MidiFile& midi, int format) {
  file.getParentDirectory().createDirectory();
  juce::TemporaryFile fresh(file);
  {
    juce::FileOutputStream out(fresh.getFile());
    if (!out.openedOk() || !midi.writeTo(out, format)) return false;
    out.flush();
    if (out.getStatus().failed()) return false;
  }
  return fresh.overwriteTargetFileWithTemporary();
}

bool MidiRecorder::saveToFile(const juce::File& file, const DeviceName& nameOf) {
  if (!writeTake(file, takeEvents(), nameOf, organ_)) return false;
  // The take is on disk now, so a new recording may replace it without asking.
  saved_ = true;
  return true;
}

bool MidiRecorder::loadFromFile(const juce::File& file, const DeviceId& idOf) {
  juce::FileInputStream in(file);
  if (!in.openedOk()) return false;

  juce::MidiFile mf;
  if (!mf.readFrom(in)) return false;
  mf.convertTimestampTicksToSeconds();

  // Read whole before it replaces the take that is there: a file with nothing
  // to play leaves that one.
  std::vector<Event> events;
  std::string organName;
  size_t registrationEvents = 0;
  for (int t = 0; t < mf.getNumTracks(); ++t) {
    const auto* track = mf.getTrack(t);
    // The console a track was played on, by the name it opens with; a track
    // with no name, or a console not known here, plays by the organ's own
    // assignment of its channels.
    int device = 0;
    for (int i = 0; i < track->getNumEvents() && device == 0; ++i) {
      const auto& m = track->getEventPointer(i)->message;
      if (m.isMetaEvent() && m.getMetaEventType() == 9 && idOf)
        device = idOf(m.getTextFromTextMetaEvent().toStdString());
    }
    for (int i = 0; i < track->getNumEvents(); ++i) {
      const auto& m = track->getEventPointer(i)->message;
      // Tempo and names carry no performance; the registration does.
      if (std::string organ; readOrgan(m, organ)) organName = organ;
      uint32_t id = 0;
      bool on = false;
      const bool registration = readRegistration(m, id, on);
      if (m.isMetaEvent() && !registration) continue;
      if (registration) ++registrationEvents;
      events.push_back(
          {static_cast<int64_t>(m.getTimeStamp() * sampleRate_), m, device});
    }
  }
  if (events.empty()) return false;
  std::stable_sort(events.begin(), events.end(),
                   [](const Event& a, const Event& b) {
                     return a.samplePos < b.samplePos;
                   });
  clear();
  events_.swap(events);
  organ_ = std::move(organName);
  registrationEvents_ = registrationEvents;
  registration_ = registrationEvents > 0;
  // The take came from a file, so it is on disk: a new recording may replace
  // it without asking.
  saved_ = true;
  // The write head sits at the end of the take, so that recording on from here
  // carries on after what the file holds.
  writePos_ = events_.back().samplePos + 1;
  return true;
}

} // namespace mp
