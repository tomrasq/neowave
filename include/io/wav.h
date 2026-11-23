#ifndef NW_IO_WAV_H
#define NW_IO_WAV_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw {

struct WavBuffer {
    std::vector<float> samples;
    int channels = 0;
    int sample_rate = 0;
    int bits_per_sample = 0;
    int format_tag = 0;

    std::size_t frame_count() const {
        return channels > 0 ? samples.size() / static_cast<std::size_t>(channels) : 0;
    }
    bool empty() const { return samples.empty(); }
};

bool read_wav_file(const std::string &path, WavBuffer *out,
                   std::string *error = nullptr);

bool write_wav_float(const std::string &path, const float *interleaved,
                     std::size_t frame_count, int channels, int sample_rate,
                     std::string *error = nullptr);

bool write_wav_float(const std::string &path,
                     const std::vector<float> &interleaved,
                     int channels, int sample_rate,
                     std::string *error = nullptr);

bool split_stereo(const WavBuffer &source, std::vector<float> *left,
                  std::vector<float> *right, std::string *error = nullptr);

} // namespace nw

#endif
