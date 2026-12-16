#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "base/result.hpp"
#include "os/socket.hpp"
#include "os/system_proxy.hpp"

namespace rdm {

class ProxyTunnel {
public:
    using Callback = std::function<void(Result<void>)>;

    static void EstablishHttpConnect(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                                     std::uint16_t target_port, std::string username,
                                     std::string password, Callback cb);

    static void EstablishSocks5(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                                std::uint16_t target_port, std::string username,
                                std::string password, Callback cb);
};

} // namespace rdm
