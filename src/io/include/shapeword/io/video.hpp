#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace shapeword::io {

// Writes an H.264 video in an .mp4 file frame by frame, so it plays in any player, browser or
// editor: on Windows with the encoder built into it (Media Foundation), on Linux and macOS with the
// ffmpeg program, if the user has installed it. Frames of an
// odd width or height get one more column or row (H.264 needs even sizes), and frames under 64 pixels
// on a side are scaled up by a whole factor (the encoder refuses tiny ones). The file is written next
// to `path` and moved into place by finish(), so a failed render leaves no half-written file.
// Throws std::runtime_error when Windows has no H.264 encoder (the N editions without the Media
// Feature Pack), when there is no ffmpeg elsewhere, or when the encoder refuses the size.
class VideoWriter {
public:
    VideoWriter(const std::filesystem::path& path, int width, int height, double fps);
    ~VideoWriter();
    VideoWriter(const VideoWriter&) = delete;
    VideoWriter& operator=(const VideoWriter&) = delete;

    // 8-bit sRGB pixels, top row first, at the size given to the constructor.
    void add_frame(const std::uint8_t* rgb);
    void finish();

    int width() const;   // of the video (even)
    int height() const;
    int frames() const;
    double megabits_per_second() const;

    struct State;

private:
    std::unique_ptr<State> state_;
};

// A video's frames, decoded: for tests and checks.
struct DecodedVideo {
    int width = 0;
    int height = 0;
    double seconds = 0.0;  // the file's duration
    std::vector<std::vector<std::uint8_t>> frames;  // 8-bit RGB, top row first
};

// Reads every frame of a video file, with Media Foundation or ffmpeg. Throws std::runtime_error.
DecodedVideo read_video(const std::filesystem::path& path);

// Whether .mp4 video can be written and read here: always on Windows, with ffmpeg on Linux and macOS,
// never in a browser.
bool video_supported();

}  // namespace shapeword::io
