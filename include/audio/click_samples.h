#ifndef NW_AUDIO_CLICK_SAMPLES_H
#define NW_AUDIO_CLICK_SAMPLES_H

#include <cstdint>
#include <string>
#include <vector>

namespace nw {

/* Loads a WAV, averages its channels to mono, and linearly resamples it to
 * `target_rate`. Used for the metronome's tick/tock assets so playback pitch
 * follows the JACK host rate instead of the bundled 44.1 kHz asset rate. */
bool load_metronome_click(const std::string &path, uint32_t target_rate,
                          std::vector<float> *out, std::string *error = nullptr);

} // namespace nw

#endif
