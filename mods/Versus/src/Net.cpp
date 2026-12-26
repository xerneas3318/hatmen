#include "Net.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#include "Logging.h"

namespace versus {

namespace {

void PutU32(std::vector<uint8_t>& p_Out, uint32_t p_Value) {
    for (int i = 0; i < 4; ++i) p_Out.push_back(static_cast<uint8_t>(p_Value >> (8 * i)));
}

// Bounds-checked reading of match messages.
struct Reader {
    const uint8_t* p;
    size_t n;
    bool ok = true;

    uint8_t U8() {
        if (n < 1) { ok = false; return 0; }
        --n;
        return *p++;
    }
    uint32_t U32() {
        uint32_t v = 0;
        if (n < 4) { ok = false; return 0; }
        std::memcpy(&v, p, 4);
        p += 4;
        n -= 4;
        return v;
    }
    std::string Str() {
        const size_t l = U8();
        if (!ok || n < l) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p), l);
        p += l;
        n -= l;
        return s;
    }
};

#ifdef __APPLE__
// select() can't handle descriptors above 1023, and the game has many files open. Like it: > 0 ready, 0 time is up.
int WaitFor(SOCKET p_Socket, bool p_Write, int p_Milliseconds) {
    pollfd p { p_Socket, static_cast<short>(p_Write ? POLLOUT : POLLIN), 0 };
    const int n = poll(&p, 1, p_Milliseconds);
    return n < 0 && errno == EINTR ? 0 : n;
}
#endif

// connect() with a time limit that also gives up when the client is being stopped.
bool ConnectWithin(SOCKET p_Socket, const sockaddr* p_Addr, int p_Len, const std::atomic<bool>& p_Running) {
    u_long s_NonBlocking = 1, s_Blocking = 0;
    ioctlsocket(p_Socket, FIONBIO, &s_NonBlocking);
    bool s_Ok = connect(p_Socket, p_Addr, p_Len) == 0;
    if (!s_Ok && WSAGetLastError() == WSAEWOULDBLOCK) {
        for (int i = 0; i < 50 && p_Running; ++i) {
#ifdef __APPLE__
            if (WaitFor(p_Socket, true, 100) > 0) {
                int s_Error = 0;
                socklen_t s_Size = sizeof(s_Error);
                s_Ok = getsockopt(p_Socket, SOL_SOCKET, SO_ERROR, &s_Error, &s_Size) == 0 && s_Error == 0;
                break;
            }
#else
            fd_set s_Write, s_Error;
            FD_ZERO(&s_Write);
            FD_ZERO(&s_Error);
            FD_SET(p_Socket, &s_Write);
            FD_SET(p_Socket, &s_Error);
            timeval s_Wait { 0, 100000 };
            if (select(0, nullptr, &s_Write, &s_Error, &s_Wait) > 0) {
                s_Ok = FD_ISSET(p_Socket, &s_Write) && !FD_ISSET(p_Socket, &s_Error);
                break;
            }
#endif
        }
    }
    ioctlsocket(p_Socket, FIONBIO, &s_Blocking);
    return s_Ok;
}

uint32_t GetU32(const uint8_t* p_Data) {
    uint32_t s_Value;
    std::memcpy(&s_Value, p_Data, 4);
    return s_Value;
}

bool SendAll(SOCKET p_Socket, const uint8_t* p_Data, size_t p_Len) {
    while (p_Len > 0) {
        const int s_Sent = send(p_Socket, reinterpret_cast<const char*>(p_Data), static_cast<int>(p_Len), 0);
        if (s_Sent <= 0) return false;
        p_Data += s_Sent;
        p_Len -= static_cast<size_t>(s_Sent);
    }
    return true;
}

} // namespace

NetClient::~NetClient() { Stop(); }

void NetClient::Start(const std::string& p_Host, uint16_t p_Port, const std::string& p_Name) {
    Stop();
    m_Host = p_Host;
    m_Port = p_Port;
    m_Name = p_Name;
    m_Failures = 0;
    {
        std::scoped_lock s_Lock(m_Mutex);
        m_Incoming.clear();
    }
    m_Running = true;
    m_Thread = std::thread(&NetClient::Run, this);
}

void NetClient::Stop() {
    m_Running = false;
    if (m_Thread.joinable()) m_Thread.join();
    m_Connected = false;
}

void NetClient::Queue(MsgType p_Type, const void* p_Payload, size_t p_Size, bool p_Droppable) {
    std::vector<uint8_t> s_Frame;
    s_Frame.reserve(p_Size + 3);
    const uint16_t s_Len = static_cast<uint16_t>(p_Size + 1);
    s_Frame.push_back(static_cast<uint8_t>(s_Len));
    s_Frame.push_back(static_cast<uint8_t>(s_Len >> 8));
    s_Frame.push_back(static_cast<uint8_t>(p_Type));
    const auto* s_Bytes = static_cast<const uint8_t*>(p_Payload);
    s_Frame.insert(s_Frame.end(), s_Bytes, s_Bytes + p_Size);

    std::scoped_lock s_Lock(m_Mutex);
    if (!m_Connected && p_Droppable) return;
    // State updates are droppable: never let them pile up behind a slow link.
    if (p_Droppable && m_Outgoing.size() > 32) return;
    m_Outgoing.push_back(std::move(s_Frame));
}

void NetClient::SendState(const PlayerState& p_State, const pose::WirePose* p_Pose, const ItemId& p_Item) {
    uint8_t b[sizeof(PlayerState) + sizeof(pose::WirePose) + sizeof(ItemId)];
    size_t n = sizeof(p_State);
    std::memcpy(b, &p_State, n);
    if (p_Pose) {
        std::memcpy(b + n, p_Pose, sizeof(*p_Pose));
        n += sizeof(*p_Pose);
        std::memcpy(b + n, p_Item.data(), sizeof(p_Item));
        n += sizeof(p_Item);
    }
    Queue(MsgType::State, b, n, true);
}

void NetClient::SendNpcs(const std::vector<uint8_t>& p_Data) { Queue(MsgType::Npcs, p_Data.data(), p_Data.size(), true); }

void NetClient::SendBodies(const std::vector<uint8_t>& p_Data) { Queue(MsgType::Bodies, p_Data.data(), p_Data.size(), true); }

void NetClient::SendNpcDown(const NpcDown& p_Down) { Queue(MsgType::NpcDown, &p_Down, sizeof(p_Down), false); }

void NetClient::SendKill(uint32_t p_Victim) { Queue(MsgType::Kill, &p_Victim, 4, false); }

void NetClient::SendHeld(const HeldFrame& p_Frame) { Queue(MsgType::Held, &p_Frame, sizeof(p_Frame), true); }

static std::vector<uint8_t> Text(const std::string& p_Text) {
    std::vector<uint8_t> b { static_cast<uint8_t>(std::min<size_t>(p_Text.size(), 64)) };
    b.insert(b.end(), p_Text.begin(), p_Text.begin() + b[0]);
    return b;
}

void NetClient::SendCreate(const std::string& p_Map) { const auto b = Text(p_Map); Queue(MsgType::Create, b.data(), b.size(), false); }
void NetClient::SendJoin(uint32_t p_Room) { Queue(MsgType::Join, &p_Room, 4, false); }
void NetClient::SendLeave() { Queue(MsgType::Leave, nullptr, 0, false); }
void NetClient::SendSetMap(const std::string& p_Map) { const auto b = Text(p_Map); Queue(MsgType::SetMap, b.data(), b.size(), false); }
void NetClient::SendStart() { Queue(MsgType::Start, nullptr, 0, false); }

void NetClient::SendReady() { Queue(MsgType::Ready, nullptr, 0, false); }

std::vector<InMsg> NetClient::Poll() {
    std::scoped_lock s_Lock(m_Mutex);
    std::vector<InMsg> s_Out;
    s_Out.swap(m_Incoming);
    return s_Out;
}

bool NetClient::ParseFrame(const uint8_t* p_Body, size_t p_Len) {
    if (p_Len < 1) return false;
    InMsg s_Msg { static_cast<MsgType>(p_Body[0]) };
    const uint8_t* b = p_Body + 1;
    const size_t n = p_Len - 1;

    auto s_Name = [&](size_t p_At) -> bool {
        if (n < p_At + 1 || n < p_At + 1 + b[p_At]) return false;
        s_Msg.name.assign(reinterpret_cast<const char*>(b + p_At + 1), b[p_At]);
        return true;
    };

    switch (s_Msg.type) {
        case MsgType::Welcome:
        case MsgType::Died:
        case MsgType::PeerLeft:
            if (n < 4) return false;
            s_Msg.a = GetU32(b);
            break;
        case MsgType::PeerState:
            if (n < 4 + sizeof(PlayerState)) return false;
            s_Msg.a = GetU32(b);
            std::memcpy(&s_Msg.state, b + 4, sizeof(PlayerState));
            if (n >= 4 + sizeof(StateFrame)) {
                std::memcpy(&s_Msg.pose, b + 4 + sizeof(PlayerState), sizeof(pose::WirePose));
                if (n >= 4 + sizeof(PlayerState) + sizeof(pose::WirePose) + sizeof(ItemId))
                    std::memcpy(s_Msg.item.data(), b + 4 + sizeof(PlayerState) + sizeof(pose::WirePose), sizeof(ItemId));
                s_Msg.hasPose = true;
            }
            break;
        case MsgType::PeerHeld:
            if (n < sizeof(HeldFrame)) return false;
            s_Msg.a = GetU32(b);
            s_Msg.data.assign(b, b + n);
            break;
        case MsgType::Rooms: {
            Reader r { b, n };
            for (int i = r.U8(); i > 0 && r.ok; --i) {
                RoomInfo x;
                x.id = r.U32();
                x.host = r.Str();
                x.map = r.Str();
                x.players = r.U8();
                x.max = r.U8();
                x.playing = r.U8() != 0;
                s_Msg.rooms.push_back(std::move(x));
            }
            if (!r.ok) return false;
            break;
        }
        case MsgType::Room: {
            if (n == 0) break; // left the match
            Reader r { b, n };
            s_Msg.room.id = r.U32();
            s_Msg.room.host = r.U32();
            s_Msg.room.map = r.Str();
            s_Msg.room.playing = r.U8() != 0;
            for (int i = r.U8(); i > 0 && r.ok; --i) {
                RoomState::Player x;
                x.id = r.U32();
                x.name = r.Str();
                x.inLevel = r.U8() != 0;
                s_Msg.room.players.push_back(std::move(x));
            }
            if (!r.ok) return false;
            break;
        }
        case MsgType::Load: {
            Reader r { b, n };
            s_Msg.name = r.Str();
            if (!r.ok) return false;
            s_Msg.a = r.U32(); // seed; 0 from servers before 1.1
            s_Msg.b = r.U8(); // slot
            break;
        }
        case MsgType::Go:
            if (n < 1) return false;
            s_Msg.a = b[0];
            break;
        case MsgType::PeerNpcs:
        case MsgType::PeerNpcDown:
        case MsgType::PeerBodies:
            if (n < 4) return false;
            s_Msg.a = GetU32(b);
            s_Msg.data.assign(b + 4, b + n);
            break;
        case MsgType::MatchOver:
            if (n < 8) return false;
            s_Msg.a = GetU32(b);
            s_Msg.b = GetU32(b + 4);
            break;
        case MsgType::PeerJoined:
            if (n < 4 || !s_Name(4)) return false;
            s_Msg.a = GetU32(b);
            break;
        default:
            return true; // ignore unknown/unexpected types
    }

    std::scoped_lock s_Lock(m_Mutex);
    m_Incoming.push_back(std::move(s_Msg));
    return true;
}

void NetClient::Run() {
    WSADATA s_WsaData;
    if (WSAStartup(MAKEWORD(2, 2), &s_WsaData) != 0) {
        Logger::Error("[Versus] WSAStartup failed");
        return;
    }

    while (m_Running) {
        addrinfo s_Hints {};
        s_Hints.ai_family = AF_INET;
        s_Hints.ai_socktype = SOCK_STREAM;
        s_Hints.ai_protocol = IPPROTO_TCP;
        addrinfo* s_Result = nullptr;
        const std::string s_Port = std::to_string(m_Port);

        SOCKET s_Socket = INVALID_SOCKET;
        if (getaddrinfo(m_Host.c_str(), s_Port.c_str(), &s_Hints, &s_Result) == 0 && s_Result) {
            s_Socket = socket(s_Result->ai_family, s_Result->ai_socktype, s_Result->ai_protocol);
            if (s_Socket != INVALID_SOCKET &&
                !ConnectWithin(s_Socket, s_Result->ai_addr, static_cast<int>(s_Result->ai_addrlen), m_Running)) {
                closesocket(s_Socket);
                s_Socket = INVALID_SOCKET;
            }
            freeaddrinfo(s_Result);
        }

        if (s_Socket == INVALID_SOCKET) {
            ++m_Failures;
            for (int i = 0; i < 20 && m_Running; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        BOOL s_NoDelay = TRUE;
#ifdef __APPLE__
        const int s_NoSignal = 1; // a lost connection is an error, not a reason to end the game
        setsockopt(s_Socket, SOL_SOCKET, SO_NOSIGPIPE, &s_NoSignal, sizeof(s_NoSignal));
#endif
        setsockopt(s_Socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&s_NoDelay), sizeof(s_NoDelay));
        Logger::Info("[Versus] Connected to {}:{}", m_Host, m_Port);

        {
            std::scoped_lock s_Lock(m_Mutex);
            m_Outgoing.clear();
            m_Incoming.push_back(InMsg { MsgType::Connected });
        }
        m_Connected = true;
        m_Failures = 0;

        // HELLO
        {
            std::vector<uint8_t> s_Hello;
            s_Hello.push_back(static_cast<uint8_t>(kProtocolVersion));
            s_Hello.push_back(static_cast<uint8_t>(kProtocolVersion >> 8));
            const std::string s_Name = m_Name.substr(0, 64);
            s_Hello.push_back(static_cast<uint8_t>(s_Name.size()));
            s_Hello.insert(s_Hello.end(), s_Name.begin(), s_Name.end());
            Queue(MsgType::Hello, s_Hello.data(), s_Hello.size(), false);
        }

        std::vector<uint8_t> s_RecvBuf;
        bool s_Ok = true;

        while (m_Running && s_Ok) {
            // Flush outgoing.
            std::deque<std::vector<uint8_t>> s_ToSend;
            {
                std::scoped_lock s_Lock(m_Mutex);
                s_ToSend.swap(m_Outgoing);
            }
            for (auto& s_Frame : s_ToSend) {
                if (!SendAll(s_Socket, s_Frame.data(), s_Frame.size())) {
                    s_Ok = false;
                    break;
                }
            }
            if (!s_Ok) break;

            // Wait up to 10ms for incoming data.
#ifdef __APPLE__
            const int s_Ready = WaitFor(s_Socket, false, 10);
#else
            fd_set s_ReadSet;
            FD_ZERO(&s_ReadSet);
            FD_SET(s_Socket, &s_ReadSet);
            timeval s_Timeout { 0, 10000 };
            const int s_Ready = select(0, &s_ReadSet, nullptr, nullptr, &s_Timeout);
#endif
            if (s_Ready < 0) break;
            if (s_Ready == 0) continue;

            char s_Chunk[65536];
            const int s_Got = recv(s_Socket, s_Chunk, sizeof(s_Chunk), 0);
            if (s_Got <= 0) break;
            s_RecvBuf.insert(s_RecvBuf.end(), s_Chunk, s_Chunk + s_Got);

            size_t s_Offset = 0;
            while (s_RecvBuf.size() - s_Offset >= 2) {
                const uint16_t s_Len = static_cast<uint16_t>(s_RecvBuf[s_Offset] | (s_RecvBuf[s_Offset + 1] << 8));
                if (s_Len == 0 || s_Len > 60000) {
                    s_Ok = false;
                    break;
                }
                if (s_RecvBuf.size() - s_Offset < 2u + s_Len) break;
                ParseFrame(s_RecvBuf.data() + s_Offset + 2, s_Len);
                s_Offset += 2u + s_Len;
            }
            s_RecvBuf.erase(s_RecvBuf.begin(), s_RecvBuf.begin() + static_cast<ptrdiff_t>(s_Offset));
        }

        closesocket(s_Socket);
        m_Connected = false;
        ++m_Failures; // a server that hangs up at once usually runs another version
        {
            std::scoped_lock s_Lock(m_Mutex);
            m_Outgoing.clear();
            m_Incoming.push_back(InMsg { MsgType::Disconnected });
        }
        Logger::Warn("[Versus] Disconnected from {}:{}", m_Host, m_Port);
        for (int i = 0; i < 20 && m_Running; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    WSACleanup();
}

} // namespace versus
