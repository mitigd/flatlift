// Description: IPC/remote desktop support (ConnectToParent, SendPacket, OnClientConnected, ProcessClientMessage, MapClientHandle, HandleIPC)
#include "user32_internal.hpp"
#include "ListView.h"
#include "../Common/IpcPerf.h"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <vector>
#include <cstdint>
#include <mutex>
#include <queue>
#include <condition_variable>
#include <memory>
#include <unordered_map>

namespace User32 {
extern void SyncHostCursorToDesktopPos(int x, int y);

} // namespace User32
#include "../DesktopProtocol.h"

// ============================================================

#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace User32 {
extern "C" void Desktop_SendButtonClick(uint32_t parentHandle, uint32_t controlId, uint32_t buttonHandle);

// ---- Transport primitives -----------------------------------------------
// The protocol is a byte stream of PacketHeader + payload. Windows uses a
// duplex named pipe; POSIX hosts use one end of an AF_UNIX socketpair.

static bool IpcWriteAll(IpcHandle h, const uint8_t* data, size_t size) {
    while (size > 0) {
#ifdef _WIN32
        uint32_t written = 0;
        uint32_t chunk = (uint32_t)std::min<size_t>(size, 1u << 30);
        if (!fl_host_pipe_write(h, data, chunk, &written)) return false;
#else
        ssize_t written = send(h, data, size, MSG_NOSIGNAL);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
#endif
        data += written;
        size -= (size_t)written;
    }
    return true;
}

static bool IpcReadExact(IpcHandle h, void* buf, size_t size) {
    uint8_t* out = (uint8_t*)buf;
    while (size > 0) {
#ifdef _WIN32
        uint32_t read = 0;
        uint32_t chunk = (uint32_t)std::min<size_t>(size, 1u << 30);
        if (!fl_host_pipe_read(h, out, chunk, &read)) return false;
#else
        ssize_t read = recv(h, out, size, 0);
        if (read < 0 && errno == EINTR) continue;
        if (read <= 0) return false;
#endif
        out += read;
        size -= (size_t)read;
    }
    return true;
}

// 1 = a packet can be read now, 0 = not yet, -1 = channel closed.
// Windows waits until the whole packet is buffered (4MB pipe buffers).
// A socket buffer is smaller than a framebuffer packet, so POSIX only waits
// for the header and then reads the payload blocking while the writer streams it.
static int IpcPollPacket(IpcHandle h, PacketHeader& header) {
#ifdef _WIN32
    uint32_t bytesRead = 0;
    uint32_t available = 0;
    if (!fl_host_pipe_peek(h, &header, sizeof(header), &bytesRead, &available)) return -1;
    if (bytesRead < sizeof(header)) return 0;
    if (available < sizeof(header) + header.payloadSize) return 0;
    return 1;
#else
    ssize_t n = recv(h, &header, sizeof(header), MSG_PEEK | MSG_DONTWAIT);
    if (n == 0) return -1;
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    return (size_t)n < sizeof(header) ? 0 : 1;
#endif
}

static void IpcWaitReadable(IpcHandle h, int timeoutMs) {
#ifdef _WIN32
    (void)h;
    fl_host_sleep_ms(timeoutMs > 0 ? 1 : 0);
#else
    pollfd pfd = {h, POLLIN, 0};
    poll(&pfd, 1, timeoutMs);
#endif
}

static void IpcClose(IpcHandle h) {
    if (h == FL_IPC_INVALID) return;
#ifdef _WIN32
    fl_host_close_handle(h);
#else
    close(h);
#endif
}

static bool IpcReadPacket(IpcHandle h, PacketHeader& header, std::vector<uint8_t>& payload) {
    if (!IpcReadExact(h, &header, sizeof(header))) return false;
    payload.resize(header.payloadSize);
    return header.payloadSize == 0 || IpcReadExact(h, payload.data(), header.payloadSize);
}

struct PipeWriteQueue {
    IpcHandle pipe;
    struct Packet {
        std::vector<uint8_t> bytes;
        uint64_t queuedNs;
    };
    std::deque<Packet> queue;
    std::mutex mutex;
    std::condition_variable cv;
    std::thread thread;
    std::atomic<bool> running{true};

    PipeWriteQueue(IpcHandle h) : pipe(h) {
        thread = std::thread([this]() {
            while (true) {
                Packet queued;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    cv.wait(lock, [this]() { return !queue.empty() || !running; });
                    if (!running && queue.empty()) {
                        break;
                    }
                    queued = std::move(queue.front());
                    queue.pop_front();
                }

                auto& packet = queued.bytes;
                const auto op = ((const PacketHeader*)packet.data())->op;
                const bool frame = op == DesktopOp::SetFramebuffer;
                if (queued.queuedNs) PR::IpcPerf::Record(frame ? "child.frame_write_queue_age" : "ipc.control_write_queue_age", PerfNowNs() - queued.queuedNs);
                PR::IpcPerf::Scope writeTiming(frame ? "child.frame_socket_write" : "ipc.control_socket_write", packet.size());
                if (!IpcWriteAll(pipe, packet.data(), packet.size())) {
                    std::unique_lock<std::mutex> lock(mutex);
                    running = false;
                    break;
                }
            }
        });
    }

    ~PipeWriteQueue() {
        {
            std::unique_lock<std::mutex> lock(mutex);
            running = false;
        }
        cv.notify_one();
        if (thread.joinable()) {
            thread.join();
        }
    }

    void Enqueue(std::vector<uint8_t> packet) {
        const void* data = packet.data();
        const size_t size = packet.size();
        PR::IpcPerf::Scope enqueueTiming("ipc.enqueue_lock_and_coalesce");
        std::unique_lock<std::mutex> lock(mutex);
        if (!running) return;
        // The receiver only shows the newest framebuffer per window, so a frame
        // still waiting behind a slow socket is dead weight (1.9MB at 800x600).
        // Drop it instead of letting the queue, and the picture's latency, grow.
        const PacketHeader* newHeader = size >= sizeof(PacketHeader) + sizeof(SetFramebufferReq)
                                            ? (const PacketHeader*)data : nullptr;
        if (newHeader && newHeader->op == DesktopOp::SetFramebuffer) {
            const uint32_t handle = ((const SetFramebufferReq*)((const uint8_t*)data + sizeof(PacketHeader)))->handle;
            for (auto it = queue.begin(); it != queue.end();) {
                const PacketHeader* h = (const PacketHeader*)it->bytes.data();
                if (it->bytes.size() >= sizeof(PacketHeader) + sizeof(SetFramebufferReq) && h->op == DesktopOp::SetFramebuffer &&
                    ((const SetFramebufferReq*)(it->bytes.data() + sizeof(PacketHeader)))->handle == handle) {
                    PR::IpcPerf::Record("child.dropped_queued_frame", 0);
                    it = queue.erase(it);
                } else {
                    ++it;
                }
            }
        }
        queue.push_back({std::move(packet), PerfReportEnabled() ? PerfNowNs() : 0});
        cv.notify_one();
    }
};

static std::mutex s_writeQueuesMutex;
static std::unordered_map<IpcHandle, std::shared_ptr<PipeWriteQueue>> s_writeQueues;


void Desktop::ConnectToParent(const std::string& pipeName) {
    LOG_INFO << "[Desktop] Connecting to parent pipe: " << pipeName << std::endl;
#ifdef _WIN32
    m_pipe = fl_host_pipe_open(pipeName.c_str());
#else
    // The parent passes the inherited socketpair end as "fd:N".
    m_pipe = FL_IPC_INVALID;
    if (pipeName.rfind("fd:", 0) == 0) {
        int fd = std::atoi(pipeName.c_str() + 3);
        if (fd > 2 && fcntl(fd, F_GETFD) != -1) {
            fcntl(fd, F_SETFD, FD_CLOEXEC); // don't leak into our own children
            m_pipe = fd;
        }
    }
#endif

    if (m_pipe != FL_IPC_INVALID) {
        LOG_INFO << "[Desktop] Connected to parent!" << std::endl;
        m_isRemote = true;
    } else {
        LOG_ERROR << "[Desktop] Failed to connect to parent pipe: " << pipeName << std::endl;
    }
}

void Desktop::SendPacket(IpcHandle pipe, const void* data, size_t size) {
    if (pipe == FL_IPC_INVALID) return;
    SendPacketOwned(pipe, std::vector<uint8_t>((const uint8_t*)data, (const uint8_t*)data + size));
}

void Desktop::SendPacketOwned(IpcHandle pipe, std::vector<uint8_t> packet) {
    if (pipe == FL_IPC_INVALID) return;
    std::shared_ptr<PipeWriteQueue> queue;
    {
        std::lock_guard<std::mutex> lock(s_writeQueuesMutex);
        // Periodically clean up stopped queues to avoid accumulation of dead connections
        for (auto it = s_writeQueues.begin(); it != s_writeQueues.end(); ) {
            if (!it->second->running) {
                it = s_writeQueues.erase(it);
            } else {
                ++it;
            }
        }

        auto it = s_writeQueues.find(pipe);
        if (it == s_writeQueues.end()) {
            queue = std::make_shared<PipeWriteQueue>(pipe);
            s_writeQueues[pipe] = queue;
        } else {
            queue = it->second;
        }
    }

    if (queue) {
        queue->Enqueue(std::move(packet));
    }
}

void Desktop::SendRemote(DesktopOp op, const void* req, size_t reqSize,
                         const void* tail1, size_t tail1Size,
                         const void* tail2, size_t tail2Size) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return;
    PacketHeader header = {op, (uint32_t)(reqSize + tail1Size + tail2Size)};
    std::vector<uint8_t> buffer(sizeof(header) + header.payloadSize);
    uint8_t* out = buffer.data();
    std::memcpy(out, &header, sizeof(header)); out += sizeof(header);
    std::memcpy(out, req, reqSize); out += reqSize;
    if (tail1Size) { std::memcpy(out, tail1, tail1Size); out += tail1Size; }
    if (tail2Size) { std::memcpy(out, tail2, tail2Size); }
    SendPacket(m_pipe, buffer.data(), buffer.size());
}

void Desktop::OnPipeClosed(IpcHandle pipe) {
    if (pipe == FL_IPC_INVALID) return;
    std::shared_ptr<PipeWriteQueue> queueToDelete;
    {
        std::lock_guard<std::mutex> lock(s_writeQueuesMutex);
        auto it = s_writeQueues.find(pipe);
        if (it != s_writeQueues.end()) {
            queueToDelete = it->second;
            s_writeQueues.erase(it);
        }
    }
}


// SetGameSetting packet: header + GameSettingReq.
static std::vector<uint8_t> MakeGameSettingPacket(uint32_t id, int32_t value) {
    PacketHeader header = {DesktopOp::SetGameSetting, sizeof(GameSettingReq)};
    GameSettingReq req = {id, value};
    std::vector<uint8_t> buffer(sizeof(header) + sizeof(req));
    std::memcpy(buffer.data(), &header, sizeof(header));
    std::memcpy(buffer.data() + sizeof(header), &req, sizeof(req));
    return buffer;
}

// Child: mirror one overlay setting into this process, with the same side effects
// the parent's overlay/main loop apply locally.
static void ApplyGameSetting(uint32_t id, int32_t value) {
    Host* host = GetInstance();
    if (!host) return;
    GameSettings& gs = const_cast<GameSettings&>(host->GetGameSettings());
    switch ((RuntimeSetting)id) {
        case RuntimeSetting::DeferredPresent:
            gs.deferredPresent = value != 0;
            DDraw::ReconfigureDeferredPresent();
            break;
        case RuntimeSetting::CursorVisible:          gs.forceFullscreenCursorVisible = value != 0; break;
        case RuntimeSetting::PaletteIndexShift:      gs.paletteIndexShift = value; break;
        case RuntimeSetting::FrameRateLimit:         gs.frameRateLimit = value; break;
        case RuntimeSetting::DeferredPresentFlushMs: gs.deferredPresentFlushMs = value; break;
        case RuntimeSetting::VideoMemoryMB:
            gs.videoMemoryMB = std::clamp(value, 8, 1024);
            break;
        default:
            LOG_INFO << "[Desktop] Unknown runtime setting id=" << id << std::endl;
            return;
    }
    LOG_INFO << "[Desktop] Runtime setting " << id << " = " << value << " (from parent)" << std::endl;
}

void Desktop::OnClientConnected(IpcHandle pipe) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_clients.push_back({pipe, {}});
    LOG_INFO << "[Desktop] Client connected! Total clients: " << m_clients.size() << std::endl;
    // A child launched after the user changed a setting starts with its own
    // config/CLI values; the overlay choices win, as they do in this process.
    for (const auto& [id, value] : m_settingOverrides) {
        const auto packet = MakeGameSettingPacket(id, value);
        SendPacket(pipe, packet.data(), packet.size());
    }
}

void Desktop::BroadcastGameSetting(RuntimeSetting id, int32_t value) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_settingOverrides[(uint32_t)id] = value;
    const auto packet = MakeGameSettingPacket((uint32_t)id, value);
    for (const auto& client : m_clients) SendPacket(client.pipe, packet.data(), packet.size());
}

void Desktop::OnClientDisconnected(IpcHandle pipe) {
    std::vector<uint32_t> orphaned;
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
            if (it->pipe == pipe) {
                for (const auto& pair : it->clientToHostHandle) orphaned.push_back(pair.second);
                m_clients.erase(it);
                LOG_INFO << "[Desktop] Client disconnected! Total clients: " << m_clients.size() << std::endl;
                break;
            }
        }
        // The child process is gone; its mirrored windows must not linger.
        for (uint32_t hwnd : orphaned) {
            if (GetWindow(hwnd)) CloseWindow(hwnd);
        }
    }
    OnPipeClosed(pipe);
    {
        std::lock_guard<std::mutex> lock(m_procMutex);
        for (auto& [id, req] : m_procPending) {
            if (req.pipe == pipe) req.done = true; // ok stays false
        }
        m_procCv.notify_all();
    }
}

bool Desktop::RemoteProcessRequest(IpcHandle pipe, ProcRequestKind kind, uint32_t addr,
                                   void* data, uint32_t size, uint32_t* result) {
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        bool alive = false;
        for (const auto& c : m_clients) if (c.pipe == pipe) { alive = true; break; }
        if (!alive) return false;
    }
    constexpr uint32_t kMaxChunk = 1u << 20;
    const bool isWrite = kind == ProcRequestKind::WriteMemory;
    const bool isRead = kind == ProcRequestKind::ReadMemory;
    if ((isRead || isWrite) && size > kMaxChunk) {
        // Split large transfers; the socket and packet vectors stay small.
        uint32_t done = 0;
        while (done < size) {
            uint32_t n = std::min(kMaxChunk, size - done);
            uint32_t got = 0;
            if (!RemoteProcessRequest(pipe, kind, addr + done, (uint8_t*)data + done, n, &got)) {
                if (result) *result = done;
                return false;
            }
            done += n;
        }
        if (result) *result = done;
        return true;
    }

    uint32_t id;
    {
        std::lock_guard<std::mutex> lock(m_procMutex);
        id = m_nextProcRequestId++;
        m_procPending[id].pipe = pipe;
    }
    ProcRequestHdr hdr = {id, kind, addr, size};
    const bool hasPayload = isWrite || kind == ProcRequestKind::AllocMemory;
    PacketHeader ph = {DesktopOp::ProcRequest, (uint32_t)(sizeof(hdr) + (hasPayload ? size : 0))};
    std::vector<uint8_t> buf(sizeof(ph) + ph.payloadSize);
    std::memcpy(buf.data(), &ph, sizeof(ph));
    std::memcpy(buf.data() + sizeof(ph), &hdr, sizeof(hdr));
    if (hasPayload && size) std::memcpy(buf.data() + sizeof(ph) + sizeof(hdr), data, size);
    SendPacket(pipe, buf.data(), buf.size());

    std::unique_lock<std::mutex> lock(m_procMutex);
    bool finished = m_procCv.wait_for(lock, std::chrono::seconds(5),
                                      [&] { return m_procPending[id].done; });
    PendingProcRequest r = std::move(m_procPending[id]);
    m_procPending.erase(id);
    if (!finished || !r.ok) return false;
    if ((isRead || kind == ProcRequestKind::WatchThread) && data)
        std::memcpy(data, r.data.data(), std::min<size_t>(size, r.data.size()));
    if (result) *result = r.result;
    return true;
}

bool Desktop::HasClients() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return !m_clients.empty();
}

void Desktop::CloseWindowsNotOwnedByClients() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<uint32_t> local;
    for (const auto& win : windows) {
        bool mirrored = false;
        for (const auto& client : m_clients) {
            for (const auto& pair : client.clientToHostHandle) {
                if (pair.second == win.handle) { mirrored = true; break; }
            }
            if (mirrored) break;
        }
        if (!mirrored) local.push_back(win.handle);
    }
    for (uint32_t hwnd : local) {
        if (GetWindow(hwnd)) CloseWindow(hwnd);
    }
    LOG_INFO << "[Desktop] Parent guest exited; closed " << local.size()
             << " local windows, keeping " << m_clients.size() << " child session(s)" << std::endl;
}

void Desktop::ServeClient(IpcHandle pipe) {
    OnClientConnected(pipe);
    while (true) {
        PacketHeader header;
        int state = IpcPollPacket(pipe, header);
        if (state < 0) break;
        if (state == 0) {
            IpcWaitReadable(pipe, 20);
            continue;
        }
        if (!ProcessClientMessage(pipe)) {
            // A packet was announced but could not be read in full: the child died mid-write.
            if (IpcPollPacket(pipe, header) < 0) break;
        }
    }
    OnClientDisconnected(pipe);
    IpcClose(pipe);
}


bool Desktop::ProcessClientMessage(IpcHandle pipe) {
    PacketHeader header;
    if (IpcPollPacket(pipe, header) <= 0) {
        return false;
    }

    PacketHeader realHeader;
    std::vector<uint8_t> payload;
    {
        PR::IpcPerf::Scope readTiming(header.op == DesktopOp::SetFramebuffer ? "parent.frame_socket_read" : "ipc.control_socket_read", header.payloadSize);
        if (!IpcReadPacket(pipe, realHeader, payload)) return false;
    }
    header = realHeader;

    // Process Op
    switch (realHeader.op) {
        case DesktopOp::CreateWindow: {
            if (header.payloadSize < sizeof(CreateWinReq)) break;
            CreateWinReq* req = (CreateWinReq*)payload.data();

            // Map parent handle
            uint32_t hostParent = 0;
            if (req->parentHandle != 0) {
                hostParent = MapClientHandle(pipe, req->parentHandle);
            }

            uint32_t hostHandle = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(m_mutex);
                // A client numbering from its own range keeps its handle here too.
                if (req->handle >= kProcessHandleRangeBase && !IsRemoteHwnd(req->handle) && !GetWindow(req->handle))
                    m_forcedNextHandle = req->handle;
                hostHandle = CreateVirtualWindow(
                    req->title, req->x, req->y, req->w, req->h,
                    hostParent, req->controlId, req->style, req->extStyle, req->className
                );
            }

            // Map client handle to host handle
            {
                std::lock_guard<std::recursive_mutex> lock(m_mutex);
                for (auto& client : m_clients) {
                    if (client.pipe == pipe) {
                        client.clientToHostHandle[req->handle] = hostHandle;
                        LOG_INFO << "[IPC] Map client HWND " << req->handle << " -> host HWND " << hostHandle << std::endl;
                        break;
                    }
                }
            }
            break;
        }
        case DesktopOp::DestroyWindow: {
            if (header.payloadSize < sizeof(DestroyWinReq)) break;
            DestroyWinReq* req = (DestroyWinReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                CloseWindow(hostHandle);
                std::lock_guard<std::recursive_mutex> lock(m_mutex);
                for (auto& client : m_clients) {
                    if (client.pipe == pipe) client.clientToHostHandle.erase(req->handle);
                }
            }
            break;
        }
        case DesktopOp::SetWindowTitle: {
            if (header.payloadSize < sizeof(SetTitleReq)) break;
            SetTitleReq* req = (SetTitleReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) SetWindowTitle(hostHandle, req->title);
            break;
        }
        case DesktopOp::AddDrawCmd: {
            if (header.payloadSize < sizeof(DrawCmdReq)) break;
            DrawCmdReq* req = (DrawCmdReq*)payload.data();
            if ((uint64_t)sizeof(DrawCmdReq) + req->textLen + req->bitmapLen > header.payloadSize) break;
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                const uint8_t* tail = payload.data() + sizeof(DrawCmdReq);
                DrawCmd cmd;
                cmd.type = (DrawCmd::Type)req->type;
                cmd.x = req->x; cmd.y = req->y; cmd.w = req->w; cmd.h = req->h;
                cmd.color = req->color;
                cmd.fontHeight = req->fontHeight;
                cmd.overlay = req->overlay != 0;
                cmd.text.assign((const char*)tail, req->textLen);
                cmd.bitmapWidth = req->bitmapWidth;
                cmd.bitmapHeight = req->bitmapHeight;
                cmd.bitmapData.assign(tail + req->textLen, tail + req->textLen + req->bitmapLen);
                AddDrawCmd(hostHandle, cmd, req->nonClient != 0);
            }
            break;
        }
        case DesktopOp::SetFramebuffer: {
            if (header.payloadSize < sizeof(SetFramebufferReq)) break;
            SetFramebufferReq* req = (SetFramebufferReq*)payload.data();
            PR::IpcPerf::Scope dispatchTiming("parent.frame_dispatch");
            if (req->width <= 0 || req->height <= 0 || req->width > 8192 || req->height > 8192) break;
            const size_t pixelSize = (size_t)req->width * req->height * 4;
            if (payload.size() - sizeof(SetFramebufferReq) < pixelSize) break;
            uint32_t hostHandle;
            {
                PR::IpcPerf::Scope mapTiming("parent.map_handle_lock");
                hostHandle = MapClientHandle(pipe, req->handle);
            }

            static PaceTracker receivePace("ipc.parent_received");
            receivePace.Mark();
            if (req->producedNs) PR::IpcPerf::Record("parent.produced_to_receive", PerfNowNs() - req->producedNs, pixelSize, req->frameId);

            // If no mapping exists yet (child created window before IPC setup),
            // auto-create the window on the parent side.
            if (hostHandle == 0) {
                hostHandle = CreateVirtualWindow(
                    "", 0, 0, (int)req->width, (int)req->height,
                    0, 0, 0, 0, "");
                std::lock_guard<std::recursive_mutex> lock(m_mutex);
                for (auto& client : m_clients) {
                    if (client.pipe == pipe) {
                        client.clientToHostHandle[req->handle] = hostHandle;
                        LOG_INFO << "[IPC] SetFramebuffer auto-created host HWND " << hostHandle << " for client HWND " << req->handle << std::endl;
                        break;
                    }
                }
            }
            // A session that is itself a child (a launcher between the top-level desktop
            // and the game: GOTHIC.EXE -> GothicStarter -> GothicMod) draws nothing; its
            // window mirrors go to its parent, so relay the frame there under our handle
            // for the window. Queued locally it was dropped: ProcessFramebufferQueue does
            // not run in remote sessions.
            if (hostHandle != 0 && m_isRemote) {
                static int relayLogs = 0;
                if (relayLogs++ < 4) {
                    LOG_INFO << "[IPC] Relaying child framebuffer client HWND " << req->handle << " -> HWND "
                             << hostHandle << " (" << req->width << "x" << req->height << ") to parent" << std::endl;
                }
                SetFramebuffer(hostHandle, nullptr, payload.data() + sizeof(SetFramebufferReq), req->width,
                               req->height);
                break;
            }
            if (hostHandle != 0) {
                if (DDraw::CooperativeWindow() != hostHandle) {
                    DDraw::CooperativeWindow() = hostHandle;
                    LOG_INFO << "[IPC] Setting DDraw::CooperativeWindow() to host HWND " << hostHandle << std::endl;
                }
                // Keep the received allocation: no second full-frame copy under
                // the queue lock. The renderer consumes pixels after the header.
                FramebufferUpdate update;
                update.producedNs = req->producedNs;
                update.frameId = req->frameId;
                update.windowHandle = hostHandle;
                update.width = req->width;
                update.height = req->height;
                update.pixelOffset = sizeof(SetFramebufferReq);
                update.pixels = std::move(payload);
                QueueFramebufferUpdate(std::move(update));
            }
            break;
        }
        case DesktopOp::SetFullscreen: {
            if (header.payloadSize < sizeof(SetFullscreenReq)) break;
            SetFullscreenReq* req = (SetFullscreenReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                if (req->fullscreen == 2) PromoteTopLevelFullscreen(hostHandle);
                else SetFullscreen(hostHandle, req->fullscreen != 0);
            }
            break;
        }
        case DesktopOp::InputEvent: {
            // Usually sent host -> client, but if received client -> host, ignore or handle
            break;
        }
        case DesktopOp::ForwardMessage: {
            if (header.payloadSize < sizeof(ForwardMessageReq)) break;
            ForwardMessageReq* req = (ForwardMessageReq*)payload.data();
            if (req->handle == kForwardBroadcastHandle) {
                PostBroadcastToLocalWindows(req->message, req->wParam, req->lParam);
                break;
            }
            uint32_t hostHandle = IsRemoteHwnd(req->handle)
                ? UnpackRemoteHwnd(req->handle)
                : MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                if (!ForwardMessageToClient(hostHandle, req->message, req->wParam, req->lParam)) {
                    PushMessage(hostHandle, req->message, req->wParam, req->lParam);
                }
            }
            break;
        }
        case DesktopOp::ListBoxAddString: {
            if (header.payloadSize < sizeof(ListBoxAddStringReq)) break;
            ListBoxAddStringReq* req = (ListBoxAddStringReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                VirtualWindow* win = GetWindow(hostHandle);
                if (win) {
                    win->listItems.push_back(req->text);
                    win->listItemData.push_back(0);
                    if (IsRemote()) ForwardListBoxAddString(hostHandle, req->text);
                    InvalidateWindow(hostHandle);
                }
            }
            break;
        }
        case DesktopOp::ListBoxInsertString: {
            if (header.payloadSize < sizeof(ListBoxInsertStringReq)) break;
            const auto* req = (const ListBoxInsertStringReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                VirtualWindow* win = GetWindow(hostHandle);
                if (win) {
                    const int count = (int)win->listItems.size();
                    const int index = req->index < 0 || req->index > count ? count : req->index;
                    win->listItems.insert(win->listItems.begin() + index, req->text);
                    win->listItemData.insert(win->listItemData.begin() + index, 0);
                    if (win->listSelection >= index) ++win->listSelection;
                    if (IsRemote()) ForwardListBoxInsertString(hostHandle, index, req->text);
                    InvalidateWindow(hostHandle);
                }
            }
            break;
        }
        case DesktopOp::ListBoxResetContent: {
            if (header.payloadSize < sizeof(ListBoxResetContentReq)) break;
            ListBoxResetContentReq* req = (ListBoxResetContentReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                VirtualWindow* win = GetWindow(hostHandle);
                if (win) {
                    win->listItems.clear();
                    win->listItemData.clear();
                    win->listSelection = -1;
                    win->listTopIndex = 0;
                    if (IsRemote()) ForwardListBoxResetContent(hostHandle);
                    InvalidateWindow(hostHandle);
                }
            }
            break;
        }
        case DesktopOp::ListBoxSetCurSel: {
            if (header.payloadSize < sizeof(ListBoxSetCurSelReq)) break;
            ListBoxSetCurSelReq* req = (ListBoxSetCurSelReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                VirtualWindow* win = GetWindow(hostHandle);
                if (win) {
                    int index = req->index;
                    if (index >= -1 && index < (int)win->listItems.size()) {
                        win->listSelection = index;
                        if (IsRemote()) ForwardListBoxSetCurSel(hostHandle, index);
                        InvalidateWindow(hostHandle);
                    }
                }
            }
            break;
        }
        case DesktopOp::ListViewSync: {
            if (header.payloadSize < sizeof(ListViewSyncReq)) break;
            const auto* req = (const ListViewSyncReq*)payload.data();
            if ((uint64_t)sizeof(ListViewSyncReq) + req->dataLen > header.payloadSize) break;
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle == 0) break;
            const uint8_t* p = payload.data() + sizeof(ListViewSyncReq);
            const uint8_t* end = p + req->dataLen;
            bool ok = true;
            auto get = [&](void* dst, size_t n) {
                if (!ok || (size_t)(end - p) < n) { ok = false; return; }
                std::memcpy(dst, p, n);
                p += n;
            };
            auto getStr = [&]() {
                uint16_t len = 0;
                get(&len, 2);
                if (!ok || (size_t)(end - p) < len) { ok = false; return std::string(); }
                std::string s((const char*)p, len);
                p += len;
                return s;
            };
            std::vector<ListViewColumn> columns;
            for (uint32_t i = 0; ok && i < req->columnCount; i++) {
                ListViewColumn c;
                int32_t width = 0;
                get(&width, 4);
                c.width = width;
                c.text = getStr();
                columns.push_back(std::move(c));
            }
            std::vector<ListViewItem> items;
            for (uint32_t i = 0; ok && i < req->itemCount; i++) {
                ListViewItem it;
                int32_t image = 0;
                uint16_t texts = 0;
                get(&it.state, 4);
                get(&image, 4);
                get(&texts, 2);
                it.image = image;
                for (uint16_t t = 0; ok && t < texts; t++) {
                    std::string s = getStr();
                    if (t == 0) it.text = std::move(s); else it.subItems.push_back(std::move(s));
                }
                items.push_back(std::move(it));
            }
            if (!ok) break;
            std::lock_guard<std::recursive_mutex> lock(m_mutex);
            VirtualWindow* win = GetWindow(hostHandle);
            if (!win) break;
            win->lvColumns = std::move(columns);
            win->lvItems = std::move(items);
            win->lvExStyle = req->exStyle;
            win->lvScrollRow = req->scrollRow;
            // The image lists live in the client; draw without icons at the same row size.
            win->lvImageNormal = win->lvImageSmall = win->lvImageState = 0;
            win->lvSyncedImageW = req->imageW;
            win->lvSyncedImageH = req->imageH;
            InvalidateWindow(hostHandle);
            break;
        }
        case DesktopOp::BeginPaintBatch: {
            if (header.payloadSize < sizeof(GenericHandleReq)) break;
            GenericHandleReq* req = (GenericHandleReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0) {
                const PaintBatchReq* clip = header.payloadSize >= sizeof(PaintBatchReq)
                    ? (const PaintBatchReq*)payload.data() : nullptr;
                const SDL_Rect r = clip ? SDL_Rect{clip->x, clip->y, clip->w, clip->h} : SDL_Rect{0, 0, 0, 0};
                BeginPaintBatch(hostHandle, clip && clip->clipped ? &r : nullptr);
            }
            break;
        }
        case DesktopOp::EndPaintBatch: {
            if (header.payloadSize < sizeof(GenericHandleReq)) break;
            GenericHandleReq* req = (GenericHandleReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0)
                EndPaintBatch(hostHandle);
            break;
        }
        case DesktopOp::SyncWindow: {
            if (header.payloadSize < sizeof(SyncWindowReq)) break;
            SyncWindowReq* req = (SyncWindowReq*)payload.data();
            if ((uint64_t)sizeof(SyncWindowReq) + req->titleLen > header.payloadSize) break;
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle == 0) break;
            std::string title((const char*)payload.data() + sizeof(SyncWindowReq), req->titleLen);
            std::lock_guard<std::recursive_mutex> lock(m_mutex);
            VirtualWindow* win = GetWindow(hostHandle);
            if (!win) break;
            win->rect = {req->x, req->y, req->w, req->h};
            win->style = req->style;
            win->extStyle = req->extStyle;
            win->visible = req->visible != 0;
            win->enabled = req->enabled != 0;
            win->comboBoxOpen = req->comboBoxOpen != 0;
            win->checkState = req->checkState;
            win->font = req->font;
            if (req->listSelection >= -1 && req->listSelection < (int)win->listItems.size())
                win->listSelection = req->listSelection;
            if (!win->listItems.empty())
                win->listTopIndex = std::clamp(req->listTopIndex, 0, (int)win->listItems.size() - 1);
            else
                win->listTopIndex = 0;
            if (win->title != title) SetWindowTitle(hostHandle, title);
            win->needsRepaint = true;
            needsRepaint = true;
            // Relaying for a grandchild: pass the new state up now. Its drawing is
            // forwarded at once (BlitGdiAccum) and would otherwise reach our parent
            // before the size, clipped to the old one.
            if (m_isRemote) SyncRemoteWindowState();
            break;
        }
        case DesktopOp::BlitGdiAccum: {
            if (header.payloadSize < sizeof(BlitGdiAccumReq)) break;
            BlitGdiAccumReq* req = (BlitGdiAccumReq*)payload.data();
            if (req->w <= 0 || req->h <= 0) break;
            if ((uint64_t)sizeof(BlitGdiAccumReq) + (uint64_t)req->w * req->h * 4 > header.payloadSize) break;
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0)
                BlitToGdiAccum(hostHandle, payload.data() + sizeof(BlitGdiAccumReq), req->x, req->y, req->w, req->h,
                               req->nonClient != 0);
            break;
        }
        case DesktopOp::GdiLine: {
            if (header.payloadSize < sizeof(GdiLineReq)) break;
            GdiLineReq* req = (GdiLineReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0)
                GdiDrawLineToWindow(hostHandle, req->x1, req->y1, req->x2, req->y2, req->color,
                                    req->rop2, req->skipLast != 0, req->nonClient != 0);
            break;
        }
        case DesktopOp::BringToFront: {
            if (header.payloadSize < sizeof(GenericHandleReq)) break;
            GenericHandleReq* req = (GenericHandleReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0)
                BringWindowToFront(hostHandle);
            break;
        }
        case DesktopOp::SetStaticImage: {
            if (header.payloadSize < sizeof(StaticImageReq)) break;
            StaticImageReq* req = (StaticImageReq*)payload.data();
            uint64_t pixelBytes = (req->width > 0 && req->height > 0) ? (uint64_t)req->width * req->height * 4 : 0;
            if (sizeof(StaticImageReq) + pixelBytes > header.payloadSize) break;
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle == 0) break;
            std::lock_guard<std::recursive_mutex> lock(m_mutex);
            VirtualWindow* win = GetWindow(hostHandle);
            if (!win) break;
            if (win->imageHandle >= 0xF0000000u) m_mirroredImages.erase(win->imageHandle);
            if (pixelBytes > 0) {
                uint32_t key = m_nextMirroredImageKey++;
                if (m_nextMirroredImageKey == 0) m_nextMirroredImageKey = 0xF0000000u;
                MirroredImage& img = m_mirroredImages[key];
                img.width = req->width;
                img.height = req->height;
                const uint8_t* px = payload.data() + sizeof(StaticImageReq);
                img.pixels.assign(px, px + pixelBytes);
                win->imageType = req->imageType;
                win->imageHandle = key;
            } else {
                win->imageType = 0;
                win->imageHandle = 0;
            }
            win->needsRepaint = true;
            needsRepaint = true;
            break;
        }
        case DesktopOp::SetCursorState: {
            if (header.payloadSize < sizeof(CursorStateReq)) break;
            CursorStateReq* req = (CursorStateReq*)payload.data();
            uint64_t pixelBytes = (req->width > 0 && req->height > 0) ? (uint64_t)req->width * req->height * 4 : 0;
            if (sizeof(CursorStateReq) + pixelBytes > header.payloadSize) break;
            uint32_t ddrawHost = req->ddrawHandle ? MapClientHandle(pipe, req->ddrawHandle) : 0;
            std::lock_guard<std::recursive_mutex> lock(m_mutex);
            for (auto& client : m_clients) {
                if (client.pipe != pipe) continue;
                RemoteCursor& c = client.cursor;
                c.valid = true;
                c.visible = req->visible != 0;
                c.ddrawHostHandle = ddrawHost;
                c.hotspotX = req->hotspotX;
                c.hotspotY = req->hotspotY;
                c.width = pixelBytes ? req->width : 0;
                c.height = pixelBytes ? req->height : 0;
                const uint8_t* px = payload.data() + sizeof(CursorStateReq);
                c.pixels.assign(px, px + pixelBytes);
                break;
            }
            break;
        }
        case DesktopOp::WarpCursor: {
            if (header.payloadSize < sizeof(WarpCursorReq)) break;
            const auto* req = (const WarpCursorReq*)payload.data();
            ApplyClientCursorWarp(pipe, req->handle, req->x, req->y);
            break;
        }
        case DesktopOp::ProcResponse: {
            if (header.payloadSize < sizeof(ProcResponseHdr)) break;
            const auto* resp = (const ProcResponseHdr*)payload.data();
            std::lock_guard<std::mutex> lock(m_procMutex);
            auto it = m_procPending.find(resp->id);
            if (it == m_procPending.end() || it->second.pipe != pipe) break;
            it->second.ok = resp->ok != 0;
            it->second.result = resp->result;
            it->second.data.assign(payload.begin() + sizeof(ProcResponseHdr), payload.end());
            it->second.done = true;
            m_procCv.notify_all();
            break;
        }
        case DesktopOp::RemoteThreadExited: {
            if (header.payloadSize < sizeof(RemoteThreadExitedReq)) break;
            const auto* req = (const RemoteThreadExitedReq*)payload.data();
#ifndef _WIN32
            SignalRemoteThreadExited((int)pipe, req->handle, req->exitCode);
#endif
            break;
        }
        case DesktopOp::GuestExited: {
            if (header.payloadSize < sizeof(GuestExitedReq)) break;
            const auto* req = (const GuestExitedReq*)payload.data();
            LOG_INFO << "[Desktop] Child guest exited code=" << req->exitCode << std::endl;
#ifndef _WIN32
            SignalChildGuestExited((int)pipe, req->exitCode);
#endif
            break;
        }
        case DesktopOp::OverwriteGdiRegion: {
            if (header.payloadSize < sizeof(OverwriteGdiRegionReq)) break;
            const auto* req = (const OverwriteGdiRegionReq*)payload.data();
            const uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle) OverwriteGdiRegion(hostHandle, req->x, req->y, req->w, req->h);
            break;
        }
        case DesktopOp::ClearCommands: {
            if (header.payloadSize < sizeof(GenericHandleReq)) break;
            GenericHandleReq* req = (GenericHandleReq*)payload.data();
            uint32_t hostHandle = MapClientHandle(pipe, req->handle);
            if (hostHandle != 0)
                ClearWindowCommands(hostHandle);
            break;
        }
        case DesktopOp::FindWindow: {
            if (header.payloadSize < sizeof(FindWindowReq)) break;
            FindWindowReq req;
            std::memcpy(&req, payload.data(), sizeof(req));
            req.className[sizeof(req.className) - 1] = 0;
            req.title[sizeof(req.title) - 1] = 0;

            auto mapQueryHandle = [&](uint32_t h) -> uint32_t {
                if (h == 0) return 0;
                if (IsRemoteHwnd(h)) return UnpackRemoteHwnd(h);
                return MapClientHandle(pipe, h);
            };
            uint32_t parentHost = mapQueryHandle(req.parentHandle);
            uint32_t childAfterHost = mapQueryHandle(req.childAfterHandle);
            std::string sClass = req.className;
            std::string sTitle = req.title;

            uint32_t foundHost = 0;
            uint32_t resultHandle = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(m_mutex);
                bool foundChildAfter = (childAfterHost == 0);
                for (const auto& win : windows) {
                    if (win.parentHandle != parentHost) continue;
                    if (!foundChildAfter) {
                        if (win.handle == childAfterHost) foundChildAfter = true;
                        continue;
                    }
                    if (req.hasClass && win.className != sClass) continue;
                    if (req.hasTitle && win.title != sTitle) continue;
                    foundHost = win.handle;
                    break;
                }
                if (foundHost != 0) {
                    resultHandle = kRemoteHwndTag | foundHost;
                    for (const auto& client : m_clients) {
                        if (client.pipe == pipe) {
                            for (const auto& pair : client.clientToHostHandle) {
                                if (pair.second == foundHost) {
                                    resultHandle = pair.first;
                                    break;
                                }
                            }
                            break;
                        }
                    }
                }
            }

            if (resultHandle == 0 && m_isRemote) {
                resultHandle = RemoteFindWindow(
                    parentHost ? (kRemoteHwndTag | parentHost) : 0,
                    childAfterHost ? (kRemoteHwndTag | childAfterHost) : 0,
                    req.hasClass ? &sClass : nullptr,
                    req.hasTitle ? &sTitle : nullptr);
            }

            FindWindowResp resp{req.id, resultHandle};
            PacketHeader ph{DesktopOp::FindWindowResp, sizeof(resp)};
            uint8_t buf[sizeof(ph) + sizeof(resp)];
            std::memcpy(buf, &ph, sizeof(ph));
            std::memcpy(buf + sizeof(ph), &resp, sizeof(resp));
            SendPacket(pipe, buf, sizeof(buf));
            break;
        }
    }
    return true;
}

uint32_t Desktop::MapClientHandle(IpcHandle pipe, uint32_t clientHandle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (auto& client : m_clients) {
        if (client.pipe == pipe) {
            if (client.clientToHostHandle.count(clientHandle)) {
                return client.clientToHostHandle[clientHandle];
            }
        }
    }
    return 0;
}

// Parent: a child's guest called SetCursorPos. The child only sees the mouse
// positions this desktop forwards, so its recentre has to move this desktop's
// pointer; otherwise the next forwarded WM_MOUSEMOVE reports the old absolute
// position and a GetCursorPos-delta mouse (Descent 3) reads it as huge motion.
void Desktop::ApplyClientCursorWarp(IpcHandle pipe, uint32_t clientHwnd, int clientX, int clientY) {
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        const uint32_t hostHwnd = MapClientHandle(pipe, clientHwnd);
        VirtualWindow* win = hostHwnd ? GetWindow(hostHwnd) : nullptr;
        if (win && win->parentHandle == 0) {
            const SDL_Rect r = RenderedTopLevelRect(*win);
            auto mapX = [&](int sx) { return MapScreenToWindowClient(*win, sx, mouseY, false).x; };
            auto mapY = [&](int sy) { return MapScreenToWindowClient(*win, mouseX, sy, false).y; };
            // First host coordinate in [lo, hi) that maps to >= target (the map is monotonic).
            auto lowerBound = [](int lo, int hi, int target, const auto& f) {
                while (lo < hi) {
                    const int mid = lo + (hi - lo) / 2;
                    if (f(mid) < target) lo = mid + 1; else hi = mid;
                }
                return lo;
            };
            // Host span of the guest pixel `target`, with the pointer kept at the same
            // offset inside its pixel as now: recentring every poll must not drop the
            // sub-pixel part of the motion (at 2x it lost every 1-pixel move right/down).
            auto warpAxis = [&](int target, int cur, int lo, int hi, const auto& f) {
                const int t0 = lowerBound(lo, hi, target, f);
                const int t1 = std::max(t0 + 1, lowerBound(lo, hi, target + 1, f));
                const int c0 = lowerBound(lo, hi, f(cur), f);
                return t0 + std::clamp(cur - c0, 0, t1 - t0 - 1);
            };
            const int hx = warpAxis(clientX, mouseX, r.x, r.x + r.w, mapX);
            const int hy = warpAxis(clientY, mouseY, r.y, r.y + r.h, mapY);
            LOG_DEBUG << "[Desktop] Child cursor warp hwnd=" << hostHwnd << " client=(" << clientX << ","
                      << clientY << ") host=(" << mouseX << "," << mouseY << ")->(" << hx << "," << hy << ")"
                      << std::endl;
            mouseX = hx;
            mouseY = hy;
            SyncHostCursorToDesktopPos(hx, hy);
        }
    }
    // Ack even when the window is gone: the child holds back its forwarded
    // cursor until every warp it sent is acknowledged.
    PacketHeader done = {DesktopOp::WarpCursorDone, 0};
    SendPacket(pipe, &done, sizeof(done));
}

void Desktop::RequestRemoteCursorWarp(uint32_t clientHwnd, int clientX, int clientY) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID || m_parentGone) return;
    WarpCursorReq req = {clientHwnd, clientX, clientY};
    m_pendingCursorWarps.fetch_add(1);
    SendRemote(DesktopOp::WarpCursor, &req, sizeof(req));
}

void Desktop::NotifyParentGuestExited(uint32_t exitCode) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID || m_parentGone) return;
    GuestExitedReq req = {exitCode};
    SendRemote(DesktopOp::GuestExited, &req, sizeof(req));
}

void Desktop::NotifyParentThreadExited(uint32_t handle, uint32_t exitCode) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID || m_parentGone) return;
    RemoteThreadExitedReq req = {handle, exitCode};
    SendRemote(DesktopOp::RemoteThreadExited, &req, sizeof(req));
}

// A child's broadcast reaches this guest's top-level windows; windows that
// mirror a child process belong to that process, not to this guest.
void Desktop::PostBroadcastToLocalWindows(uint32_t message, uint32_t wParam, uint32_t lParam) {
    std::vector<std::pair<uint32_t, uint32_t>> targets;
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        for (uint32_t h : GetTopLevelWindows()) {
            VirtualWindow* win = GetWindow(h);
            if (!win || win->ownerThreadId == 0) continue;
            bool clientOwned = false;
            for (auto& client : m_clients) {
                for (auto& pair : client.clientToHostHandle) {
                    if (pair.second == h) { clientOwned = true; break; }
                }
                if (clientOwned) break;
            }
            if (!clientOwned) targets.push_back({h, win->ownerThreadId});
        }
    }
    LOG_INFO << "[IPC] Child broadcast msg=0x" << std::hex << message << std::dec
             << " -> " << targets.size() << " local window(s)" << std::endl;
    for (const auto& t : targets) PushMessage(t.first, message, wParam, lParam, t.second);
}

void Desktop::UseProcessHandleRange() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_isRemote || !windows.empty()) return;
#ifdef _WIN32
    const uint32_t pid = (uint32_t)fl_host_pid();
#else
    const uint32_t pid = (uint32_t)getpid();
#endif
    nextHandle = kProcessHandleRangeBase + (pid & 0xFFFu) * 0x10000u;
}

bool Desktop::ForwardMessageToParent(uint32_t clientHwnd, uint32_t message, uint32_t wParam, uint32_t lParam) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    ForwardMessageReq req{};
    req.handle = clientHwnd;
    req.message = message;
    req.wParam = wParam;
    req.lParam = lParam;
    req.sentNs = PerfReportEnabled() ? PerfNowNs() : 0;
    SendRemote(DesktopOp::ForwardMessage, &req, sizeof(req));
    return true;
}

uint32_t Desktop::RemoteFindWindow(uint32_t parentHandle, uint32_t childAfterHandle,
                                   const std::string* cls, const std::string* title) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID || m_parentGone) return 0;

    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(m_findWindowMutex);
        id = m_nextFindWindowId++;
        m_findWindowPending[id] = PendingFindWindow{};
    }

    FindWindowReq req{};
    req.id = id;
    req.parentHandle = parentHandle;
    req.childAfterHandle = childAfterHandle;
    if (cls) {
        req.hasClass = 1;
        strncpy(req.className, cls->c_str(), sizeof(req.className) - 1);
    }
    if (title) {
        req.hasTitle = 1;
        strncpy(req.title, title->c_str(), sizeof(req.title) - 1);
    }
    SendRemote(DesktopOp::FindWindow, &req, sizeof(req));

    std::unique_lock<std::mutex> lock(m_findWindowMutex);
    m_findWindowCv.wait_for(lock, std::chrono::seconds(2),
                            [&] { return m_findWindowPending[id].done || m_parentGone; });
    uint32_t handle = m_findWindowPending[id].done ? m_findWindowPending[id].handle : 0;
    m_findWindowPending.erase(id);
    return handle;
}

bool Desktop::ForwardListBoxAddString(uint32_t clientHwnd, const std::string& text) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    ListBoxAddStringReq req;
    req.handle = clientHwnd;
    strncpy(req.text, text.c_str(), 255); req.text[255] = 0;
    SendRemote(DesktopOp::ListBoxAddString, &req, sizeof(req));
    return true;
}

bool Desktop::ForwardListBoxInsertString(uint32_t clientHwnd, int32_t index, const std::string& text) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    ListBoxInsertStringReq req{};
    req.handle = clientHwnd;
    req.index = index;
    strncpy(req.text, text.c_str(), sizeof(req.text) - 1);
    SendRemote(DesktopOp::ListBoxInsertString, &req, sizeof(req));
    return true;
}

bool Desktop::ForwardListBoxSetCurSel(uint32_t clientHwnd, int32_t index) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    ListBoxSetCurSelReq req;
    req.handle = clientHwnd;
    req.index = index;
    SendRemote(DesktopOp::ListBoxSetCurSel, &req, sizeof(req));
    return true;
}

bool Desktop::ForwardListViewState(const VirtualWindow& win) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    std::vector<uint8_t> data;
    auto put = [&](const void* p, size_t n) { data.insert(data.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
    auto putStr = [&](const std::string& s) {
        const uint16_t len = (uint16_t)std::min<size_t>(s.size(), 0xFFFF);
        put(&len, 2);
        put(s.data(), len);
    };
    for (const auto& c : win.lvColumns) {
        const int32_t width = c.width;
        put(&width, 4);
        putStr(c.text);
    }
    for (const auto& it : win.lvItems) {
        const uint32_t state = it.state;
        const int32_t image = it.image;
        const uint16_t texts = (uint16_t)(1 + std::min<size_t>(it.subItems.size(), 0xFFFE));
        put(&state, 4);
        put(&image, 4);
        put(&texts, 2);
        putStr(it.text);
        for (uint16_t i = 1; i < texts; i++) putStr(it.subItems[i - 1]);
    }
    ListViewSyncReq req{};
    req.handle = win.handle;
    req.exStyle = win.lvExStyle;
    req.scrollRow = win.lvScrollRow;
    const ListViewUI::Layout L = ListViewUI::MakeLayout(win);
    req.imageW = L.imageW;
    req.imageH = L.imageH;
    req.columnCount = (uint32_t)win.lvColumns.size();
    req.itemCount = (uint32_t)win.lvItems.size();
    req.dataLen = (uint32_t)data.size();
    SendRemote(DesktopOp::ListViewSync, &req, sizeof(req), data.data(), data.size());
    return true;
}

bool Desktop::ForwardListBoxResetContent(uint32_t clientHwnd) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return false;
    ListBoxResetContentReq req;
    req.handle = clientHwnd;
    SendRemote(DesktopOp::ListBoxResetContent, &req, sizeof(req));
    return true;
}

void Desktop::SyncRemoteWindowState() {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);

    std::unordered_map<uint32_t, RemoteWindowSnapshot> current;
    current.reserve(windows.size());
    for (const auto& win : windows) {
        RemoteWindowSnapshot snap;
        snap.rect = win.rect;
        snap.style = win.style;
        snap.extStyle = win.extStyle;
        snap.visible = win.visible;
        snap.enabled = win.enabled;
        snap.comboBoxOpen = win.comboBoxOpen;
        snap.checkState = win.checkState;
        snap.listSelection = win.listSelection;
        snap.listTopIndex = win.listTopIndex;
        snap.title = win.title;
        snap.font = win.font;
        snap.imageType = win.imageType;
        snap.imageHandle = win.imageHandle;
        const Gdi32::GdiBitmap* image =
            (win.imageType != 0 && win.imageHandle != 0) ? Gdi32::GetGdiBitmap(win.imageHandle) : nullptr;
        snap.imageBytes = image ? image->pixels.size() : 0;

        auto prev = m_remoteSnapshots.find(win.handle);
        bool changed = prev == m_remoteSnapshots.end();
        if (!changed) {
            const RemoteWindowSnapshot& p = prev->second;
            changed = p.rect.x != snap.rect.x || p.rect.y != snap.rect.y ||
                      p.rect.w != snap.rect.w || p.rect.h != snap.rect.h ||
                      p.style != snap.style || p.extStyle != snap.extStyle ||
                      p.visible != snap.visible || p.enabled != snap.enabled ||
                      p.comboBoxOpen != snap.comboBoxOpen ||
                      p.checkState != snap.checkState || p.listSelection != snap.listSelection ||
                      p.listTopIndex != snap.listTopIndex ||
                      p.title != snap.title || p.font != snap.font;
        }
        bool imageChanged = prev == m_remoteSnapshots.end()
            ? snap.imageHandle != 0
            : (prev->second.imageType != snap.imageType || prev->second.imageHandle != snap.imageHandle ||
               prev->second.imageBytes != snap.imageBytes);
        if (imageChanged) {
            StaticImageReq req = {win.handle, snap.imageType, 0, 0};
            if (image && image->width > 0 && image->height > 0 &&
                image->pixels.size() >= (size_t)image->width * image->height * 4) {
                req.width = image->width;
                req.height = image->height;
            }
            SendRemote(DesktopOp::SetStaticImage, &req, sizeof(req),
                       image ? image->pixels.data() : nullptr, (size_t)req.width * req.height * 4);
        }
        if (changed) {
            SyncWindowReq req = {};
            req.handle = win.handle;
            req.x = snap.rect.x; req.y = snap.rect.y; req.w = snap.rect.w; req.h = snap.rect.h;
            req.style = snap.style;
            req.extStyle = snap.extStyle;
            req.visible = snap.visible ? 1 : 0;
            req.enabled = snap.enabled ? 1 : 0;
            req.comboBoxOpen = snap.comboBoxOpen ? 1 : 0;
            req.checkState = snap.checkState;
            req.listSelection = snap.listSelection;
            req.listTopIndex = snap.listTopIndex;
            req.font = snap.font;
            req.titleLen = (uint32_t)snap.title.size();
            SendRemote(DesktopOp::SyncWindow, &req, sizeof(req), snap.title.data(), snap.title.size());
        }
        current.emplace(win.handle, std::move(snap));
    }
    m_remoteSnapshots = std::move(current);
    SyncRemoteCursorState();
}

// Child side: the parent draws the cursor, so it needs this process's USER32
// cursor (EarthSiege 2 runs as VSHELL.EXE under ES.EXE and sets the arrow).
void Desktop::SyncRemoteCursorState() {
    const bool visible = IsCursorVisible();
    const uint32_t handle = GetCurrentCursorHandle();
    const uint32_t ddraw = GetDirectDrawWindowHandle();
    const Gdi32::GdiBitmap* bmp = handle ? Gdi32::GetGdiBitmap(handle) : nullptr;
    // Same custom-cursor test as RenderCursor; Win16 resource cursors fall back to the arrow.
    const bool custom = bmp && bmp->bpp == 32 && !bmp->cursorResourceBytes && bmp->width > 0 && bmp->height > 0 &&
                        bmp->pixels.size() >= (size_t)bmp->width * bmp->height * 4;
    const size_t bytes = custom ? (size_t)bmp->width * bmp->height * 4 : 0;
    if (m_sentCursorState && visible == m_sentCursorVisible && handle == m_sentCursorHandle &&
        bytes == m_sentCursorBytes && ddraw == m_sentCursorDDraw) {
        return;
    }
    CursorStateReq req = {};
    req.visible = visible ? 1 : 0;
    req.ddrawHandle = ddraw;
    if (custom) {
        req.hotspotX = bmp->hotspotX;
        req.hotspotY = bmp->hotspotY;
        req.width = bmp->width;
        req.height = bmp->height;
    }
    SendRemote(DesktopOp::SetCursorState, &req, sizeof(req), custom ? bmp->pixels.data() : nullptr, bytes);
    m_sentCursorState = true;
    m_sentCursorVisible = visible;
    m_sentCursorHandle = handle;
    m_sentCursorBytes = bytes;
    m_sentCursorDDraw = ddraw;
}

const Desktop::RemoteCursor* Desktop::FindRemoteCursor(uint32_t hostHandle) const {
    if (hostHandle == 0) return nullptr;
    for (const auto& client : m_clients) {
        if (!client.cursor.valid) continue;
        for (const auto& pair : client.clientToHostHandle) {
            if (pair.second == hostHandle) return &client.cursor;
        }
    }
    return nullptr;
}

// Child: the parent's guest used ReadProcessMemory/WriteProcessMemory/SuspendThread
// on our process handle. Our guest memory is only reachable from here.
void Desktop::HandleProcRequest(const std::vector<uint8_t>& payload) {
    if (payload.size() < sizeof(ProcRequestHdr)) return;
    ProcRequestHdr req;
    std::memcpy(&req, payload.data(), sizeof(req));
    const uint8_t* wdata = payload.data() + sizeof(req);
    const size_t wlen = payload.size() - sizeof(req);

    ProcResponseHdr resp = {req.id, 0, 0};
    std::vector<uint8_t> out;
    {
        switch (req.kind) {
        case ProcRequestKind::ReadMemory: {
            out.resize(req.size);
            uint32_t done = 0;
            while (done < req.size) {
                uint32_t a = req.addr + done;
                uint32_t n = std::min<uint32_t>(req.size - done, 0x1000 - (a & 0xFFF));
                const uint8_t* src = guest::ptr(a);
                if (!src) break;
                std::memcpy(out.data() + done, src, n);
                done += n;
            }
            resp.ok = done == req.size;
            resp.result = done;
            out.resize(done);
            break;
        }
        case ProcRequestKind::WriteMemory: {
            if (wlen < req.size) break;
            uint32_t done = 0;
            while (done < req.size) {
                uint32_t a = req.addr + done;
                uint32_t n = std::min<uint32_t>(req.size - done, 0x1000 - (a & 0xFFF));
                if (!guest::ptr(a)) break;
                guest::write(a, wdata + done, n);
                done += n;
            }
            resp.ok = done == req.size;
            resp.result = done;
            break;
        }
        case ProcRequestKind::AllocMemory: {
            if (wlen < 8) break;
            uint32_t type, prot;
            std::memcpy(&type, wdata, 4);
            std::memcpy(&prot, wdata + 4, 4);
            void* p = VirtualAlloc((void*)(uintptr_t)req.addr, req.size, type, prot);
            resp.result = (uint32_t)(uintptr_t)p;
            resp.ok = p != nullptr;
            break;
        }
        case ProcRequestKind::SuspendMain:
            resp.result = m_childMainSuspendCount++;
            if (resp.result == 0) guest::set_thread_suspended(1, true);
            resp.ok = 1;
            break;
        case ProcRequestKind::ResumeMain:
            resp.result = m_childMainSuspendCount;
            if (m_childMainSuspendCount > 0 && --m_childMainSuspendCount == 0)
                guest::set_thread_suspended(1, false);
            resp.ok = 1;
            break;
        case ProcRequestKind::WatchThread: {
#ifndef _WIN32
            bool exited = false;
            uint32_t exitCode = 0;
            if (WatchThreadForParent(req.addr, exited, exitCode)) {
                resp.ok = 1;
                resp.result = exitCode;
                const uint32_t flag = exited ? 1u : 0u;
                out.assign((const uint8_t*)&flag, (const uint8_t*)&flag + 4);
            }
#endif
            break;
        }
        }
    }
    SendRemote(DesktopOp::ProcResponse, &resp, sizeof(resp), out.data(), out.size());
}

void Desktop::WaitForIPC(int timeoutMs) {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID || m_parentGone || timeoutMs <= 0) return;
    // Do not impose a fixed sleep after draining input. A newly arriving mouse
    // packet must wake the child immediately; the timeout only services state sync.
#ifdef _WIN32
    const uint32_t started = SDL_GetTicks();
    PacketHeader header;
    while (IpcPollPacket(m_pipe, header) == 0 &&
           SDL_GetTicks() - started < (uint32_t)timeoutMs) {
        fl_host_sleep_ms(1);
    }
#else
    IpcWaitReadable(m_pipe, timeoutMs);
#endif
}

void Desktop::HandleIPC() {
    if (!m_isRemote || m_pipe == FL_IPC_INVALID) return;

    while (true) {
        // Check for messages from server (Input Events)
        PacketHeader header;
        int state = IpcPollPacket(m_pipe, header);
        if (state < 0) {
            if (!m_parentGone) {
                LOG_INFO << "[Desktop] Parent desktop closed the IPC channel" << std::endl;
            }
            m_parentGone = true;
            m_findWindowCv.notify_all();
            return;
        }
        if (state == 0) break;

        std::vector<uint8_t> payload;
        if (!IpcReadPacket(m_pipe, header, payload)) {
            m_parentGone = true;
            m_findWindowCv.notify_all();
            return;
        }

        if (header.op == DesktopOp::InputEvent) {
            if (payload.size() < sizeof(InputEventReq)) continue;
            InputEventReq* req = (InputEventReq*)payload.data();
            // req->windowHandle is the client-side handle (the server maps it back).
            if (req->type == InputEventType::MouseMove) {
                // Compute delta from last known position for DInput
                static int s_lastPipeMouseX = -1;
                static int s_lastPipeMouseY = -1;
                if (s_lastPipeMouseX >= 0 && s_lastPipeMouseY >= 0) {
                    int dx = req->x - s_lastPipeMouseX;
                    int dy = req->y - s_lastPipeMouseY;
                    if (dx != 0) PushDInputEvent(true, 0x00, (uint32_t)dx);
                    if (dy != 0) PushDInputEvent(true, 0x04, (uint32_t)dy);
                }
                s_lastPipeMouseX = req->x;
                s_lastPipeMouseY = req->y;
                // Post WM_MOUSEMOVE to the target window
                uint32_t lParam = (uint32_t)((req->y << 16) | (req->x & 0xFFFF));
                PushMessage(req->windowHandle, 0x0200, 0, lParam);
            } else if (req->type == InputEventType::MouseButtonDown) {
                 PushMessage(req->windowHandle, 0x0201, req->button, 0); // WM_LBUTTONDOWN
            } else if (req->type == InputEventType::MouseButtonUp) {
                 PushMessage(req->windowHandle, 0x0202, req->button, 0); // WM_LBUTTONUP
            } else if (req->type == InputEventType::DInputMouse) {
                 PushDInputEvent(true, (uint32_t)req->button, (uint32_t)req->x);
            }
        } else if (header.op == DesktopOp::ProcRequest) {
            HandleProcRequest(payload);
        } else if (header.op == DesktopOp::WarpCursorDone) {
            if (m_pendingCursorWarps.load() > 0) m_pendingCursorWarps.fetch_sub(1);
        } else if (header.op == DesktopOp::FindWindowResp) {
            if (payload.size() < sizeof(FindWindowResp)) continue;
            FindWindowResp resp;
            std::memcpy(&resp, payload.data(), sizeof(resp));
            {
                std::lock_guard<std::mutex> lock(m_findWindowMutex);
                auto it = m_findWindowPending.find(resp.id);
                if (it != m_findWindowPending.end()) {
                    it->second.handle = resp.handle;
                    it->second.done = true;
                }
            }
            m_findWindowCv.notify_all();
        } else if (header.op == DesktopOp::SetGameSetting) {
            if (payload.size() < sizeof(GameSettingReq)) continue;
            const GameSettingReq* req = (const GameSettingReq*)payload.data();
            ApplyGameSetting(req->id, req->value);
            // Pass it on to our own children (a launcher's game can spawn helpers).
            BroadcastGameSetting((RuntimeSetting)req->id, req->value);
        } else if (header.op == DesktopOp::ForwardMessage) {
            if (payload.size() < sizeof(ForwardMessageReq)) continue;
            ForwardMessageReq* req = (ForwardMessageReq*)payload.data();
            // Parent enqueue -> child guest queue. Includes the parent writer
            // thread, the socket, and the child IPC dispatch loop.
            if (req->sentNs) {
                const bool mouseMove = req->message == 0x0200;
                const bool inputMsg = (req->message >= 0x0100 && req->message <= 0x0109) || // WM_KEY*/WM_CHAR
                                      (req->message >= 0x0200 && req->message <= 0x020E);   // WM_MOUSE*
                if (inputMsg)
                    PR::IpcPerf::Record(mouseMove ? "child.input_mousemove_forward_to_queue"
                                                  : "child.input_other_forward_to_queue",
                                        PerfNowNs() - req->sentNs); // id 0: >=33 ms emits [HITCH]
            }
            if (ForwardMessageToClient(req->handle, req->message, req->wParam, req->lParam)) {
                // Target window is mirrored from our own child (e.g. a grandchild
                // installer spawned by a child launcher): relay the message down.
                continue;
            }
            s_forwardedKeyToggles.store(req->keyToggles);
            s_haveForwardedKeyToggles.store(true);
            // This process sees no host key events either: track key state from
            // the forwarded WM_KEYDOWN/UP (and SYS variants), or TranslateMessage
            // never sees Shift and every character comes out lower case.
            if (req->message >= 0x0100 && req->message <= 0x0105 &&
                req->message != 0x0102 && req->message != 0x0103) {
                const bool keyDown = req->message == 0x0100 || req->message == 0x0104;
                const int vk = (int)(req->wParam & 0xFF);
                SetKeyState(vk, keyDown);
                if (uint32_t diOfs = VkToDInputOffset(vk)) {
                    PushDInputEvent(false, diOfs, keyDown ? 0x80u : 0u);
                }
            }
            if (req->message == 0x0111 && (req->wParam >> 16) == 0 && req->lParam != 0) {
                // A button click the parent desktop handled on our mirrored window.
                // Mirror auto-button checkState locally before BN_CLICKED so BM_GETCHECK sees it.
                if (VirtualWindow* btn = GetWindow(req->lParam)) {
                    uint32_t btnType = btn->style & 0xF;
                    if (btnType == 0x9) { // BS_AUTORADIOBUTTON
                        for (auto& sibling : windows) {
                            if (sibling.parentHandle == btn->parentHandle && sibling.handle != btn->handle &&
                                (sibling.style & 0xF) == 0x9 && sibling.checkState != 0) {
                                sibling.checkState = 0;
                            }
                        }
                        btn->checkState = 1;
                    } else if (btnType == 0x6) { // BS_AUTO3STATE
                        btn->checkState = (btn->checkState + 1) % 3;
                    } else if (btnType == 0x3) { // BS_AUTOCHECKBOX
                        btn->checkState = btn->checkState ? 0 : 1;
                    }
                }
                // Route it like a local click: a MessageBox waits on its result
                // rather than pumping WM_COMMAND, so a plain post would be lost.
                // lParam is the clicked button, already mapped to our handle by the parent.
                Desktop_SendButtonClick(req->handle, req->wParam & 0xFFFF, req->lParam);
            } else {
                // This process sees no host button events, so GetKeyState(VK_LBUTTON)
                // stayed up; Descent 3's menus poll buttons that way instead of
                // reading the click messages. Mouse messages carry MK_* flags.
                if (req->message >= 0x0200 && req->message <= 0x020D) {
                    const uint32_t mk = req->wParam;
                    SetKeyState(0x01, (mk & 0x0001) != 0); // MK_LBUTTON -> VK_LBUTTON
                    SetKeyState(0x02, (mk & 0x0002) != 0); // MK_RBUTTON -> VK_RBUTTON
                    SetKeyState(0x04, (mk & 0x0010) != 0); // MK_MBUTTON -> VK_MBUTTON
                }
                // Positions sent before the parent applied our SetCursorPos predate it.
                if (req->message >= 0x0200 && req->message <= 0x020E && // client-area mouse messages
                    !IsRemoteCursorWarpPending()) {
                    // Track the cursor for GetCursorPos: this process never sees
                    // host mouse motion, and EarthSiege 2 hit-tests its buttons
                    // with GetCursorPos + ScreenToClient.
                    int x = (int16_t)(req->lParam & 0xFFFF);
                    int y = (int16_t)(req->lParam >> 16);
                    if (ClientPointToScreen(req->handle, x, y)) {
                        s_forwardedCursorX = x;
                        s_forwardedCursorY = y;
                        s_forwardedCursorValid = true;
                    }
                }
                PushMessage(req->handle, req->message, req->wParam, req->lParam);
            }
        }
    }

    SyncRemoteWindowState();
}

bool Desktop::ForwardMessageToClient(uint32_t hostHwnd, uint32_t message, uint32_t wParam, uint32_t lParam) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (auto& client : m_clients) {
        for (auto& pair : client.clientToHostHandle) {
            if (pair.second == hostHwnd) {
                // Found client that owns this window!
                uint32_t clientHwnd = pair.first;

                // Map lParam if it is a window handle (e.g. for WM_COMMAND or WM_SETFOCUS etc)
                uint32_t clientLParam = lParam;
                if (message == 0x0111 && lParam != 0) { // WM_COMMAND
                    for (auto& p2 : client.clientToHostHandle) {
                        if (p2.second == lParam) {
                            clientLParam = p2.first;
                            break;
                        }
                    }
                } else if ((message == 0x0007 || message == 0x0008) && wParam != 0) { // WM_SETFOCUS / WM_KILLFOCUS
                    // wParam is HWND
                    for (auto& p2 : client.clientToHostHandle) {
                        if (p2.second == wParam) {
                            wParam = p2.first;
                            break;
                        }
                    }
                }

                auto send = [&](uint32_t msg, uint32_t wp, uint32_t lp) {
                    PacketHeader header;
                    header.op = DesktopOp::ForwardMessage;
                    header.payloadSize = sizeof(ForwardMessageReq);

                    ForwardMessageReq req{};
                    req.handle = clientHwnd;
                    req.message = msg;
                    req.wParam = wp;
                    req.lParam = lp;
                    req.sentNs = PerfReportEnabled() ? PerfNowNs() : 0;
                    req.keyToggles = CurrentKeyToggles();

                    uint8_t buffer[sizeof(header) + sizeof(req)];
                    std::memcpy(buffer, &header, sizeof(header));
                    std::memcpy(buffer + sizeof(header), &req, sizeof(req));
                    SendPacket(client.pipe, buffer, sizeof(buffer));
                };

                // The list box scrolls here, in the drawing process; the
                // client hit-tests clicks against its own copy, so hand it
                // the top row first (LB_SETTOPINDEX) or a click after
                // scrolling picks the row that was there before.
                if (message == 0x0201 || message == 0x0202 || message == 0x0203) {
                    if (const VirtualWindow* win = GetWindow(hostHwnd)) {
                        const std::string& cls = win->className;
                        if (cls == "ListBox" || cls == "LISTBOX" || cls == "listbox" ||
                            cls == "atom:32771" ||
                            cls == "ComboBox" || cls == "COMBOBOX" || cls == "atom:32773")
                            send(0x0197, (uint32_t)win->listTopIndex, 0);
                        // Same for a list view scrolled here by the wheel: LVM_SCROLL
                        // to the top, then down to this copy's first row.
                        if (cls == "SysListView32") {
                            const ListViewUI::Layout L = ListViewUI::MakeLayout(*win);
                            send(0x1014, 0, (uint32_t)(int32_t)-0x40000000);
                            if (L.firstRow > 0) send(0x1014, 0, (uint32_t)(L.firstRow * L.rowH));
                        }
                    }
                }
                send(message, wParam, clientLParam);
                return true;
            }
        }
    }
    return false;
}

void Desktop::ForwardDInputMouseToClient(uint32_t hostHwnd, uint32_t ofs, uint32_t data) {
    if (hostHwnd == 0) return;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (auto& client : m_clients) {
        for (auto& pair : client.clientToHostHandle) {
            if (pair.second == hostHwnd) {
                PacketHeader header{DesktopOp::InputEvent, sizeof(InputEventReq)};
                InputEventReq req{};
                req.type = InputEventType::DInputMouse;
                req.windowHandle = pair.first;
                req.x = (int)data;
                req.button = (int)ofs;
                uint8_t buffer[sizeof(header) + sizeof(req)];
                std::memcpy(buffer, &header, sizeof(header));
                std::memcpy(buffer + sizeof(header), &req, sizeof(req));
                SendPacket(client.pipe, buffer, sizeof(buffer));
                return;
            }
        }
    }
}
} // namespace User32
