#pragma once

namespace voice {

// Voice chat recording: no crash without a recording device, and on a Mac no microphone before the player talks.
void Install();

}  // namespace voice
