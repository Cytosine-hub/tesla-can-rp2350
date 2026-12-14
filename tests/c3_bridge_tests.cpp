// SPDX-License-Identifier: GPL-3.0-or-later
#include "bridge_reply.hpp"
#include "snapshot_poll.hpp"
#include <cassert>
using namespace tesla_port;

static void snapshotDemand(){
  SnapshotPoll home;
  assert(home.due(100,true)); // one GET, without an editor lease
  assert(!home.due(200,true)); // shared by a second client
  assert(!home.due(1100,false)&&!home.due(2100,false));
  assert(home.due(2100,true));
  SnapshotPoll poll;
  assert(!poll.due(5000,false));
  poll.request(5000);
  assert(poll.due(5000,false));
  poll.request(5010); // A second client reuses the first query.
  assert(!poll.due(5010,false));
  assert(poll.due(6000,false));
  assert(poll.due(7000,false));
  assert(!poll.due(8000,false));
  assert(poll.due(8000,true));  // BLE / restore needs data without a page.
  assert(!poll.due(8100,true));
  poll.invalidate();
  assert(poll.due(8100,true));
  poll.request(UINT32_MAX-100);
  assert(poll.due(UINT32_MAX-100,false));
  assert(!poll.due(898,false));
  assert(poll.due(899,false));
  assert(!poll.due(2499,false));
}

static void responses(){
  BridgeReply reply;
  SystemState state;
  state.boot=17;
  state.hold=true;
  reply.begin(1,17,PacketType::SystemState);
  reply.accept(systemStatePacket(state,1));
  assert(reply.pending()&&!reply.held()); // Data cannot replace ACK.
  reply.accept(resultPacket(1,ResultCode::Ok));
  assert(reply.finish()&&reply.held());

  reply.begin(2,17,PacketType::SystemState);
  reply.accept(resultPacket(2,ResultCode::Busy));
  assert(reply.finish()&&!reply.held()&&!reply.received); // Previous hold is stale.
  reply.begin(3,17,PacketType::SystemState);
  reply.accept(resultPacket(2,ResultCode::Ok));
  reply.accept(systemStatePacket(state,2));
  assert(reply.pending()&&!reply.received&&!reply.acknowledged);
  reply.accept(resultPacket(3,ResultCode::Ok));
  state.boot=18;
  reply.accept(systemStatePacket(state,3));
  assert(reply.pending()&&!reply.finish()&&!reply.held());
  state.boot=17;
  reply.accept(systemStatePacket(state,3));
  assert(!reply.held()); // Late data after timeout.
  reply.begin(4,17,PacketType::SystemState);
  reply.accept(systemStatePacket(state,4));
  reply.cancel();
  reply.accept(resultPacket(4,ResultCode::Ok));
  assert(!reply.finish()&&!reply.held());
  reply.begin(5,17,PacketType::SystemState);
  DiagnosticJournal journal;
  journal.enable(true);
  journal.transport(1,0,1,2);
  auto page=journalPacket(journal,17,0,5);
  reply.accept(page);
  reply.accept(resultPacket(5,ResultCode::Ok));
  assert(reply.finish()&&!reply.held()); // Journal count bit isn't the hold flag.
  put32(page.payload+8,UINT32_MAX);
  assert(!systemResponseValid(page));

  reply.begin(6,17,PacketType::UpdateState);
  reply.accept(systemStatePacket(state,6));
  assert(!reply.received);
  Packet update;
  update.type=PacketType::UpdateState;
  update.sequence=6;
  update.size=48;
  update.payload[0]=1;
  put32(update.payload+4,17);
  reply.accept(resultPacket(6,ResultCode::Ok));
  reply.accept(update);
  assert(reply.finish()&&reply.received&&reply.data.type==PacketType::UpdateState);
  reply.begin(7,17,PacketType::Result);
  reply.accept(resultPacket(7,ResultCode::StorageError));
  assert(reply.finish()&&reply.code==ResultCode::StorageError&&!reply.received);
}
int main(){snapshotDemand();responses();}
