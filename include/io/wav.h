#ifndef NW_IO_WAV_H
#define NW_IO_WAV_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw {

struct ProjectModel;
struct ClipModel;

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

/* 24-bit PCM WAV with a WAVE_FORMAT_EXTENSIBLE header. External converters
 * such as the flac CLI reject the float (format tag 3) files above, but accept
 * this format without warnings. */
bool write_wav_pcm24(const std::string &path, const float *interleaved,
                     std::size_t frame_count, int channels, int sample_rate,
                     std::string *error = nullptr);

bool split_stereo(const WavBuffer &source, std::vector<float> *left,
                  std::vector<float> *right, std::string *error = nullptr);

/* Converts any WAV to mono at `target_rate`, generates peaks, and allocates a
 * stable clip id from `project`. The clip is not inserted into the project. */
bool build_wav_import_clip(const WavBuffer &source, int target_rate,
                           double start_time, const std::string &source_name,
                           ProjectModel *project, ClipModel *out,
                           std::string *error = nullptr);

} // namespace nw

#endif
