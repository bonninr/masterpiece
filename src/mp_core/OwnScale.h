// How an organ is tuned, as its own pipes tell it: for the pipes that come to
// it from elsewhere, to be in tune with them.
#pragma once

#include "OrganModel.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mp {

// Cents beside equal temperament at A = 440 Hz, for each note of the scale, C
// first.
using ScaleCents = std::array<double, 12>;

// The pitch of a pipe there.
double plainPitchHz(const Pipe& pipe);

// A rank that beats with the others. It tells nothing of how they are tuned,
// and tuned like them it would fall silent.
bool isCeleste(const std::string& rankName);

// By what `hzOf` says of a pipe, 0 for nothing. Each note is the middle one of
// its pipes. Nothing where a note has fewer than three, or where a third of
// them are not the pitch of their pipe: an editor's default in every file.
std::optional<ScaleCents> scaleOf(const OrganModel& organ, const std::function<double(const Pipe&)>& hzOf);

// By the notes in the files of its samples, MIDI numbers with their fraction:
// for an organ whose definition takes each recording for in tune. `some` are
// samples enough for that.
std::vector<Id> someOfEachNote(const OrganModel& organ);
std::optional<ScaleCents> scaleInFiles(const OrganModel& organ, const std::unordered_map<Id, double>& notes);

}  // namespace mp
