// The host's router over UPnP (miniupnpc), for portmap.hpp. Blocking: call it on a thread of its own.
//
// The environment variable KYUBU_UPNP_URL, when it holds an http://127.0.0.1 address of a router description, takes the
// place of the search: for tests with a made-up router on this PC.
#pragma once

#include <winsock2.h>   // before windows.h
#include <windows.h>

#include <cstdlib>
#include <string>

#include "miniupnpc.h"
#include "portmap.hpp"
#include "upnpcommands.h"

namespace serverx {

inline std::string test_router_url() {
    char buf[256] = {};
    const DWORD n = GetEnvironmentVariableA("KYUBU_UPNP_URL", buf, sizeof buf);
    if (!n || n >= sizeof buf) return "";
    const std::string url(buf, n);
    return url.rfind("http://127.0.0.1:", 0) == 0 ? url : "";
}

class Upnp : public Gateway {
public:
    explicit Upnp(std::string url = test_router_url()) : url_(std::move(url)) {
        WSADATA wsa;
        started_ = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }
    ~Upnp() override {
        forget();
        if (started_) WSACleanup();
    }
    Upnp(const Upnp&) = delete;
    Upnp& operator=(const Upnp&) = delete;

    // Searches anew each time: a router that restarted may answer elsewhere.
    bool find(std::string* lan_ip) override {
        forget();
        char lan[64] = {}, wan[64] = {};
        if (!url_.empty()) {
            found_ = UPNP_GetIGDFromUrl(url_.c_str(), &urls_, &data_, lan, sizeof lan) == 1;
        } else {
            int error = 0;
            if (UPNPDev* list = upnpDiscover(2000, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error)) {
                const int got = UPNP_GetValidIGD(list, &urls_, &data_, lan, sizeof lan, wan, sizeof wan);
                freeUPNPDevlist(list);
                // connected, or connected with a private outside address (another NAT above it)
                found_ = got == UPNP_CONNECTED_IGD || got == UPNP_PRIVATEIP_IGD;
                if (got != UPNP_NO_IGD && !found_) FreeUPNPUrls(&urls_);
            }
        }
        if (found_) *lan_ip = lan;
        return found_;
    }

    std::string outside() override {
        char ip[64] = {};
        if (!found_ || UPNP_GetExternalIPAddress(urls_.controlURL, service(), ip) != UPNPCOMMAND_SUCCESS) return "";
        return ip;
    }

    PortEntry entry(int port) override {
        PortEntry out;
        if (!found_) return out;
        char client[64] = {}, in_port[8] = {}, name[128] = {}, enabled[8] = {}, lease[16] = {};
        const std::string p = std::to_string(port);
        const int r = UPNP_GetSpecificPortMappingEntryExt(urls_.controlURL, service(), p.c_str(), "TCP", nullptr, client,
                                                          in_port, name, sizeof name, enabled, lease);
        if (r == UPNPCOMMAND_SUCCESS) out = {PortEntry::There, client, name};
        else if (r == 714 || r == 713) out.state = PortEntry::None;   // no such entry
        return out;
    }

    int add(int port, const std::string& lan_ip, const char* name, int lease_s) override {
        if (!found_) return -1;
        const std::string p = std::to_string(port), lease = std::to_string(lease_s);
        return UPNP_AddPortMapping(urls_.controlURL, service(), p.c_str(), p.c_str(), lan_ip.c_str(), name, "TCP", nullptr,
                                   lease.c_str());
    }

    bool remove(int port) override {
        const std::string p = std::to_string(port);
        return found_ && UPNP_DeletePortMapping(urls_.controlURL, service(), p.c_str(), "TCP", nullptr) == UPNPCOMMAND_SUCCESS;
    }

private:
    const char* service() const { return data_.first.servicetype; }
    void forget() {
        if (found_) FreeUPNPUrls(&urls_);
        found_ = false;
        urls_ = {};
        data_ = {};
    }

    const std::string url_;
    UPNPUrls urls_{};
    IGDdatas data_{};
    bool found_ = false, started_ = false;
};

}  // namespace serverx
