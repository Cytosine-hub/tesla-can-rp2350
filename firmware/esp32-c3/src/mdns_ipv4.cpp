// SPDX-License-Identifier: GPL-3.0-or-later
#include "mdns_ipv4.hpp"
#include <esp_idf_version.h>
#include <mdns.h>
#include <memory>
#include <new>

// In this pinned SDK both A and AAAA questions generate an address response.
// Extend that same outgoing packet rather than competing for UDP port 5353.
// Recheck the private ABI and native NSEC support on an SDK upgrade.
static_assert(ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(4,4,7), "Review mDNS adapter on SDK update");
extern "C" size_t __real__mdns_udp_pcb_write(mdns_if_t, mdns_ip_protocol_t,
                                            const esp_ip_addr_t*, uint16_t, uint8_t*, size_t);
extern "C" size_t __wrap__mdns_udp_pcb_write(mdns_if_t iface, mdns_ip_protocol_t family,
                                            const esp_ip_addr_t* dst, uint16_t port,
                                            uint8_t* data, size_t len) {
  if (family == MDNS_IP_PROTOCOL_V4 && port == 5353 && (iface == MDNS_IF_STA || iface == MDNS_IF_AP)) {
    const auto offset = mdns_ipv4::ipv4Owner(data,len);
    if (offset) {
      const size_t total = len + mdns_ipv4::kNsecBytes;
      std::unique_ptr<uint8_t[]> copy(new(std::nothrow) uint8_t[total]);
      if (copy) {
        mdns_ipv4::appendNsec(copy.get(),data,len,offset);
        if (__real__mdns_udp_pcb_write(iface,family,dst,port,copy.get(),total) == total) return len;
      }
    }
  }
  return __real__mdns_udp_pcb_write(iface,family,dst,port,data,len);
}
