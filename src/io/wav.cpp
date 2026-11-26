#include "io/wav.h"

#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace nw {

namespace {

constexpr std::uint16_t kWavFormatPcm = 1;
constexpr std::uint16_t kWavFormatIeeeFloat = 3;

std::uint16_t read_u16(const unsigned char *p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t read_u32(const unsigned char *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

void append_u16(std::string *out, std::uint16_t value) {
    out->push_back(static_cast<char>(value & 0xff));
    out->push_back(static_cast<char>((value >> 8) & 0xff));
}

void append_u32(std::string *out, std::uint32_t value) {
    out->push_back(static_cast<char>(value & 0xff));
    out->push_back(static_cast<char>((value >> 8) & 0xff));
    out->push_back(static_cast<char>((value >> 16) & 0xff));
    out->push_back(static_cast<char>((value >> 24) & 0xff));
}

bool read_bytes(std::istream &file, char *dst, std::size_t count) {
    file.read(dst, static_cast<std::streamsize>(count));
    return file.gcount() == static_cast<std::streamsize>(count);
}

bool skip_bytes(std::istream &file, std::uint64_t count) {
    while (count > 0) {
        const std::uint64_t step = std::min<std::uint64_t>(
            count, static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()));
        file.seekg(static_cast<std::streamoff>(step), std::ios::cur);
        if (!file) return false;
        count -= step;
    }
    return true;
}

bool set_error(std::string *error, const std::string &message) {
    if (error) *error = message;
    return false;
}

} // namespace

bool read_wav_file(const std::string &path, WavBuffer *out, std::string *error) {
    if (!out) return set_error(error, "null WAV output");
    *out = WavBuffer();

    std::ifstream file(path, std::ios::binary);
    if (!file) return set_error(error, "could not open WAV: " + path);

    char riff[4] = {0};
    char wave[4] = {0};
    unsigned char riff_size[4] = {0};
    if (!read_bytes(file, riff, 4) || std::memcmp(riff, "RIFF", 4) != 0 ||
        !read_bytes(file, reinterpret_cast<char *>(riff_size), 4) ||
        !read_bytes(file, wave, 4) || std::memcmp(wave, "WAVE", 4) != 0) {
        return set_error(error, "not a RIFF/WAVE file: " + path);
    }
    (void)riff_size;

    bool have_fmt = false;
    bool have_data = false;
    std::uint16_t format_tag = 0;
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t bits_per_sample = 0;
    std::vector<unsigned char> data;

    while (file) {
        char chunk_id[4] = {0};
        unsigned char chunk_size_bytes[4] = {0};
        if (!read_bytes(file, chunk_id, 4)) break;
        if (!read_bytes(file, reinterpret_cast<char *>(chunk_size_bytes), 4)) break;
        const std::uint32_t chunk_size = read_u32(chunk_size_bytes);

        if (std::memcmp(chunk_id, "fmt ", 4) == 0) {
            if (chunk_size < 16) {
                return set_error(error, "truncated fmt chunk: " + path);
            }
            unsigned char fmt[16] = {0};
            if (!read_bytes(file, reinterpret_cast<char *>(fmt), 16)) {
                return set_error(error, "truncated fmt chunk: " + path);
            }
            format_tag = read_u16(fmt);
            channels = read_u16(fmt + 2);
            sample_rate = read_u32(fmt + 4);
            bits_per_sample = read_u16(fmt + 14);
            have_fmt = true;

            const std::uint32_t skipped = chunk_size - 16;
            if (!skip_bytes(file, skipped + (skipped & 1u))) break;
        } else if (std::memcmp(chunk_id, "data", 4) == 0) {
            data.resize(chunk_size);
            if (chunk_size > 0 &&
                !read_bytes(file, reinterpret_cast<char *>(data.data()), chunk_size)) {
                return set_error(error, "truncated data chunk: " + path);
            }
            if (chunk_size & 1u) {
                if (!skip_bytes(file, 1)) break;
            }
            have_data = true;
        } else {
            if (!skip_bytes(file, static_cast<std::uint64_t>(chunk_size) +
                                      (chunk_size & 1u))) {
                break;
            }
        }

        if (have_fmt && have_data) break;
    }

    if (!have_fmt || !have_data) {
        return set_error(error, "missing fmt or data chunk: " + path);
    }
    if (channels <= 0 || sample_rate == 0 || bits_per_sample == 0) {
        return set_error(error, "invalid WAV header: " + path);
    }

    std::size_t bytes_per_sample = 0;
    switch (bits_per_sample) {
    case 8: bytes_per_sample = 1; break;
    case 16: bytes_per_sample = 2; break;
    case 24: bytes_per_sample = 3; break;
    case 32: bytes_per_sample = 4; break;
    default:
        return set_error(error, "unsupported WAV bit depth: " + path);
    }

    const std::size_t sample_count = data.size() / bytes_per_sample;
    out->samples.resize(sample_count);
    out->channels = channels;
    out->sample_rate = static_cast<int>(sample_rate);
    out->bits_per_sample = bits_per_sample;
    out->format_tag = format_tag;

    for (std::size_t i = 0; i < sample_count; ++i) {
        const unsigned char *p = data.data() + i * bytes_per_sample;
        switch (bits_per_sample) {
        case 8:
            out->samples[i] = (static_cast<int>(p[0]) - 128) / 128.0f;
            break;
        case 16: {
            const std::int16_t value = static_cast<std::int16_t>(read_u16(p));
            out->samples[i] = static_cast<float>(value) / 32768.0f;
            break;
        }
        case 24: {
            std::int32_t value = static_cast<std::int32_t>(p[0]) |
                                 (static_cast<std::int32_t>(p[1]) << 8) |
                                 (static_cast<std::int32_t>(p[2]) << 16);
            if (value & 0x00800000) value |= ~0x00ffffff;
            /* 24-bit samples are sign-extended in place; use their native
             * full scale, not the 32-bit full scale, or audio is 256x quiet. */
            out->samples[i] = static_cast<float>(value) / 8388608.0f;
            break;
        }
        case 32:
            if (format_tag == kWavFormatIeeeFloat) {
                std::uint32_t bits = read_u32(p);
                float value = 0.0f;
                std::memcpy(&value, &bits, sizeof(value));
                out->samples[i] = value;
            } else {
                const std::int32_t value = static_cast<std::int32_t>(read_u32(p));
                out->samples[i] = static_cast<float>(value) / 2147483648.0f;
            }
            break;
        default:
            break;
        }
    }

    return true;
}

bool write_wav_float(const std::string &path, const float *interleaved,
                     std::size_t frame_count, int channels, int sample_rate,
                     std::string *error) {
    if (!interleaved && frame_count > 0) {
        return set_error(error, "null WAV sample data");
    }
    if (channels <= 0 || sample_rate <= 0) {
        return set_error(error, "invalid WAV format");
    }

    const std::uint64_t total_samples =
        static_cast<std::uint64_t>(frame_count) * static_cast<std::uint64_t>(channels);
    const std::uint64_t data_size_u64 = total_samples * sizeof(float);
    if (data_size_u64 > std::numeric_limits<std::uint32_t>::max() - 36) {
        return set_error(error, "WAV file too large");
    }

    const std::uint32_t data_size = static_cast<std::uint32_t>(data_size_u64);
    const std::uint32_t file_size = 36 + data_size;
    const std::uint16_t format = kWavFormatIeeeFloat;
    const std::uint16_t bits = 32;
    const std::uint16_t block_align = static_cast<std::uint16_t>(channels * sizeof(float));
    const std::uint32_t byte_rate =
        static_cast<std::uint32_t>(sample_rate) * block_align;

    std::string header;
    header.reserve(44);
    header += "RIFF";
    append_u32(&header, file_size);
    header += "WAVE";
    header += "fmt ";
    append_u32(&header, 16);
    append_u16(&header, format);
    append_u16(&header, static_cast<std::uint16_t>(channels));
    append_u32(&header, static_cast<std::uint32_t>(sample_rate));
    append_u32(&header, byte_rate);
    append_u16(&header, block_align);
    append_u16(&header, bits);
    header += "data";
    append_u32(&header, data_size);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return set_error(error, "could not write WAV: " + path);
    file.write(header.data(), static_cast<std::streamsize>(header.size()));
    if (total_samples > 0) {
        file.write(reinterpret_cast<const char *>(interleaved),
                   static_cast<std::streamsize>(total_samples * sizeof(float)));
    }
    if (!file) return set_error(error, "failed while writing WAV: " + path);
    return true;
}

bool write_wav_float(const std::string &path,
                     const std::vector<float> &interleaved,
                     int channels, int sample_rate, std::string *error) {
    if (channels <= 0 || interleaved.size() % static_cast<std::size_t>(channels) != 0) {
        return set_error(error, "interleaved sample count is not channel aligned");
    }
    return write_wav_float(path, interleaved.data(),
                           interleaved.size() / static_cast<std::size_t>(channels),
                           channels, sample_rate, error);
}

bool write_wav_pcm24(const std::string &path, const float *interleaved,
                     std::size_t frame_count, int channels, int sample_rate,
                     std::string *error) {
    if (!interleaved && frame_count > 0) {
        return set_error(error, "null WAV sample data");
    }
    if (channels <= 0 || sample_rate <= 0) {
        return set_error(error, "invalid WAV format");
    }

    const std::uint64_t total_samples =
        static_cast<std::uint64_t>(frame_count) * static_cast<std::uint64_t>(channels);
    const std::uint64_t data_size_u64 = total_samples * 3u;
    /* Header is 4 ("WAVE") + two 8-byte chunks + 40-byte fmt body. */
    if (data_size_u64 > std::numeric_limits<std::uint32_t>::max() - 60) {
        return set_error(error, "WAV file too large");
    }

    const std::uint32_t data_size = static_cast<std::uint32_t>(data_size_u64);
    const std::uint32_t file_size = 60 + data_size;
    const std::uint16_t block_align = static_cast<std::uint16_t>(channels * 3);
    const std::uint32_t byte_rate =
        static_cast<std::uint32_t>(sample_rate) * block_align;
    const std::uint32_t channel_mask = channels == 1 ? 0x4u : 0x3u;
    /* PCM subtype GUID for WAVE_FORMAT_EXTENSIBLE. */
    const unsigned char pcm_guid[16] = {
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
        0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71,
    };

    std::string header;
    header.reserve(68);
    header += "RIFF";
    append_u32(&header, file_size);
    header += "WAVE";
    header += "fmt ";
    append_u32(&header, 40);
    append_u16(&header, 0xFFFE); /* WAVE_FORMAT_EXTENSIBLE */
    append_u16(&header, static_cast<std::uint16_t>(channels));
    append_u32(&header, static_cast<std::uint32_t>(sample_rate));
    append_u32(&header, byte_rate);
    append_u16(&header, block_align);
    append_u16(&header, 24);
    append_u16(&header, 22); /* extension size */
    append_u16(&header, 24); /* valid bits per sample */
    append_u32(&header, channel_mask);
    header.append(reinterpret_cast<const char *>(pcm_guid), sizeof(pcm_guid));
    header += "data";
    append_u32(&header, data_size);

    std::string pcm;
    pcm.reserve(static_cast<std::size_t>(data_size));
    for (std::size_t i = 0; i < total_samples; ++i) {
        float value = interleaved[i];
        if (value > 1.0f) value = 1.0f;
        else if (value < -1.0f) value = -1.0f;
        const std::int32_t sample = static_cast<std::int32_t>(std::lround(
            value * (value < 0.0f ? 8388608.0f : 8388607.0f)));
        const std::uint32_t bits = static_cast<std::uint32_t>(sample) & 0x00ffffffu;
        pcm.push_back(static_cast<char>(bits & 0xffu));
        pcm.push_back(static_cast<char>((bits >> 8) & 0xffu));
        pcm.push_back(static_cast<char>((bits >> 16) & 0xffu));
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return set_error(error, "could not write WAV: " + path);
    file.write(header.data(), static_cast<std::streamsize>(header.size()));
    if (!pcm.empty()) {
        file.write(pcm.data(), static_cast<std::streamsize>(pcm.size()));
    }
    if (!file) return set_error(error, "failed while writing WAV: " + path);
    return true;
}

bool split_stereo(const WavBuffer &source, std::vector<float> *left,
                  std::vector<float> *right, std::string *error) {
    if (!left || !right) return set_error(error, "null stereo output");
    left->clear();
    right->clear();
    if (source.channels < 2) {
        return set_error(error, "source WAV is not stereo");
    }

    const std::size_t frames = source.frame_count();
    left->resize(frames);
    right->resize(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        (*left)[i] = source.samples[i * static_cast<std::size_t>(source.channels)];
        (*right)[i] = source.samples[i * static_cast<std::size_t>(source.channels) + 1];
    }
    return true;
}

bool build_wav_import_clip(const WavBuffer &source, int target_rate,
                           double start_time, const std::string &source_name,
                           ProjectModel *project, ClipModel *out,
                           std::string *error) {
    if (!project || !out) return set_error(error, "null import target");
    if (source.channels <= 0 || source.sample_rate <= 0 ||
        source.samples.empty()) {
        return set_error(error, "invalid WAV data");
    }
    if (target_rate <= 0) return set_error(error, "invalid sample rate");

    const std::size_t frames = source.frame_count();
    if (frames == 0) return set_error(error, "empty WAV file");

    const double ratio =
        static_cast<double>(target_rate) / static_cast<double>(source.sample_rate);
    const std::size_t out_frames =
        std::max<std::size_t>(1, static_cast<std::size_t>(
                                     std::llround(static_cast<double>(frames) * ratio)));

    ClipSource source_data;
    source_data.wav_file = source_name;
    source_data.audio_sample_rate = target_rate;
    source_data.audio_channels = 1;
    source_data.audio_left.resize(out_frames);

    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Audio;
    clip.stereo = false;
    clip.start_time = std::max(0.0, start_time);
    clip.offset = 0.0;
    clip.duration = static_cast<double>(out_frames) /
                    static_cast<double>(target_rate);
    clip.active_length = static_cast<std::int64_t>(out_frames);

    const std::size_t channels = static_cast<std::size_t>(source.channels);
    for (std::size_t i = 0; i < out_frames; ++i) {
        const double position =
            static_cast<double>(i) / ratio;
        const std::size_t low =
            std::min(frames - 1, static_cast<std::size_t>(std::floor(position)));
        const std::size_t high =
            std::min(frames - 1, low + 1);
        const float mix =
            static_cast<float>(position - std::floor(position));
        double sum = 0.0;
        for (std::size_t c = 0; c < channels; ++c) {
            const float a = source.samples[low * channels + c];
            const float b = source.samples[high * channels + c];
            sum += static_cast<double>(a + (b - a) * mix);
        }
        source_data.audio_left[i] =
            static_cast<float>(sum / static_cast<double>(channels));
    }
    generate_peaks(source_data.audio_left, &source_data.peaks);
    clip.source_id = project->add_clip_source(source_data)->id;

    *out = std::move(clip);
    return true;
}

} // namespace nw
