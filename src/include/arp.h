#pragma once

/** This file implements the ARP protocol and an ARP table */

#include <arpa/inet.h>
#include <link.h>
#include <net/ethernet.h>
#include <net/if_arp.h>
#include <netinet/in.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "socket.h"

using ARP_Table_Entry = std::pair<uint32_t, MAC_addr>;
class ARP_Table {
 private:
  std::unordered_map<uint32_t, MAC_addr> _table = {};
  char* send_buf;

 public:
  ARP_Table() = default;

  std::optional<ARP_Table_Entry> query(uint32_t ip);
  void insert_or_update(ARP_Table_Entry entry);
  void print_arp_table();
};

class ARP_Service {
 private:
  MAC_addr _own_addr;
  uint32_t _own_ip;
  ARP_Table _arp_table;
  SocketManager& _socket_manager;
  MAC_addr _BROADCAST;

  // buffer for preparing packets
  char* buffer;
  size_t buffer_len;

 public:
  ARP_Service(SocketManager& socket_manager, char* buf, size_t buf_len);

  void broadcast_arp_requests(uint32_t target_ip);
  void process_arp_request(char* buf, size_t buf_size, size_t stride,
                           const std::string& iface);

 private:
  void inline print_ip(const char* label, uint32_t ip) {
    struct in_addr ip_addr{.s_addr = ip};
    std::cout << label << " " << inet_ntoa(ip_addr) << std::endl;
  }
};