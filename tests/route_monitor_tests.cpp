// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/route_monitor.hpp"
#include <cassert>
#include <limits>
using namespace route_monitor;

static void metric(Packet& p, unsigned tag, float value) {
  uint32_t word;
  std::memcpy(&word,&value,sizeof word);
  p.fixed(tag,word);
}

static Packet response(const Packet& drive) {
  Packet vehicle,out;
  vehicle.field(5,drive.view());
  out.field(2,vehicle.view());
  return out;
}

static void testTrip() {
  Trip t;
  Packet drive;
  metric(drive,8,20.3667f);
  metric(drive,9,6.0f);
  metric(drive,11,94);
  drive.number(24,100);
  drive.number(24,140); // Unknown repeated fields
  auto reply=response(drive);
  assert(decodeTrip(reply.view(),t)&&t.active&&t.meters==9656&&t.seconds==1222&&t.percent==94);
  for(size_t size=0;size<reply.size;size++)assert(!decodeTrip({reply.data,size},t));

  Packet end;
  metric(end,11,94);
  end.field(12,Packet{}.view());
  assert(decodeTrip(response(end).view(),t)&&!t.active&&t.percent==-1);
  Packet partial;
  metric(partial,9,.5f);
  metric(partial,8,std::numeric_limits<float>::infinity());
  metric(partial,11,101);
  assert(decodeTrip(response(partial).view(),t)&&t.active&&t.meters==805&&t.seconds==-1&&t.percent==-1);
  metric(partial,9,0);
  assert(!decodeTrip(response(partial).view(),t));
  Packet invalid;
  invalid.number(8,50);
  assert(!decodeTrip(response(invalid).view(),t));
  Packet error;
  error.number(1,1);
  reply.field(1,error.view());
  assert(!decodeTrip(reply.view(),t));
  const uint8_t oversized[]={0x12,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
  assert(!decodeTrip(bytes(oversized),t));
  Writer<2> bounded;
  bounded.field(1,bytes(oversized));
  assert(!bounded.ok&&!bounded.view().present());
}

static void testEnrollment() {
  assert(validVin("TEST1234567890123"));
  assert(!validVin("TEST123456789012I")&&!validVin("TEST12345")&&!validVin(nullptr));
  uint8_t pub[65]={4};
  Packet pair;
  assert(!monitorPair(pair,{pub,32}));
  assert(monitorPair(pair,bytes(pub)));
  Message outer(pair.view()),nfc(outer.get(1)),request(nfc.get(2)),enroll(request.get(16));
  Message permission(enroll.get(5)),key(permission.get(1)),kind(enroll.get(6));
  assert(nfc.num(3)==2&&kind.num(1)==9&&permission.num(4)==5&&key.get(1).same(bytes(pub)));
  assert(outer.ok&&nfc.ok&&request.ok&&enroll.ok&&permission.ok&&key.ok&&kind.ok);
  const uint8_t waiting[]={0x22,2,8,1};
  const uint8_t denied[]={0x22,2,8,2};
  const uint8_t success[]={0x22,2,0x1a,0};
  const uint8_t refused[]={0x22,4,0x1a,2,8,24};
  assert(pairingStatus(bytes(waiting))==Reply::Wait);
  assert(pairingStatus(bytes(denied))==Reply::Rejected);
  assert(pairingStatus(bytes(refused))==Reply::Rejected);
  assert(pairingStatus(bytes(success))==Reply::Ready);
  Packet wrapped;
  wrapped.field(10,bytes(success));
  assert(pairingStatus(wrapped.view())==Reply::Ready);
  assert(pairingStatus({success,3})!=Reply::Ready);
}

int main() {
  testTrip();
  testEnrollment();
}
