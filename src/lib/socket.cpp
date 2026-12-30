#include "socket.h"

#include <arpa/inet.h>
#include <linux/sockios.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>

#include "message.h"
#include "util.h"

PacketSocket::PacketSocket(std::string network_iface)
    : iface_mame(network_iface) {
  // Initialize dest struct
  // see packet(7) man

  static_assert(std::is_trivially_default_constructible_v<struct sockaddr_ll> &&
                    std::is_trivially_destructible_v<struct sockaddr_ll>,
                "struct needs to have implicit lifetime");
  static_assert(std::is_trivially_default_constructible_v<struct sockaddr> &&
                    std::is_trivially_destructible_v<struct sockaddr>,
                "struct needs to have implicit lifetime");

  memset(&socket_addr, 0, sizeof(struct sockaddr_ll));
  // To send packets: specify sll_family, sll_addr, sll_halen, sll_ifindex, and
  // sll_protocol
  socket_addr.sll_family = AF_PACKET;
  socket_addr.sll_protocol =
      htons(ETH_P_ALL);  // get all packets (incl. IP and ARP)
  socket_addr.sll_ifindex = if_nametoindex(network_iface.c_str());
  assert(socket_addr.sll_ifindex != 0);  // could not find interface

  socketfd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
  assert(socketfd != -1);

  int rc = bind(socketfd, (struct sockaddr*)&socket_addr, sizeof(socket_addr));
  if (rc != 0) {
    std::cerr << "Could not bind socket!" << std::endl;
    close(socketfd);
    exit(1);
  }
}

void PacketSocket::blockingSend(void* buf, size_t buf_size) {
  std::cout << "==> Sending msg" << std::endl;
  assert(buf != nullptr);
  assert(socketfd > 0);
  int rc = send(socketfd, buf, buf_size, 0);
  if (rc == -1) {
    std::cerr << "Err in send with errno " << errno << std::endl;
    _cleanup();
  }
  return;
}

void PacketSocket::blockingRecv(void* buf, size_t buf_size) {
  int rc = ::recv(socketfd, buf, buf_size, 0);
  if (rc == -1) {
    std::cerr << "Err in recv with errno " << errno << std::endl;
    _cleanup();
  }
}

ssize_t PacketSocket::recv(void* buf, size_t buf_size) {
  int rc = ::recv(socketfd, buf, buf_size, MSG_DONTWAIT);
  if (rc < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    if (errno == EINTR) return 0;
    std::cerr << "recv failed: " << strerror(errno) << '\n';
    _cleanup();
  }
  return rc;
}

size_t generate_ether_header(char* buffer, size_t buf_size, uint16_t protocol,
                             MAC_addr& src, MAC_addr& dest) {
  static_assert(
      std::is_trivially_default_constructible_v<struct ether_header> &&
          std::is_trivially_destructible_v<struct ether_header>,
      "struct needs to have implicit lifetime");

  assert(buf_size >= sizeof(struct ether_header));
  ASSERT_ALIGNMENT(buffer, struct ether_header);

  memset(buffer, 0, sizeof(struct ether_header));
  struct ether_header* header =
      std::launder(reinterpret_cast<struct ether_header*>(buffer));

  header->ether_type = htons(protocol);
  std::copy(std::begin(src.addr), std::end(src.addr), header->ether_shost);
  std::copy(std::begin(dest.addr), std::end(dest.addr), header->ether_dhost);

  return sizeof(struct ether_header);
}

void SocketManager::addConnection(std::string network_iface) {
  U_ASSERT(!_sockets.contains(network_iface));
  U_ASSERT(!_macs.contains(network_iface));
  U_ASSERT(!_ips.contains(network_iface));

  _sockets.emplace(network_iface, network_iface);

  auto& socket = _sockets.at(network_iface);

  // set mac
  struct ifreq ifr;
  U_ASSERT(socket.iface_mame.size() < IFNAMSIZ);
  std::memcpy(ifr.ifr_name, socket.iface_mame.c_str(),
              network_iface.size() + 1);
  U_ASSERT(ioctl(socket.socketfd, SIOCGIFHWADDR, &ifr) == 0);
  const uint8_t* u_mac = (uint8_t*)ifr.ifr_hwaddr.sa_data;
  printf("Local MAC Address : %02x:%02x:%02x:%02x:%02x:%02x\n", u_mac[0],
         u_mac[1], u_mac[2], u_mac[3], u_mac[4], u_mac[5]);
  auto [it, ins] = _macs.try_emplace(network_iface, MAC_addr{});
  U_ASSERT(ins);
  memcpy(it->second.addr.data(), u_mac, 6);

  // set ip
  struct ifreq ifr_ip;
  assert(socket.iface_mame.size() < IFNAMSIZ);
  memcpy(ifr_ip.ifr_name, socket.iface_mame.c_str(), IFNAMSIZ);
  if (ioctl(socket.socketfd, SIOCGIFADDR, &ifr_ip) == 0) {
    auto addr = (struct sockaddr_in*)&ifr_ip.ifr_addr;
    auto address = inet_ntoa(addr->sin_addr);
    std::cout << "IP ADDR: " << address << std::endl;
    _ips.emplace(network_iface, inet_addr(address));
  } else {
    // could not get the IP addr
    // TODO: This could be expected behaviour in I want to implement DHCP
    U_ASSERT(false);  // for now we assume if must have one
  }
}

void SocketManager::broadcast(void* buf, size_t buf_size) {
  for (auto& [ifname, sock] : _sockets) sock.blockingSend(buf, buf_size);
}

void SocketManager::sendTo(std::string iface, void* buf, size_t buf_size) {
  assert(_sockets.contains(iface));
  _sockets.at(iface).blockingSend(buf, buf_size);
}

void SocketManager::recycle_buffer(void* buf) {
  memset(buf, 0, MAX_BUFFER);
  _free_buffers.push_back(buf);
}

SocketManager::buffer SocketManager::get_buffer() {
  void* buf;
  if (!_free_buffers.empty() && _free_buffers.front()) {
    buf = std::move(_free_buffers.front());
    _free_buffers.pop_front();
  } else {
    buf = std::malloc(MAX_BUFFER);
    U_ASSERT(buf != nullptr);
  }

  SocketManager::buffer b;
  b._mgr = this;
  b._buffer = std::move(buf);

  return b;
}

SocketManager::~SocketManager() {
  for (auto it : _free_buffers) {
    std::free(it);
  }
}