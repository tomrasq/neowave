#ifndef NW_MODEL_PROJECT_H
#define NW_MODEL_PROJECT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw {

constexpr int NW_MIDI_PPQ = 960;
constexpr std::size_t PEAK_BLOCK_SIZE = 256;

constexpr int MAX_TRACKS = 24;
constexpr int MAX_TRACK_CLIPS = 1000;
constexpr int MAX_TRACK_FX = 12;
constexpr int MAX_MIDI_NOTES = 2048;

constexpr double DEFAULT_TEMPO = 110.0;
constexpr int DEFAULT_TIME_SIGNATURE_NUMERATOR = 4;
constexpr int DEFAULT_TIME_SIGNATURE_DENOMINATOR = 4;
constexpr int DEFAULT_SAMPLE_RATE = 48000;
/* v4 converts legacy Grumpy Equalizer band gains (0..2, 1.0 = flat) to
 * centered decibels (-12..12, 0.0 = flat). */
constexpr int PROJECT_FORMAT_VERSION = 4;

using StableId = std::uint64_t;
constexpr StableId kInvalidStableId = 0;

enum class ClipKind {
    Audio,
    Midi,
};

struct MidiNote {
    int start_tick = 0;
    int length_tick = 0;
    int pitch = 0;
    int velocity = 100;
    /* Session-stable identity. Editor selection, gestures, clipboard and MIDI
     * undo snapshots refer to notes by this id, never by array position. */
    StableId id = kInvalidStableId;
};

struct PeakBuffer {
    std::vector<float> max_data;
    std::vector<float> min_data;

    std::size_t capacity() const { return max_data.size(); }
    bool empty() const { return max_data.empty() || min_data.empty(); }
    void clear() {
        max_data.clear();
        min_data.clear();
    }
};

struct FxPort {
    std::string symbol;
    double value = 0.0;
};

struct FxEntry {
    StableId id = kInvalidStableId;
    std::string plugin_uri;
    bool enabled = false;
    std::vector<FxPort> ports;
    std::string atom_path;
};

/* Immutable audio material, owned once by the project and shared by every
 * clip instance that points at it. Copying a clip copies only its placement,
 * never the PCM or peak data. MIDI notes stay with the instance so editing one
 * MIDI clip does not change its siblings. */
struct ClipSource {
    StableId id = kInvalidStableId;
    std::string wav_file;
    bool stereo = false;
    int audio_sample_rate = DEFAULT_SAMPLE_RATE;
    int audio_channels = 1;
    std::vector<float> audio_left;
    std::vector<float> audio_right;
    PeakBuffer peaks;
    PeakBuffer peaks_r;

    std::size_t frame_count() const { return audio_left.size(); }
    bool has_audio_data() const { return !audio_left.empty(); }
};

struct ClipModel {
    StableId id = kInvalidStableId;
    /* Stable id into ProjectModel::clip_sources; zero for MIDI clips. Array
     * indices would shift whenever a clip is inserted, so instances use ids. */
    StableId source_id = kInvalidStableId;
    int legacy_id = 0;
    ClipKind kind = ClipKind::Audio;
    bool stereo = false;

    double start_time = 0.0;
    double offset = 0.0;
    double duration = 0.0;
    std::int64_t active_length = 0;

    /* Number of MIDI ticks occupied by the clip. The old project format stores
     * this for MIDI clips but derives it from duration when saving. */
    int length_ticks = 0;

    std::vector<MidiNote> notes;

    bool selected = false;
    int group_id = 0;

    std::int64_t start_samples(int sample_rate) const;
    std::int64_t end_samples(int sample_rate) const;
};

struct TrackModel {
    StableId id = kInvalidStableId;
    int idx = 0;
    std::string name;

    float volume = 1.0f;
    float vol_l = 1.0f;
    float vol_r = 1.0f;
    float pan = 0.0f;

    bool muted = false;
    bool solo = false;
    bool collapsed = false;
    bool record_armed = false;

    std::string input_source_name = "<Select Input>";

    std::vector<ClipModel> clips;
    std::vector<FxEntry> fx_chain;
    int selected_fx_index = -1;
};

struct MasterModel {
    float volume = 1.0f;
    float vol_l = 1.0f;
    float vol_r = 1.0f;
    float pan = 0.0f;
    std::vector<FxEntry> fx_chain;
    int selected_fx_index = -1;
};

struct LoopRegion {
    bool enabled = false;
    double left = 0.0;
    double right = 0.0;

    bool valid() const { return left >= 0.0 && right > left; }
};

struct ProjectModel {
    int version = PROJECT_FORMAT_VERSION;
    double tempo = DEFAULT_TEMPO;
    int time_signature_numerator = DEFAULT_TIME_SIGNATURE_NUMERATOR;
    int time_signature_denominator = DEFAULT_TIME_SIGNATURE_DENOMINATOR;

    LoopRegion loop;
    std::vector<TrackModel> tracks;
    MasterModel master;
    std::vector<ClipSource> clip_sources;

    /* The loaded folder is metadata, not part of the serialized document. */
    std::string folder_path;
    std::string name;
    bool has_unsaved_changes = false;

    StableId next_stable_id = 1;

    StableId allocate_id() { return next_stable_id++; }

    /* Adds a source to the pool, assigning an id when needed. The returned
     * pointer is invalidated by later pool insertions. */
    ClipSource *add_clip_source(const ClipSource &source);
    ClipSource *find_source_by_id(StableId id);
    const ClipSource *find_source_by_id(StableId id) const;
    ClipSource *source_for(const ClipModel &clip);
    const ClipSource *source_for(const ClipModel &clip) const;
    /* Drops sources no clip references; called before saving. */
    void prune_unused_sources();

    TrackModel *find_track_by_index(int idx);
    const TrackModel *find_track_by_index(int idx) const;
    ClipModel *find_clip_by_legacy_id(int track_idx, int clip_id);
    const ClipModel *find_clip_by_legacy_id(int track_idx, int clip_id) const;

    /* Ensures tracks.size() covers `idx` and returns that slot. Returns nullptr
     * for invalid or over-limit indices. */
    TrackModel *ensure_track_index(int idx);

    void normalize_indices();
    void clear();
};

int bar_ticks(int numerator);
double bar_seconds(int numerator, double tempo);
int seconds_to_ticks(double seconds, double tempo);
double ticks_to_seconds(int ticks, double tempo);
std::int64_t ticks_to_samples(int ticks, double tempo, int sample_rate);
std::int64_t seconds_to_samples(double seconds, int sample_rate);

std::string uri_encode_path(const std::string &path);
std::string uri_decode_path(const std::string &path);

/* Builds min/max envelope blocks exactly like the old PEAK_BLOCK_SIZE cache. */
void generate_peaks(const std::vector<float> &samples, PeakBuffer *out);

} // namespace nw

#endif
