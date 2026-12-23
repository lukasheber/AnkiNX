// Silent audio backend for builds without SDL2_mixer (ANKINX_AUDIO=OFF).
#include "util/audio.hpp"

namespace audio
{
void play(const std::vector<std::string>&, std::function<void(bool)> stopped)
{
    if (stopped)
        stopped(false);
}
void stop() { }
bool playing() { return false; }
void shutdown() { }
} // namespace audio
