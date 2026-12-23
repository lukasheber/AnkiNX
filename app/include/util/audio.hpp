#pragma once

#include <functional>
#include <string>
#include <vector>

// Plays card audio ([sound:...] files) with SDL2_mixer: MP3, OGG/Vorbis,
// Opus, WAV and tracker formats. Files are played one after another.
namespace audio
{

// Replace the queue with `paths` and start playing. Missing files are skipped.
// `stopped` is called once, on the UI thread, when they have all played (true)
// or were cut short by stop() or another play() (false).
void play(const std::vector<std::string>& paths, std::function<void(bool atEnd)> stopped = {});
void stop();
// Whether something is playing, being decoded, or queued.
bool playing();
// Release the audio device (call before exit).
void shutdown();

} // namespace audio
