#include "audio/click_samples.h"

#include "io/wav.h"

#include <algorithm>
#include <cmath>

namespace nw {

bool load_metronome_click(const std::string &path, uint32_t target_rate,
                          std::vector<float> *out, std::string *error) {
    if (!out || target_rate == 0) {
        if (error) *error = "invalid metronome sample request: " + path;
        return false;
    }
    out->clear();

    WavBuffer wav;
    if (!read_wav_file(path, &wav, error)) return false;
    if (wav.channels <= 0 || wav.sample_rate <= 0 || wav.frame_count() == 0) {
        if (error) *error = "invalid metronome sample: " + path;
        return false;
    }

    const std::size_t frames = wav.frame_count();
    const double ratio =
        static_cast<double>(target_rate) / static_cast<double>(wav.sample_rate);
    const std::size_t out_frames =
        std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(
                                     static_cast<double>(frames) * ratio)));
    out->resize(out_frames);

    for (std::size_t dst = 0; dst < out_frames; ++dst) {
        const double position = static_cast<double>(dst) /
                                static_cast<double>(ratio);
        std::size_t i0 = static_cast<std::size_t>(position);
        if (i0 >= frames) i0 = frames - 1;
        std::size_t i1 = i0 + 1 < frames ? i0 + 1 : frames - 1;
        const float fraction =
            static_cast<float>(position - static_cast<double>(i0));

        float s0 = 0.0f;
        float s1 = 0.0f;
        for (int channel = 0; channel < wav.channels; ++channel) {
            const std::size_t base0 = i0 * static_cast<std::size_t>(wav.channels);
            const std::size_t base1 = i1 * static_cast<std::size_t>(wav.channels);
            s0 += wav.samples[base0 + static_cast<std::size_t>(channel)];
            s1 += wav.samples[base1 + static_cast<std::size_t>(channel)];
        }
        const float divisor = static_cast<float>(wav.channels);
        s0 /= divisor;
        s1 /= divisor;
        (*out)[dst] = s0 + (s1 - s0) * fraction;
    }
    return true;
}

} // namespace nw
