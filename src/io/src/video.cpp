#include "shapeword/io/video.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#endif
#endif

namespace shapeword::io {

#ifndef __EMSCRIPTEN__
namespace {

// The size of the video for frames of a size, the same with every encoder.
struct Layout {
    int width = 0, height = 0;          // of the frames given
    int out_width = 0, out_height = 0;  // of the video
    int factor = 1;                     // tiny frames are scaled up: encoders need more than 32 pixels
};

Layout lay_out(int width, int height, double fps) {
    if (width < 2 || height < 2 || width > 4096 || height > 4096) throw std::invalid_argument("video frames must be 2 to 4096 pixels on a side");
    if (!(fps >= 1.0 && fps <= 240.0)) throw std::invalid_argument("the video's frame rate must be from 1 to 240");
    Layout l;
    l.width = width;
    l.height = height;
    while (std::min(width, height) * l.factor < 64) ++l.factor;
    l.out_width = width * l.factor + ((width * l.factor) & 1);
    l.out_height = height * l.factor + ((height * l.factor) & 1);
    return l;
}

// Where the video is written until it is finished: beside its place.
std::filesystem::path partial_path(const std::filesystem::path& path) {
    std::filesystem::path partial = path;
    partial.replace_filename(path.stem().u8string() + u8".partial" + path.extension().u8string());
    return partial;
}

void move_into_place(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::rename(from, to, error);
    if (!error) return;
    const std::string why = error.message();
    std::filesystem::remove(from, error);
    throw std::runtime_error("could not move the finished video into place: " + why);
}

}  // namespace
#endif

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

std::string hresult_text(HRESULT hr) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "0x%08lX", static_cast<unsigned long>(hr));
    return buffer;
}

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        if (hr == MF_E_TOPO_CODEC_NOT_FOUND || hr == MF_E_TRANSFORM_NOT_POSSIBLE_FOR_CURRENT_MEDIATYPE_COMBINATION ||
            hr == MF_E_INVALIDMEDIATYPE || hr == MF_E_UNSUPPORTED_D3D_TYPE) {
            throw std::runtime_error(std::string("Windows could not ") + what + " (" + hresult_text(hr) +
                                     "): its H.264 video encoder is missing or refuses this size; GIF and PNG frames still work");
        }
        throw std::runtime_error(std::string("Windows could not ") + what + " (" + hresult_text(hr) + ")");
    }
}

// COM and Media Foundation for the lifetime of one writer or reader, on this thread.
class MediaSession {
public:
    MediaSession() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        uninitialize_ = SUCCEEDED(co);  // RPC_E_CHANGED_MODE: COM is already up here, in the other model
        const HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
        if (FAILED(hr)) {
            if (uninitialize_) CoUninitialize();
            throw std::runtime_error("Windows Media Foundation is not available (" + hresult_text(hr) +
                                     "); on Windows N editions install the Media Feature Pack. GIF and PNG frames still work");
        }
    }
    ~MediaSession() {
        MFShutdown();
        if (uninitialize_) CoUninitialize();
    }
    MediaSession(const MediaSession&) = delete;
    MediaSession& operator=(const MediaSession&) = delete;

private:
    bool uninitialize_ = false;
};

}  // namespace

struct VideoWriter::State : Layout {
    MediaSession session;
    ComPtr<IMFSinkWriter> writer;
    DWORD stream = 0;
    std::filesystem::path path, temporary;
    double fps = 24.0;
    int frames = 0;
    std::uint32_t bitrate = 0;
    bool finished = false;
};

VideoWriter::VideoWriter(const std::filesystem::path& path, int width, int height, double fps) : state_(std::make_unique<State>()) {
    State& s = *state_;
    static_cast<Layout&>(s) = lay_out(width, height, fps);
    s.path = path;
    s.temporary = partial_path(path);
    s.fps = fps;
    // About a sixth of a bit per pixel: clean for renders, which are smooth and change little
    // between frames.
    const double bits = 0.16 * static_cast<double>(s.out_width) * static_cast<double>(s.out_height) * fps;
    s.bitrate = static_cast<std::uint32_t>(std::clamp(bits, 400'000.0, 60'000'000.0));

    std::error_code error;
    std::filesystem::remove(s.temporary, error);

    ComPtr<IMFAttributes> attributes;
    check(MFCreateAttributes(&attributes, 2), "start a video file");
    check(attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4), "start a video file");
    check(attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE), "start a video file");
    check(MFCreateSinkWriterFromURL(s.temporary.wstring().c_str(), nullptr, attributes.Get(), &s.writer), "create the video file");

    const UINT32 rate_num = static_cast<UINT32>(std::lround(fps * 1000.0)), rate_den = 1000;
    ComPtr<IMFMediaType> out;
    check(MFCreateMediaType(&out), "set up the video");
    check(out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "set up the video");
    check(out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "set up the video");
    check(out->SetUINT32(MF_MT_AVG_BITRATE, s.bitrate), "set up the video");
    check(out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "set up the video");
    check(out->SetUINT32(MF_MT_MPEG2_PROFILE, 100 /* eAVEncH264VProfile_High */), "set up the video");
    check(MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(s.out_width), static_cast<UINT32>(s.out_height)), "set up the video");
    check(MFSetAttributeRatio(out.Get(), MF_MT_FRAME_RATE, rate_num, rate_den), "set up the video");
    check(MFSetAttributeRatio(out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "set up the video");
    check(s.writer->AddStream(out.Get(), &s.stream), "add the video stream");

    ComPtr<IMFMediaType> in;
    check(MFCreateMediaType(&in), "set up the video");
    check(in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "set up the video");
    check(in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32), "set up the video");
    check(in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "set up the video");
    check(in->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(4 * s.out_width)), "set up the video");  // top row first
    check(MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(s.out_width), static_cast<UINT32>(s.out_height)), "set up the video");
    check(MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, rate_num, rate_den), "set up the video");
    check(MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "set up the video");
    check(s.writer->SetInputMediaType(s.stream, in.Get(), nullptr), "encode H.264 video");
    check(s.writer->BeginWriting(), "start writing the video");
}

VideoWriter::~VideoWriter() {
    if (state_ && !state_->finished) {
        state_->writer.Reset();
        std::error_code error;
        std::filesystem::remove(state_->temporary, error);
    }
}

void VideoWriter::add_frame(const std::uint8_t* rgb) {
    State& s = *state_;
    if (s.finished) throw std::logic_error("the video is already finished");
    const DWORD bytes = static_cast<DWORD>(4) * static_cast<DWORD>(s.out_width) * static_cast<DWORD>(s.out_height);
    ComPtr<IMFMediaBuffer> buffer;
    check(MFCreateMemoryBuffer(bytes, &buffer), "make room for a video frame");
    BYTE* data = nullptr;
    check(buffer->Lock(&data, nullptr, nullptr), "make room for a video frame");
    for (int y = 0; y < s.out_height; ++y) {
        const std::uint8_t* row = rgb + static_cast<std::size_t>(std::min(y / s.factor, s.height - 1)) * static_cast<std::size_t>(s.width) * 3;
        BYTE* to = data + static_cast<std::size_t>(y) * static_cast<std::size_t>(s.out_width) * 4;
        for (int x = 0; x < s.out_width; ++x) {
            const std::uint8_t* p = row + static_cast<std::size_t>(std::min(x / s.factor, s.width - 1)) * 3;
            to[4 * x] = p[2];  // RGB32 is blue, green, red, unused
            to[4 * x + 1] = p[1];
            to[4 * x + 2] = p[0];
            to[4 * x + 3] = 255;
        }
    }
    buffer->Unlock();
    check(buffer->SetCurrentLength(bytes), "fill a video frame");
    ComPtr<IMFSample> sample;
    check(MFCreateSample(&sample), "make a video frame");
    check(sample->AddBuffer(buffer.Get()), "make a video frame");
    const auto at = [&](int frame) { return static_cast<LONGLONG>(std::llround(static_cast<double>(frame) * 1e7 / s.fps)); };
    check(sample->SetSampleTime(at(s.frames)), "time a video frame");
    check(sample->SetSampleDuration(at(s.frames + 1) - at(s.frames)), "time a video frame");
    check(s.writer->WriteSample(s.stream, sample.Get()), "encode a video frame");
    ++s.frames;
}

void VideoWriter::finish() {
    State& s = *state_;
    if (s.finished) return;
    if (s.frames == 0) throw std::logic_error("a video needs at least one frame");
    check(s.writer->Finalize(), "finish the video file");
    s.writer.Reset();
    s.finished = true;
    move_into_place(s.temporary, s.path);
}

int VideoWriter::width() const { return state_->out_width; }
int VideoWriter::height() const { return state_->out_height; }
int VideoWriter::frames() const { return state_->frames; }
double VideoWriter::megabits_per_second() const { return state_->bitrate / 1e6; }

bool video_supported() {
    return true;
}

DecodedVideo read_video(const std::filesystem::path& path) {
    MediaSession session;
    ComPtr<IMFAttributes> attributes;
    check(MFCreateAttributes(&attributes, 1), "open the video");
    check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE), "open the video");
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(path.wstring().c_str(), attributes.Get(), &reader), "open the video");
    const DWORD stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFMediaType> type;
    check(MFCreateMediaType(&type), "read the video");
    check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "read the video");
    check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32), "read the video");
    check(reader->SetCurrentMediaType(stream, nullptr, type.Get()), "decode the video");
    // The decoder's frames: their stored size (often padded to whole blocks), row pitch, and the part
    // that is the picture. It may change them once the first frame is decoded.
    UINT32 w = 0, h = 0;
    UINT32 stored_w = 0, stored_h = 0, left = 0, top = 0;
    LONG stride = 0;
    const auto describe = [&] {
        ComPtr<IMFMediaType> current;
        check(reader->GetCurrentMediaType(stream, &current), "read the video");
        check(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &stored_w, &stored_h), "read the video size");
        UINT32 value = 0;
        stride = SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &value)) ? static_cast<LONG>(value) : static_cast<LONG>(4 * stored_w);
        w = stored_w;
        h = stored_h;
        left = top = 0;
        MFVideoArea area{};
        UINT32 size = 0;
        for (const GUID& key : {MF_MT_MINIMUM_DISPLAY_APERTURE, MF_MT_GEOMETRIC_APERTURE}) {
            if (SUCCEEDED(current->GetBlob(key, reinterpret_cast<UINT8*>(&area), sizeof area, &size)) && size == sizeof area && area.Area.cx > 0 &&
                area.Area.cy > 0) {
                left = static_cast<UINT32>(std::max(0, static_cast<int>(area.OffsetX.value)));
                top = static_cast<UINT32>(std::max(0, static_cast<int>(area.OffsetY.value)));
                w = std::min(static_cast<UINT32>(area.Area.cx), stored_w - std::min(left, stored_w));
                h = std::min(static_cast<UINT32>(area.Area.cy), stored_h - std::min(top, stored_h));
                break;
            }
        }
    };
    describe();

    DecodedVideo video;
    PROPVARIANT duration;
    PropVariantInit(&duration);
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &duration))) {
        video.seconds = static_cast<double>(duration.uhVal.QuadPart) / 1e7;
    }
    PropVariantClear(&duration);
    for (;;) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        check(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample), "decode a video frame");
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) describe();
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        video.width = static_cast<int>(w);
        video.height = static_cast<int>(h);
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->GetBufferByIndex(0, &buffer), "decode a video frame");
        std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 3);
        // The rows as the decoder lays them out: a 2D buffer knows its real pitch (rows are often
        // padded), and a negative one means the picture is stored bottom row first.
        BYTE* first = nullptr;
        LONG pitch = stride;
        ComPtr<IMF2DBuffer> plane;
        BYTE* data = nullptr;
        DWORD length = 0;
        const bool two_d = SUCCEEDED(buffer.As(&plane)) && SUCCEEDED(plane->Lock2D(&first, &pitch));
        if (!two_d) {
            check(buffer->Lock(&data, nullptr, &length), "decode a video frame");
            first = stride >= 0 ? data : data + static_cast<std::size_t>(std::abs(stride)) * (stored_h - 1);
            if (static_cast<std::size_t>(std::abs(stride)) * stored_h > length) first = nullptr;
        }
        if (first != nullptr) {
            for (UINT32 y = 0; y < h; ++y) {
                const BYTE* row = first + static_cast<std::ptrdiff_t>(y + top) * pitch + 4 * static_cast<std::ptrdiff_t>(left);
                for (UINT32 x = 0; x < w; ++x) {
                    std::uint8_t* to = &rgb[(static_cast<std::size_t>(y) * w + x) * 3];
                    to[0] = row[4 * x + 2];
                    to[1] = row[4 * x + 1];
                    to[2] = row[4 * x];
                }
            }
        }
        if (two_d) {
            plane->Unlock2D();
        } else {
            buffer->Unlock();
        }
        video.frames.push_back(std::move(rgb));
        if (video.frames.size() > 100000) throw std::runtime_error("the video has too many frames");
    }
    return video;
}

#elif !defined(__EMSCRIPTEN__)

// Linux and macOS: the ffmpeg program, when it is installed, encodes and decodes in a process of its
// own. Raw frames go to it over a socket, so nothing is written but the video.
namespace {

// Looked for where the user's own shell would find it, and where package managers put it: programs
// started from the desktop often get a short PATH.
std::filesystem::path find_ffmpeg() {
    std::string folders = std::getenv("PATH") != nullptr ? std::getenv("PATH") : "";
    folders += ":/opt/homebrew/bin:/usr/local/bin:/opt/local/bin:/usr/bin";
    std::size_t start = 0;
    while (start <= folders.size()) {
        const std::size_t end = std::min(folders.find(':', start), folders.size());
        const std::filesystem::path file = std::filesystem::path(folders.substr(start, end - start)) / "ffmpeg";
        std::error_code error;
        if (file.is_absolute() && std::filesystem::is_regular_file(file, error) && ::access(file.c_str(), X_OK) == 0) return file;
        start = end + 1;
    }
    return {};
}

std::filesystem::path need_ffmpeg() {
    std::filesystem::path file = find_ffmpeg();
    if (file.empty()) {
        throw std::runtime_error("MP4 video needs the ffmpeg program on this computer: install it (macOS: brew install ffmpeg; "
                                 "Ubuntu: sudo apt install ffmpeg) and render again. PNG frames and GIF work without it");
    }
    return file;
}

class File {
public:
    explicit File(int fd = -1) : fd_(fd) {
        if (fd_ >= 0) ::fcntl(fd_, F_SETFD, FD_CLOEXEC);  // no other program inherits it
    }
    ~File() { close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int get() const { return fd_; }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    void reset(int fd) {
        close();
        fd_ = fd;
        if (fd_ >= 0) ::fcntl(fd_, F_SETFD, FD_CLOEXEC);
    }

private:
    int fd_ = -1;
};

// ffmpeg at work. One end of a socket is its input or its output; what it says goes to a nameless file.
class Ffmpeg {
public:
    Ffmpeg(const std::vector<std::string>& arguments, bool feed) {
        const std::filesystem::path program = need_ffmpeg();
        int ends[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) throw std::runtime_error("could not talk to ffmpeg");
        pipe_.reset(ends[0]);
        File theirs(ends[1]);
#ifdef SO_NOSIGPIPE
        const int on = 1;
        ::setsockopt(pipe_.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        log_ = std::tmpfile();
        if (log_ == nullptr) throw std::runtime_error("could not make a temporary file for ffmpeg");
        ::fcntl(::fileno(log_), F_SETFD, FD_CLOEXEC);

        std::vector<std::string> words = {program.string()};
        words.insert(words.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        for (std::string& word : words) argv.push_back(word.data());
        argv.push_back(nullptr);
        posix_spawn_file_actions_t files;
        ::posix_spawn_file_actions_init(&files);
        // Shapeword's own output carries messages to the AI app: ffmpeg must never write there.
        if (feed) {
            ::posix_spawn_file_actions_adddup2(&files, theirs.get(), 0);
            ::posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
        } else {
            ::posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
            ::posix_spawn_file_actions_adddup2(&files, theirs.get(), 1);
        }
        ::posix_spawn_file_actions_adddup2(&files, ::fileno(log_), 2);
        const int error = ::posix_spawn(&process_, program.c_str(), &files, nullptr, argv.data(), environ);
        ::posix_spawn_file_actions_destroy(&files);
        if (error != 0) {
            process_ = -1;
            std::fclose(log_);
            log_ = nullptr;
            throw std::runtime_error("could not start " + program.string() + ": " + std::strerror(error));
        }
    }
    ~Ffmpeg() {
        if (process_ > 0) {
            ::kill(process_, SIGKILL);
            wait();
        }
        if (log_ != nullptr) std::fclose(log_);
    }
    Ffmpeg(const Ffmpeg&) = delete;
    Ffmpeg& operator=(const Ffmpeg&) = delete;

    bool write(const std::uint8_t* data, std::size_t size) {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;  // macOS: SO_NOSIGPIPE above
#endif
        while (size > 0) {
            const ssize_t n = ::send(pipe_.get(), data, size, flags);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }

    // Everything it writes, until it ends or `limit` bytes are there.
    std::vector<std::uint8_t> read_all(std::size_t limit) {
        std::vector<std::uint8_t> data;
        std::vector<std::uint8_t> block(1 << 16);
        while (data.size() < limit) {
            const ssize_t n = ::recv(pipe_.get(), block.data(), block.size(), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            data.insert(data.end(), block.begin(), block.begin() + n);
        }
        return data;
    }

    // Ends its input and waits for it. Whether it did its work.
    bool finish() {
        pipe_.close();
        return process_ > 0 && wait() == 0;
    }

    // What it said, the last part.
    std::string said() {
        std::string text;
        std::fflush(log_);
        std::rewind(log_);
        char block[4096];
        while (const std::size_t n = std::fread(block, 1, sizeof block, log_)) text.append(block, n);
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
        return text;
    }

private:
    int wait() {
        int status = 0;
        while (::waitpid(process_, &status, 0) < 0 && errno == EINTR) {}
        process_ = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    File pipe_;
    pid_t process_ = -1;
    std::FILE* log_ = nullptr;
};

std::string last_line(const std::string& text) {
    const std::size_t at = text.find_last_of('\n');
    return at == std::string::npos ? text : text.substr(at + 1);
}

// The best H.264 encoder this ffmpeg has: some builds leave x264 out for its license.
std::string h264_encoder() {
    Ffmpeg ffmpeg({"-hide_banner", "-loglevel", "error", "-encoders"}, false);
    const std::vector<std::uint8_t> bytes = ffmpeg.read_all(1 << 20);
    const std::string list(bytes.begin(), bytes.end());
    for (const char* name : {"libx264", "h264_videotoolbox", "libopenh264"}) {
        if (list.find(std::string(" ") + name + " ") != std::string::npos) return name;
    }
    throw std::runtime_error("the ffmpeg on this computer cannot write H.264 video; install a full build. PNG frames and GIF work without it");
}

// As a "file:" address, so that no name is taken for an option or a protocol.
std::string file_argument(const std::filesystem::path& path) {
    return "file:" + std::filesystem::absolute(path).string();
}

}  // namespace

bool video_supported() {
    return !find_ffmpeg().empty();
}

struct VideoWriter::State : Layout {
    std::unique_ptr<Ffmpeg> ffmpeg;
    std::filesystem::path path, temporary;
    std::vector<std::uint8_t> frame;
    double bitrate = 0.0;
    int frames = 0;
    bool finished = false;
};

VideoWriter::VideoWriter(const std::filesystem::path& path, int width, int height, double fps) : state_(std::make_unique<State>()) {
    State& s = *state_;
    static_cast<Layout&>(s) = lay_out(width, height, fps);
    s.path = path;
    s.temporary = partial_path(path);
    s.frame.resize(static_cast<std::size_t>(s.out_width) * static_cast<std::size_t>(s.out_height) * 3);
    // As on Windows: about a sixth of a bit per pixel.
    s.bitrate = std::clamp(0.16 * s.out_width * s.out_height * fps, 400'000.0, 60'000'000.0);
    const std::string encoder = h264_encoder();
    // Whole numbers only: a decimal point would depend on the language set on the computer.
    const std::string rate = std::to_string(std::lround(fps * 1000.0)) + "/1000";
    std::vector<std::string> arguments = {"-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pixel_format", "rgb24",
                                          "-video_size", std::to_string(s.out_width) + "x" + std::to_string(s.out_height), "-framerate", rate,
                                          "-i", "pipe:0", "-an",
                                          // The colors of HD video, said in the file too, so that players show them as drawn.
                                          "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p", "-colorspace", "bt709",
                                          "-color_primaries", "bt709", "-color_trc", "bt709", "-c:v", encoder};
    if (encoder == "libx264") {
        arguments.insert(arguments.end(), {"-crf", "18", "-preset", "medium"});
    } else {
        arguments.insert(arguments.end(), {"-b:v", std::to_string(std::lround(s.bitrate))});
    }
    arguments.insert(arguments.end(), {"-movflags", "+faststart", "-f", "mp4", file_argument(s.temporary)});
    std::error_code error;
    std::filesystem::remove(s.temporary, error);
    s.ffmpeg = std::make_unique<Ffmpeg>(arguments, true);
}

VideoWriter::~VideoWriter() {
    if (state_ && !state_->finished) {
        state_->ffmpeg.reset();
        std::error_code error;
        std::filesystem::remove(state_->temporary, error);
    }
}

void VideoWriter::add_frame(const std::uint8_t* rgb) {
    State& s = *state_;
    if (s.finished) throw std::logic_error("the video is already finished");
    std::uint8_t* to = s.frame.data();
    for (int y = 0; y < s.out_height; ++y) {
        const std::uint8_t* row = rgb + static_cast<std::size_t>(std::min(y / s.factor, s.height - 1)) * static_cast<std::size_t>(s.width) * 3;
        for (int x = 0; x < s.out_width; ++x) {
            const std::uint8_t* p = row + static_cast<std::size_t>(std::min(x / s.factor, s.width - 1)) * 3;
            to = std::copy(p, p + 3, to);
        }
    }
    if (!s.ffmpeg->write(s.frame.data(), s.frame.size())) {
        s.ffmpeg->finish();
        throw std::runtime_error("ffmpeg stopped while encoding the video: " + last_line(s.ffmpeg->said()));
    }
    ++s.frames;
}

void VideoWriter::finish() {
    State& s = *state_;
    if (s.finished) return;
    if (s.frames == 0) throw std::logic_error("a video needs at least one frame");
    if (!s.ffmpeg->finish()) throw std::runtime_error("ffmpeg could not finish the video: " + last_line(s.ffmpeg->said()));
    s.finished = true;
    move_into_place(s.temporary, s.path);
}

int VideoWriter::width() const { return state_->out_width; }
int VideoWriter::height() const { return state_->out_height; }
int VideoWriter::frames() const { return state_->frames; }
double VideoWriter::megabits_per_second() const { return state_->bitrate / 1e6; }

DecodedVideo read_video(const std::filesystem::path& path) {
    // As PPM pictures one after the other, each with its size in front.
    Ffmpeg ffmpeg({"-hide_banner", "-nostats", "-protocol_whitelist", "file,pipe", "-i", file_argument(path), "-an", "-f", "image2pipe", "-c:v",
                   "ppm", "pipe:1"},
                  false);
    const std::vector<std::uint8_t> data = ffmpeg.read_all(std::size_t{1} << 31);
    const bool worked = ffmpeg.finish();
    const std::string said = ffmpeg.said();
    if (!worked) throw std::runtime_error("could not decode the video: " + last_line(said));
    DecodedVideo video;
    int hours = 0, minutes = 0, seconds = 0, hundredths = 0;
    const std::size_t at = said.find("Duration: ");
    if (at != std::string::npos && std::sscanf(said.c_str() + at, "Duration: %d:%d:%d.%d", &hours, &minutes, &seconds, &hundredths) == 4) {
        video.seconds = 3600.0 * hours + 60.0 * minutes + seconds + hundredths / 100.0;
    }
    std::size_t i = 0;
    const auto number = [&] {
        while (i < data.size() && (data[i] == ' ' || data[i] == '\n')) ++i;
        int value = 0;
        while (i < data.size() && data[i] >= '0' && data[i] <= '9' && value < 100000) value = value * 10 + (data[i++] - '0');
        return value;
    };
    while (i + 2 < data.size()) {
        if (data[i] != 'P' || data[i + 1] != '6') throw std::runtime_error("could not decode the video");
        i += 2;
        video.width = number();
        video.height = number();
        number();
        ++i;
        const std::size_t size = static_cast<std::size_t>(video.width) * static_cast<std::size_t>(video.height) * 3;
        if (size == 0 || i > data.size() || size > data.size() - i) throw std::runtime_error("could not decode the video");
        const auto first = data.begin() + static_cast<std::ptrdiff_t>(i);
        video.frames.emplace_back(first, first + static_cast<std::ptrdiff_t>(size));
        i += size;
    }
    return video;
}

#else

bool video_supported() {
    return false;
}

struct VideoWriter::State {};
VideoWriter::VideoWriter(const std::filesystem::path&, int, int, double) {
    throw std::runtime_error("MP4 video is not supported on this platform yet; use PNG frames or a GIF (gif: true, or a .gif path)");
}
VideoWriter::~VideoWriter() = default;
void VideoWriter::add_frame(const std::uint8_t*) {}
void VideoWriter::finish() {}
int VideoWriter::width() const { return 0; }
int VideoWriter::height() const { return 0; }
int VideoWriter::frames() const { return 0; }
double VideoWriter::megabits_per_second() const { return 0.0; }
DecodedVideo read_video(const std::filesystem::path&) {
    throw std::runtime_error("MP4 video is not supported on this platform yet");
}

#endif

}  // namespace shapeword::io
