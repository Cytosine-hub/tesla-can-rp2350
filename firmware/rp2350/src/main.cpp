// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/unique_id.h"
#include "pico/rand.h"
#include "hardware/uart.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "tesla_port/board_health.hpp"
#include "tusb.h"
#include "board_config.hpp"
#include "can_driver.hpp"
#include "can_tx_safety.hpp"
#include "ota_update.hpp"
#include "tesla_port/boot_capture.hpp"
#include "tesla_port/observer.hpp"
#include "tesla_port/packet_output.hpp"
#include "tesla_port/link_diagnostics.hpp"
#include "tesla_port/feature_controller.hpp"
#include "tesla_port/research_capture.hpp"
#include "tesla_port/system_model.hpp"
#include "hardware/watchdog.h"
#include <malloc.h>
#include <unistd.h>

using namespace tesla_port;
static Status status;
static Observer observer;
static FeatureController features;
static Decoder decoders[2];
static uint16_t sequences[2]{};
static uint32_t streamAt[2]{}, previousEpoch[3]{};
static UartRxDiagnostics uartRxDiagnostics;
static uint32_t bridgeActualBaud = 0;
static_assert(UART_UARTDR_FE_BITS == (1u << 8) && UART_UARTDR_PE_BITS == (1u << 9) &&
              UART_UARTDR_BE_BITS == (1u << 10) && UART_UARTDR_OE_BITS == (1u << 11));
// Core0 owns USB/UART queues. Whole packets are admitted or dropped; no
// blocking serial operation can stall core1's PIO IRQ handling.
static PacketOutput<8192> outputs[2];
static uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }
static void sendStatus(uint8_t target) {
  status.uptimeMs = nowMs(); observer.append(status, status.uptimeMs);
  status.gear = features.business().currentGear(status.uptimeMs);
  status.linkErrors = 0;
  for (const auto& decoder : decoders)
    status.linkErrors += decoder.counters.crcErrors + decoder.counters.malformed + decoder.counters.overflow;
  if (!outputs[target].enqueue(statusPacket(status, sequences[target]++))) ++status.streamDropped;
}
static ResearchCapture<512,2048> research;
static DiagnosticJournal journal;static BootCapture bootCapture;
static uint32_t loggerSession=0,loggerSeen=0,loggerQueued=0,loggerDropped=0,rebootAt=0;
static uint8_t loggerMask=7;
static bool loggerActive=false;
static console::Settings settings;
static ResultCode saveSettings() {
  return console::save(settings) ? ResultCode::Ok : ResultCode::StorageError;
}
static ResultCode saveBusinessSettings() {
  const auto& next=features.business().configuration();
  using F=BusinessField;
  if(settings.business[F::Vehicle]!=next[F::Vehicle] || settings.business[F::BusA]!=next[F::BusA] ||
      settings.business[F::BusB]!=next[F::BusB] || settings.business[F::BusExtra]!=next[F::BusExtra]) {
    settings.profile=Profile::Automatic;observer.setProfile(settings.profile);
  }
  settings.business = next;
  observer.setVehicle(next.configuration());
  settings.advanced = features.business().advancedConfiguration();
  if(!settings.advanced[AdvancedField::ServiceRestoreWake]||
     !(next[F::PreviewMask]&featureBit(Feature::ServiceSettings))||
     !settings.serviceCache.matches(next.configuration()))settings.serviceCache={};
  settings.businessConfigured = true;
  return saveSettings();
}
[[gnu::noinline]] static void restoreSettings() {
  settings = console::load();
  driver::setBootCanSettings(settings.can);
  if (settings.businessConfigured) {
    features.configure(settings.business, nowMs());
    features.business().configureAdvanced(settings.advanced, nowMs());
    features.business().loadWakeCache(settings.serviceCache);
  }
  observer.setVehicle(settings.business.configuration());
  observer.setProfile(settings.profile);
  status.capture = settings.capture;
  journal.enable(settings.journal);
  loggerActive = settings.logger;
  loggerMask = settings.loggerMask;
  const auto mode = ResearchMode(settings.researchMode);
  research.setIdleOptions(mode, settings.researchBus, settings.researchPre, settings.researchPost);
  if (settings.research)
    research.start(mode, nowMs(), settings.researchBus, settings.researchPre, settings.researchPost);
}
static ResultCode saveCanReply(const driver::Reply& reply) {
  if (reply.code != ResultCode::Ok) return reply.code;
  switch (reply.control) {
    case driver::Control::SilentOn:
    case driver::Control::SilentOff:
    case driver::Control::Resume:
      settings.can.setSilent(reply.control != driver::Control::SilentOff);
      break;
    case driver::Control::Normal:
      if (reply.command.operation == Operation::SetMode)
        settings.can.modes[reply.command.bus] = Mode(reply.command.argument);
      else if (reply.command.operation == Operation::SetBitrate) {
        if(settings.can.bitrates[reply.command.bus]!=reply.command.argument){
          settings.serviceCache={};features.business().clearWakeCache();
        }
        settings.can.bitrates[reply.command.bus] = reply.command.argument;
      }
      else return reply.code;
      break;
    default:
      return reply.code;
  }
  return saveSettings();
}
// Save a new or stable changed template outside the receive dispatch,
// after normal and optional replies have drained. Core1 continues CAN I/O.
// The policy allows at most one automatic write attempt per five minutes.
static void persistWakeCache(uint32_t now){
  auto& business=features.business();
  if(driver::held()||ota::active()||business.currentGear(now)!=1||
     !business.wakeCacheReady(now))return;
  const auto candidate=business.wakeCache();
  if(candidate.same(settings.serviceCache)){business.wakeCachePersistenceResult(true);return;}
  business.wakeCachePersistenceAttempted(now);
  const auto previous=settings.serviceCache;settings.serviceCache=candidate;
  const bool saved=console::save(settings);
  if(!saved)settings.serviceCache=previous;
  business.wakeCachePersistenceResult(saved);
}
static ResultCode applyAction(uint8_t action) {
  if (!features.business().action(action, nowMs())) return ResultCode::Invalid;
  return action == 22 ? saveBusinessSettings() : ResultCode::Ok;
}
static void syncExecution(){features.business().synchronizeExecution(driver::silentLocked(),driver::held(),nowMs());}
extern char __StackLimit, __end__;
static uint32_t freeHeap(){
  const auto memory=mallinfo();
  return uint32_t(uintptr_t(&__StackLimit)-uintptr_t(sbrk(0)))+uint32_t(memory.fordblks);
}
static BoardHealth health;
static uint32_t core1At=0;
static void publishHealth(){
  // Sample only on core0. Do not compete with ACKs, status, or OTA traffic.
  if(ota::active()||outputs[0].available()<kWireCapacity+512)return;
  health.boot=status.bootId;
  health.uptime=status.uptimeMs;
  health.heapSize=uint32_t(uintptr_t(&__StackLimit)-uintptr_t(&__end__));
  health.freeHeap=freeHeap();
  health.snapshotAge=core1At?health.uptime-core1At:UINT32_MAX;
  const auto& runtime=features.business();
  health.service=runtime.serviceEnabled();
  health.execution=runtime.execution();
  health.changes=runtime.serviceChanges();
  health.matched=runtime.serviceMatched();
  health.proposed=runtime.serviceProposed();
  // RP2350 datasheet §12.4.6. Nominal 3.3 V reference, uncalibrated.
  const float volts=adc_read()*(3.3f/4096);
  const float temp=27.0f-(volts-0.706f)/0.001721f;
  health.temperature=temp>=-50 && temp<=150?int16_t(temp*10):INT16_MIN;
  outputs[0].enqueue(healthPacket(health,sequences[0]++));
}
static Packet systemSnapshot(uint16_t sequence){syncExecution();SystemState s;s.boot=status.bootId;s.uptime=nowMs();s.ota=ota::active();s.hold=driver::held();s.silent=driver::silentLocked();s.execution=features.business().execution()&&!s.silent;s.logger=loggerActive;s.mask=loggerMask;s.loggerSession=loggerSession;s.loggerSeen=loggerSeen;s.loggerQueued=loggerQueued;s.loggerDropped=loggerDropped;s.journal=journal.enabled();s.journalCount=journal.count();s.journalTotal=journal.total();
  std::memcpy(s.tx,board::canTx,3);std::memcpy(s.rx,board::canRx,3);s.bridgeTx=board::bridgeTx;s.bridgeRx=board::bridgeRx;s.bench=board::benchEnable;
  s.freeHeap=freeHeap();return systemStatePacket(s,sequence);
}
static void captureProposal(void*,const CanFrame& f,uint32_t now,uint8_t kind){research.proposalKind(f,now,kind);}
static bool captureAction(void*,uint8_t action,uint32_t now){return research.action(action,now);}
static BusinessActionGate businessActions;
static void dispatch(uint8_t source, const Packet& p) {
  bootCapture.stage(source?4:5,nowMs());
  if(p.type==PacketType::UpdateCommand){
    UpdateRequest request;bool ok=readUpdateRequest(p,request);
    if(ok&&request.op==1){ok=driver::held()&&!research.status().active&&research.release();loggerActive=false;}
    if(ok&&request.op==1)features.business().serviceLogCommand(0,nowMs());
    if(ok)ok=ota::command(request,status.bootId,nowMs());
    outputs[source].enqueue(resultPacket(p.sequence,ok?ResultCode::Ok:ResultCode::Invalid));
    outputs[source].enqueue(ota::status(p.sequence,status.bootId,ok&&request.op==kReadUpdateVersion));
    return;
  }
  if(ota::active()){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Busy));return;}
  if(p.type==PacketType::SystemCommand){SystemCommand command;
    if(!readSystemCommand(p,command)||(command.boot&&command.boot!=status.bootId)){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Invalid));return;}
    // Old "revoke execution" remains a stop command. Enabling execution now
    // requires the explicit global silent-test switch, not legacy Bench arm.
    if(command.op==11){if(command.argument){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Invalid));return;}command.op=14;command.argument=1;}
    if(command.op==1||command.op==2||command.op==3||command.op==6||command.op==7||command.op==14){
      const auto control=command.op==14?(command.argument?driver::Control::SilentOn:driver::Control::SilentOff):command.op==3?driver::Control::Reboot:command.op==1?driver::Control::Hold:command.op==2?driver::Control::Resume:command.op==6?driver::Control::ResetStatistics:driver::Control::Reinitialize;
      if(command.op==14)features.business().execution(false,nowMs());
      if(command.op==2||command.op==7)features.business().execution(false,nowMs());
      if(command.op==1||command.op==3)features.business().execution(false,nowMs());
      if(!driver::enqueue({{},p.sequence,source,nowMs(),control}))outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Busy));
      return;}
    ResultCode result=ResultCode::Ok;
    if(command.op==15||command.op==16){
      if(command.op==15&&!features.business().serviceLogCommand(command.argument,nowMs())){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Busy));return;}
      const auto response=features.business().serviceLogPage(status.bootId,command.op==16?command.argument:0,p.sequence,nowMs());
      outputs[source].enqueue(resultPacket(p.sequence,response.size?ResultCode::Ok:ResultCode::Invalid));
      if(response.size)outputs[source].enqueue(response);
      return;
    }
    if(command.op==12){
      if(!driver::held())result=ResultCode::Busy;
      else{
        settings = {};
        settings.businessConfigured = true;
        result = saveSettings();
        features.business().execution(false,nowMs());
        features.business().configureAdvanced(AdvancedSettings{},nowMs());
        features.configure(BusinessSettings{},nowMs());
        status.capture=false;observer.setProfile(Profile::Automatic);observer.setVehicle(settings.business.configuration());journal.enable(false);loggerActive=false;loggerMask=7;
        research.stop();research.release();research.setIdleOptions(ResearchMode::Snapshot,0,2000,5000);
      }
    }
    if(command.op==4){if(source!=1)result=ResultCode::Invalid;else{loggerActive=true;loggerMask=command.argument;++loggerSession;if(!loggerSession)++loggerSession;loggerSeen=loggerQueued=loggerDropped=0;settings.logger=true;settings.loggerMask=loggerMask;result=saveSettings();}}
    if(command.op==5){settings.logger=loggerActive=false;result=saveSettings();}
    if(command.op==8&&!research.release())result=ResultCode::Busy;
    if(command.op==9){settings.journal=command.argument!=0;journal.enable(settings.journal);result=saveSettings();}
    if(command.op==13&&command.argument>bootCapture.count())result=ResultCode::Invalid;
    if(command.op==10&&command.argument>journal.count())result=ResultCode::Invalid;
    outputs[source].enqueue(resultPacket(p.sequence,result));if(result==ResultCode::Ok)outputs[source].enqueue(command.op==13?bootCapture.packet(status.bootId,command.argument,p.sequence):command.op==10?journalPacket(journal,status.bootId,command.argument,p.sequence):systemSnapshot(p.sequence));return;
  }
  if(p.type==PacketType::ResearchCommand){
    ResearchCommand command;if(!readResearchCommand(p,command)){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Invalid));return;}
    bool ok=true;Packet response;
    switch(command.op){
      case 1:ok=research.start(ResearchMode(command.mode),nowMs(),command.bus,command.preMs,command.postMs);break;
      case 2:research.stop();break;
      case 3:ok=research.reset(nowMs());break;
      case 4:ok=command.session==research.status().session&&research.mark(command.label,nowMs());break;
      case 5:case 6:ok=research.page(command.session,command.index,p.sequence,response,command.op==6);break;
      default:break;
    }
    ResultCode result = ok ? ResultCode::Ok : ResultCode::Invalid;
    if (ok && command.op == 1) {
      settings.research = true;
      settings.researchMode = command.mode;
      settings.researchBus = command.bus;
      settings.researchPre = command.preMs;
      settings.researchPost = command.postMs;
      result = saveSettings();
    } else if (ok && command.op == 2) {
      settings.research = false;
      result = saveSettings();
    }
    outputs[source].enqueue(resultPacket(p.sequence,result));
    if(ok)outputs[source].enqueue(command.op>=5?response:research.metadata(p.sequence));
    return;
  }
  if(driver::held()&&(p.type==PacketType::AdvancedConfig||p.type==PacketType::BusinessConfig||p.type==PacketType::BusinessAction)){
    outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Busy));return;
  }
  if(p.type==PacketType::AdvancedConfig){
    AdvancedSettings next;bool ok=false;
    if(p.size==kAdvancedSettingsSize)ok=readAdvancedSettings(p.payload,p.size,next)&&features.business().configureAdvanced(next,nowMs());
    else if(source==0&&!settings.businessConfigured&&p.size==kBusinessSettingsSize+kAdvancedSettingsSize+4){BusinessSettings business;
      ok=readBusinessSettings(p.payload,kBusinessSettingsSize,business)&&readAdvancedSettings(p.payload+kBusinessSettingsSize,kAdvancedSettingsSize,next)&&
        features.business().restore(business,next,get32(p.payload+kBusinessSettingsSize+kAdvancedSettingsSize),nowMs());}
    outputs[source].enqueue(resultPacket(p.sequence,ok?saveBusinessSettings():ResultCode::Invalid));
    if(ok){outputs[source].enqueue(advancedSnapshotPacket(features.business().advancedSnapshot(nowMs()),p.sequence));outputs[source].enqueue(businessSnapshotPacket(features.businessSnapshot(nowMs()),p.sequence));}return;
  }
  if(p.type==PacketType::BusinessAction){
    BusinessAction action;
    const bool ok=source==0&&readBusinessAction(p,action)&&businessActions.admit(action,status.bootId,features.business().generation());
    outputs[source].enqueue(resultPacket(p.sequence,ok?applyAction(action.action):ResultCode::Invalid));return;
  }
  if(p.type==PacketType::BusinessConfig){
    BusinessSettings next;
    const bool parsed=features.business().parseConfiguration(p,next);
    const bool ok=parsed&&(p.size==kBusinessSettingsSize?features.configure(next,nowMs()):
        !settings.businessConfigured&&features.business().restore(next,features.business().advancedConfiguration(),get32(p.payload+kBusinessSettingsSize),nowMs()));
    outputs[source].enqueue(resultPacket(p.sequence,ok?saveBusinessSettings():ResultCode::Invalid));
    if(ok)outputs[source].enqueue(businessSnapshotPacket(features.businessSnapshot(nowMs()),p.sequence));
    return;
  }
  if (p.type != PacketType::Command) return;
  Command command;
  if (!readCommand(p, command)) { outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Invalid)); return; }
  if(driver::held()&&(command.operation==Operation::SetFeaturePreview||command.operation==Operation::ApplyAction)){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Busy));return;}
  switch (command.operation) {
    case Operation::GetTelemetry:outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Ok));outputs[source].enqueue(features.business().telemetry(command.argument,nowMs(),p.sequence));return;
    case Operation::ApplyAction:
      outputs[source].enqueue(resultPacket(p.sequence,applyAction(uint8_t(command.argument))));return;
    case Operation::GetAdvancedSnapshot:
      outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Ok));outputs[source].enqueue(advancedSnapshotPacket(features.business().advancedSnapshot(nowMs()),p.sequence));return;
    case Operation::GetBusinessSnapshot:
      outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Ok));
      outputs[source].enqueue(businessSnapshotPacket(features.businessSnapshot(nowMs()),p.sequence));return;
    case Operation::GetFeaturePreview:
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok));
      outputs[source].enqueue(featureSnapshotPacket(features.snapshot(nowMs()),p.sequence)); return;
    case Operation::SetFeaturePreview:
      if(!features.apply(command.argument,nowMs())){outputs[source].enqueue(resultPacket(p.sequence,ResultCode::Invalid));return;}
      outputs[source].enqueue(resultPacket(p.sequence,saveBusinessSettings()));
      outputs[source].enqueue(featureSnapshotPacket(features.snapshot(nowMs()),p.sequence)); return;
    case Operation::GetLinkDiagnostics: {
      // Read-only diagnostics are USB-only. Never expose raw UART content or
      // credentials, and never enqueue diagnostic work on the CAN core.
      if (source != 1) { outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Invalid)); return; }
      LinkDiagnostics d; d.baud = bridgeActualBaud; d.uart = uartRxDiagnostics;
      d.uartPackets = decoders[0].counters; d.usbPackets = decoders[1].counters;
      d.rxHigh = gpio_get(board::bridgeRx);
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok));
      outputs[source].enqueue(linkDiagnosticsPacket(d, p.sequence)); return;
    }
    case Operation::GetStatus:
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok)); sendStatus(source); return;
    case Operation::SetCapture:
      settings.capture = status.capture = command.argument != 0;
      outputs[source].enqueue(resultPacket(p.sequence, saveSettings())); sendStatus(source); return;
    case Operation::SetProfile:
      settings.profile = Profile(command.argument);
      observer.setProfile(settings.profile);
      outputs[source].enqueue(resultPacket(p.sequence, saveSettings())); sendStatus(source); return;
    default:
      if(command.operation==Operation::SetMode||command.operation==Operation::SetBitrate)features.business().execution(false,nowMs());
      if (!driver::enqueue({command, p.sequence, source, nowMs()}))
        outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Busy));
  }
}
static void pumpLinks() {
  // Reused only by this non-reentrant core0 pump, never borrowed by core1.
  static Packet packet;
  for (unsigned budget = 0; budget < 1024 && uart_is_readable(uart1); ++budget) {
    const uint8_t byte = uartRxDiagnostics.observe(uart_get_hw(uart1)->dr);
    if (decoders[0].feed(byte, packet)) dispatch(0, packet);
  }
  uint8_t chunk[CFG_TUD_CDC_EP_BUFSIZE];
  for (unsigned budget=1024;budget && tud_cdc_available();) {
    const unsigned count=tud_cdc_read(chunk,budget<sizeof(chunk)?budget:sizeof(chunk));
    if(!count)break;
    budget-=count;
    for(unsigned n=0;n<count;++n)if(decoders[1].feed(chunk[n],packet))dispatch(1,packet);
  }
  outputs[0].drain(1024,[](const uint8_t* data,size_t size){
    size_t n=0;
    while(n<size && uart_is_writable(uart1))uart_get_hw(uart1)->dr=data[n++];
    return n;
  });
  if (tud_cdc_connected()) {
    outputs[1].drain(1024,[](const uint8_t* data,size_t size){
      const size_t room=tud_cdc_write_available();
      return room?tud_cdc_write(data,size<room?size:room):0u;
    });
    tud_cdc_write_flush();
  } else {
    // Do not replay telemetry/old ACKs when a USB host reconnects.
    outputs[1].clear();
  }
}
int main() {
  bootCapture.stage(0,nowMs());
  for (uint8_t b = 0; b < 3; ++b) {
    driver::holdTxdRecessive(board::canTx[b]);
  }
  pico_unique_board_id_t id; pico_get_unique_board_id(&id);
  // Boot-time clocks are repeatable; mix SDK hardware entropy before CAN core
  // launch so a reset is not mistaken for the previous preview session.
  status.bootId = crc32(id.id, sizeof(id.id)) ^ get_rand_32();if(!status.bootId)status.bootId=1;loggerSession=status.bootId;
  features.business().bindExecution([](void*,const CanFrame& f,uint32_t token,uint32_t generation,uint8_t kind,uint32_t deadline){return driver::submitBusiness(f,token,generation,kind,deadline);},[](void*,uint32_t generation){driver::businessGeneration(generation);},nullptr,[](void*,uint16_t mask,uint32_t token){driver::revokeBusiness(mask,token);});
  features.setSeed(get_rand_32());research.seedSession(status.bootId);features.business().setCaptureAction(captureAction,nullptr);features.business().setProposalObserver(captureProposal,nullptr);
  bootCapture.stage(2,nowMs());bridgeActualBaud = uart_init(uart1, board::bridgeBaud); uart_set_hw_flow(uart1, false, false);
  uart_set_format(uart1, 8, 1, UART_PARITY_NONE);
  gpio_set_function(board::bridgeTx, GPIO_FUNC_UART); gpio_set_function(board::bridgeRx, GPIO_FUNC_UART);
  health.reset=watchdog_enable_caused_reboot()?2:watchdog_caused_reboot()?1:0;
  health.mhz=clock_get_hz(clk_sys)/1000000;
  adc_init();adc_set_temp_sensor_enabled(true);adc_select_input(ADC_TEMPERATURE_CHANNEL_NUM);
  tusb_init();bootCapture.stage(1,nowMs());ota::bootHealth();restoreSettings();
  features.business().startServiceMonitoring();
  multicore_launch_core1(driver::core1Main);
  uint32_t lastStatus = nowMs(),previousLoop = lastStatus,lastHealth = lastStatus-2000;
  while (true) {
    tud_task(); pumpLinks();
    driver::Snapshot snapshot;
    while (driver::popSnapshot(snapshot)) {
      const uint32_t receivedAt=nowMs();
      core1At=snapshot.atMs;
      health.core1Gap=snapshot.maxGap;
      health.portRestarts=snapshot.restarts;
      health.queued=snapshot.serviceQueued;
      health.completed=snapshot.serviceCompleted;
      bootCapture.stage(3,receivedAt);
      bool changed=false;
      status.benchJumper = snapshot.benchJumper;
      for (uint8_t b = 0; b < 3; ++b) {
        changed|=previousEpoch[b]!=snapshot.buses[b].epoch;
        previousEpoch[b] = snapshot.buses[b].epoch;
        status.buses[b] = snapshot.buses[b];
      }
      if(changed){observer.reset();features.invalidate(receivedAt);}
      journal.observe(status,receivedAt);
    }
    driver::Reply reply;
    while (driver::popReply(reply)) {
      outputs[reply.source].enqueue(resultPacket(reply.sequence,saveCanReply(reply)));
      if(reply.control==driver::Control::Normal)continue;
      if(reply.code==ResultCode::Ok&&reply.control==driver::Control::ResetStatistics){
        features.business().clearStatistics();
        journal.resetBaseline();
        status.streamDropped=status.linkErrors=0;
        uartRxDiagnostics={};
        for(auto& decoder:decoders)decoder.counters={};
      }
      outputs[reply.source].enqueue(systemSnapshot(reply.sequence));
      if(reply.control==driver::Control::Reboot&&reply.code==ResultCode::Ok)rebootAt=nowMs()+150;
    }
    driver::BusinessReply businessReply;while(driver::popBusinessReply(businessReply)){features.business().executionResult(businessReply.token,businessReply.generation,businessReply.accepted,nowMs());if(!businessReply.accepted)journal.transport(nowMs(),0,1,0);}
    syncExecution();
    for (uint8_t bus = 0; bus < 3; ++bus) {
      CanFrame frame;
      for (unsigned budget = 0; budget < 64 && driver::popFrame(bus, frame); ++budget) {
        if (previousEpoch[bus] != frame.epoch) { observer.reset();features.invalidate(nowMs()); previousEpoch[bus] = frame.epoch; }
        const auto receivedAt=nowMs();
        bootCapture.observe(frame,receivedAt);observer.observe(frame);research.observe(frame,receivedAt);
        if(loggerActive&&(loggerMask&(1u<<frame.bus))){const uint32_t index=++loggerSeen;if(tud_cdc_connected()&&outputs[1].available()>=kWireCapacity+512&&outputs[1].enqueue(fullFramePacket(frame,frame.timestampUs,loggerSession,index,sequences[1]++)))++loggerQueued;else ++loggerDropped;}
        features.observe(frame,nowMs());features.service(nowMs());
        if (status.capture) {
          const uint32_t streamNow = nowMs();
          for (uint8_t target = 0; target < 2; ++target) {
            // Max 50 sampled RX frames/sec/link, leaving room for status/ACK.
            if (uint32_t(streamNow - streamAt[target]) < 20) continue;
            streamAt[target] = streamNow;
            if (!outputs[target].enqueue(framePacket(frame, sequences[target]++))) ++status.streamDropped;
          }
        }
      }
    }
    const uint32_t now = nowMs();
    if(now-previousLoop>health.core0Gap)health.core0Gap=now-previousLoop;
    previousLoop=now;
    if(rebootAt&&int32_t(now-rebootAt)>=0)watchdog_reboot(0,0,0);
    features.service(now);research.service(now);ota::service(now);persistWakeCache(now);
    if (uint32_t(now - lastStatus) >= 500) {
      lastStatus = now;
      sendStatus(0);
      // Use the UART status timestamp before the USB sample updates it.
      if(now-lastHealth>=2000){lastHealth=now;publishHealth();}
      sendStatus(1);
    }
    tight_loop_contents();
  }
}
