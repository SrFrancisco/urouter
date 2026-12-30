#pragma once

#include <assert.h>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <list>
#include <string>

#include "message.h"
// #include <linux/ip.h>
#include <sys/socket.h>
#include <sys/types.h>

#include <memory>
#include <new>
// #include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/ethernet.h> /* the L2 protocols */
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/ip.h>  // see: https://stackoverflow.com/questions/42840636/difference-between-struct-ip-and-struct-iphdr
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>

// based on the code in
// https://ventspace.wordpress.com/2022/04/11/quick-snippet-c-type-trait-templates-for-lambda-details/
template <typename T>
struct first_arg {
  using type = std::tuple_element_t<0, T>;
};
template <>
struct first_arg<std::tuple<>> {
  using type = void;
};
template <typename T>
struct fun_type {
  using type = void;
};

template <typename Ret, typename Class, typename... Args>
struct fun_type<Ret (Class::*)(Args...) const> {
  using arg_types = std::tuple<Args...>;
  using first_arg = typename first_arg<arg_types>::type;
};
template <typename F>
using function_info = fun_type<decltype(&F::operator())>;

template <typename T>
std::true_type IsL2TImpl(const L2Message<T>*);
std::false_type IsL2TImpl(const void*);
template <typename T>
using IsL2T = decltype(IsL2TImpl(std::declval<std::remove_cvref_t<T>*>()));

static constexpr unsigned long MAX_BUFFER = 1 << 13;

enum ETH_OP_TYPE : uint16_t {
  IPv4 = 0x0800,
  ARP = 0x0806,
};

struct MAC_addr {
  std::array<uint8_t, 6> addr = {};

  MAC_addr() = default;

  static MAC_addr bcast() {
    MAC_addr addr;
    addr.addr.fill(std::numeric_limits<uint8_t>::max());
    return addr;
  };

  bool isBcast() {
    return std::all_of(addr.begin(), addr.end(), [](uint8_t u) {
      return u == std::numeric_limits<uint8_t>::max();
    });
  }

  static inline MAC_addr from_c_struct(uint8_t data[6]) {
    MAC_addr mac;
    memcpy(mac.addr.data(), data, 6);  // TODO: is this a safe operation?

    return mac;
  }

  std::string toString() const {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(2) << (int)addr[0] << ":"
        << std::setw(2) << (int)addr[1] << ":" << std::setw(2) << (int)addr[2]
        << ":" << std::setw(2) << (int)addr[3] << ":" << std::setw(2)
        << (int)addr[4] << ":" << std::setw(2) << (int)addr[5];
    return oss.str();
  }
};

bool inline operator==(const MAC_addr& lhs, const MAC_addr& rhs) {
  return lhs.addr == rhs.addr;
}

template <>
struct std::hash<MAC_addr> {
  std::size_t operator()(MAC_addr const& s) const noexcept {
    uint64_t value = 0;
    std::memcpy(&value, s.addr.data(), 6);
    return std::hash<uint64_t>{}(value);
  }
};

size_t generate_ether_header(char* buffer, size_t buf_size, uint16_t protocol,
                             MAC_addr& src, MAC_addr& dest);

struct PacketSocket {
  struct sockaddr_ll socket_addr;
  int socketfd;
  MAC_addr mac;
  std::string iface_mame;

  PacketSocket(std::string network_iface);
  PacketSocket(const PacketSocket&) = delete;
  PacketSocket& operator=(const PacketSocket&) = delete;

  ~PacketSocket();

  void blockingRecv(void* buf, size_t buf_size);
  ssize_t recv(void* buf, size_t buf_size);

  /**
   * WARN! This function will not verify the structure of the payload. Make
   *       sure it is a correct L2 payload with Ethernet Header + all above
   */
  void blockingSend(void* buf, size_t buf_size);

 private:
  inline void _cleanup() noexcept {
    if (socketfd >= 0) {
      close(socketfd);
      socketfd = -1;
    }
  }
};

class SocketManager {
 private:
  std::unordered_map<std::string, PacketSocket> _sockets{};
  std::unordered_map<std::string, MAC_addr> _macs{};
  std::unordered_map<std::string, uint32_t> _ips;

  // buffers
  class buffer {
    friend class SocketManager;

   public:
    buffer() = default;
    buffer(const buffer&) = delete;
    buffer& operator=(const buffer&) = delete;

    buffer(buffer&& other) {
      std::swap(_buffer, other._buffer);
      std::swap(_mgr, other._mgr);
    }

    ~buffer() {
      if (_mgr != nullptr) {
        _mgr->recycle_buffer(_buffer);
      }
    }

    inline void* get() { return _buffer; }

    template <typename T>
    inline T& cast() {
      // TODO: memory aligment check!
      return *std::launder(reinterpret_cast<T*>(_buffer));
    }

   private:
    void* _buffer = nullptr;
    SocketManager* _mgr = nullptr;
  };

  std::list<void*> _free_buffers;

  void recycle_buffer(void* buf);

 public:
  buffer get_buffer();
  SocketManager() = default;
  ~SocketManager();
  SocketManager(const SocketManager&) = delete;
  SocketManager& operator=(const SocketManager&) = delete;

  void addConnection(std::string network_iface);

  void L2recvApplyAll(void* buf, size_t buf_size,
                      std::function<void(struct ether_header header,
                                         std::string iface, ssize_t total_size)>
                          callback) {
    ssize_t rc;
    for (auto& [ifname, sock] : _sockets) {
      rc = sock.recv(buf, buf_size);
      if (rc != -1) {
        struct ether_header header = *static_cast<struct ether_header*>(buf);
        callback(header, ifname, rc);
      }
    }
  }

  inline void L3Apply(void* buffer, [[maybe_unused]] size_t len,
                      [[maybe_unused]] const std::string& ifname) {
    std::cout << "No action for message type "
              << ntohs(static_cast<struct ether_header*>(buffer)->ether_type)
              << std::endl;
  }

  template <typename Callback, typename... Callbacks>
    requires std::invocable<Callback,
                            typename function_info<Callback>::first_arg,
                            const std::string&> &&
             IsL2T<typename function_info<Callback>::first_arg>::value &&
             (std::tuple_size_v<typename function_info<Callback>::arg_types> ==
              2) &&
             std::is_same_v<std::tuple_element_t<
                                1, typename function_info<Callback>::arg_types>,
                            const std::string&>
  void L3Apply(void* buffer, size_t len, const std::string& ifname,
               Callback function, Callbacks... callbacks) {
    struct ether_header* header = static_cast<struct ether_header*>(buffer);
    uint16_t type = ntohs(header->ether_type);
    using MsgType =  // we have ref types
        std::remove_reference_t<typename function_info<Callback>::first_arg>;
    if (MsgType::ETHER_TYPE == type) {
      // this requires the struct to have an implicit lifetime
      // https://en.cppreference.com/w/cpp/language/classes.html#Implicit-lifetime_class
      // https://stackoverflow.com/a/78198111
      static_assert(std::is_trivially_default_constructible_v<MsgType> &&
                        std::is_trivially_destructible_v<MsgType>,
                    "struct needs to have implicit lifetime");

      auto& message = *std::launder(reinterpret_cast<MsgType*>(
          static_cast<uint8_t*>(buffer) + sizeof(ether_header)));
      function(message, ifname);

    } else {
      L3Apply(buffer, len, ifname, callbacks...);
    }
  }

  template <typename... Args>
  void L3recvApplyAll(void* buf, size_t buf_size, Args... callbacks) {
    ssize_t rc;
    for (auto& [ifname, sock] : _sockets) {
      rc = sock.recv(buf, buf_size);
      if (rc != -1) {
        L3Apply(buf, rc, std::string(ifname), callbacks...);
      }
    }
  }

  void broadcast(void* buf, size_t buf_size);
  void sendTo(std::string iface, void* buf, size_t buf_size);
};
