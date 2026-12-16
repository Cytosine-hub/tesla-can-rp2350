// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/system_model.hpp"
#include "tesla_port/boot_capture.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
int main(){SystemCommand read;assert(readSystemCommand(systemCommandPacket({4,7,123},1),read));assert(!readSystemCommand(systemCommandPacket({4,8,123},1),read));assert(!readSystemCommand(systemCommandPacket({1,0,0},1),read));
  for(uint32_t enabled=0;enabled<2;++enabled)assert(readSystemCommand(systemCommandPacket({14,enabled,123},1),read));
  assert(!readSystemCommand(systemCommandPacket({14,2,123},1),read));
  assert(!readSystemCommand(systemCommandPacket({14,1,0},1),read));
  assert(!readSystemCommand(systemCommandPacket({17,0,123},1),read));
  SystemState safety;auto safetyPacket=systemStatePacket(safety,1);
  assert((safetyPacket.payload[2]&128)==128); // real test semantics capability
  assert(systemResponseValid(safetyPacket)&&(safetyPacket.payload[2]&96)==96);
  safety.silent=false;safetyPacket=systemStatePacket(safety,1);
  assert(systemResponseValid(safetyPacket)&&(safetyPacket.payload[2]&96)==64);
  safetyPacket.payload[2]=0;assert(systemResponseValid(safetyPacket)); // legacy, no switch capability
  safetyPacket.payload[2]=32;assert(!systemResponseValid(safetyPacket));
  safetyPacket.payload[2]=128;assert(!systemResponseValid(safetyPacket));
  BootCapture boot;boot.stage(0,0);boot.stage(0,99);CanFrame first;first.id=0x399;first.bus=2;first.dlc=8;first.epoch=1;boot.observe(first,100);boot.observe(first,101);assert(boot.count()==3&&systemResponseValid(boot.packet(5,0,1)));
  DiagnosticJournal journal;Status status;journal.observe(status,1);status.buses[0].errors=1;journal.observe(status,2);assert(journal.count()==0);journal.enable(true);
  for(unsigned n=0;n<70;++n){++status.buses[0].errors;journal.observe(status,n+3);}assert(journal.total()==70&&journal.count()==64);JournalEntry e;assert(journal.read(0,e)&&e.at==9&&e.first==1);
  auto page=journalPacket(journal,5,0,1);assert(systemResponseValid(page));page.payload[37]=255;assert(!systemResponseValid(page));
  journal.resetBaseline();status.buses[0].errors=0;journal.observe(status,100);
  assert(journal.total()==70);
  status.buses[0].errors=2;journal.observe(status,101);
  assert(journal.total()==71&&journal.read(63,e)&&e.first==2);
  SystemState s;s.journal=true;s.journalCount=64;s.boot=5;assert(systemResponseValid(systemStatePacket(s,1)));CanFrame f;f.id=0x18abcdef;f.flags=1;f.dlc=8;f.epoch=2;
  auto p=fullFramePacket(f,0x100000000ull,1,99,3);assert(p.size==39&&get32(p.payload+16)==1&&p.payload[22]==1);std::puts("System maintenance shape, bounded real-counter journal and full USB frame tests passed");}
