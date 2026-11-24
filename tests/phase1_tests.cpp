#include "audio/click_samples.h"
#include "audio/protocol.h"
#include "core/json.h"
#include "io/project_io.h"
#include "io/wav.h"
#include "model/project.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
using namespace nw;

namespace {

int g_failures = 0;
int g_checks = 0;

void report_failure(const char *file, int line, const std::string &message) {
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
    ++g_failures;
}

#define CHECK(condition)                                                            \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(condition)) {                                                         \
            report_failure(__FILE__, __LINE__, #condition);                         \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(actual, expected, epsilon)                                       \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                              \
        const double e_ = static_cast<double>(expected);                            \
        if (!(std::fabs(a_ - e_) <= (epsilon))) {                                   \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +             \
                               " (got " + std::to_string(a_) + ")");                \
        }                                                                           \
    } while (0)

std::string old_projects_root() {
    const char *env = std::getenv("NW_OLD_PROJECTS");
    return env ? std::string(env) : std::string("/home/tomrasq/dev/neowave.old");
}

std::string old_project(const std::string &name) {
    return (fs::path(old_projects_root()) / name).string();
}

struct TempDir {
    fs::path path;

    TempDir() {
        path = fs::temp_directory_path() /
               ("neowave-phase1-" + std::to_string(static_cast<long>(::getpid())));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

double sample_sum(const std::vector<float> &samples) {
    double sum = 0.0;
    for (const float sample : samples) sum += sample;
    return sum;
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

void write_pcm24_wav(const fs::path &path,
                     const std::vector<unsigned char> &bytes) {
    std::string wav = "RIFF";
    append_u32(&wav, static_cast<std::uint32_t>(36 + bytes.size()));
    wav += "WAVEfmt ";
    append_u32(&wav, 16);
    append_u16(&wav, 1);
    append_u16(&wav, 1);
    append_u32(&wav, 48000);
    append_u32(&wav, 48000 * 3);
    append_u16(&wav, 3);
    append_u16(&wav, 24);
    wav += "data";
    append_u32(&wav, static_cast<std::uint32_t>(bytes.size()));
    wav.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());

    std::ofstream file(path, std::ios::binary);
    file.write(wav.data(), static_cast<std::streamsize>(wav.size()));
}

void collect_ids(const ProjectModel &project, std::set<StableId> *ids) {
    for (const TrackModel &track : project.tracks) {
        ids->insert(track.id);
        for (const ClipModel &clip : track.clips) ids->insert(clip.id);
        for (const FxEntry &fx : track.fx_chain) ids->insert(fx.id);
    }
    for (const FxEntry &fx : project.master.fx_chain) ids->insert(fx.id);
}

void test_json() {
    const std::string text =
        R"({"a":1,"b":[true,null,"x\"y"],"obj":{"k":-2.5,"flag":false}})";
    JsonValue root;
    std::string error;
    CHECK(JsonValue::parse(text, &root, &error));
    CHECK(root.is_object());
    CHECK(root.get_int("a") == 1);

    const JsonValue *array = root.find("b");
    CHECK(array && array->is_array());
    if (array) {
        CHECK(array->items().size() == 3);
        CHECK(array->items()[0].bool_value() == true);
        CHECK(array->items()[1].is_null());
        CHECK(array->items()[2].string_value() == "x\"y");
    }

    const JsonValue *object = root.find("obj");
    CHECK(object && object->get_number("k") == -2.5);
    CHECK(object && object->get_bool("flag") == false);

    JsonValue reparsed;
    CHECK(JsonValue::parse(root.dump(), &reparsed, &error));
    const JsonValue *reparsed_string = reparsed.find("b");
    CHECK(reparsed_string && reparsed_string->items()[2].string_value() == "x\"y");

    JsonValue invalid;
    CHECK(!JsonValue::parse("{\"a\":}", &invalid));
}

void test_model_helpers() {
    CHECK(NW_MIDI_PPQ == 960);
    CHECK(PEAK_BLOCK_SIZE == 256);
    CHECK(bar_ticks(4) == 3840);
    CHECK(bar_ticks(0) == 3840);
    CHECK_NEAR(bar_seconds(4, 120.0), 2.0, 1e-9);
    CHECK(seconds_to_ticks(1.0, 120.0) == 1920);
    CHECK_NEAR(ticks_to_seconds(1920, 120.0), 1.0, 1e-9);
    CHECK(ticks_to_samples(1920, 120.0, 48000) == 48000);
    CHECK(seconds_to_samples(1.0, 48000) == 48000);

    CHECK(uri_encode_path("a b/c") == "a%20b/c");
    CHECK(uri_decode_path("a%20b/c") == "a b/c");

    std::vector<float> samples(PEAK_BLOCK_SIZE + 2, 0.0f);
    samples[3] = 0.5f;
    samples[PEAK_BLOCK_SIZE] = -0.25f;
    PeakBuffer peaks;
    generate_peaks(samples, &peaks);
    CHECK(peaks.capacity() == 2);
    CHECK_NEAR(peaks.max_data[0], 0.5f, 1e-6);
    CHECK_NEAR(peaks.min_data[1], -0.25f, 1e-6);
}

void test_midi_project() {
    ProjectModel project;
    std::string error;
    CHECK(load_project(old_project("midi-test.nw"), &project, &error));
    CHECK(project.version == 2);
    CHECK_NEAR(project.tempo, 110.0, 1e-9);
    CHECK(project.time_signature_numerator == 4);
    CHECK(project.time_signature_denominator == 4);
    CHECK(!project.loop.enabled);
    CHECK(project.tracks.size() == 1);
    CHECK(project.master.fx_chain.empty());
    CHECK_NEAR(project.master.volume, 1.0f, 1e-6);

    if (project.tracks.empty()) return;
    const TrackModel &track = project.tracks[0];
    CHECK(track.clips.size() == 1);
    CHECK(track.fx_chain.size() == 1);
    if (!track.fx_chain.empty()) {
        CHECK(track.fx_chain[0].plugin_uri ==
              "https://grumpydog.dev/plugins/polysynth");
        CHECK(track.fx_chain[0].enabled);
        bool found_volume = false;
        for (const FxPort &port : track.fx_chain[0].ports) {
            if (port.symbol == "volume") {
                found_volume = true;
                CHECK_NEAR(port.value, 0.5, 1e-6);
            }
        }
        CHECK(found_volume);
    }

    if (track.clips.empty()) return;
    const ClipModel &clip = track.clips[0];
    CHECK(clip.kind == ClipKind::Midi);
    CHECK(clip.notes.size() == 10);
    CHECK_NEAR(clip.start_time, 2.181818182, 1e-7);
    CHECK_NEAR(clip.duration, 4.398484708, 1e-7);
    CHECK(clip.length_ticks == 7741);
    if (!clip.notes.empty()) {
        CHECK(clip.notes[0].start_tick == 960);
        CHECK(clip.notes[0].length_tick == 960);
        CHECK(clip.notes[0].pitch == 31);
        CHECK(clip.notes[0].velocity == 100);
        CHECK(clip.notes.back().pitch == 43);
    }

    std::set<StableId> ids;
    collect_ids(project, &ids);
    CHECK(ids.size() >= 3);
    CHECK(ids.count(kInvalidStableId) == 0);
}

void test_funk_project() {
    ProjectModel project;
    std::string error;
    CHECK(load_project(old_project("funk-110.nw"), &project, &error));
    CHECK(project.version == 1);
    CHECK_NEAR(project.tempo, 110.0, 1e-9);
    CHECK(project.tracks.size() == 4);

    std::size_t audio_clips = 0;
    std::size_t midi_clips = 0;
    for (const TrackModel &track : project.tracks) {
        for (const ClipModel &clip : track.clips) {
            if (clip.kind == ClipKind::Audio) ++audio_clips;
            if (clip.kind == ClipKind::Midi) ++midi_clips;
        }
    }
    CHECK(audio_clips == 19);
    CHECK(midi_clips == 0);

    if (project.tracks.empty() || project.tracks[0].clips.empty()) return;
    const ClipModel &clip = project.tracks[0].clips[0];
    const ClipSource *source = project.find_source_by_id(clip.source_id);
    CHECK(source != nullptr);
    if (source) {
        CHECK(!source->wav_file.empty());
        CHECK(source->has_audio_data());
        CHECK(source->frame_count() > 0);
        CHECK(source->peaks.capacity() > 0);
    }
    CHECK(clip.active_length == seconds_to_samples(clip.duration, DEFAULT_SAMPLE_RATE));
    CHECK(project.tracks[0].fx_chain.size() == 2);
}

void test_better_days_project() {
    ProjectModel project;
    std::string error;
    CHECK(load_project(old_project("better-days.nw"), &project, &error));
    CHECK(project.version == 2);
    CHECK_NEAR(project.tempo, 104.0, 1e-9);
    CHECK(project.loop.enabled);
    CHECK_NEAR(project.loop.left, 2.307692308, 1e-7);
    CHECK_NEAR(project.loop.right, 30.0, 1e-7);
    CHECK(project.tracks.size() == 7);
    CHECK(project.master.fx_chain.size() == 2);

    std::size_t audio_clips = 0;
    std::size_t midi_clips = 0;
    bool found_decoded_atom_path = false;
    for (const TrackModel &track : project.tracks) {
        for (const ClipModel &clip : track.clips) {
            if (clip.kind == ClipKind::Audio) ++audio_clips;
            if (clip.kind == ClipKind::Midi) ++midi_clips;
        }
        for (const FxEntry &fx : track.fx_chain) {
            if (fx.atom_path.find("%20") == std::string::npos &&
                fx.atom_path.find(' ') != std::string::npos) {
                found_decoded_atom_path = true;
            }
        }
    }
    CHECK(audio_clips == 111);
    CHECK(midi_clips == 8);
    CHECK(found_decoded_atom_path);

    if (!project.tracks.empty()) {
        CHECK(project.tracks[0].collapsed);
        CHECK(project.tracks[0].input_source_name == "system:capture_1");
    }
}

void test_wav_roundtrip(TempDir &temp) {
    const fs::path path = temp.path / "stereo-test.wav";
    const std::vector<float> samples = {0.0f, 0.5f, -0.5f, 0.25f,
                                        1.0f, -1.0f, 0.125f, -0.125f};
    CHECK(write_wav_float(path.string(), samples, 2, 48000));

    WavBuffer wav;
    std::string error;
    CHECK(read_wav_file(path.string(), &wav, &error));
    CHECK(wav.channels == 2);
    CHECK(wav.sample_rate == 48000);
    CHECK(wav.bits_per_sample == 32);
    CHECK(wav.samples.size() == samples.size());
    CHECK(wav.frame_count() == 4);
    for (std::size_t i = 0; i < samples.size() && i < wav.samples.size(); ++i) {
        CHECK_NEAR(wav.samples[i], samples[i], 1e-6);
    }

    std::vector<float> left;
    std::vector<float> right;
    CHECK(split_stereo(wav, &left, &right, &error));
    CHECK(left.size() == 4);
    CHECK(right.size() == 4);
    CHECK_NEAR(left[0], 0.0f, 1e-6);
    CHECK_NEAR(right[0], 0.5f, 1e-6);
    CHECK_NEAR(left[1], -0.5f, 1e-6);
    CHECK_NEAR(right[1], 0.25f, 1e-6);
}

void test_pcm24_decode_amplitude(TempDir &temp) {
    const fs::path path = temp.path / "pcm24.wav";
    /* Little-endian 24-bit PCM: +0.5, -0.5, ~+1, -1. */
    const std::vector<unsigned char> bytes = {
        0x00, 0x00, 0x40, 0x00, 0x00, 0xc0,
        0xff, 0xff, 0x7f, 0x00, 0x00, 0x80,
    };
    write_pcm24_wav(path, bytes);

    WavBuffer wav;
    std::string error;
    CHECK(read_wav_file(path.string(), &wav, &error));
    CHECK(error.empty());
    CHECK(wav.bits_per_sample == 24);
    CHECK(wav.samples.size() == 4);
    CHECK_NEAR(wav.samples[0], 0.5f, 1e-6);
    CHECK_NEAR(wav.samples[1], -0.5f, 1e-6);
    CHECK_NEAR(wav.samples[2], 8388607.0f / 8388608.0f, 1e-6);
    CHECK_NEAR(wav.samples[3], -1.0f, 1e-6);
}

void test_metronome_click_resample(TempDir &temp) {
    const fs::path path = temp.path / "click-src.wav";
    /* Stereo 44.1 kHz asset; both channels carry the same level so downmix
     * must preserve amplitude while resampling changes only the frame count. */
    const std::vector<float> source(200, 0.5f);
    CHECK(write_wav_float(path.string(), source, 2, 44100));

    std::vector<float> click;
    std::string error;
    CHECK(load_metronome_click(path.string(), 48000, &click, &error));
    CHECK(error.empty());
    CHECK(click.size() == 109);
    for (const float sample : click) {
        CHECK_NEAR(sample, 0.5f, 1e-5);
    }
}

void test_save_roundtrip(TempDir &temp) {
    ProjectModel original;
    std::string error;
    CHECK(load_project(old_project("funk-110.nw"), &original, &error));
    if (original.tracks.empty()) return;

    const std::string folder = (temp.path / "roundtrip").string();
    SaveOptions options;
    options.timestamp = 1234567890;
    CHECK(save_project(original, folder, options, &error));

    const fs::path json_path = fs::path(folder + ".nw") / "project.json";
    JsonValue saved_json;
    CHECK(JsonValue::parse_file(json_path.string(), &saved_json, &error));
    CHECK(saved_json.get_int("version") == PROJECT_FORMAT_VERSION);

    ProjectModel reloaded;
    CHECK(load_project(folder, &reloaded, &error));
    CHECK(reloaded.version == PROJECT_FORMAT_VERSION);
    CHECK(reloaded.tracks.size() == original.tracks.size());

    for (std::size_t t = 0; t < original.tracks.size() &&
                            t < reloaded.tracks.size(); ++t) {
        const TrackModel &before = original.tracks[t];
        const TrackModel &after = reloaded.tracks[t];
        CHECK(before.clips.size() == after.clips.size());
        CHECK(before.fx_chain.size() == after.fx_chain.size());
        CHECK_NEAR(before.volume, after.volume, 1e-6);
        CHECK_NEAR(before.pan, after.pan, 1e-6);

        for (std::size_t c = 0; c < before.clips.size() &&
                                c < after.clips.size(); ++c) {
            const ClipModel &a = before.clips[c];
            const ClipModel &b = after.clips[c];
            CHECK(a.kind == b.kind);
            CHECK_NEAR(a.start_time, b.start_time, 1e-6);
            CHECK_NEAR(a.offset, b.offset, 1e-6);
            CHECK_NEAR(a.duration, b.duration, 1e-6);
            CHECK(a.active_length == b.active_length);
            const ClipSource *source_a = original.find_source_by_id(a.source_id);
            const ClipSource *source_b = reloaded.find_source_by_id(b.source_id);
            CHECK(source_a != nullptr);
            CHECK(source_b != nullptr);
            if (source_a && source_b) {
                CHECK(source_a->frame_count() == source_b->frame_count());
                CHECK_NEAR(sample_sum(source_a->audio_left),
                           sample_sum(source_b->audio_left), 1e-3);
                CHECK(!source_b->wav_file.empty());
                CHECK(fs::exists(fs::path(folder + ".nw") / source_b->wav_file));
            }
        }
    }
}

void test_save_removes_orphaned_recordings(TempDir &temp) {
    const fs::path folder = temp.path / "cleanup.nw";
    std::error_code ec;
    fs::create_directories(folder, ec);

    const auto touch = [&folder](const std::string &name) {
        std::ofstream file(folder / name, std::ios::binary | std::ios::trunc);
        file << "stub";
    };
    touch("rec_100_t0_c0.wav"); /* legacy per-clip recording */
    touch("rec_100_s7.wav");    /* source recording from an earlier save */
    touch("my-notes.wav");      /* user-owned WAV must survive */

    ProjectModel project;

    ClipSource source;
    source.wav_file = "old.wav";
    source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source.audio_channels = 1;
    source.audio_left.assign(4, 0.1f);
    generate_peaks(source.audio_left, &source.peaks);

    ClipModel clip;
    clip.kind = ClipKind::Audio;
    clip.duration = 4.0 / static_cast<double>(DEFAULT_SAMPLE_RATE);
    clip.active_length = 4;
    clip.source_id = project.add_clip_source(source)->id;

    TrackModel track;
    track.name = "Track";
    track.clips.push_back(clip);
    project.tracks.push_back(track);

    SaveOptions options;
    options.timestamp = 1234567890;
    std::string error;
    CHECK(save_project(project, folder.string(), options, &error));

    CHECK(!fs::exists(folder / "rec_100_t0_c0.wav"));
    CHECK(!fs::exists(folder / "rec_100_s7.wav"));
    CHECK(fs::exists(folder / "my-notes.wav"));
    CHECK(fs::exists(folder / "rec_1234567890_s0.wav"));
}

} // namespace

int main() {
    test_json();
    test_model_helpers();
    test_midi_project();
    test_funk_project();
    test_better_days_project();

    TempDir temp;
    test_wav_roundtrip(temp);
    test_pcm24_decode_amplitude(temp);
    test_metronome_click_resample(temp);
    test_save_roundtrip(temp);
    test_save_removes_orphaned_recordings(temp);

    CHECK(sizeof(NwAudioCommand) > 0);
    CHECK(sizeof(NwAudioSnapshot) > 0);

    std::cout << "phase1 checks: " << g_checks << ", failures: " << g_failures << '\n';
    return g_failures == 0 ? 0 : 1;
}
