#ifndef NW_AUDIO_MIDI_BOUNCE_H
#define NW_AUDIO_MIDI_BOUNCE_H

#include <cstdint>
#include <string>
#include <vector>

#include "model/project.h"

namespace nw {

struct MidiBounceResult {
    bool ok = false;
    std::vector<float> left;
    std::vector<float> right;
    uint32_t sample_rate = 0;
    std::string error;
};

/* Offline-renders one MIDI clip through its track's FX chain. The live engine
 * and transport are untouched; mixer, master FX and the loop region are not
 * part of the bounce. The result includes the instrument release tail. */
MidiBounceResult bounce_midi_clip(const ProjectModel &project,
                                  StableId track_id, StableId clip_id,
                                  uint32_t sample_rate);

} // namespace nw

#endif
