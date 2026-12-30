#include "arp.h"

#include <arpa/inet.h>
#include <link.h>
#include <netinet/in.h>
#include <sys/ioctl.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>

#include "message.h"
#include "socket.h"

#define ARP_REQUEST (htons(1))
#define ARP_ANSWER (htons(2))

std::optional<ARP_Table_Entry> ARP_Table::query(uint32_t ip) {
  if (auto it = _table.find(ip); it != _table.end())
    return {{it->first, it->second}};
  else
    return {};
}

void ARP_Table::insert_or_update(ARP_Table_Entry entry) {
  if (query(entry.first).has_value())
    _table[entry.first] = entry.second;
  else
    _table.insert(entry);

  // FIXME: Debug
  print_arp_table();
}

void ARP_Table::print_arp_table() {
  std::cout << " --- START ARP TABLE ---" << std::endl;
  for (auto& elem : _table) {
    struct in_addr ip_addr;
    ip_addr.s_addr = htonl(elem.first);
    std::string ip_str = inet_ntoa(ip_addr);
    std::cout << "- IP: " << ip_str << " MAC: " << elem.second.toString()
              << std::endl;
  }
  std::cout << " --- END ARP TABLE ---" << std::endl << std::endl;
}

ARP_Service::ARP_Service(SocketManager& socket_manager)
    : _socket_manager(socket_manager), _BROADCAST(MAC_addr::bcast()) {}

void ARP_Service::broadcast_arp_requests(uint32_t target_ip_no) {
  // TODO: Impl circular buffer
  auto buffer_d = _socket_manager.get_buffer();
  char* buffer = static_cast<char*>(buffer_d.get());

  size_t stride =
      generate_ether_header(buffer, MAX_BUFFER, ARP, _own_addr, _BROADCAST);
  assert(MAX_BUFFER >= sizeof(arp_request) + stride);

  ASSERT_ALIGNMENT(buffer + stride, arp_request);
  struct arp_request* req =
      std::launder(reinterpret_cast<struct arp_request*>(buffer + stride));
  memset(req, 0, sizeof(struct arp_request));

  req->hrd = htons(1);
  req->pro = htons(IPv4);
  req->hln = 6;
  req->pln = 4;        // single byte, don't need reordering
  req->op = htons(1);  // request
  req->spa = htonl(this->_own_ip);
  req->tpa = htonl(target_ip_no);

  std::copy(_own_addr.addr.begin(), _own_addr.addr.end(), req->sha);

  _socket_manager.broadcast(buffer, stride + sizeof(struct arp_request));
}

void ARP_Service::process_arp_request(char* buf, size_t buf_size, size_t stride,
                                      const std::string& iface) {
  // we assume that the buf will be pointing to the struct
  assert(MAX_BUFFER >= stride + sizeof(arp_request));
  assert(stride < buf_size && buf_size <= MAX_BUFFER);

  if (buf_size < 14) {
    std::cout << "Packet is too small for ARP, discarding" << std::endl;
    return;
  }

  ASSERT_ALIGNMENT(stride + buf, arp_request);
  struct arp_request* req =
      std::launder(reinterpret_cast<struct arp_request*>(stride + buf));

  print_ip("Sender IP:", req->spa);
  print_ip("Target IP:", req->tpa);

  // partially implement the algo from the RFC-826 in `Packet Reception`
  if (req->hrd == htons(1)           // Do I have the hardware type in ar$hrd
      && req->pro == htons(IPv4)     // do I speak the protocol in ar$pro?
      && req->tpa == htonl(_own_ip)  // am I the target protocol address?
      && req->op == htons(1)         // request msg type
  ) {
    auto remote_mac = MAC_addr::from_c_struct(req->sha);
    auto remote_ip = ntohl(req->spa);
    _arp_table.insert_or_update({remote_ip, remote_mac});

    auto buffer_d = _socket_manager.get_buffer();
    char* buffer = static_cast<char*>(buffer_d.get());

    size_t stride =
        generate_ether_header(buffer, MAX_BUFFER, ARP, _own_addr, remote_mac);
    assert(MAX_BUFFER >= sizeof(arp_request) + stride);

    ASSERT_ALIGNMENT(buffer + stride, arp_request);
    struct arp_request* resp =
        std::launder(reinterpret_cast<struct arp_request*>(buffer + stride));
    memcpy(resp, req, sizeof(struct arp_request));
    // We will use the same memory to send the reply, with the fields swapped
    uint8_t tmp[6];
    memcpy(tmp, resp->sha, 6);
    memcpy(resp->sha, _own_addr.addr.data(), 6);
    memcpy(resp->tha, tmp, 6);
    uint32_t tmp_ip = resp->spa;
    resp->spa = (resp->tpa);
    resp->tpa = (tmp_ip);
    resp->op = ARP_ANSWER;

    _socket_manager.sendTo(iface, buffer, stride + sizeof(struct arp_request));

  } else if ((req->pro == htons(IPv4) && req->op == htons(1)) ||
             (req->tpa == htonl(_own_ip) && req->op == htons(2))) {
    auto remote_mac = MAC_addr::from_c_struct(req->sha);
    auto remote_ip = req->spa;
    _arp_table.insert_or_update({remote_ip, remote_mac});
  } else {
    assert(false);  // should not happen
  }
}
