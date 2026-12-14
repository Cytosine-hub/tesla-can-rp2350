// SPDX-License-Identifier: GPL-3.0-or-later
#include "mdns_ipv4.hpp"
#include <cassert>
#include <vector>

using namespace mdns_ipv4;
using Bytes = std::vector<uint8_t>;
static size_t locate(const Bytes& data) {
  return ipv4Owner(data.data(), data.size());
}

int main() {
  const Bytes a = {
    0,0, 0x84,0, 0,0, 0,1, 0,0, 0,0,
    3,'z','z','b',5,'l','o','c','a','l',0,
    0,1, 0x80,1, 0,0,0,120, 0,4, 172,20,10,2
  };
  assert(locate(a)==12);
  for (size_t i=0; i<a.size(); ++i) assert(!ipv4Owner(a.data(),i));
  Bytes out(a.size()+kNsecBytes);
  appendNsec(out.data(),a.data(),a.size(),locate(a));
  const Bytes nsec = {0xc0,12, 0,47, 0x80,1, 0,0,0,120, 0,5, 0xc0,12, 0,1,0x40};
  Bytes expected=a;
  expected[11]=1;
  expected.insert(expected.end(),nsec.begin(),nsec.end());
  assert(expected==out && !locate(out));
  // Compressed .local suffix in the additional section of a service reply.
  Bytes service = {0,0, 0x84,0, 0,0, 0,1, 0,0, 0,1,
    1,'x',5,'l','o','c','a','l',0, 0,16,0,1, 0,0,0,120, 0,1,0};
  const auto offset=service.size();
  service.insert(service.end(),{3,'z','z','b',0xc0,14});
  service.insert(service.end(),a.begin()+23,a.end());
  assert(locate(service)==offset);
  out.resize(service.size()+kNsecBytes);
  appendNsec(out.data(),service.data(),service.size(),offset);
  assert(read16(out.data()+10)==2 && out[service.size()+1]==offset && !locate(out));
  // Both address families, a goodbye, probes, or a different owner must pass through.
  Bytes dual=a;
  dual[7]=2;
  dual.insert(dual.end(),{0xc0,12, 0,28, 0x80,1, 0,0,0,120, 0,16});
  dual.resize(dual.size()+16,1);
  assert(!locate(dual));
  for (size_t index : {2,7,12,13,25,30,32}) {
    Bytes other=a;
    other[index]=0;
    assert(!locate(other));
  }
  for (unsigned pointer : {0,12,15,255}) {
    Bytes bad=a;
    bad[12]=0xc0;
    bad[13]=pointer;
    assert(!locate(bad));
  }
  Bytes oversized=a;
  oversized.resize(kMaxDatagram,0);
  assert(!locate(oversized));
}
