#ifndef NW_AUDIO_PROJECT_BRIDGE_H
#define NW_AUDIO_PROJECT_BRIDGE_H

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio/engine.h"
#include "audio/fx_runtime.h"
#include "audio/rt_snapshot.h"
#include "model/project.h"

namespace nw {

/* Owns the UI-side immutable snapshots published to the audio engine. */
class AudioBridge {
public:
    explicit AudioBridge(NwAudioEngine *engine);
    ~AudioBridge();

    AudioBridge(const AudioBridge &) = delete;
    AudioBridge &operator=(const AudioBridge &) = delete;

    bool publish(const ProjectModel &project, std::string *error = nullptr);
    void reclaim();
    /* Stop handing the current snapshot to the engine. With a running RT
     * backend, call this before shutting the engine down and clear snapshots
     * only after the engine can no longer render. */
    void unpublish();
    void clear();
    /* Drop only cached FX instances after opening a different project. Snapshot
     * owners keep their shared runtimes alive until the audio thread retires
     * them, so this is safe while the engine is running. */
    void clear_fx_cache();
    /* Convenience for engines with no concurrent callback. */
    void detach();

    uint64_t generation() const { return next_generation_ - 1; }

    /* Diagnostics: runtime currently published for a track, if any. */
    NwFxRuntime *fx_runtime(uint64_t track_id) const;

private:
    struct SnapshotOwner;
    struct FxCacheEntry {
        std::string signature;
        std::shared_ptr<NwFxRuntime> runtime;
    };

    NwAudioEngine *engine_ = nullptr;
    std::vector<std::unique_ptr<SnapshotOwner>> retired_;
    std::unordered_map<uint64_t, FxCacheEntry> fx_cache_;
    uint64_t next_generation_ = 1;
    uint64_t command_sequence_ = 1;
};

} // namespace nw

#endif
