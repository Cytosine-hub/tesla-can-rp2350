// SPDX-License-Identifier: GPL-3.0-or-later
// Called only from setup/loop. Scans and connection attempts never wait for a network.
static StationProfiles stationProfiles;
static uint8_t stationIndex=0;
static uint32_t stationAttemptAt=0, wifiScanAt=0, stationApplyAt=0;
static constexpr uint32_t kStationRetryMs=60000;
static uint32_t stationAutoAttempts=0, lastStationAutoAt=0;
static bool stationApplyPending=false, stationApplyManual=false;
static bool automaticAttempt=false, retryPaused=false;
static bool retryCurrentStation=false, wifiScanning=false;
static uint32_t seenLosses=0;
static String wifiScanResult="{\"scanning\":false,\"networks\":[]}";
static bool networkMaintenanceActive();
static String wifiQuoted(const String& value) {
  String out="\"";
  for(size_t i=0;i<value.length();++i) {
    const uint8_t c=value[i];
    if(c=='"'||c=='\\') {out+='\\';out+=char(c);}
    else if(c<32) {char b[7];snprintf(b,sizeof(b),"\\u%04x",c);out+=b;}
    else out+=char(c);
  }
  return out+'"';
}
static bool persistStationProfiles(const StationProfiles& next) {
  if(!next.valid()) return false;
  Preferences p;
  if(!p.begin("port-wifi",false)) return false;
  StationProfiles check;
  const bool ok=p.putBytes("networks",&next,sizeof(next))==sizeof(next) &&
      p.getBytes("networks",&check,sizeof(check))==sizeof(check) &&
      !std::memcmp(&next,&check,sizeof(next));
  if(ok) {p.remove("station");p.remove("ssid");p.remove("pass");}
  p.end(); return ok;
}
static void selectStation(uint8_t index){
  stationIndex=index;
  stationSsid=stationProfiles.entries[index].ssid;
  stationPass=stationProfiles.entries[index].password;
}
static void loadStationSettings() {
  Preferences p;
  if(!p.begin("port-wifi",true)) return;
  StationProfiles saved;
  const bool hasProfiles=p.getBytesLength("networks")!=0;
  if(p.getBytesLength("networks")==sizeof(saved) &&
      p.getBytes("networks",&saved,sizeof(saved))==sizeof(saved) && saved.valid()) stationProfiles=saved;
  else if(!hasProfiles) {
    // Migrate the previous single network without restarting first-use onboarding.
    StationSettings legacy;
    StationProfile entry;
    bool enabled=false;
    if(p.getBytesLength("station")==sizeof(legacy) &&
        p.getBytes("station",&legacy,sizeof(legacy))==sizeof(legacy) &&
        legacy.enabled<=1 && !legacy.ssid[32] && !legacy.password[63]) {
      std::memcpy(entry.ssid,legacy.ssid,sizeof(entry.ssid));
      std::memcpy(entry.password,legacy.password,sizeof(entry.password));enabled=legacy.enabled;
    } else {
      const String name=p.getString("ssid",""),pass=p.getString("pass","");
      if(name.length()<=32 && pass.length()<=63) {name.toCharArray(entry.ssid,33);pass.toCharArray(entry.password,64);}
    }
    if(stationProfiles.put(entry)) stationProfiles.enabled=enabled;
  }
  p.end();
  if(!hasProfiles) (void)persistStationProfiles(stationProfiles);
  stationEnabled=stationProfiles.enabled;
  if(stationProfiles.count)selectStation(stationProfiles.preferred);
}
// Arduino updates this bit on AP association and clears it after the last
// station leaves. No driver queries in the 100 ms loop or browser heartbeat.
static bool hotspotInUse(){
  return apReady && (WiFi.getStatusBits() & AP_HAS_CLIENT_BIT);
}
static bool stationOnline(){
  return stationEnabled && stationQuality.hadIp.load() && WiFi.status()==WL_CONNECTED;
}
static String wifiJson() {
  const bool connected=!stationApplyPending && stationOnline();
  const bool paused=stationEnabled && !connected && hotspotInUse();
  String j="{\"ap\":";j+=apReady?"true":"false";
  j+=",\"password_change_required\":";j+=hotspotPasswordRequired()?"true":"false";
  j+=",\"ap_close_seconds\":0"; // Legacy clients. No timed shutdown.
  j+=",\"station_enabled\":";j+=stationEnabled?"true":"false";
  j+=",\"station_retry_paused\":";j+=paused?"true":"false";
  j+=",\"station_connected\":";j+=connected?"true":"false";
  j+=",\"station_configured\":";j+=stationProfiles.count?"true":"false";
  j+=",\"boot_station_enabled\":";j+=stationProfiles.enabled?"true":"false";
  j+=",\"mdns_ready\":";j+=mdnsReady?"true":"false";
  j+=",\"local_hostname\":\""+String(kLocalDomain)+"\",\"station_ip\":"+wifiQuoted(connected?WiFi.localIP().toString():String(""));
  j+=",\"station_ssid\":"+wifiQuoted(stationEnabled?stationSsid:String(""))+",\"saved\":[";
  for(unsigned i=0;i<stationProfiles.count;++i) {
    if(i)j+=',';
    const auto& e=stationProfiles.entries[i];
    j+="{\"ssid\":"+wifiQuoted(e.ssid)+",\"secured\":"+(e.password[0]?String("true"):String("false"));
    j+=",\"connected\":";j+=(connected && stationSsid==e.ssid)?"true":"false";
    j+=",\"connecting\":";j+=(stationEnabled && !paused && !connected && stationSsid==e.ssid)?"true":"false";
    j+='}';
  }
  return j+"]}";
}
static void applyStationConnection(bool enabled) {
  stationEnabled = enabled;
  automaticAttempt = retryPaused = false;
  retryCurrentStation = false;
  seenLosses=stationQuality.losses.load();
  WiFi.disconnect(false,false);
  if(enabled){
    WiFi.mode(apReady ? WIFI_AP_STA : WIFI_STA);
    WiFi.begin(stationSsid.c_str(), stationPass.c_str());
  }else if(apReady){
    WiFi.mode(WIFI_AP);
  }
  // When disabling STA from the LAN, the hotspot service restores the AP
  // with its saved credentials in this same loop, without cycling WIFI_OFF.
}
static void connectStation(uint8_t index) {
  selectStation(index);
  stationAttemptAt=millis();
  applyStationConnection(true);
}
static void tryAutomaticStation(uint8_t index) {
  // Recheck the driver at boot and at retry deadlines, in case an association
  // event is still queued. If the client list is unavailable, defer this turn.
  if(!stationEnabled || !stationProfiles.count || stationOnline())return;
  if(apReady){
    wifi_sta_list_t clients{};
    if(hotspotInUse() || esp_wifi_ap_get_sta_list(&clients)!=ESP_OK || clients.num){
      stationAttemptAt=millis();
      return;
    }
  }
  connectStation(index);
  automaticAttempt=true;
  ++stationAutoAttempts;lastStationAutoAt=stationAttemptAt;
}
static void serviceStationNetworks() {
  // Acknowledge the persisted settings before disconnecting the HTTP client's network.
  if(stationApplyPending) {
    if(networkMaintenanceActive() || int32_t(millis()-stationApplyAt)<0) return;
    stationApplyPending=false;
    if(!stationProfiles.enabled) applyStationConnection(false);
    else if(stationApplyManual) connectStation(stationProfiles.preferred);
    else{
      // Enabling automatic mode and forgetting a network both respect direct clients.
      if(stationEnabled)WiFi.disconnect(false,false);
      stationEnabled=true;
      automaticAttempt=false;
      selectStation(stationProfiles.preferred);
      retryCurrentStation=true;stationAttemptAt=millis();
      tryAutomaticStation(stationIndex);
    }
    return;
  }
  if(wifiScanning) {
    int16_t count=WiFi.scanComplete();
    if(count==WIFI_SCAN_RUNNING && uint32_t(millis()-wifiScanAt)<20000) return;
    if(count==WIFI_SCAN_RUNNING) {esp_wifi_scan_stop();count=WIFI_SCAN_FAILED;}
    String j="{\"scanning\":false,\"failed\":";j+=count<0?"true":"false";j+=",\"networks\":[";
    String names[20];unsigned found=0;
    for(int i=0;i<count && i<80 && found<20;++i) {
      const String name=WiFi.SSID(i);if(!validHotspotName(name))continue;
      bool duplicate=false;for(unsigned k=0;k<found;++k)if(names[k]==name)duplicate=true;
      if(duplicate)continue;
      if(found)j+=',';names[found++]=name;
      j+="{\"ssid\":"+wifiQuoted(name)+",\"rssi\":"+String(WiFi.RSSI(i))+",\"secured\":";
      j+=WiFi.encryptionType(i)==WIFI_AUTH_OPEN?"false":"true";j+='}';
    }
    wifiScanResult=j+"]}";WiFi.scanDelete();wifiScanning=false;
    if(!stationEnabled)applyStationConnection(false); // scan temporarily enabled STA
  }
  if(!stationEnabled || !stationProfiles.count) return;
  // Count even a short-lived lease between two loop ticks. Repeated failed
  // associations do not increment losses or postpone the next retry.
  const uint32_t losses=stationQuality.losses.load();
  if(seenLosses!=losses){
    seenLosses=losses;retryCurrentStation=true;stationAttemptAt=stationQuality.lastLoss.load();
  }
  if(stationOnline()){automaticAttempt=retryPaused=false;return;}
  if(networkMaintenanceActive())return;
  if(hotspotInUse()){
    // A client can join while the driver is still looking for a saved SSID.
    // Cancel only our automatic attempt, never an explicit connection.
    if(automaticAttempt){
      automaticAttempt=false;
      WiFi.disconnect(false,false);
    }
    retryPaused=true;
    return;
  }
  if(retryPaused){
    retryPaused=false;
    stationAttemptAt=millis(); // Give a temporarily disconnected phone time to rejoin.
  }
  if(uint32_t(millis()-stationAttemptAt)<kStationRetryMs)return;
  tryAutomaticStation(retryCurrentStation ? stationIndex : (stationIndex+1)%stationProfiles.count);
}
static void stationHttp() {
  if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
  if(hotspotPasswordRequired()){server.send(409,"application/json","{\"error\":\"change_hotspot_password_first\"}");return;}
  if(networkMaintenanceActive() || wifiScanning || stationApplyPending){server.send(409,"application/json","{\"error\":\"maintenance_busy\"}");return;}
  if(server.args()<1 || server.args()>3 || server.arg("plain").length()>400){server.send(400,"application/json","{\"error\":\"invalid_wifi\"}");return;}
  for(int i=0;i<server.args();++i) for(int k=0;k<i;++k) if(server.argName(i)==server.argName(k)){server.send(400,"application/json","{\"error\":\"invalid_wifi\"}");return;}
  StationProfiles next=stationProfiles;
  const String op=server.arg("op"),name=server.arg("ssid");
  bool ok=false, reconnect=true;
  if(server.args()==2 && server.hasArg("op") && server.hasArg("ssid") && validHotspotName(name)) {
    const int index=next.find(name.c_str());
    if(op=="connect" && index>=0){next.preferred=uint8_t(index);next.enabled=1;ok=true;}
    if(op=="forget" && index>=0){ok=next.erase(name.c_str());reconnect=stationSsid==name;}
  } else if(server.args()==1 && server.hasArg("enabled")) {
    uint32_t enabled=0;ok=parseNumber(server.arg("enabled"),enabled)&&enabled<=1&&(!enabled||next.count);next.enabled=enabled;
  } else if(server.args()==3 && server.hasArg("enabled") && server.arg("enabled")=="1" && server.hasArg("ssid") && server.hasArg("password")) {
    const String password=server.arg("password");
    if(validHotspotName(name) && password.length()<=63) {
      StationProfile entry;name.toCharArray(entry.ssid,33);password.toCharArray(entry.password,64);
      if(next.find(name.c_str())<0 && next.count==3){server.send(409,"application/json","{\"error\":\"wifi_list_full\"}");return;}
      ok=next.put(entry);
    }
  }
  if(!ok || !next.valid()){server.send(400,"application/json","{\"error\":\"invalid_wifi\"}");return;}
  if(!persistStationProfiles(next)){server.send(500,"application/json","{\"error\":\"wifi_save_failed\"}");return;}
  stationProfiles=next;
  if(!next.enabled || reconnect){
    stationApplyPending=true;
    stationApplyManual=server.hasArg("ssid") && op!="forget";
    stationApplyAt=millis()+500;
  }
  else {const int current=next.find(stationSsid.c_str());stationIndex=current<0?next.preferred:uint8_t(current);}
  server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",wifiJson());
}
static void stationScanHttp(bool start) {
  if(start) {
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    if(hotspotPasswordRequired() || networkMaintenanceActive() || stationApplyPending){server.send(409,"application/json","{\"error\":\"maintenance_busy\"}");return;}
    if(server.args()!=0){server.send(400,"application/json","{\"error\":\"invalid_wifi\"}");return;}
    if(!wifiScanning) {
      automaticAttempt=false; // Explicit one-shot scan, including first-use setup.
      WiFi.mode(apReady?WIFI_AP_STA:WIFI_STA);
      if(WiFi.status()!=WL_CONNECTED)WiFi.disconnect(false,false);
      WiFi.scanDelete();wifiScanAt=millis();wifiScanning=true;
      WiFi.scanNetworks(true,false,false,120);
    }
  }
  server.sendHeader("Cache-Control","no-store");
  server.send(200,"application/json",wifiScanning?String("{\"scanning\":true,\"networks\":[]}"):wifiScanResult);
}
