#include "io/project_io.h"

#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

namespace {

using namespace nw;

std::string fixed(double value) {
    if (std::abs(value) < 0.0000005) value = 0.0;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(6) << value;
    return oss.str();
}

void print_fx(const FxEntry &fx) {
    std::cout << "    fx id=" << fx.id << " uri=" << fx.plugin_uri
              << " enabled=" << (fx.enabled ? 1 : 0) << '\n';
    for (const FxPort &port : fx.ports) {
        std::cout << "      port " << port.symbol << '=' << fixed(port.value) << '\n';
    }
    if (!fx.atom_path.empty()) {
        std::cout << "      atom_path=" << fx.atom_path << '\n';
    }
}

void print_project(const ProjectModel &project) {
    std::cout << "project name=" << project.name << '\n';
    std::cout << "  version=" << project.version
              << " tempo=" << fixed(project.tempo)
              << " signature=" << project.time_signature_numerator << '/'
              << project.time_signature_denominator << '\n';
    std::cout << "  loop enabled=" << (project.loop.enabled ? 1 : 0)
              << " left=" << fixed(project.loop.left)
              << " right=" << fixed(project.loop.right) << '\n';
    std::cout << "  tracks=" << project.tracks.size() << '\n';

    for (std::size_t t = 0; t < project.tracks.size(); ++t) {
        const TrackModel &track = project.tracks[t];
        std::cout << "  track " << t << " id=" << track.id
                  << " name=\"" << track.name << '"'
                  << " volume=" << fixed(track.volume)
                  << " pan=" << fixed(track.pan)
                  << " vol_l=" << fixed(track.vol_l)
                  << " vol_r=" << fixed(track.vol_r)
                  << " muted=" << (track.muted ? 1 : 0)
                  << " solo=" << (track.solo ? 1 : 0)
                  << " collapsed=" << (track.collapsed ? 1 : 0)
                  << " armed=" << (track.record_armed ? 1 : 0)
                  << " input=\"" << track.input_source_name << "\"\n";

        for (std::size_t c = 0; c < track.clips.size(); ++c) {
            const ClipModel &clip = track.clips[c];
            std::cout << "    clip " << c << " id=" << clip.id
                      << " legacy_id=" << clip.legacy_id
                      << " kind=" << (clip.kind == ClipKind::Midi ? "midi" : "audio")
                      << " start=" << fixed(clip.start_time)
                      << " offset=" << fixed(clip.offset)
                      << " duration=" << fixed(clip.duration)
                      << " active=" << clip.active_length << '\n';

            if (clip.kind == ClipKind::Midi) {
                std::cout << "      length_ticks=" << clip.length_ticks
                          << " notes=" << clip.notes.size() << '\n';
                for (const MidiNote &note : clip.notes) {
                    std::cout << "        note start=" << note.start_tick
                              << " length=" << note.length_tick
                              << " pitch=" << note.pitch
                              << " velocity=" << note.velocity << '\n';
                }
            } else {
                const ClipSource *source = project.find_source_by_id(clip.source_id);
                double sum = 0.0;
                if (source) {
                    for (const float sample : source->audio_left) sum += sample;
                }
                std::cout << "      source_id=" << clip.source_id
                          << " wav=" << (source
                              ? std::filesystem::path(source->wav_file).filename().string()
                              : std::string("-"))
                          << " stereo=" << (clip.stereo ? 1 : 0)
                          << " rate=" << (source ? source->audio_sample_rate : 0)
                          << " channels=" << (source ? source->audio_channels : 0)
                          << " frames=" << (source ? source->frame_count() : 0)
                          << " peaks=" << (source ? source->peaks.capacity() : 0)
                          << " audio_sum=" << fixed(sum) << '\n';
            }
        }

        for (const FxEntry &fx : track.fx_chain) print_fx(fx);
    }

    std::cout << "  master volume=" << fixed(project.master.volume)
              << " fx=" << project.master.fx_chain.size() << '\n';
    for (const FxEntry &fx : project.master.fx_chain) print_fx(fx);
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: project-dump <project-folder-or-name>\n";
        return 1;
    }

    ProjectModel project;
    std::string error;
    if (!load_project(argv[1], &project, &error)) {
        std::cerr << "load failed: " << error << '\n';
        return 1;
    }

    print_project(project);
    return 0;
}
