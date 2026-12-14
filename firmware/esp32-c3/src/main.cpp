// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include <WiFi.h>
#include "esp_wifi.h"
#include "tesla_port/station_profiles.hpp"
#include <ESPmDNS.h>
#include "mdns_ipv4.hpp"
#include "dashboard_server.hpp"
#include <Preferences.h>
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "mbedtls/sha256.h"
#include "tesla_port/update_model.hpp"
#include "tesla_port/telemetry.hpp"
#include "esp_system.h"
#include "tesla_port/model.hpp"
#include "tesla_port/feature_snapshot.hpp"
#include "tesla_port/business_model.hpp"
#include "dashboard.hpp"
#include "s3xy_ble.hpp"
#include "route_ble.hpp"
#include "tesla_port/route_monitor.hpp"
#include "snapshot_poll.hpp"
#include "bridge_reply.hpp"
#include "tesla_port/business_action.hpp"
#include "tesla_port/advanced_model.hpp"
#include "tesla_port/research_model.hpp"
#include "tesla_port/system_model.hpp"
#include "tesla_port/text_validation.hpp"

using namespace tesla_port;
static HardwareSerial bridge(1);
static DashboardServer server(80);
static Decoder decoder;
static Status latest;
static FeatureSnapshot featureState;
static FeatureReplyGate featureReplies;
static FeatureReplyGate businessReplies;
static bool bleEnabled=false,bleActionsEnabled=false,bleActionsSuspended=false;
static uint32_t bridgeBoot=0,bleLastAt=0;
static uint8_t bleLastAction=0,bleLastResult=255;
static FeatureReplyGate advancedReplies;
static AdvancedState advancedState;
static AdvancedSettings savedAdvanced;
static bool advancedSeen=false,savedAdvancedValid=false;
static BridgeReply bridgeReply;
static uint32_t c3RestartAt=0,resetToken=0,resetStarted=0;static String maintenanceError;
static String stationSsid,stationPass;static bool stationEnabled=false;
using mdns_ipv4::kLocalHostname;
using mdns_ipv4::kLocalDomain;
static bool mdnsReady = false;
static uint32_t advancedAt=0,webActionToken=0;
static BusinessState businessState;
static BusinessSettings savedBusiness;
static bool businessSeen=false,savedBusinessValid=false,restoreConsidered=false;
static uint32_t businessAt=0;
static bool featureSeen = false;
static uint32_t featureAt = 0;
static SnapshotPoll featurePoll,businessPoll,advancedPoll;
static bool statusSeen = false;
static uint32_t statusAt = 0, sequence = 0, frameCount = 0, frameWrite = 0;
static constexpr uint32_t kSettingsAckMs = 900;
static CanFrame frames[32];
static String ssid;
static String apPassword;
static bool apReady = false, consoleConnected = false;
static uint32_t apCloseAt = 0;
static String quotedApName() {
  String escaped = ssid;
  escaped.replace("\\", "\\\\");
  escaped.replace("\"", "\\\"");
  return "\"" + escaped + "\"";
}
static void printConnectionInfo() {
  Serial.printf("\nTesla CAN port v%s\nSSID: %s\nPassword: %s\nURL: http://192.168.4.1\n", port_c3_version, ssid.c_str(), apPassword.c_str());
  if (mdnsReady) Serial.printf("Local URL: http://%s/\n", kLocalDomain);
}

static void receive() {
  if(!bridge.available())return;
  Packet packet;
  uint8_t bytes[128];
  for(size_t budget=4096;budget;){
    // HardwareSerial::read(buffer, length) uses a zero UART timeout.
    const size_t count=bridge.read(bytes,budget<sizeof(bytes)?budget:sizeof(bytes));
    if(!count)break;
    budget-=count;
    for(size_t i=0;i<count;++i){
      if(!decoder.feed(bytes[i],packet))continue;
      if (packet.type == PacketType::Status) {
        Status decoded;
        if (!readStatus(packet, decoded)) continue;
        if(statusSeen && statusRestarted(latest,decoded)){
          frameCount=frameWrite=0;
          featureSeen=businessSeen=advancedSeen=restoreConsidered=false;
          featureReplies.reset();businessReplies.reset();advancedReplies.reset();
          featurePoll.invalidate();businessPoll.invalidate();advancedPoll.invalidate();
          bridgeReply.cancel();
        }
        latest = decoded; statusSeen = true; statusAt = millis();
      } else if(packet.type==PacketType::AdvancedSnapshot){
        AdvancedState decoded;if(readAdvancedSnapshot(packet,decoded)&&advancedReplies.accept(packet.sequence,millis())){advancedState=decoded;advancedSeen=true;advancedAt=millis();}
      } else if(packet.type==PacketType::BusinessSnapshot){
        BusinessState decoded;
        if(readBusinessSnapshot(packet,decoded)&&businessReplies.accept(packet.sequence,millis())){businessState=decoded;businessSeen=true;businessAt=millis();}
      } else if (packet.type == PacketType::FeaturePreview) {
        FeatureSnapshot decoded;
        if (readFeatureSnapshot(packet,decoded)&&featureReplies.accept(packet.sequence,millis())) {featureState=decoded;featureSeen=true;featureAt=millis();}
      } else if (packet.type == PacketType::Frame && packet.size == 19) {
        CanFrame frame; frame.bus = packet.payload[0]; frame.dlc = packet.payload[1];
        frame.flags = packet.payload[2]; frame.id = get32(packet.payload + 3);
        frame.timestampMs = get32(packet.payload + 7); std::memcpy(frame.data, packet.payload + 11, 8);
        if (!validFrame(frame)) continue;
        frames[frameWrite++ % 32] = frame; if (frameCount < 32) ++frameCount;
      } else bridgeReply.accept(packet);
    }
  }
}
static bool linked() { return statusSeen && uint32_t(millis() - statusAt) <= kStaleMs; }
static bool sendPacket(const Packet& packet);
static bool send(const Command& command, uint16_t seq) {
  return sendPacket(commandPacket(seq, command));
}
static bool sendPacket(const Packet& packet) {
  const uint16_t seq=packet.sequence;
  uint8_t wire[kWireCapacity]; const size_t length = encodePacket(packet, wire, sizeof(wire));
  // With only bounded commands, never block on a congested or faulty UART.
  const bool sent=length && bridge.availableForWrite() >= int(length) && bridge.write(wire, length) == length;
  if(sent&&packet.type==PacketType::Command&&packet.size==6){
    const auto op=Operation(packet.payload[0]);
    if(op==Operation::GetFeaturePreview||op==Operation::SetFeaturePreview)featureReplies.expect(op==Operation::SetFeaturePreview,seq,millis());
    if(op==Operation::GetBusinessSnapshot)businessReplies.expect(false,seq,millis());
    if(op==Operation::GetAdvancedSnapshot)advancedReplies.expect(false,seq,millis());
  }
  if(sent&&packet.type==PacketType::AdvancedConfig){advancedReplies.expect(true,seq,millis());businessReplies.expect(true,seq,millis());}
  if(sent&&packet.type==PacketType::BusinessConfig)businessReplies.expect(true,seq,millis());
  return sent;
}
static bool exchangePacket(const Packet& packet,PacketType expected=PacketType::Result,
                           uint32_t timeout=kSettingsAckMs){
  bridgeReply.begin(packet.sequence,latest.bootId,expected);
  if(!sendPacket(packet)){bridgeReply.cancel();return false;}
  const uint32_t started=millis();
  while(bridgeReply.pending()&&uint32_t(millis()-started)<timeout){
    receive();
    if(bridgeReply.pending())delay(1);
  }
  return bridgeReply.finish();
}
static bool transact(const Command& command){
  return exchangePacket(commandPacket(uint16_t(++sequence),command));
}
static bool transactBusiness(const BusinessSettings& next){
  return exchangePacket(businessConfigurationPacket(next,uint16_t(++sequence)));
}
static bool transactAdvanced(const AdvancedSettings& settings,bool restore=false){
  const auto seq=uint16_t(++sequence);
  return exchangePacket(restore?
      portRestorePacket(savedBusinessValid?savedBusiness:businessState.settings,settings,businessState.generation,seq):
      advancedConfigurationPacket(settings,seq));
}
static void loadAdvanced(){Preferences p;uint8_t raw[kAdvancedSettingsSize+4]{};if(!p.begin("port-advanced",true))return;
  const bool read=p.getBytesLength("params")==sizeof(raw)&&p.getBytes("params",raw,sizeof(raw))==sizeof(raw);p.end();
  savedAdvancedValid=read&&get32(raw+kAdvancedSettingsSize)==crc32(raw,kAdvancedSettingsSize)&&readAdvancedSettings(raw,kAdvancedSettingsSize,savedAdvanced);if(savedAdvancedValid)savedAdvanced.disarm();
}
static bool readAdvancedHex(const String& value,AdvancedSettings& out){if(value.length()!=2*kAdvancedSettingsSize)return false;uint8_t raw[kAdvancedSettingsSize]{};
  auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
  for(size_t n=0;n<sizeof(raw);++n){int a=digit(value[2*n]),b=digit(value[2*n+1]);if(a<0||b<0)return false;raw[n]=(a<<4)|b;}return readAdvancedSettings(raw,sizeof(raw),out);
}
static void loadBusiness(){
  Preferences p;uint8_t raw[kBusinessSettingsSize+4]{};
  if(p.begin("port-business",true)){
    const bool read=p.getBytesLength("params")==sizeof(raw)&&p.getBytes("params",raw,sizeof(raw))==sizeof(raw);p.end();
    savedBusinessValid=read&&get32(raw+kBusinessSettingsSize)==crc32(raw,kBusinessSettingsSize)&&readBusinessSettings(raw,kBusinessSettingsSize,savedBusiness);
    if(savedBusinessValid)savedBusiness.disarm();
  }
}
static bool readBusinessHex(const String& value,BusinessSettings& out){
  if(value.length()!=2*kBusinessSettingsSize)return false;uint8_t raw[kBusinessSettingsSize]{};
  auto digit=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
  for(size_t n=0;n<sizeof(raw);++n){int a=digit(value[2*n]),b=digit(value[2*n+1]);if(a<0||b<0)return false;raw[n]=uint8_t((a<<4)|b);}
  return readBusinessSettings(raw,sizeof(raw),out);
}
static bool parseNumber(const String& value, uint32_t& out) {
  if (value.isEmpty() || value.length() > 10) return false;
  uint64_t number = 0;
  for (size_t i = 0; i < value.length(); ++i) {
    if (value[i] < '0' || value[i] > '9') return false;
    number = number * 10 + unsigned(value[i] - '0');
    if (number > 0xffffffffull) return false;
  }
  out = uint32_t(number); return true;
}
static String statusJson() {
  // The 500 ms endpoint is shared by phones and the car. Append numeric
  // fields in place, with no floating point or intermediate JSON documents.
  String json;
  const bool compact=server.header("X-Dashboard-Compact")=="1";
  json.reserve(compact?640:1280);
  json = "{\"simulation\":false,\"linked\":"; json += linked() ? "true" : "false";
  if(compact)json+=",\"compact\":true";
  else{
    json += ",\"ssid\":"; json += quotedApName();
    json += ",\"version\":\""; json += port_c3_version; json += '"';
  }
  json += ",\"status_age_ms\":";
  if(statusSeen)json+=uint32_t(millis()-statusAt);else json+="null";
  json += ",\"boot_id\":"; json += latest.bootId;
  if(!compact){
    json += ",\"uptime_ms\":"; json += latest.uptimeMs;
    json += ",\"bench_jumper\":"; json += latest.benchJumper ? "true" : "false";
    json += ",\"capture\":"; json += latest.capture ? "true" : "false";
  }
  json += ",\"profile\":"; json += uint8_t(latest.profile);
  json += ",\"ap_valid\":"; json += latest.apValid ? "true" : "false";
  json += ",\"speed_valid\":"; json += latest.speedValid ? "true" : "false";
  json += ",\"gear_valid\":"; json += latest.gear >= 1 && latest.gear <= 4 ? "true" : "false";
  json += ",\"gear\":"; json += latest.gear;
  json += ",\"ap_state\":"; json += latest.apState;
  if(!compact){
    json += ",\"hands_on\":"; json += latest.handsOnState;
    json += ",\"noa_phase\":"; json += latest.noaPhase;
  }
  json += ",\"speed_kph\":";
  const int32_t raw=latest.speedKphX100;
  const uint32_t speed=raw<0?0u-uint32_t(raw):uint32_t(raw);
  if(raw<0)json+='-';
  json+=speed/100;json+='.';if(speed%100<10)json+='0';json+=speed%100;
  if(!compact){
    json += ",\"link_errors\":"; json += latest.linkErrors;
    json += ",\"stream_dropped\":"; json += latest.streamDropped;
    json += ",\"c3_link_errors\":"; json += decoder.counters.crcErrors + decoder.counters.malformed + decoder.counters.overflow;
  }
  json += ",\"buses\":[";
  for (uint8_t b = 0; b < kBusCount; ++b) {
    if (b) json += ',';
    const auto& bus = latest.buses[b];
    json += "{\"index\":"; json += b;
    json += ",\"mode\":"; json += uint8_t(bus.mode);
    json += ",\"bitrate\":"; json += bus.bitrate;
    if(!compact){
      json += ",\"rx\":"; json += bus.rx;
      json += ",\"tx\":"; json += bus.tx;
      json += ",\"errors\":"; json += bus.errors;
      json += ",\"dropped\":"; json += bus.dropped;
    }
    json += ",\"last_rx_age_ms\":";
    if(bus.lastRxAgeMs==kUnknownAge)json+="null";else json+=bus.lastRxAgeMs;
    if(!compact){
      json += ",\"last_id\":"; json += bus.lastId;
      json += ",\"epoch\":"; json += bus.epoch;
    }
    json+='}';
  }
  json+=']';
  route_ble::appendStatus(json,linked()&&server.header("X-Dashboard-Screen")=="home");
  json+='}';
  return json;
}
static String framesJson() {
  String json = "[";
  for (uint32_t i = 0; i < frameCount; ++i) {
    if (i) json += ',';
    const auto& f = frames[(frameWrite - frameCount + i) % 32];
    json += "{\"bus\":" + String(f.bus) + ",\"id\":" + String(f.id);
    json += ",\"dlc\":" + String(f.dlc) + ",\"flags\":" + String(f.flags);
    json += ",\"timestamp_ms\":" + String(f.timestampMs) + ",\"data\":\"";
    char hex[3];
    for (unsigned j = 0; j < f.dlc; ++j) { snprintf(hex, sizeof(hex), "%02X", f.data[j]); json += hex; }
    json += "\"}";
  }
  return json + ']';
}
static String featuresJson() {
  String json;json.reserve(850);
  const bool fresh=linked()&&featureSeen&&uint32_t(millis()-featureAt)<=kStaleMs;
  json="{\"supported\":";json+=featureSeen?"true":"false";
  json+=",\"linked\":";json+=fresh?"true":"false";
  json+=",\"vehicle\":"+String(featureState.settings.config.vehicle);
  json+=",\"turn_signal\":"+String(featureState.settings.config.turnSignal);
  json+=",\"auto_blinker_preview\":";json+=featureState.settings.config.preview?"true":"false";
  json+=",\"buses\":[";
  for(unsigned n=0;n<3;++n){if(n)json+=',';json+=String(featureState.settings.config.buses[n]);}
  json+="],\"delay_ms\":"+String(featureState.settings.delayMs);
  json+=",\"stabilize_seconds\":"+String(featureState.settings.stabilizationSeconds);
  json+=",\"generation\":"+String(featureState.generation);
  json+=",\"observed_frames\":"+String(featureState.observed);
  json+=",\"decisions\":"+String(featureState.decisions);
  json+=",\"last_decision_at_ms\":"+String(featureState.lastDecisionAt);
  json+=",\"last_token\":"+String(featureState.lastToken);
  json+=",\"snapshot_ms\":"+String(featureState.at);
  json+=",\"last_direction\":"+String(featureState.lastDirection);
  json+=",\"ap_fresh\":";json+=featureState.apFresh?"true":"false";
  json+=",\"noa_phase\":"+String(featureState.noaPhase);
  json+=",\"armed\":";json+=featureState.armed?"true":"false";
  json+=",\"preview_supported\":"+String(featureState.previewSupported);
  json+=",\"actuators\":"+String(featureState.actuators);return json+'}';
}
static String businessJson(){
  String j;j.reserve(2100);const bool fresh=linked()&&businessSeen&&uint32_t(millis()-businessAt)<=kStaleMs;
  j="{\"supported\":";j+=businessSeen?"true":"false";j+=",\"linked\":";j+=fresh?"true":"false";j+=",\"settings\":{";
  for(unsigned n=0;n<uint8_t(BusinessField::Count);++n){if(n)j+=',';j+='"';j+=kBusinessFields[n].key;j+="\":";j+=businessState.settings.values[n];}
  j+="},\"generation\":"+String(businessState.generation)+",\"snapshot_ms\":"+String(businessState.at)+",\"observed_frames\":"+String(businessState.observed);
  j+=",\"decisions\":"+String(businessState.decisions)+",\"preview_supported\":"+String(kBusinessPreviewMask)+",\"actuators\":0,\"last_features\":"+String(businessState.lastFeatures);
  j+=",\"last_decision_ms\":"+String(businessState.lastAt)+",\"ap_state\":"+String(businessState.apState)+",\"ap_fresh\":";j+=businessState.apFresh?"true":"false";
  j+=",\"last_frame\":{\"id\":"+String(businessState.last.id)+",\"dlc\":"+String(businessState.last.dlc)+",\"bus\":"+String(businessState.last.bus)+",\"data\":\"";
  for(unsigned n=0;n<businessState.last.dlc;++n){char b[3];snprintf(b,sizeof(b),"%02X",businessState.last.data[n]);j+=b;}j+="\"},\"counts\":[";
  for(unsigned n=0;n<uint8_t(Feature::Count);++n){if(n)j+=',';j+=businessState.counts[n];}j+="],\"reasons\":[";
  for(unsigned n=0;n<uint8_t(Feature::Count);++n){if(n)j+=',';j+=businessState.reasons[n];}j+="]}";return j;
}
template<size_t N> static void sendSchema(const uint8_t (&data)[N]){
  server.sendHeader("Content-Encoding","gzip");
  server.sendHeader("Cache-Control","no-store");
  server.send_P(200,"application/json",reinterpret_cast<const char*>(data),N);
}
static String advancedJson(){String j;j.reserve(1536);j="{\"supported\":";j+=advancedSeen?"true":"false";j+=",\"linked\":";j+=(linked()&&advancedSeen&&uint32_t(millis()-advancedAt)<=kStaleMs)?"true":"false";j+=",\"settings\":{";
  for(unsigned n=0;n<unsigned(AdvancedField::Count);++n){if(n)j+=',';j+='"';j+=kAdvancedFields[n].key;j+="\":";j+=advancedState.settings.values[n];}
  j+="},\"generation\":"+String(advancedState.generation)+",\"snapshot_ms\":"+String(advancedState.at)+",\"counts\":[";
  for(unsigned n=0;n<10;++n){if(n)j+=',';j+=String(advancedState.counts[n]);}return j+"],\"blinker_busy\":"+String(advancedState.blinkerBusy)+",\"input_active\":"+String(advancedState.inputActive)+",\"window_pending\":"+String(advancedState.windowPending)+",\"h_phase\":"+String(advancedState.hPhase)+",\"h_raw\":"+String(advancedState.hRaw)+'}';}
static bool localOrigin(){const String host=server.hostHeader();const bool address=host=="192.168.4.1"||(mdnsReady&&host==kLocalDomain)||(stationEnabled&&WiFi.status()==WL_CONNECTED&&host==WiFi.localIP().toString());return address&&(!server.hasHeader("Origin")||server.header("Origin")==String("http://")+host);}
static bool transactAction(const BusinessAction& action){
  return exchangePacket(businessActionPacket(action,uint16_t(++sequence)));
}
static bool buttonActionsReady() {
  return s3xy::enabled() && linked() && businessSeen &&
      uint32_t(millis()-businessAt)<=kStaleMs && businessState.settings[BusinessField::Vehicle];
}
static bool saveButtonControls(bool enabled, bool actions) {
  Preferences p;
  const uint8_t value = enabled | (actions << 1);
  if (!p.begin("port-controls", false)) return false;
  const bool ok = p.putUChar("buttons", value) == 1 && p.getUChar("buttons", 255) == value;
  p.end();
  if (ok) {
    bleEnabled = enabled;
    bleActionsEnabled = actions;
  }
  return ok;
}
static void serviceButtons(){
  s3xy::Event event;unsigned budget=4;
  while(budget--&&s3xy::pop(event)){
    if(!event.action)continue;bleLastAt=millis();bleLastAction=event.action;bleLastResult=255;
    if(bleActionsSuspended||!bleActionsEnabled||!buttonActionsReady()){bleLastResult=254;continue;}
    BusinessAction action{latest.bootId,businessState.generation,bridgeBoot,event.gesture.session,event.gesture.token,
      uint16_t(millis()-event.gesture.at),event.slot,uint8_t(event.gesture.gesture),event.action};
    if(!businessActionValid(action)){bleLastResult=253;continue;}
    bleLastResult=transactAction(action)?uint8_t(bridgeReply.code):252;
    // Refresh before another gesture can use a generation changed by a toggle.
    businessSeen=false;businessPoll.invalidate();
  }
}
static bool transactResearch(const ResearchCommand& command){
  if(!exchangePacket(researchCommandPacket(command,uint16_t(++sequence)),PacketType::ResearchData))return false;
  const uint8_t kind=command.op==5?2:command.op==6?3:1;
  return bridgeReply.code!=ResultCode::Ok || bridgeReply.data.payload[1]==kind;
}
static String researchJson(){const auto* d=bridgeReply.data.payload;String j="{\"supported\":true,";
  if(d[1]==1){const char* names[]={"session","seen","stored","archive_dropped","pre_overwritten","filtered","auto_rejected","auto_merged","pre_capacity","archive_capacity","memory_bytes"};
    j+="\"kind\":\"metadata\",\"mode\":"+String(d[2])+",\"active\":";j+=(d[3]&1)?"true":"false";j+=",\"collecting\":";j+=(d[3]&2)?"true":"false";j+=",\"full\":";j+=(d[3]&4)?"true":"false";j+=",\"allocation_failed\":";j+=(d[3]&8)?"true":"false";
    for(unsigned n=0;n<11;++n)j+=String(",\"")+names[n]+"\":"+String(get32(d+4+4*n));return j+",\"pre_count\":"+String(get16(d+48))+",\"segments\":"+String(d[50])+",\"auto_bus\":"+String(d[51])+'}';}
  j+="\"kind\":\"";j+=d[1]==2?"records":"segments";j+="\",\"session\":"+String(get32(d+4))+",\"index\":"+String(get32(d+8))+",\"total\":"+String(get32(d+12))+",\"rows\":[";
  for(unsigned n=0;n<d[2];++n){if(n)j+=',';const auto* r=d+20+n*d[3];
    if(d[1]==2){j+="{\"timestamp_ms\":"+String(get32(r))+",\"source_ms\":"+String(get32(r+4))+",\"epoch\":"+String(get32(r+8))+",\"id\":"+String(get16(r+12))+",\"segment\":"+String(r[14])+",\"bus\":"+String(r[15])+",\"dlc\":"+String(r[16])+",\"flags\":"+String(r[17])+",\"kind\":"+String(r[18])+",\"label\":"+String(r[19])+",\"data\":\"";
      for(unsigned b=0;b<r[16];++b){char h[3];snprintf(h,sizeof(h),"%02X",r[20+b]);j+=h;}j+="\"}";}
    else{j+="{\"trigger_ms\":"+String(get32(r))+",\"first\":"+String(get32(r+4))+",\"count\":"+String(get32(r+8))+",\"events\":"+String(get32(r+12))+",\"label\":"+String(r[16])+",\"truncated\":";j+=(r[17]&1)?"true":"false";j+=",\"complete\":";j+=(r[17]&2)?"true":"false";j+='}';}}
  return j+"]}";
}
static void researchHttp(uint8_t operation){
  if(operation==255&&!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
  for(int n=0;n<server.args();++n)for(int k=0;k<n;++k)if(server.argName(n)==server.argName(k)){server.send(400,"application/json","{\"error\":\"duplicate_field\"}");return;}
  if(!linked()){server.send(503,"application/json","{\"error\":\"rp2350_offline\"}");return;}
  ResearchCommand command;command.op=operation;uint32_t value=0;bool ok=true;
  if(operation==255){ok=localOrigin()&&parseNumber(server.arg("op"),value)&&value<=4;command.op=value;
    const char* names[]={"mode","bus","pre","post","session","label"};for(const auto* name:names)if(server.hasArg(name)){uint32_t parsed=0;ok=ok&&parseNumber(server.arg(name),parsed);if(!std::strcmp(name,"mode")){ok=ok&&parsed<=5;command.mode=parsed;}else if(!std::strcmp(name,"bus")){ok=ok&&parsed<=2;command.bus=parsed;}else if(!std::strcmp(name,"pre")){ok=ok&&parsed<=5000;command.preMs=parsed;}else if(!std::strcmp(name,"post")){ok=ok&&parsed<=60000;command.postMs=parsed;}else if(!std::strcmp(name,"session"))command.session=parsed;else{ok=ok&&parsed<=5;command.label=parsed;}}
    for(int n=0;n<server.args();++n){const String name=server.argName(n);bool known=name=="op";for(auto* allowed:names)known|=name==allowed;ok=ok&&known;}
  }else if(operation>=5){uint32_t session=0,index=0;ok=server.args()==2&&parseNumber(server.arg("session"),session)&&parseNumber(server.arg("index"),index);command.session=session;command.index=index;}
  else ok=server.args()==0;
  ResearchCommand verified;ok=ok&&readResearchCommand(researchCommandPacket(command,0),verified);
  if(!ok){server.send(400,"application/json","{\"error\":\"invalid_research_command\"}");return;}
  if(!transactResearch(command)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}
  if(bridgeReply.code==ResultCode::StorageError){server.send(500,"application/json","{\"error\":\"settings_save_failed\"}");return;}
  if(bridgeReply.code!=ResultCode::Ok){server.send(409,"application/json","{\"error\":\"research_rejected_stop_before_export\"}");return;}
  server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",researchJson());
}
static String buttonsJson(){String j=s3xy::json();if(j.endsWith("}"))j.remove(j.length()-1);
  j+=",\"actions_armed\":";j+=(!bleActionsSuspended&&bleActionsEnabled&&buttonActionsReady())?"true":"false";
  j+=",\"actions_saved\":";j+=bleActionsEnabled?"true":"false";
  j+=",\"action_supported\":"+String(kBusinessActionMask)+",\"last_action\":"+String(bleLastAction)+",\"last_result\":"+String(bleLastResult)+",\"last_action_ms\":"+String(bleLastAt)+",\"actuators\":0}";return j;}
static bool transactSystem(const SystemCommand& command){
  if(!exchangePacket(systemCommandPacket(command,uint16_t(++sequence)),PacketType::SystemState))return false;
  const uint8_t kind=command.op==10?2:command.op==13?3:1;
  return bridgeReply.code!=ResultCode::Ok || bridgeReply.data.payload[1]==kind;
}
static String systemJson(){const auto* d=bridgeReply.data.payload;String j="{\"supported\":true,\"boot_id\":"+String(get32(d+4));
  if(d[1]>=2){j+=String(",\"kind\":\"")+(d[1]==3?"boot":"journal")+"\",\"index\":"+String(get32(d+8))+",\"total\":"+String(get32(d+12))+",\"rows\":[";for(unsigned n=0;n<d[2];++n){if(n)j+=',';const auto* r=d+20+24*n;j+="{\"at_ms\":"+String(get32(r))+",\"first\":"+String(get32(r+4))+",\"second\":"+String(get32(r+8))+",\"epoch\":"+String(get32(r+12))+",\"bus\":"+String(r[16])+",\"kind\":"+String(r[17])+'}';}return j+"]}";}
  const char* names[]={"uptime_ms","logger_session","logger_seen","logger_queued","logger_dropped","journal_total","journal_count","free_heap"};for(unsigned n=0;n<8;++n)j+=String(",\"")+names[n]+"\":"+String(get32(d+8+4*n));
  j+=",\"logger\":";j+=(d[2]&2)?"true":"false";j+=",\"logger_mask\":";j+=d[3];
  j+=",\"kind\":\"status\",\"hold\":";j+=(d[2]&1)?"true":"false";j+=",\"execution\":";j+=(d[2]&16)?"true":"false";j+=",\"journal\":";j+=(d[2]&4)?"true":"false";j+=",\"ota\":";j+=(d[2]&8)?"true":"false";
  j+=",\"silent_supported\":";j+=(d[2]&64)?"true":"false";j+=",\"silent\":";j+=(d[2]&32)?"true":"false";
  j+=",\"vehicle_test_supported\":";j+=(d[2]&128)?"true":"false";
  j+=",\"can_tx\":[";for(unsigned n=40;n<43;++n){if(n>40)j+=',';j+=String(d[n]);}j+="],\"can_rx\":[";for(unsigned n=43;n<46;++n){if(n>43)j+=',';j+=String(d[n]);}return j+"],\"uart_tx\":"+String(d[46])+",\"uart_rx\":"+String(d[47])+",\"bench_pin\":"+String(d[48])+'}';
}
static void systemHttp(bool mutation,bool journal=false,bool bootCapture=false){if(mutation&&!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
  SystemCommand c;bool ok=true;uint32_t op=0,arg=0;
  if(mutation){ok=(server.args()==1||server.args()==2)&&parseNumber(server.arg("op"),op)&&op<=14&&op!=0&&op!=4&&op!=10&&op!=13;
    if(op==14)ok=ok&&server.args()==2&&server.hasArg("argument");
    if(server.args()==2)ok=ok&&parseNumber(server.arg("argument"),arg);
    c={uint8_t(op),arg,latest.bootId};
  }
  else if(journal){ok=server.args()==1&&parseNumber(server.arg("index"),arg);c={uint8_t(bootCapture?13:10),arg,latest.bootId};}else ok=server.args()==0;
  if(mutation)for(int n=0;n<server.args();++n)ok=ok&&(server.argName(n)=="op"||server.argName(n)=="argument");
  SystemCommand checked;ok=ok&&readSystemCommand(systemCommandPacket(c,0),checked);for(int n=0;n<server.args();++n)for(int k=0;k<n;++k)if(server.argName(n)==server.argName(k))ok=false;
  if(!ok){server.send(400,"application/json","{\"error\":\"invalid_system_command\"}");return;}if(!linked()){server.send(503,"application/json","{\"error\":\"rp2350_offline\"}");return;}
  if(!transactSystem(c)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}if(bridgeReply.code==ResultCode::StorageError){server.send(500,"application/json","{\"error\":\"settings_save_failed\"}");return;}if(bridgeReply.code!=ResultCode::Ok){server.send(409,"application/json","{\"error\":\"system_conditions_not_met\"}");return;}server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",systemJson());
}
struct StationSettings {
  uint8_t enabled = 0;
  char ssid[33]{};
  char password[64]{};
};

struct HotspotSettings {
  char name[33]{};
  char password[64]{};
  uint8_t onboardingVersion = 1;
};
static constexpr char kInitialHotspotName[] = "TCAN";
static constexpr char kInitialHotspotPassword[] = "admin123456";
static bool hotspotPasswordRequired() { return apPassword == kInitialHotspotPassword; }
static bool saveHotspotSettings(const String& name, const String& password);

static bool validHotspotName(const String& name) {
  return name.length() >= 1 && name.length() <= 32 &&
      validUtf8Label(name.c_str(), name.length());
}

static bool validHotspotPassword(const String& password) {
  if (password.length() < 8 || password.length() > 63) return false;
  for (size_t i = 0; i < password.length(); ++i) {
    const auto c = uint8_t(password[i]);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

static bool loadHotspotSettings() {
  Preferences p;
  if (!p.begin("tesla-port", false)) return false;
  HotspotSettings saved;
  if (p.getBytesLength("ap-config") == sizeof(saved) &&
      p.getBytes("ap-config", &saved, sizeof(saved)) == sizeof(saved) &&
      saved.onboardingVersion == 1 &&
      !saved.name[32] && !saved.password[63] &&
      validHotspotName(saved.name) && validHotspotPassword(saved.password)) {
    ssid = saved.name;
    apPassword = saved.password;
    p.end();
    return true;
  }
  // One-time migration: older layouts and blank devices enter the same onboarding.
  p.end();
  ssid = kInitialHotspotName;
  apPassword = kInitialHotspotPassword;
  return saveHotspotSettings(ssid, apPassword);
}

static bool saveHotspotSettings(const String& name, const String& password) {
  Preferences p;
  if (!p.begin("tesla-port", false)) return false;
  HotspotSettings next, check;
  name.toCharArray(next.name, sizeof(next.name));
  password.toCharArray(next.password, sizeof(next.password));
  const bool ok = p.putBytes("ap-config", &next, sizeof(next)) == sizeof(next) &&
      p.getBytes("ap-config", &check, sizeof(check)) == sizeof(check) &&
      !std::memcmp(&next, &check, sizeof(next));
  p.end();
  return ok;
}
static void loadStationSettings();
#include "wifi_networks.inc"
static bool clearSettings(bool clearBle=false){const char* spaces[]={"port-business","port-advanced","port-wifi","tesla-port","port-controls","port-s3xy","port-nav"};for(auto name:spaces){if(!clearBle&&(!std::strcmp(name,"port-s3xy")||!std::strcmp(name,"port-nav")))continue;Preferences p;if(!p.begin(name,false))return false;const bool ok=p.clear();p.end();if(!ok)return false;}return true;}
static void telemetryHttp(){uint32_t page=0;if(server.args()!=1||!parseNumber(server.arg("page"),page)||page>1){server.send(400,"application/json","{\"error\":\"invalid_page\"}");return;}
  if(!linked()){server.send(503,"application/json","{\"error\":\"rp2350_offline\"}");return;}
  const auto packet=commandPacket(uint16_t(++sequence),{Operation::GetTelemetry,0,page});
  if(!exchangePacket(packet,PacketType::Telemetry,500)||bridgeReply.code!=ResultCode::Ok||
     bridgeReply.data.payload[1]!=page){
    server.send(504,"application/json","{\"error\":\"telemetry_timeout\"}");return;
  }
  const auto* d=bridgeReply.data.payload;String j="{\"supported\":true,\"generation\":"+String(get32(d+4))+",\"page\":"+String(page)+",\"rows\":[";for(unsigned n=0;n<d[2];++n){if(n)j+=',';const uint32_t age=get32(d+12+n*8);j+="{\"name\":\""+String(kTelemetryFields[24*page+n])+"\",\"value\":"+String(int32_t(get32(d+8+n*8)))+",\"age_ms\":"+(age==0xffffffffu?String("null"):String(age))+'}';}server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",j+"]}");
}
static void managementRoutes(){
  server.on("/api/system/boot",HTTP_GET,[]{systemHttp(false,true,true);});
  server.on("/api/telemetry",HTTP_GET,telemetryHttp);
  server.on("/api/system/rp",HTTP_GET,[]{systemHttp(false);});server.on("/api/system/rp",HTTP_POST,[]{systemHttp(true);});server.on("/api/system/journal",HTTP_GET,[]{systemHttp(false,true);});
  server.on("/api/wifi",HTTP_GET,[]{server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",wifiJson());});
  server.on("/api/wifi",HTTP_POST,stationHttp);
  server.on("/api/wifi/scan",HTTP_GET,[]{stationScanHttp(false);});
  server.on("/api/wifi/scan",HTTP_POST,[]{stationScanHttp(true);});
  server.on("/api/system/c3",HTTP_GET,[]{
    // Read allocator statistics only on the diagnostics endpoint.
    const auto free=ESP.getFreeHeap();
    const auto minimum=ESP.getMinFreeHeap();
    const auto largest=ESP.getMaxAllocHeap();
    String json;json.reserve(352);
    json="{\"supported\":true,\"free_heap\":";json+=free;
    json+=",\"min_free_heap\":";json+=minimum;
    json+=",\"largest_free_block\":";json+=largest;
    json+=",\"ble_radio\":";json+=s3xy::radioActive()?"true":"false";
    json+=",\"ap_active\":";json+=(WiFi.getMode()&WIFI_AP)?"true":"false";
    json+=",\"http_deferred\":";json+=server.deferred;
    json+=",\"http_slow_500ms\":";json+=server.slow;
    json+=",\"http_longest_ms\":";json+=server.longestMs;
    if(WiFi.status()==WL_CONNECTED){json+=",\"wifi_rssi_dbm\":";json+=WiFi.RSSI();}
    json+=",\"uptime_ms\":";json+=millis();
    json+=",\"reset_pending\":";json+=resetToken?"true":"false";
    json+=",\"restart_pending\":";json+=c3RestartAt?"true":"false";
    json+=",\"error\":\"";json+=maintenanceError;json+="\"}";
    server.sendHeader("Cache-Control","no-store");
    server.send(200,"application/json",json);
  });
  server.on("/api/system/c3",HTTP_POST,[]{if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}uint32_t op=0;
    if(server.args()!=1||!parseNumber(server.arg("op"),op)||op<1||op>3){server.send(400,"application/json","{\"error\":\"invalid_reset\"}");return;}if(resetToken||c3RestartAt){server.send(409,"application/json","{\"error\":\"maintenance_busy\"}");return;}
    if(op>=2&&(!linked()||!transactSystem({1,0,latest.bootId})||bridgeReply.code!=ResultCode::Ok||!transactSystem({12,0,latest.bootId})||bridgeReply.code!=ResultCode::Ok)){server.send(409,"application/json","{\"error\":\"rp_reset_failed\"}");return;}
    bleActionsSuspended=true;maintenanceError="";
    if(op==3){s3xy::Request request;request.op=s3xy::Op::ResetAll;request.token=esp_random();if(!request.token)request.token=1;if(!s3xy::request(request)){server.send(409,"application/json","{\"error\":\"ble_worker_busy\"}");return;}resetToken=request.token;resetStarted=millis();}
    else if(op==2){if(!clearSettings()){server.send(500,"application/json","{\"error\":\"settings_clear_failed\"}");return;}c3RestartAt=millis()+500;}
    else c3RestartAt=millis()+500;
    server.send(202,"application/json","{\"ok\":true,\"queued\":true}");
  });
}
#include "ota_http.inc"
static bool pollSnapshot(SnapshotPoll& poll,Operation op,bool background){
  return poll.due(millis(),background) && send({op,0,0},uint16_t(++sequence));
}
static void requestSnapshot(SnapshotPoll& poll,Operation op,const bool& seen,const uint32_t& at,bool once=false){
  receive();
  const uint32_t started=millis();
  // A home read shares the rate limiter, without renewing the editor lease.
  if(!once)poll.request(started);
  if(!linked()||uploadStarted||!pollSnapshot(poll,op,once))return;
  // Home has no next periodic read. If this request started a new query,
  // give its CRC/sequence-checked reply the same bounded wait as a cold read.
  const uint32_t boot=latest.bootId,previous=at;
  while((!seen||(once&&at==previous)||uint32_t(millis()-at)>kStaleMs) && latest.bootId==boot &&
        uint32_t(millis()-started)<80){
    receive();delay(1);
  }
}
static bool networkMaintenanceActive(){return c3Trial || updateArmed || uploadStarted || resetToken || c3RestartAt;}
static void serviceHotspotClosure() {
  if (!apReady) return;
  if (route_ble::pending() || hotspotPasswordRequired() || !stationEnabled || WiFi.status()!=WL_CONNECTED ||
      c3Trial || updateArmed || uploadStarted || resetToken || c3RestartAt) {
    apCloseAt = 0;
    return;
  }
  // Leave time for the phone to display the LAN address before disconnecting it.
  if (!apCloseAt) apCloseAt = millis() + 30000;
  if (int32_t(millis()-apCloseAt)>=0 && WiFi.mode(WIFI_STA)) {
    apReady = false;
    apCloseAt = 0;
  }
}
static bool onManagementHotspot() {
  return apReady && localOrigin() &&
      server.client().localIP() == WiFi.softAPIP();
}

static void configureHotspotRoutes() {
  server.on("/api/wifi/ap", HTTP_GET, [] {
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", "{\"ssid\":" + quotedApName() +
        ",\"password_change_required\":" + (hotspotPasswordRequired() ? "true" : "false") +
        ",\"editable\":" + (onManagementHotspot() ? "true" : "false") + '}');
  });
  server.on("/api/wifi/ap", HTTP_POST, [] {
    server.sendHeader("Cache-Control", "no-store");
    if (!localOrigin() || !onManagementHotspot()) {
      server.send(403, "application/json", "{\"error\":\"hotspot_only\"}");
      return;
    }
    if (resetToken || c3RestartAt || updateArmed || uploadStarted || c3Trial) {
      server.send(409, "application/json", "{\"error\":\"maintenance_busy\"}");
      return;
    }
    uint32_t length = 0;
    if (!server.header("Content-Type").startsWith("application/x-www-form-urlencoded") ||
        !parseNumber(server.header("Content-Length"), length) || !length || length > 300 ||
        server.args() != 2 || !server.hasArg("ssid") || !server.hasArg("password")) {
      server.send(400, "application/json", "{\"error\":\"invalid_hotspot_form\"}");
      return;
    }
    const String name = server.arg("ssid");
    String password = server.arg("password");
    if (!validHotspotName(name)) {
      server.send(400, "application/json", "{\"error\":\"invalid_hotspot_name\"}");
      return;
    }
    if (password.isEmpty()) password = apPassword;
    if (!validHotspotPassword(password)) {
      server.send(400, "application/json", "{\"error\":\"invalid_hotspot_password\"}");
      return;
    }
    if (password == kInitialHotspotPassword) {
      server.send(400, "application/json", "{\"error\":\"change_hotspot_password_first\"}");
      return;
    }
    if (name == ssid && password == apPassword) {
      server.send(200, "application/json", "{\"ok\":true,\"restarting\":false}");
      return;
    }
    if (!saveHotspotSettings(name, password)) {
      server.send(500, "application/json", "{\"error\":\"hotspot_save_failed\"}");
      return;
    }
    server.send(202, "application/json", "{\"ok\":true,\"restarting\":true}");
    c3RestartAt = millis() + 1000;
  });
}

static bool navEditable() {
  return onManagementHotspot() && !hotspotPasswordRequired() && !networkMaintenanceActive()
    && linked() && latest.gear==1;
}
static void navHttp(){
  server.sendHeader("Cache-Control","no-store");
  if(server.method()==HTTP_POST){
    if(!navEditable()){server.send(403,"application/json","{}");return;}
    uint32_t length=0;
    if(!server.header("Content-Type").startsWith("application/x-www-form-urlencoded")||
       !parseNumber(server.header("Content-Length"),length)||!length||length>96){
      server.send(400,"application/json","{}");return;
    }
    const String action=server.arg("action");
    const bool forget=action=="forget";
    String vin=server.arg("vin");vin.trim();vin.toUpperCase();
    if(!server.hasArg("action")||server.args()!=(forget?1:2)||
       (!forget&&(action!="pair"||!server.hasArg("vin")||
       (vin.length()&&(vin.length()!=17||!route_monitor::validVin(vin.c_str())))||
       (!vin.length()&&!route_ble::configured())))){
      server.send(400,"application/json","{}");return;
    }
    if(bleEnabled||route_ble::pending()||!route_ble::schedule(vin,forget)){
      server.send(409,"application/json","{}");return;
    }
  }
  server.send(server.method()==HTTP_POST?202:200,"application/json",route_ble::stateJson(navEditable(),bleEnabled));
}
static void configureHttp() {
  const char* headers[] = {"Origin", "Content-Type", "Content-Length","X-Dashboard-Screen","X-Dashboard-Compact"};
  server.collectHeaders(headers, sizeof(headers)/sizeof(headers[0]));
  server.on("/api/navigation", HTTP_GET, navHttp);
  server.on("/api/navigation", HTTP_POST, navHttp);
  server.on("/", HTTP_GET, [] {
    server.sendHeader("Content-Encoding", "gzip"); server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html; charset=utf-8", reinterpret_cast<const char*>(dashboard_gz), sizeof(dashboard_gz));
  });
  server.on("/api/status", HTTP_GET, [] {
    // A slow HTTP header can outlast a UART status interval. Consume any
    // pending CRC-checked packets before deciding whether the RP is offline.
    receive();
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", statusJson());
  });
  server.on("/api/frames", HTTP_GET, [] { server.send(200, "application/json", framesJson()); });
  server.on("/api/research",HTTP_GET,[]{researchHttp(0);});
  server.on("/api/research",HTTP_POST,[]{researchHttp(255);});
  server.on("/api/research/page",HTTP_GET,[]{researchHttp(5);});
  server.on("/api/research/segments",HTTP_GET,[]{researchHttp(6);});
  server.on("/api/advanced/schema",HTTP_GET,[]{sendSchema(advanced_schema_gz);});
  server.on("/api/advanced",HTTP_GET,[]{
    requestSnapshot(advancedPoll,Operation::GetAdvancedSnapshot,advancedSeen,advancedAt);
    server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",advancedJson());});
  server.on("/api/advanced",HTTP_POST,[]{
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    AdvancedSettings settings;if(server.args()!=1||!readAdvancedHex(server.arg("settings"),settings)){server.send(400,"application/json","{\"error\":\"advanced_invalid\"}");return;}
    if(!linked()||!advancedSeen||uint32_t(millis()-advancedAt)>kStaleMs){server.send(503,"application/json","{\"error\":\"advanced_offline\"}");return;}
    if(!transactAdvanced(settings)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}
    if(bridgeReply.code==ResultCode::StorageError){server.send(500,"application/json","{\"applied\":true,\"error\":\"settings_save_failed\"}");return;}
    if(bridgeReply.code!=ResultCode::Ok){server.send(409,"application/json","{\"error\":\"advanced_rejected\"}");return;}
    server.send(200,"application/json","{\"ok\":true,\"saved\":true}");
  });
  server.on("/api/action",HTTP_POST,[]{
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    uint32_t action=0;if(server.args()!=1||!parseNumber(server.arg("action"),action)||action>=32||!(kBusinessActionMask&(1u<<action))){server.send(400,"application/json","{\"error\":\"invalid_action\"}");return;}
    if(!linked()||!businessSeen||uint32_t(millis()-businessAt)>kStaleMs){server.send(503,"application/json","{\"error\":\"business_offline\"}");return;}
    const bool bleSaved=action!=22||!bleActionsEnabled||saveButtonControls(bleEnabled,false);
    if(action==22&&!bleSaved)bleActionsSuspended=true;
    BusinessAction a{latest.bootId,businessState.generation,bridgeBoot,0x80000000u,++webActionToken,0,0,1,uint8_t(action)};
    if(!transactAction(a)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}
    businessPoll.invalidate();advancedPoll.invalidate();
    if(bridgeReply.code==ResultCode::StorageError||!bleSaved){server.send(500,"application/json","{\"error\":\"settings_save_failed\"}");return;}
    server.send(bridgeReply.code==ResultCode::Ok?200:409,"application/json",bridgeReply.code==ResultCode::Ok?"{\"ok\":true,\"execution_controlled_by_silent_test\":true}":"{\"error\":\"action_conditions_not_met\"}");
  });
  server.on("/api/buttons/log.csv",HTTP_GET,[]{server.sendHeader("Cache-Control","no-store");server.send(200,"text/csv",s3xy::logCsv());});
  server.on("/api/buttons",HTTP_GET,[]{server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",buttonsJson());});
  server.on("/api/buttons",HTTP_POST,[]{
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    uint32_t op=0,slot=0,found=0,enabled=0;bool ok=parseNumber(server.arg("op"),op)&&op<=15;
    const bool needsSlot=(op>=3&&op<=7)||op==10||op==11||op==13;
    if(needsSlot)ok=ok&&parseNumber(server.arg("slot"),slot)&&slot<3;
    if(op==3)ok=ok&&parseNumber(server.arg("found"),found)&&found<8;
    if(op==11||op==12)ok=ok&&parseNumber(server.arg("enabled"),enabled)&&enabled<=1;
    const int expected=op==3||op==10||op==11?3:op==7?5:needsSlot||op==12?2:1;
    if(server.args()!=expected)ok=false;
    for(int n=0;n<server.args();++n)for(int k=0;k<n;++k)if(server.argName(n)==server.argName(k))ok=false;
    s3xy::Request request;request.op=op<=7?s3xy::Op(op):op==10?s3xy::Op::Rename:op==11?s3xy::Op::Auto:op==12?s3xy::Op::AutoMaster:op==13?s3xy::Op::Handshake:op==14?s3xy::Op::ResetAll:s3xy::Op::ClearLog;
    request.slot=slot;request.found=found;request.enabled=enabled;
    if(op==10){const String name=server.arg("name");ok=ok&&name.length()<sizeof(request.name)&&server.hasArg("name");if(ok)std::memcpy(request.name,name.c_str(),name.length()+1);ok=ok&&s3xyNameValid(request.name);}
    if(op==7)for(unsigned n=0;n<3;++n){uint32_t value=0;ok=ok&&parseNumber(server.arg(n==0?"single":n==1?"double":"long"),value)&&value<=16&&(!value||(kBusinessActionMask&(1u<<value)));request.actions[n]=value;}
    if(!ok){server.send(400,"application/json","{\"error\":\"invalid_button_request\"}");return;}
    if(op==8&&(route_ble::configured()||!buttonActionsReady())){server.send(409,"application/json","{\"error\":\"business_not_ready\"}");return;}
    if(op!=8&&op!=9&&!s3xy::request(request)){server.send(409,"application/json","{\"error\":\"worker_busy\"}");return;}
    if((op==0||op==1||op==8||op==9||op==14)&&
       !saveButtonControls(op==1||op==8||(op==9&&bleEnabled),op==8||(op==1&&bleActionsEnabled))){
      if(op==9||op==14||op==0)bleActionsSuspended=true;
      server.send(500,"application/json","{\"error\":\"settings_save_failed\"}");return;
    }
    if(op==0||op==1||op==8||op==9)bleActionsSuspended=false;
    server.send(202,"application/json","{\"ok\":true,\"queued\":true}");
  });
  server.on("/api/business/schema",HTTP_GET,[]{sendSchema(business_schema_gz);});
  server.on("/api/business",HTTP_GET,[]{
    requestSnapshot(businessPoll,Operation::GetBusinessSnapshot,businessSeen,businessAt,server.header("X-Dashboard-Screen")=="home");
    server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",businessJson());});
  server.on("/api/business",HTTP_POST,[]{
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    if(!linked()||!businessSeen||uint32_t(millis()-businessAt)>kStaleMs){server.send(503,"application/json","{\"error\":\"business_offline\"}");return;}
    BusinessSettings next;if(server.args()!=1||!readBusinessHex(server.arg("settings"),next)){server.send(400,"application/json","{\"error\":\"invalid_business_settings\"}");return;}
    if(!transactBusiness(next)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}
    if(bridgeReply.code==ResultCode::StorageError){server.send(500,"application/json","{\"applied\":true,\"error\":\"settings_save_failed\"}");return;}
    if(bridgeReply.code!=ResultCode::Ok){server.send(409,"application/json","{\"error\":\"business_rejected\"}");return;}
    server.send(200,"application/json","{\"ok\":true,\"code\":0,\"saved\":true}");
  });
  server.on("/api/features",HTTP_GET,[]{
    requestSnapshot(featurePoll,Operation::GetFeaturePreview,featureSeen,featureAt);
    server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",featuresJson());});
  server.on("/api/feature-preview",HTTP_POST,[]{
    if(!localOrigin()){
      server.send(403,"application/json","{\"error\":\"origin\"}");return;
    }
    if(!linked()){server.send(503,"application/json","{\"error\":\"rp2350_offline\"}");return;}
    if(!featureSeen||uint32_t(millis()-featureAt)>kStaleMs){server.send(409,"application/json","{\"error\":\"feature_unavailable\"}");return;}
    uint32_t argument=0;Command checked;
    if(server.args()!=1||!parseNumber(server.arg("argument"),argument)||
       !readCommand(commandPacket(0,{Operation::SetFeaturePreview,0,argument}),checked)){
      server.send(400,"application/json","{\"error\":\"invalid_preview_settings\"}");return;
    }
    if(!transact(checked)){server.send(504,"application/json","{\"error\":\"rp2350_timeout\"}");return;}
    String body="{\"ok\":";body+=bridgeReply.code==ResultCode::Ok?"true":"false";
    body+=",\"code\":"+String(uint8_t(bridgeReply.code))+'}';
    server.send(bridgeReply.code==ResultCode::Ok?200:409,"application/json",body);
  });
  server.on("/api/command", HTTP_POST, [] {
    // Web UI is served only at this local AP address. Reject cross-origin and
    // DNS-rebinding form submissions; CLI clients may omit Origin.
    if (!localOrigin()) {
      server.send(403, "application/json", "{\"error\":\"origin\"}"); return;
    }
    if (!linked()) { server.send(503, "application/json", "{\"error\":\"rp2350_offline\"}"); return; }
    uint32_t op = 0, bus = 0, argument = 0;
    if (!parseNumber(server.arg("op"), op) || !parseNumber(server.arg("bus"), bus) ||
        !parseNumber(server.arg("argument"), argument) || op < 1 || op > 6 || bus > 255) {
      server.send(400, "application/json", "{\"error\":\"invalid_argument\"}"); return;
    }
    Command command{Operation(op), uint8_t(bus), argument}, checked;
    if (!readCommand(commandPacket(0, command), checked)) {
      server.send(400, "application/json", "{\"error\":\"invalid_command\"}"); return;
    }
    if (!transact(command)) { server.send(504, "application/json", "{\"error\":\"rp2350_timeout\"}"); return; }
    String body = "{\"ok\":"; body += bridgeReply.code == ResultCode::Ok ? "true" : "false";
    body += ",\"code\":" + String(uint8_t(bridgeReply.code)) + '}';
    server.send(bridgeReply.code == ResultCode::Ok ? 200 : 409, "application/json", body);
  });
  managementRoutes();configureHotspotRoutes();configureUpdates();
  server.onNotFound([] { server.send(404, "text/plain", "Not found"); });
  server.begin();
}
void setup() {
  Serial.begin(115200);
  bridgeBoot=esp_random();if(!bridgeBoot)bridgeBoot=1;
  setupTrial();
  {
    Preferences p;
    if(p.begin("port-controls",true)){
      const uint8_t value=p.getUChar("buttons",0);
      bleEnabled=value==1||value==3;
      bleActionsEnabled=value==3;
      p.end();
    }
  }
  bridge.setRxBufferSize(8192);bridge.setTxBufferSize(512);
  bridge.begin(921600, SERIAL_8N1, PORT_C3_UART_RX, PORT_C3_UART_TX);
  ssid = kInitialHotspotName;
  loadBusiness();loadAdvanced();
  if (!loadHotspotSettings()) {
    Serial.println("AP credential persistence failed; retry after reboot");
    return;
  }
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  WiFi.setHostname(kLocalHostname);
  loadStationSettings();
  if (hotspotPasswordRequired()) {
    stationEnabled = false; stationSsid = ""; stationPass = "";
    stationProfiles = {};
    if (!persistStationProfiles(stationProfiles)) {
      Serial.println("Initial WiFi settings reset failed; retry after reboot");
      return;
    }
  }
  WiFi.mode(stationEnabled?WIFI_AP_STA:WIFI_AP);
  const IPAddress address(192,168,4,1);
  if (!WiFi.softAPConfig(address, address, IPAddress(255,255,255,0)) || !WiFi.softAP(ssid.c_str(), apPassword.c_str())) {
    Serial.println("WiFi AP failed"); return;
  }
  apReady = true;
  if(stationEnabled && !hotspotPasswordRequired())connectStation(stationProfiles.preferred);
  if(bleEnabled)(void)s3xy::request({s3xy::Op::On});
  else route_ble::load();
  configureHttp();
  mdnsReady = MDNS.begin(kLocalHostname);
  if (mdnsReady) {
    MDNS.setInstanceName("Tesla CAN management");
    if (!MDNS.addService("http", "tcp", 80)) Serial.println("mDNS HTTP discovery unavailable; hostname remains enabled");
  } else {
    MDNS.end();
    Serial.println("mDNS unavailable; use the management IP address");
  }
}
void loop() {
  // Credentials remain discoverable when the USB console is opened after boot.
  if (apReady && Serial && !consoleConnected) printConnectionInfo();
  consoleConnected = bool(Serial);
  serviceUpdate();
  receive();
  route_ble::suspend(networkMaintenanceActive()||(route_ble::pending()&&(!linked()||latest.gear!=1)));
  if(apReady||stationEnabled)server.handleClient();
  receive();
  const bool buttonsActive=bleEnabled&&s3xy::radioActive();
  if(buttonsActive)serviceButtons();
  // Network state changes are measured in seconds. Keep the millisecond
  // loop free for UART, OTA and HTTP without slowing the status feed.
  static uint32_t lastNetworkCheck=0;
  const uint32_t now=millis();
  if(uint32_t(now-lastNetworkCheck)>=100){
    lastNetworkCheck=now;
    if(stationEnabled||stationApplyPending||wifiScanning)serviceStationNetworks();
    if(apReady && stationEnabled)serviceHotspotClosure();
  }
  if(linked()&&!uploadStarted){
    const bool migrating=!restoreConsidered&&(savedBusinessValid||savedAdvancedValid);
    pollSnapshot(featurePoll,Operation::GetFeaturePreview,false);
    pollSnapshot(businessPoll,Operation::GetBusinessSnapshot,migrating||buttonsActive);
    pollSnapshot(advancedPoll,Operation::GetAdvancedSnapshot,migrating);
  }
  if(businessSeen&&advancedSeen&&!restoreConsidered){
    restoreConsidered=true;
    if((savedBusinessValid||savedAdvancedValid)&&businessState.settings[BusinessField::Vehicle]==0&&businessState.settings[BusinessField::PreviewMask]==0)
      (void)transactAdvanced(savedAdvanced,true);
  }
  if(resetToken){bool ok=false;if(s3xy::completed(resetToken,ok)){resetToken=0;if(ok&&clearSettings(true))c3RestartAt=millis()+500;else maintenanceError="factory_reset_failed";}else if(uint32_t(millis()-resetStarted)>20000){resetToken=0;maintenanceError="ble_reset_timeout";}}
  if(c3RestartAt&&int32_t(millis()-c3RestartAt)>=0)ESP.restart();
  delay(1);
}
