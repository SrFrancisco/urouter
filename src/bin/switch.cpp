#include <arpa/inet.h>
#include <net/ethernet.h>
#include <netinet/in.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <ostream>
#include <unordered_map>
#include <utility>

#include "arp.h"
#include "link.h"
#include "message.h"
#include "socket.h"
#include "util.h"

volatile std::sig_atomic_t interrupted = 0;
static void handle_signal([[maybe_unused]] int i) { interrupted = 1; }

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::cerr << "Usage ./switch [iface]+" << std::endl;
    return 1;
  }

  struct sigaction action{};
  action.sa_handler = handle_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;

  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);

  std::list<std::string> ifaces{};

  SocketManager manager;
  for (long i = 1; i < argc; ++i) {
    std::cout << "Starting socket in " << argv[i] << std::endl;
    manager.addConnection(std::string(argv[i]));
    ifaces.emplace_back(argv[i]);
  }

  char* recv_buffer = (char*)malloc(MAX_BUFFER);
  U_ASSERT(recv_buffer != nullptr);

  // TODO: Have a tiemout system to invalidade entries
  std::unordered_map<MAC_addr, std::string> mac_table{};

  while (true) {
    if (interrupted) break;

    manager.L2recvApplyAll(
        recv_buffer, MAX_BUFFER,
        [&](struct ether_header header, std::string iface, ssize_t total_len) {
          auto dest_mac = MAC_addr::from_c_struct(header.ether_dhost);
          auto src_mac = MAC_addr::from_c_struct(header.ether_shost);

          // register source
          mac_table[src_mac] = iface;

          if (dest_mac.isBcast() || !mac_table.contains(dest_mac)) {
            for (auto& c_iface : ifaces) {
              if (iface != c_iface)
                manager.sendTo(c_iface, recv_buffer, total_len);
            }
          } else {  // unicast
            auto sending_iface = mac_table.at(dest_mac);
            if (sending_iface != iface)  // malformed?
              manager.sendTo(sending_iface, recv_buffer, total_len);
          }

          std::cout << " --- START MAC TABLE --- " << std::endl;
          for (const auto& [m, f] : mac_table)
            std::cout << "- MAC: " << m.toString() << " IFACE: " << f
                      << std::endl;
          std::cout << " --- END MAC TABLE --- " << std::endl;
        });
  }

  std::free(recv_buffer);

  return 0;
}