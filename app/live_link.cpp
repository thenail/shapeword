#include "live_link.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "shapeword/io/scene_file.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <set>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace shapeword::app {

using nlohmann::json;

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string client_label(const std::string& client_name, const std::string& folder) {
    if (client_name == "claude-ai") return "Claude Desktop";
    if (client_name == "claude-code") return folder.empty() ? "Claude Code" : "Claude Code (" + folder + ")";
    return client_name.empty() ? "an AI session" : client_name;
}

std::uint64_t LiveSession::changed() const {
    const auto it = status.find("changed");
    return it != status.end() && it->is_number_unsigned() ? it->get<std::uint64_t>() : 0;
}

std::string follow_session(const std::vector<LiveSession>& sessions, const std::string& current, std::uint64_t now,
                           std::uint64_t settle_ms) {
    const LiveSession* latest = nullptr;
    for (const LiveSession& s : sessions) {
        if (s.ended) continue;
        if (s.id == current && s.changed() != 0 && now < s.changed() + settle_ms) return current;  // still busy
        if (s.changed() != 0 && (!latest || s.changed() > latest->changed())) latest = &s;
    }
    return latest ? latest->id : current;
}

namespace {

// Messages: type (u32), payload length (u64), payload; little-endian.
enum MessageType : std::uint32_t {
    kStatus = 1,   // server -> viewer: JSON about the session
    kScene = 2,    // server -> viewer: generation (u64), then a live scene update
    kWatch = 3,    // viewer -> server: generation (u64); send the scene from scratch, then updates
    kUnwatch = 4,  // viewer -> server: stop sending the scene
    kAck = 5,      // viewer -> server: generation (u64); the last update is shown, send the next
    kPoint = 6,    // viewer -> server: JSON, what the user points at (older servers ignore it)
};

constexpr std::size_t kHeaderBytes = 12;
constexpr std::size_t kMaxSmallMessage = 64 * 1024;
constexpr std::size_t kMaxViewers = 8;

std::size_t max_payload(std::uint32_t type) {
    return type == kScene ? io::kMaxSceneFileBytes + 8 : kMaxSmallMessage;
}

std::vector<std::uint8_t> frame(std::uint32_t type, const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out(kHeaderBytes + size);
    for (int i = 0; i < 4; ++i) out[i] = static_cast<std::uint8_t>(type >> (8 * i));
    const std::uint64_t length = size;
    for (int i = 0; i < 8; ++i) out[4 + i] = static_cast<std::uint8_t>(length >> (8 * i));
    if (size > 0) std::memcpy(out.data() + kHeaderBytes, data, size);
    return out;
}

std::vector<std::uint8_t> u64_bytes(std::uint64_t v) {
    std::vector<std::uint8_t> out(8);
    for (int i = 0; i < 8; ++i) out[i] = static_cast<std::uint8_t>(v >> (8 * i));
    return out;
}

std::uint64_t read_u64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[i]) << (8 * i);
    return v;
}

// Hands each whole message at the front of `buffer` to `on_message` and drops it from the buffer.
// False when a header is not a Shapeword one (not a Shapeword peer, or a broken one).
template <typename Handler>
bool take_messages(std::vector<std::uint8_t>& buffer, const Handler& on_message) {
    bool good = true;
    std::size_t at = 0;
    while (buffer.size() - at >= kHeaderBytes) {
        std::uint32_t type = 0;
        for (int i = 0; i < 4; ++i) type |= static_cast<std::uint32_t>(buffer[at + i]) << (8 * i);
        const std::uint64_t length = read_u64(buffer.data() + at + 4);
        if (length > max_payload(type)) {
            good = false;
            break;
        }
        if (buffer.size() - at - kHeaderBytes < length) break;
        std::vector<std::uint8_t> payload(buffer.begin() + static_cast<std::ptrdiff_t>(at + kHeaderBytes),
                                          buffer.begin() + static_cast<std::ptrdiff_t>(at + kHeaderBytes + length));
        at += kHeaderBytes + static_cast<std::size_t>(length);
        on_message(type, payload);
    }
    buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(at));
    return good;
}

}  // namespace

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring pipe_path(const std::string& name) {
    return L"\\\\.\\pipe\\" + widen(name);
}

class Handle {
public:
    explicit Handle(HANDLE h = nullptr) : h_(h) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return h_; }
    bool valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    void reset(HANDLE h = nullptr) {
        if (valid()) CloseHandle(h_);
        h_ = h;
    }

private:
    HANDLE h_;
};

// The user account a process runs as (a TOKEN_USER), or empty.
std::vector<std::uint8_t> token_user(HANDLE process) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return {};
    Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (size == 0) return {};
    std::vector<std::uint8_t> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size)) return {};
    return buffer;
}

PSID sid_of(std::vector<std::uint8_t>& user) {
    return reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid;
}

// Whether the process on the other end of a pipe runs as this user.
bool server_is_same_user(HANDLE pipe) {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) return false;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid()) return false;
    std::vector<std::uint8_t> theirs = token_user(process.get());
    std::vector<std::uint8_t> mine = token_user(GetCurrentProcess());
    return !theirs.empty() && !mine.empty() && EqualSid(sid_of(theirs), sid_of(mine));
}

// A connected pipe with a thread that reads whole messages and one that writes them.
class Channel {
public:
    using Handler = std::function<void(std::uint32_t type, std::vector<std::uint8_t>& payload)>;

    Channel(HANDLE pipe, Handler on_message) : pipe_(pipe), stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
                                               on_message_(std::move(on_message)) {
        reader_ = std::thread([this] { read_loop(); });
        writer_ = std::thread([this] { write_loop(); });
    }

    ~Channel() {
        close();
        reader_.join();
        writer_.join();
    }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    void send(std::uint32_t type, const std::vector<std::uint8_t>& payload) {
        send_framed(frame(type, payload.data(), payload.size()));
    }
    void send(std::uint32_t type, const std::string& payload) {
        send_framed(frame(type, reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()));
    }

    bool open() const { return open_; }

    // Stops both threads soon; the other side sees the pipe close.
    void close() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        open_ = false;
        wake_.notify_all();
        SetEvent(stop_.get());
    }

private:
    void send_framed(std::vector<std::uint8_t> message) {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            outbox_.push_back(std::move(message));
        }
        wake_.notify_all();
    }

    // Waits for an overlapped operation; false when it failed or the channel is closing.
    bool finish(OVERLAPPED& ov, DWORD& bytes) {
        HANDLE waits[2] = {ov.hEvent, stop_.get()};
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (woke != WAIT_OBJECT_0) {
            CancelIoEx(pipe_.get(), &ov);
            GetOverlappedResult(pipe_.get(), &ov, &bytes, TRUE);
            return false;
        }
        return GetOverlappedResult(pipe_.get(), &ov, &bytes, FALSE) != 0;
    }

    void read_loop() {
        Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::vector<std::uint8_t> buffer;
        std::vector<std::uint8_t> chunk(64 * 1024);
        bool good = true;
        while (good) {
            OVERLAPPED ov{};
            ov.hEvent = event.get();
            ResetEvent(event.get());
            DWORD got = 0;
            if (!ReadFile(pipe_.get(), chunk.data(), static_cast<DWORD>(chunk.size()), nullptr, &ov) &&
                GetLastError() != ERROR_IO_PENDING) {
                break;
            }
            if (!finish(ov, got) || got == 0) break;
            buffer.insert(buffer.end(), chunk.begin(), chunk.begin() + got);
            good = take_messages(buffer, on_message_);
        }
        close();
    }

    void write_loop() {
        Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        for (;;) {
            std::vector<std::uint8_t> message;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !outbox_.empty(); });
                if (stopping_) return;
                message = std::move(outbox_.front());
                outbox_.pop_front();
            }
            std::size_t done = 0;
            while (done < message.size()) {
                const DWORD part = static_cast<DWORD>(std::min<std::size_t>(message.size() - done, 16u << 20));
                OVERLAPPED ov{};
                ov.hEvent = event.get();
                ResetEvent(event.get());
                DWORD wrote = 0;
                if ((!WriteFile(pipe_.get(), message.data() + done, part, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) ||
                    !finish(ov, wrote) || wrote == 0) {
                    close();
                    return;
                }
                done += wrote;
            }
        }
    }

    Handle pipe_;
    Handle stop_;
    Handler on_message_;
    std::atomic<bool> open_{true};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::vector<std::uint8_t>> outbox_;
    bool stopping_ = false;
    std::thread reader_;
    std::thread writer_;
};

std::uint64_t process_id() {
    return static_cast<std::uint64_t>(GetCurrentProcessId());
}

}  // namespace

bool claim_watch_window() {
    // Lives as long as this process: the name marks the first window's process.
    static HANDLE mapping = nullptr;
    if (mapping) return true;
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DWORD), L"Local\\ShapewordWatchWindow");
    if (!mapping) return true;  // cannot tell: open another
    const bool first = GetLastError() != ERROR_ALREADY_EXISTS;
    auto* pid = static_cast<volatile DWORD*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DWORD)));
    if (!pid) return true;
    if (first) {
        *pid = GetCurrentProcessId();
        return true;
    }
    // The first one may still be starting: give it a moment to show its window.
    struct Search {
        DWORD pid;
        HWND found;
    } search{*pid, nullptr};
    for (int attempt = 0; attempt < 20 && !search.found; ++attempt) {
        if (search.pid == 0) search.pid = *pid;
        EnumWindows(
            [](HWND window, LPARAM param) -> BOOL {
                auto* s = reinterpret_cast<Search*>(param);
                DWORD owner = 0;
                GetWindowThreadProcessId(window, &owner);
                if (owner != s->pid || !IsWindowVisible(window)) return TRUE;
                s->found = window;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&search));
        if (!search.found) Sleep(100);
    }
    UnmapViewOfFile(const_cast<DWORD*>(pid));
    CloseHandle(mapping);
    mapping = nullptr;
    if (!search.found) return true;  // it went away: this one takes over
    if (IsIconic(search.found)) ShowWindow(search.found, SW_RESTORE);
    SetForegroundWindow(search.found);
    return false;
}

#else  // Linux, macOS: Unix domain sockets in a folder only this user may enter

namespace {

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;  // a closed peer is an error, not SIGPIPE
#else
constexpr int kSendFlags = 0;  // macOS: SO_NOSIGPIPE on the socket instead
#endif

// The socket's folder: $XDG_RUNTIME_DIR/shapeword, else /tmp/shapeword-<uid>. Made 0700; refused
// (empty) unless it is a real folder of this user that nobody else may enter.
std::string live_directory() {
    std::string base;
    if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime != nullptr && runtime[0] == '/') {
        base = std::string(runtime) + "/shapeword";
    } else {
        base = "/tmp/shapeword-" + std::to_string(static_cast<unsigned long>(geteuid()));
    }
    if (::mkdir(base.c_str(), 0700) != 0 && errno != EEXIST) return {};
    struct stat info {};
    if (::lstat(base.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 077) != 0) {
        return {};
    }
    return base;
}

bool socket_address(const std::string& path, sockaddr_un& address) {
    address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return true;
}

// Close-on-exec, no SIGPIPE and, unless `blocking`, non-blocking.
void prepare_socket(int fd, bool blocking) {
    ::fcntl(fd, F_SETFD, ::fcntl(fd, F_GETFD) | FD_CLOEXEC);
    if (!blocking) ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    const int on = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
}

// Whether the process on the other end of a socket runs as this user.
bool peer_is_same_user(int fd) {
#if defined(__APPLE__) || defined(__FreeBSD__)
    uid_t uid = 0;
    gid_t gid = 0;
    if (::getpeereid(fd, &uid, &gid) != 0) return false;
    return uid == geteuid();
#else
    ucred credentials{};
    socklen_t size = sizeof credentials;
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0) return false;
    return credentials.uid == geteuid();
#endif
}

// Whether the process whose id ends a session's name ("shapeword-live-<pid>") still runs.
bool session_process_alive(const std::string& id) {
    const std::size_t dash = id.find_last_of('-');
    if (dash == std::string::npos || dash + 1 >= id.size()) return true;
    const long pid = std::strtol(id.c_str() + dash + 1, nullptr, 10);
    if (pid <= 0) return true;
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH;
}

// Something to wake threads waiting in poll(): once signaled it stays signaled.
class Wakeup {
public:
    Wakeup() {
        if (::pipe(fds_) != 0) {
            fds_[0] = fds_[1] = -1;
            return;
        }
        for (const int fd : fds_) {
            ::fcntl(fd, F_SETFD, ::fcntl(fd, F_GETFD) | FD_CLOEXEC);
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
    }
    ~Wakeup() {
        for (const int fd : fds_) {
            if (fd >= 0) ::close(fd);
        }
    }
    Wakeup(const Wakeup&) = delete;
    Wakeup& operator=(const Wakeup&) = delete;
    void signal() {
        const char byte = 1;
        [[maybe_unused]] const ssize_t wrote = ::write(fds_[1], &byte, 1);  // full: already signaled
    }
    int fd() const { return fds_[0]; }

private:
    int fds_[2];
};

// Waits until `fd` has `events` (or an error to report); false when `stop` is signaled first.
bool wait_ready(int fd, short events, const Wakeup& stop) {
    for (;;) {
        pollfd fds[2] = {{fd, events, 0}, {stop.fd(), POLLIN, 0}};
        const int n = ::poll(fds, 2, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (fds[1].revents != 0) return false;
        if (fds[0].revents != 0) return true;
    }
}

// A connected socket with a thread that reads whole messages and one that writes them.
class Channel {
public:
    using Handler = std::function<void(std::uint32_t type, std::vector<std::uint8_t>& payload)>;

    Channel(int fd, Handler on_message) : fd_(fd), on_message_(std::move(on_message)) {
        reader_ = std::thread([this] { read_loop(); });
        writer_ = std::thread([this] { write_loop(); });
    }

    ~Channel() {
        close();
        reader_.join();
        writer_.join();
        ::close(fd_);
    }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    void send(std::uint32_t type, const std::vector<std::uint8_t>& payload) {
        send_framed(frame(type, payload.data(), payload.size()));
    }
    void send(std::uint32_t type, const std::string& payload) {
        send_framed(frame(type, reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()));
    }

    bool open() const { return open_; }

    // Stops both threads soon; the other side sees the socket close.
    void close() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        open_ = false;
        wake_.notify_all();
        stop_.signal();
    }

private:
    void send_framed(std::vector<std::uint8_t> message) {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            outbox_.push_back(std::move(message));
        }
        wake_.notify_all();
    }

    void read_loop() {
        std::vector<std::uint8_t> buffer;
        std::vector<std::uint8_t> chunk(64 * 1024);
        bool good = true;
        while (good && wait_ready(fd_, POLLIN, stop_)) {
            const ssize_t got = ::recv(fd_, chunk.data(), chunk.size(), 0);
            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
            if (got <= 0) break;
            buffer.insert(buffer.end(), chunk.begin(), chunk.begin() + got);
            good = take_messages(buffer, on_message_);
        }
        close();
    }

    void write_loop() {
        for (;;) {
            std::vector<std::uint8_t> message;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !outbox_.empty(); });
                if (stopping_) return;
                message = std::move(outbox_.front());
                outbox_.pop_front();
            }
            std::size_t done = 0;
            while (done < message.size()) {
                const ssize_t wrote = ::send(fd_, message.data() + done, message.size() - done, kSendFlags);
                if (wrote < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    if (!wait_ready(fd_, POLLOUT, stop_)) break;
                    continue;
                }
                if (wrote < 0 && errno == EINTR) continue;
                if (wrote <= 0) break;
                done += static_cast<std::size_t>(wrote);
            }
            if (done < message.size()) {
                close();
                return;
            }
        }
    }

    int fd_;
    Wakeup stop_;
    Handler on_message_;
    std::atomic<bool> open_{true};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::vector<std::uint8_t>> outbox_;
    bool stopping_ = false;
    std::thread reader_;
    std::thread writer_;
};

std::uint64_t process_id() {
    return static_cast<std::uint64_t>(::getpid());
}

// Socket names this process serves: a second share of the same name is refused, as on Windows.
std::mutex serving_mutex;
std::set<std::string> serving;

}  // namespace

bool claim_watch_window() {
    // No single-window check here yet: every shapeword --watch opens its own window.
    return true;
}

#endif

// ---- the MCP server side ----

struct LiveShare::State {
    struct Viewer {
        std::unique_ptr<Channel> channel;
        bool watching = false;
        bool awaiting_ack = false;
        std::uint64_t generation = 0;
        std::uint64_t sent_revision = ~0ull;
        std::string sent_status;
        std::shared_ptr<io::LiveSceneWriter> writer;  // shared with an update being encoded
        bool encoding = false;                        // an update for it is on the encoder thread
        ~Viewer() { channel.reset(); }  // its reader thread uses the fields below
    };

    // An update to encode and send off the MCP thread, so a huge mesh does not hold up the AI's next
    // command. The scene is a copy (its meshes are shared, not copied).
    struct Job {
        Viewer* viewer = nullptr;
        std::shared_ptr<io::LiveSceneWriter> writer;
        std::uint64_t generation = 0;
        std::shared_ptr<const Scene> scene;
    };

    std::string name;
#ifdef _WIN32
    PSECURITY_DESCRIPTOR security = nullptr;
    Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE first = INVALID_HANDLE_VALUE;  // the instance made by the constructor, for the acceptor
#else
    std::string path;  // the socket file
    int listener = -1;
    Wakeup stop;
#endif
    std::thread acceptor;
    mutable std::mutex mutex;
    std::vector<std::unique_ptr<Viewer>> viewers;
    std::thread encoder;
    std::condition_variable encoder_wake;
    std::deque<Job> jobs;
    std::optional<json> pointed;  // came in and was not taken yet
    bool encoder_stopping = false;

    void encode_loop() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                encoder_wake.wait(lock, [this] { return encoder_stopping || !jobs.empty(); });
                if (encoder_stopping) return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            std::vector<std::uint8_t> payload = u64_bytes(job.generation);
            try {
                const std::vector<std::uint8_t> update = job.writer->write(*job.scene);
                payload.insert(payload.end(), update.begin(), update.end());
                job.viewer->channel->send(kScene, payload);  // a Channel sends from any thread
            } catch (const std::exception&) {
                job.viewer->channel->close();  // out of memory or similar: the viewer reconnects
            }
            job.scene.reset();
            std::lock_guard lock(mutex);
            job.viewer->encoding = false;
        }
    }

#ifdef _WIN32
    HANDLE create_instance(bool first_instance) {
        SECURITY_ATTRIBUTES sa{sizeof(sa), security, FALSE};
        return CreateNamedPipeW(pipe_path(name).c_str(),
                                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first_instance ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                PIPE_UNLIMITED_INSTANCES, 1 << 16, 1 << 16, 0, &sa);
    }
#endif

    void on_message(Viewer* v, std::uint32_t type, const std::vector<std::uint8_t>& payload) {
        std::lock_guard lock(mutex);
        if (type == kWatch && payload.size() == 8) {
            v->watching = true;
            v->awaiting_ack = false;
            v->generation = read_u64(payload.data());
            v->sent_revision = ~0ull;
            v->writer = std::make_shared<io::LiveSceneWriter>();
        } else if (type == kUnwatch) {
            v->watching = false;
            v->writer.reset();
        } else if (type == kAck && payload.size() == 8 && read_u64(payload.data()) == v->generation) {
            v->awaiting_ack = false;
        } else if (type == kPoint) {
            json what = json::parse(payload.begin(), payload.end(), nullptr, false);
            if (what.is_array()) pointed = std::move(what);
        }
    }

#ifdef _WIN32
    void accept_loop() {
        Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        HANDLE pipe = first;
        while (WaitForSingleObject(stop.get(), 0) != WAIT_OBJECT_0) {
            if (pipe == INVALID_HANDLE_VALUE) {
                pipe = create_instance(false);
                if (pipe == INVALID_HANDLE_VALUE) {
                    if (WaitForSingleObject(stop.get(), 500) == WAIT_OBJECT_0) break;
                    continue;
                }
            }
            OVERLAPPED ov{};
            ov.hEvent = event.get();
            ResetEvent(event.get());
            bool connected = ConnectNamedPipe(pipe, &ov) != 0;
            const DWORD error = GetLastError();
            if (!connected && error == ERROR_PIPE_CONNECTED) {
                connected = true;
            } else if (!connected && error == ERROR_IO_PENDING) {
                HANDLE waits[2] = {event.get(), stop.get()};
                DWORD bytes = 0;
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
                    CancelIoEx(pipe, &ov);
                    GetOverlappedResult(pipe, &ov, &bytes, TRUE);
                    break;
                }
                connected = GetOverlappedResult(pipe, &ov, &bytes, FALSE) != 0;
            }
            if (!connected) {
                CloseHandle(pipe);
                pipe = INVALID_HANDLE_VALUE;
                continue;
            }
            std::lock_guard lock(mutex);
            if (viewers.size() >= kMaxViewers) {
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
            } else {
                auto v = std::make_unique<Viewer>();
                Viewer* raw = v.get();
                v->channel = std::make_unique<Channel>(
                    pipe, [this, raw](std::uint32_t type, std::vector<std::uint8_t>& payload) { on_message(raw, type, payload); });
                viewers.push_back(std::move(v));
            }
            pipe = INVALID_HANDLE_VALUE;
        }
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    }
#else
    void accept_loop() {
        while (wait_ready(listener, POLLIN, stop)) {
            const int fd = ::accept(listener, nullptr, nullptr);
            if (fd < 0) {
                if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNABORTED) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));  // e.g. out of file handles
                }
                continue;
            }
            prepare_socket(fd, false);
            std::lock_guard lock(mutex);
            if (!peer_is_same_user(fd) || viewers.size() >= kMaxViewers) {
                ::close(fd);
                continue;
            }
            auto v = std::make_unique<Viewer>();
            Viewer* raw = v.get();
            v->channel = std::make_unique<Channel>(
                fd, [this, raw](std::uint32_t type, std::vector<std::uint8_t>& payload) { on_message(raw, type, payload); });
            viewers.push_back(std::move(v));
        }
    }
#endif
};

#ifdef _WIN32
LiveShare::LiveShare(const std::string& prefix) : state_(std::make_shared<State>()) {
    state_->name = prefix + std::to_string(GetCurrentProcessId());
    // Only this user may open the pipe, and only from this computer.
    std::vector<std::uint8_t> user = token_user(GetCurrentProcess());
    LPWSTR sid_text = nullptr;
    if (user.empty() || !ConvertSidToStringSidW(sid_of(user), &sid_text)) {
        throw std::runtime_error("could not find out the current user");
    }
    const std::wstring sddl = L"D:P(A;;GA;;;" + std::wstring(sid_text) + L")";
    LocalFree(sid_text);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &state_->security, nullptr)) {
        throw std::runtime_error("could not set up the pipe's access rights");
    }
    state_->first = state_->create_instance(true);
    if (state_->first == INVALID_HANDLE_VALUE) {
        LocalFree(state_->security);
        throw std::runtime_error("could not open the pipe " + state_->name + " (error " + std::to_string(GetLastError()) + ")");
    }
    state_->acceptor = std::thread([state = state_.get()] { state->accept_loop(); });
    state_->encoder = std::thread([state = state_.get()] { state->encode_loop(); });
}

LiveShare::~LiveShare() {
    SetEvent(state_->stop.get());
    state_->acceptor.join();
    {
        std::lock_guard lock(state_->mutex);
        state_->encoder_stopping = true;
    }
    state_->encoder_wake.notify_all();
    state_->encoder.join();
    std::vector<std::unique_ptr<State::Viewer>> viewers;
    {
        std::lock_guard lock(state_->mutex);
        viewers = std::move(state_->viewers);
    }
    viewers.clear();  // outside the lock: their reader threads take it
    LocalFree(state_->security);
}
#else
LiveShare::LiveShare(const std::string& prefix) : state_(std::make_shared<State>()) {
    State& st = *state_;
    st.name = prefix + std::to_string(process_id());
    {
        std::lock_guard lock(serving_mutex);
        if (!serving.insert(st.name).second) throw std::runtime_error("could not open the socket " + st.name + ": it is already open");
    }
    const auto fail = [&](const std::string& what) {
        const int error = errno;
        if (st.listener >= 0) ::close(st.listener);
        std::lock_guard lock(serving_mutex);
        serving.erase(st.name);
        throw std::runtime_error(what + (error != 0 ? " (" + std::string(std::strerror(error)) + ")" : std::string()));
    };
    // Only this user may open the socket: it lives in a folder nobody else may enter.
    errno = 0;
    const std::string directory = live_directory();
    if (directory.empty()) fail("could not make a private folder for the live link");
    st.path = directory + "/" + st.name;
    sockaddr_un address{};
    errno = 0;
    if (!socket_address(st.path, address)) fail("the socket path " + st.path + " is too long");
    st.listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (st.listener < 0) fail("could not make a socket");
    prepare_socket(st.listener, false);
    // A file of this name was left by a process that had this id and ended without cleaning up.
    struct stat info {};
    if (::lstat(st.path.c_str(), &info) == 0 && S_ISSOCK(info.st_mode)) ::unlink(st.path.c_str());
    if (::bind(st.listener, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) fail("could not open the socket " + st.path);
    ::chmod(st.path.c_str(), 0600);
    if (::listen(st.listener, 16) != 0) {
        ::unlink(st.path.c_str());
        fail("could not listen on the socket " + st.path);
    }
    st.acceptor = std::thread([state = state_.get()] { state->accept_loop(); });
    st.encoder = std::thread([state = state_.get()] { state->encode_loop(); });
}

LiveShare::~LiveShare() {
    state_->stop.signal();
    state_->acceptor.join();
    ::unlink(state_->path.c_str());  // no new viewers find it
    ::close(state_->listener);
    {
        std::lock_guard lock(state_->mutex);
        state_->encoder_stopping = true;
    }
    state_->encoder_wake.notify_all();
    state_->encoder.join();
    std::vector<std::unique_ptr<State::Viewer>> viewers;
    {
        std::lock_guard lock(state_->mutex);
        viewers = std::move(state_->viewers);
    }
    viewers.clear();  // outside the lock: their reader threads take it
    std::lock_guard lock(serving_mutex);
    serving.erase(state_->name);
}
#endif

void LiveShare::publish(const Scene& scene, std::uint64_t revision, const json& status) {
    json full = status;
    full["protocol"] = kLiveProtocol;
    full["pid"] = process_id();
    const std::string status_text = full.dump(-1, ' ', false, json::error_handler_t::replace);

    std::vector<std::unique_ptr<State::Viewer>> gone;
    std::shared_ptr<const Scene> copy;  // one copy for every viewer that needs this revision
    bool queued = false;
    {
        std::lock_guard lock(state_->mutex);
        auto& viewers = state_->viewers;
        for (auto it = viewers.begin(); it != viewers.end();) {
            State::Viewer& v = **it;
            if (!v.channel->open() && !v.encoding) {
                gone.push_back(std::move(*it));
                it = viewers.erase(it);
                continue;
            }
            if (v.sent_status != status_text) {
                v.channel->send(kStatus, status_text);
                v.sent_status = status_text;
            }
            if (v.watching && !v.awaiting_ack && !v.encoding && v.sent_revision != revision && v.writer) {
                if (!copy) copy = std::make_shared<const Scene>(scene);
                state_->jobs.push_back({&v, v.writer, v.generation, copy});
                v.encoding = true;
                v.awaiting_ack = true;
                v.sent_revision = revision;
                queued = true;
            }
            ++it;
        }
    }
    if (queued) state_->encoder_wake.notify_all();
    gone.clear();
}

std::optional<json> LiveShare::take_pointed() {
    std::lock_guard lock(state_->mutex);
    return std::exchange(state_->pointed, std::nullopt);
}

std::size_t LiveShare::viewers() const {
    std::lock_guard lock(state_->mutex);
    return state_->viewers.size();
}

const std::string& LiveShare::pipe_name() const {
    return state_->name;
}

// ---- the viewer side ----

struct LiveWatcher::State {
    struct Session {
        std::string id;
        std::unique_ptr<Channel> channel;
        json status = json::object();
        std::uint64_t order = 0;
        bool watching = false;
        bool broken = false;
        std::uint64_t generation = 0;
        std::shared_ptr<io::LiveSceneReader> reader;
        ~Session() { channel.reset(); }
    };

    std::mutex mutex;
    std::map<std::string, std::unique_ptr<Session>> sessions;
    std::map<std::string, std::chrono::steady_clock::time_point> retry_after;
    std::chrono::steady_clock::time_point next_scan{};
    std::uint64_t next_order = 1;
    std::uint64_t next_generation = 1;
    std::optional<Scene> pending;
    std::vector<std::string> warnings;
#ifndef _WIN32
    std::string directory = live_directory();  // where the sessions' sockets are; empty: none can be found
#endif

    std::string name_of(const Session& s) const {
        return s.status.value("client", std::string("an AI session"));
    }

    void on_message(Session* s, std::uint32_t type, std::vector<std::uint8_t>& payload) {
        if (type == kStatus) {
            json status = json::parse(payload.begin(), payload.end(), nullptr, false);
            if (!status.is_object()) return;
            std::lock_guard lock(mutex);
            s->status = std::move(status);
            return;
        }
        if (type != kScene || payload.size() < 8) return;
        const std::uint64_t generation = read_u64(payload.data());
        std::shared_ptr<io::LiveSceneReader> reader;
        {
            std::lock_guard lock(mutex);
            if (!s->watching || s->generation != generation) return;  // from before a switch
            reader = s->reader;
        }
        // Checked and decoded here, so the window keeps drawing meanwhile.
        payload.erase(payload.begin(), payload.begin() + 8);
        std::optional<io::LoadedScene> loaded;
        std::string problem;
        try {
            loaded = reader->read(payload);
        } catch (const std::exception& e) {
            problem = e.what();
        }
        std::lock_guard lock(mutex);
        if (!problem.empty()) {
            warnings.push_back("an update from " + name_of(*s) + " did not check out (" + problem + "); connecting again");
            s->broken = true;
            s->channel->close();
            return;
        }
        if (!s->watching || s->generation != generation || s->reader != reader) return;
        pending = std::move(loaded->scene);
        s->channel->send(kAck, u64_bytes(generation));
    }

#ifdef _WIN32
    void connect(const std::string& id) {
        HANDLE pipe = CreateFileW(pipe_path(id).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        const auto now = std::chrono::steady_clock::now();
        if (pipe == INVALID_HANDLE_VALUE) {
            // Busy: the server is between two viewers; try at the next look. Else wait longer.
            if (GetLastError() != ERROR_PIPE_BUSY) retry_after[id] = now + std::chrono::seconds(10);
            return;
        }
        if (!server_is_same_user(pipe)) {
            CloseHandle(pipe);
            retry_after[id] = now + std::chrono::minutes(10);
            return;
        }
        auto s = std::make_unique<Session>();
        Session* raw = s.get();
        s->id = id;
        s->order = next_order++;
        std::lock_guard lock(mutex);
        s->channel = std::make_unique<Channel>(
            pipe, [this, raw](std::uint32_t type, std::vector<std::uint8_t>& payload) { on_message(raw, type, payload); });
        sessions.emplace(id, std::move(s));
    }
#else
    void connect(const std::string& id) {
        const auto now = std::chrono::steady_clock::now();
        const std::string path = directory + "/" + id;
        sockaddr_un address{};
        const int fd = socket_address(path, address) ? ::socket(AF_UNIX, SOCK_STREAM, 0) : -1;
        if (fd < 0) {
            retry_after[id] = now + std::chrono::seconds(10);
            return;
        }
        prepare_socket(fd, true);
        int result = 0;
        do {
            result = ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address);
        } while (result != 0 && errno == EINTR);
        if (result != 0) {
            const int error = errno;
            ::close(fd);
            // Nobody listens: left by a server that ended without cleaning up.
            if (error == ECONNREFUSED && !session_process_alive(id)) ::unlink(path.c_str());
            // Busy: too many viewers connecting at once; try at the next look. Else wait longer.
            if (error != EAGAIN) retry_after[id] = now + std::chrono::seconds(10);
            return;
        }
        if (!peer_is_same_user(fd)) {
            ::close(fd);
            retry_after[id] = now + std::chrono::minutes(10);
            return;
        }
        prepare_socket(fd, false);
        auto s = std::make_unique<Session>();
        Session* raw = s.get();
        s->id = id;
        s->order = next_order++;
        std::lock_guard lock(mutex);
        s->channel = std::make_unique<Channel>(
            fd, [this, raw](std::uint32_t type, std::vector<std::uint8_t>& payload) { on_message(raw, type, payload); });
        sessions.emplace(id, std::move(s));
    }
#endif
};

LiveWatcher::LiveWatcher(const std::string& prefix) : state_(std::make_shared<State>()), prefix_(prefix) {}

LiveWatcher::~LiveWatcher() {
    std::map<std::string, std::unique_ptr<State::Session>> sessions;
    {
        std::lock_guard lock(state_->mutex);
        sessions = std::move(state_->sessions);
    }
}

void LiveWatcher::poll() {
    State& st = *state_;
    std::vector<std::unique_ptr<State::Session>> gone;
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard lock(st.mutex);
        for (auto it = st.sessions.begin(); it != st.sessions.end();) {
            State::Session& s = *it->second;
            // A broken connection is made again; an ended session stays listed while it is shown.
            const bool drop = s.broken || (!s.channel->open() && s.id != watching_);
            if (drop) {
                if (s.broken) st.retry_after[s.id] = now + std::chrono::seconds(2);
                gone.push_back(std::move(it->second));
                it = st.sessions.erase(it);
            } else {
                ++it;
            }
        }
    }
    gone.clear();

    if (now < st.next_scan) return;
    st.next_scan = now + std::chrono::seconds(1);
    std::vector<std::string> found;
#ifdef _WIN32
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(L"\\\\.\\pipe\\*", &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::string name = narrow(data.cFileName);
            if (name.rfind(prefix_, 0) == 0) found.push_back(name);
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
#else
    if (DIR* dir = st.directory.empty() ? nullptr : ::opendir(st.directory.c_str())) {
        while (const dirent* entry = ::readdir(dir)) {
            const std::string name = entry->d_name;
            if (name.rfind(prefix_, 0) != 0) continue;
            struct stat info {};
            if (::lstat((st.directory + "/" + name).c_str(), &info) == 0 && S_ISSOCK(info.st_mode)) found.push_back(name);
        }
        ::closedir(dir);
    }
#endif
    for (const std::string& id : found) {
        {
            std::lock_guard lock(st.mutex);
            if (st.sessions.count(id)) continue;
        }
        if (auto it = st.retry_after.find(id); it != st.retry_after.end() && now < it->second) continue;
        st.connect(id);
        // A session that was followed before a broken update is followed again.
        if (id == watching_) watch(id);
    }
}

std::vector<LiveSession> LiveWatcher::sessions() const {
    std::vector<std::pair<std::uint64_t, LiveSession>> list;
    {
        std::lock_guard lock(state_->mutex);
        for (const auto& [id, s] : state_->sessions) {
            const bool ended = !s->channel->open();
            if (s->status.value("protocol", 0u) != kLiveProtocol && !ended) continue;  // another version: not shown
            list.push_back({(ended ? 1ull << 62 : 0) + s->order, LiveSession{id, s->status, ended}});
        }
    }
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<LiveSession> out;
    for (auto& [order, session] : list) out.push_back(std::move(session));
    return out;
}

void LiveWatcher::watch(const std::string& id) {
    std::lock_guard lock(state_->mutex);
    if (id != watching_) {
        if (auto it = state_->sessions.find(watching_); it != state_->sessions.end() && it->second->watching) {
            it->second->watching = false;
            it->second->reader.reset();
            it->second->channel->send(kUnwatch, std::vector<std::uint8_t>{});
        }
        state_->pending.reset();
    }
    watching_ = id;
    auto it = state_->sessions.find(id);
    if (it == state_->sessions.end() || it->second->watching) return;
    State::Session& s = *it->second;
    s.watching = true;
    s.generation = state_->next_generation++;
    s.reader = std::make_shared<io::LiveSceneReader>();
    s.channel->send(kWatch, u64_bytes(s.generation));
}

void LiveWatcher::point(const json& pointed) {
    std::lock_guard lock(state_->mutex);
    const auto it = state_->sessions.find(watching_);
    if (it == state_->sessions.end() || !it->second->channel->open()) return;
    it->second->channel->send(kPoint, pointed.dump(-1, ' ', false, json::error_handler_t::replace));
}

std::optional<Scene> LiveWatcher::take_scene() {
    std::lock_guard lock(state_->mutex);
    std::optional<Scene> scene = std::move(state_->pending);
    state_->pending.reset();
    return scene;
}

std::vector<std::string> LiveWatcher::take_warnings() {
    std::lock_guard lock(state_->mutex);
    return std::exchange(state_->warnings, {});
}

const std::string& LiveWatcher::watching() const {
    return watching_;
}

}  // namespace shapeword::app
