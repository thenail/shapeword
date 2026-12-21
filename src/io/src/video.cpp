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
#endif

namespace shapeword::io {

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

struct VideoWriter::State {
    MediaSession session;
    ComPtr<IMFSinkWriter> writer;
    DWORD stream = 0;
    std::filesystem::path path, temporary;
    int width = 0, height = 0;          // of the frames given
    int out_width = 0, out_height = 0;  // of the video
    int factor = 1;                     // tiny frames are scaled up: the encoder needs more than 32 pixels
    double fps = 24.0;
    int frames = 0;
    std::uint32_t bitrate = 0;
    bool finished = false;
};

VideoWriter::VideoWriter(const std::filesystem::path& path, int width, int height, double fps) : state_(std::make_unique<State>()) {
    State& s = *state_;
    if (width < 2 || height < 2 || width > 4096 || height > 4096) throw std::invalid_argument("video frames must be 2 to 4096 pixels on a side");
    if (!(fps >= 1.0 && fps <= 240.0)) throw std::invalid_argument("the video's frame rate must be from 1 to 240");
    s.path = path;
    s.temporary = path;
    s.temporary.replace_filename(path.stem().u8string() + u8".partial" + path.extension().u8string());
    s.width = width;
    s.height = height;
    while (std::min(width, height) * s.factor < 64) ++s.factor;
    s.out_width = width * s.factor + ((width * s.factor) & 1);
    s.out_height = height * s.factor + ((height * s.factor) & 1);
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
    std::error_code error;
    std::filesystem::rename(s.temporary, s.path, error);
    if (error) {
        std::filesystem::remove(s.temporary, error);
        throw std::runtime_error("could not move the finished video into place: " + error.message());
    }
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
