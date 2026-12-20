#include <winsock2.h>
#include <windows.h>

#include "server_info.h"

#include <cstring>
#include <mutex>

namespace kyubu {

namespace {
std::mutex g_mu;   // g_info and g_gaps: the accept thread, and the mod's threads
std::string g_info;
InfoGaps g_gaps;

// Waits until `s` has something to read (or has closed), no later than `end`.
bool readable(SOCKET s, uint64_t end) {
    const uint64_t now = GetTickCount64();
    if (now >= end) return false;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    const uint64_t left = end - now;
    timeval t{(long)(left / 1000), (long)(left % 1000) * 1000};
    return ::select(0, &set, nullptr, nullptr, &t) > 0;
}
}  // namespace

void server_info_set(std::string_view info) {
    std::lock_guard<std::mutex> g(g_mu);
    g_info.assign(info.substr(0, kInfoBytes));
}

std::string server_info_get() {
    std::lock_guard<std::mutex> g(g_mu);
    return g_info;
}

std::string server_info_reply(std::string_view info) {
    if (info.size() > kInfoBytes) info = info.substr(0, kInfoBytes);
    const uint32_t head[2] = {kInfoQuery, (uint32_t)info.size()};
    std::string out((const char*)head, sizeof head);
    out.append(info);
    return out;
}

bool InfoGaps::allow(uint32_t addr, uint64_t now_ms) {
    size_t oldest = 0;
    for (size_t i = 0; i < used_; ++i) {
        if (seen_[i].addr == addr) {
            if (now_ms - seen_[i].at < kInfoGapMs) return false;
            seen_[i].at = now_ms;
            return true;
        }
        if (seen_[i].at < seen_[oldest].at) oldest = i;
    }
    const size_t at = used_ < kAddresses ? used_++ : oldest;
    seen_[at] = {addr, now_ms};
    return true;
}

bool server_info_took(uintptr_t sock) {
    const SOCKET s = (SOCKET)sock;
    // a client that says nothing is the game's to wait for, as it always was (the guard's hello time)
    if (!readable(s, GetTickCount64() + kInfoWaitMs)) return false;
    uint32_t first = 0;
    const int r = ::recv(s, (char*)&first, sizeof first, MSG_PEEK);
    if (r == 0) return true;   // closed before a byte: a check that the port answers
    if (r != (int)sizeof first || first != kInfoQuery) return false;

    // the whole question is read, so that the close that follows the answer is not a reset
    char question[8];
    int got = 0;
    const uint64_t end = GetTickCount64() + kInfoWaitMs;
    while (got < (int)sizeof question) {
        if (!readable(s, end)) return true;
        const int n = ::recv(s, question + got, (int)sizeof question - got, 0);
        if (n <= 0) return true;
        got += n;
    }
    sockaddr_in peer{};
    int len = sizeof peer;
    const uint32_t addr = ::getpeername(s, (sockaddr*)&peer, &len) == 0 && peer.sin_family == AF_INET ? peer.sin_addr.s_addr : 0;
    std::string reply;
    {
        std::lock_guard<std::mutex> g(g_mu);
        if ((addr & 0xFF) != 127 && !g_gaps.allow(addr, GetTickCount64())) return true;
        reply = server_info_reply(g_info);
    }
    ::send(s, reply.data(), (int)reply.size(), 0);
    ::shutdown(s, SD_SEND);
    return true;
}

void server_info_reset_for_test() {
    std::lock_guard<std::mutex> g(g_mu);
    g_info.clear();
    g_gaps = InfoGaps();
}

}  // namespace kyubu
