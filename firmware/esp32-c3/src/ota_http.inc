// SPDX-License-Identifier: GPL-3.0-or-later
// Included after the core0 HTTP/UART helpers. No upload callback runs on CAN core.
static uint8_t updateArmed=0;static uint32_t updateArmAt=0,updateSession=0,updateOffset=0;
static uint32_t updateArmEpoch=0;
// The final C3 upload can carry the already verified RP build and its own
// expected build. Persist the authorization only when committing that image.
static uint32_t armRpBuild=0,armC3Build=0;
struct PairResumePlan {uint32_t slot=0,rpBuild=0,c3Build=0;};
static PairResumePlan pairResume;
static uint8_t pairResumeState=0; // 0 none, 1 pending, 2 complete, 3 failed
static uint32_t resumeStarted=0,resumeNext=0,resumeRequestedBoot=0;
static bool clearPairResume(){
  Preferences p;
  if(!p.begin("port-ota",false))return false;
  const bool ok=!p.isKey("pairResume")||p.remove("pairResume");p.end();return ok;
}
static void cancelPairResume(bool failed){
  if(pairResumeState==1){pairResumeState=failed?3:0;clearPairResume();}
  else if(!failed&&pairResumeState==3)pairResumeState=0;
}
static bool uploadOk=false,uploadFinished=false,uploadStarted=false;static String uploadError;
static int uploadRpError=-1,uploadRpResult=-1;
static uint8_t updateHeaderBytes[64];static size_t updateHeaderUsed=0;static UpdateHeader uploadHeader;
static esp_ota_handle_t c3Ota=0;static const esp_partition_t* c3Target=nullptr;static mbedtls_sha256_context uploadSha;
static bool c3Trial=false;static uint32_t c3TrialAt=0;static const esp_partition_t* c3Previous=nullptr;
static bool transactUpdate(uint8_t op,uint32_t session=0,uint32_t offset=0,const uint8_t* data=nullptr,size_t size=0){
  const bool query=op==0||op==kReadUpdateVersion;
  const auto packet=updateRequestPacket(op,query?0:latest.bootId,session,offset,data,size,uint16_t(++sequence));
  return exchangePacket(packet,PacketType::UpdateState,1500)&&bridgeReply.code==ResultCode::Ok&&
         bridgeReply.data.payload[0]==(op==kReadUpdateVersion?2:1);
}
static uint32_t pairedVersionBoot=0;
static bool pairedVersionKnown=false,pairedVersionMatches=false;
static bool readRpUpdateInfo(){
  if(!linked())return false;
  bool versioned=transactUpdate(kReadUpdateVersion);
  // Older RP firmware explicitly rejects op 6. Do not retry link timeouts.
  if(!versioned&&!(bridgeReply.acknowledged&&bridgeReply.code==ResultCode::Invalid&&transactUpdate(0)))return false;
  const auto* data=bridgeReply.data.payload;
  char version[16]{};
  if(versioned)snprintf(version,sizeof(version),"%u.%u.%u",unsigned(data[32]),unsigned(data[33]),unsigned(data[34]));
  pairedVersionBoot=get32(data+4);pairedVersionKnown=true;
  pairedVersionMatches=versioned&&strcmp(version,port_c3_version)==0;
  return true;
}
static bool pairedFirmwareReady(){
  if(!pairedVersionKnown||pairedVersionBoot!=latest.bootId){
    if(!readRpUpdateInfo()||pairedVersionBoot!=latest.bootId)return false;
  }
  return pairedVersionMatches;
}
// One timestamp per board and OTA slot. A rollback looks up the old slot,
// never the time of the upload that just failed its trial.
static const char* updateTimeKey(uint8_t board,uint32_t slot){
  if(board==1)return slot==0x10002000?"rpTimeA":slot==0x10200000?"rpTimeB":nullptr;
  if(board==2)return slot==ESP_PARTITION_SUBTYPE_APP_OTA_0?"c3TimeA":
                     slot==ESP_PARTITION_SUBTYPE_APP_OTA_1?"c3TimeB":nullptr;
  return nullptr;
}
static void rememberUpdateTime(){
  const uint8_t board=uploadHeader.target;
  const char* key=updateTimeKey(board,board==1?get32(bridgeReply.data.payload+20):uint32_t(c3Target->subtype));
  if(!key)return;
  // The browser supplies wall time even when the C3 is offline. Only record
  // the commit after verification. Missing time must clear a previous stamp.
  const uint32_t elapsed=uint32_t(millis()-updateArmAt)/1000;
  Preferences p;
  if(p.begin("port-ota",false)){
    p.putUInt(key,updateArmEpoch&&elapsed<=UINT32_MAX-updateArmEpoch?updateArmEpoch+elapsed:0);
    p.end();
  }
}
static uint32_t updateTime(uint8_t board,uint32_t slot,uint32_t build){
  const char* key=updateTimeKey(board,slot);
  Preferences p;
  if(!key||!build||!p.begin("port-ota",true))return 0;
  const uint32_t epoch=p.getUInt(key,0);
  p.end();
  return epoch>=build?epoch:0;
}
static bool confirmRpHeld(){
  return linked() && transactSystem({0,0,0}) && bridgeReply.held();
}
// Only run after C3's boot trial succeeded. No browser or Wi-Fi is needed.
// The persisted plan binds restoration to these exact two verified images.
static void servicePairResume(){
  if(pairResumeState!=1||c3Trial||uploadStarted||updateArmed||c3RestartAt)return;
  const uint32_t now=millis();
  if(!resumeStarted){if(!now)return;resumeStarted=now;}
  if(uint32_t(now-resumeStarted)>90000){cancelPairResume(true);return;}
  if(resumeNext&&int32_t(now-resumeNext)<0)return;
  resumeNext=now+2000;
  if(!linked()||!readRpUpdateInfo())return;
  const auto* d=bridgeReply.data.payload;
  if(get32(d+4)!=latest.bootId||d[1]!=0||d[2]!=0)return;
  if(!pairedVersionMatches||get32(d+28)!=pairResume.rpBuild){cancelPairResume(true);return;}
  if(!transactSystem({0,0,0})||bridgeReply.code!=ResultCode::Ok||!bridgeReply.received)return;
  if(!bridgeReply.held()){
    if(clearPairResume())pairResumeState=2;
    return;
  }
  const uint32_t boot=latest.bootId;
  if(resumeRequestedBoot==boot)return;
  // Reboot restores the saved run/silent mode. A manual Resume command forces
  // silent mode, so it cannot replace this step.
  if(transactSystem({3,0,boot})&&bridgeReply.code==ResultCode::Ok)resumeRequestedBoot=boot;
}
static void updateAbort(){if(uploadStarted){if(uploadHeader.target==2&&c3Ota)esp_ota_abort(c3Ota);else if(uploadHeader.target==1)(void)transactUpdate(4,updateSession);}c3Ota=0;uploadStarted=false;mbedtls_sha256_free(&uploadSha);}
static bool uploadFail(const char* error){if(!uploadError.length()){uploadError=error;uploadRpError=bridgeReply.received&&bridgeReply.data.type==PacketType::UpdateState?bridgeReply.data.payload[2]:-1;uploadRpResult=bridgeReply.acknowledged?int(bridgeReply.code):-1;}uploadOk=false;updateAbort();return false;}
static bool updateBytes(const uint8_t* data,size_t size){if(!uploadOk)return false;
  while(updateHeaderUsed<64&&size){updateHeaderBytes[updateHeaderUsed++]=*data++;--size;}
  if(updateHeaderUsed<64)return true;
  if(!uploadStarted){if(!readUpdateHeader(updateHeaderBytes,64,uploadHeader)||uploadHeader.target!=updateArmed)return uploadFail("wrong_board_or_header");
    updateOffset=0;updateSession=esp_random();if(!updateSession)updateSession=1;
    if(uploadHeader.target==1){if(!transactUpdate(1,updateSession,0,updateHeaderBytes,64))return uploadFail("rp_begin_rejected_partition_or_hold");}
    else{c3Target=esp_ota_get_next_update_partition(nullptr);const auto* current=esp_ota_get_running_partition();if(!c3Target||c3Target->address==current->address||uploadHeader.size>c3Target->size||esp_ota_begin(c3Target,uploadHeader.size,&c3Ota)!=ESP_OK)return uploadFail("c3_ota_begin_failed");}
    mbedtls_sha256_init(&uploadSha);mbedtls_sha256_starts_ret(&uploadSha,0);uploadStarted=true;
  }
  if(size>uploadHeader.size-updateOffset)return uploadFail("image_too_long");
  while(size){const size_t amount=size>224?224:size;
    if(uploadHeader.target==1){if(!transactUpdate(2,updateSession,updateOffset,data,amount))return uploadFail("rp_chunk_rejected");}
    else if(esp_ota_write(c3Ota,data,amount)!=ESP_OK)return uploadFail("c3_ota_write_failed");
    mbedtls_sha256_update_ret(&uploadSha,data,amount);data+=amount;size-=amount;updateOffset+=amount;
  }
  return true;
}
static bool finishUpdate(){if(!uploadOk)return false;if(!uploadStarted||updateOffset!=uploadHeader.size)return uploadFail("image_incomplete");uint8_t sha[32];mbedtls_sha256_finish_ret(&uploadSha,sha);mbedtls_sha256_free(&uploadSha);if(std::memcmp(sha,uploadHeader.sha,32))return uploadFail("image_digest");
  if(uploadHeader.target==1){if(!transactUpdate(3,updateSession))return uploadFail("rp_commit_failed");}
  else{
    if(esp_ota_end(c3Ota)!=ESP_OK){c3Ota=0;return uploadFail("c3_image_invalid");}c3Ota=0;
    uint8_t page[512];mbedtls_sha256_init(&uploadSha);mbedtls_sha256_starts_ret(&uploadSha,0);
    for(uint32_t n=0;n<uploadHeader.size;n+=sizeof(page)){const uint32_t amount=uploadHeader.size-n<sizeof(page)?uploadHeader.size-n:sizeof(page);if(esp_partition_read(c3Target,n,page,amount)!=ESP_OK)return uploadFail("c3_readback_failed");mbedtls_sha256_update_ret(&uploadSha,page,amount);delay(0);}
    mbedtls_sha256_finish_ret(&uploadSha,sha);mbedtls_sha256_free(&uploadSha);if(std::memcmp(sha,uploadHeader.sha,32))return uploadFail("c3_readback_digest");
    if(armRpBuild&&(!confirmRpHeld()||!readRpUpdateInfo()||get32(bridgeReply.data.payload+28)!=armRpBuild||bridgeReply.data.payload[1]!=0||bridgeReply.data.payload[2]!=0))return uploadFail("rp_build_not_confirmed");
    Preferences p;const auto* current=esp_ota_get_running_partition();bool saved=false;
    if(p.begin("port-ota",false)){
      const PairResumePlan plan{c3Target->address,armRpBuild,armC3Build};
      const bool resumeSaved=armRpBuild?p.putBytes("pairResume",&plan,sizeof(plan))==sizeof(plan):(!p.isKey("pairResume")||p.remove("pairResume"));
      saved=resumeSaved&&p.putUInt("previous",current->address)==4&&p.putUInt("trial",c3Target->address)==4&&p.putBool("attempted",false)==1;
      p.end();
    }
    if(!saved||esp_ota_set_boot_partition(c3Target)!=ESP_OK){clearPairResume();return uploadFail("c3_boot_selection_failed");}c3RestartAt=millis()+750;
  }
  uploadStarted=false;uploadFinished=true;updateArmed=0;return true;
}
static void setupTrial(){Preferences p;if(!p.begin("port-ota",false))return;const uint32_t previous=p.getUInt("previous",0),trial=p.getUInt("trial",0);const bool attempted=p.getBool("attempted",false);const auto* current=esp_ota_get_running_partition();
  esp_partition_iterator_t it=esp_partition_find(ESP_PARTITION_TYPE_APP,ESP_PARTITION_SUBTYPE_ANY,nullptr);while(it){const auto* part=esp_partition_get(it);if(part->address==previous&&part->address!=current->address)c3Previous=part;it=esp_partition_next(it);}
  if(trial&&current->address==trial&&c3Previous){if(attempted){esp_app_desc_t description;if(esp_ota_get_partition_description(c3Previous,&description)==ESP_OK&&esp_ota_set_boot_partition(c3Previous)==ESP_OK){p.remove("trial");p.remove("pairResume");p.end();ESP.restart();return;}}
    if(p.putBool("attempted",true)==1){c3Trial=true;c3TrialAt=millis();esp_task_wdt_init(15,true);esp_task_wdt_add(nullptr);}}
  if(p.getBytesLength("pairResume")==sizeof(pairResume)){
    const bool loaded=p.getBytes("pairResume",&pairResume,sizeof(pairResume))==sizeof(pairResume);
    if(loaded&&pairResume.slot==current->address&&pairResume.c3Build==port_c3_build_epoch&&pairResume.rpBuild&&(!trial||c3Trial))pairResumeState=1;
    else p.remove("pairResume");
  }
  p.end();
}
static void serviceUpdate(){if(c3Trial){esp_task_wdt_reset();
    if(uint32_t(millis()-c3TrialAt)>10000&&apReady&&managementDhcpReady()&&ESP.getFreeHeap()>18000){Preferences p;if(p.begin("port-ota",false)){if(p.remove("trial")){c3Trial=false;esp_task_wdt_delete(nullptr);}p.end();}}
    else if(uint32_t(millis()-c3TrialAt)>13000&&c3Previous&&esp_ota_set_boot_partition(c3Previous)==ESP_OK){clearPairResume();ESP.restart();}
  }
  if(updateArmed&&uint32_t(millis()-updateArmAt)>60000&&!uploadStarted)updateArmed=0;
  servicePairResume();
}
static String updateInfoJson(){
  String j;
  j.reserve(336);
  j="{\"supported\":true,\"c3_version\":\"";j+=port_c3_version;
  j+="\",\"c3_build_epoch\":";j+=port_c3_build_epoch;
  j+=",\"c3_updated_epoch\":";j+=updateTime(2,esp_ota_get_running_partition()->subtype,port_c3_build_epoch);
  j+=",\"armed_target\":";j+=updateArmed;
  j+=",\"c3_trial\":";j+=c3Trial?"true":"false";
  j+=",\"resume_state\":";j+=pairResumeState;
  j+=",\"c3_rollback_available\":";j+=c3Previous?"true":"false";
  if(readRpUpdateInfo()){
    const auto* d=bridgeReply.data.payload;
    const uint32_t build=get32(d+28);
    if(d[0]==2){
      j+=",\"rp_version\":\"";j+=d[32];j+='.';j+=d[33];j+='.';j+=d[34];j+='"';
    }
    j+=",\"rp_build_epoch\":";j+=build;
    j+=",\"rp_updated_epoch\":";j+=updateTime(1,get32(d+24),build);
    j+=",\"rp_capabilities\":";j+=d[3];
    j+=",\"rp_state\":";j+=d[1];
    j+=",\"rp_error\":";j+=d[2];
  }else j+=",\"rp_capabilities\":0";
  j+='}';
  return j;
}
static void configureUpdates(){
  server.on("/api/update",HTTP_GET,[]{
    server.sendHeader("Cache-Control","no-store");
    server.send(200,"application/json",updateInfoJson());
  });
  server.on("/api/update/arm",HTTP_POST,[]{
    uint32_t target=0,epoch=0,rpBuild=0,c3Build=0;
    if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    const bool hasTime=server.hasArg("epoch");
    const bool pair=server.hasArg("rp_build")||server.hasArg("c3_build");
    if(server.args()!=1+unsigned(hasTime)+2*unsigned(pair)||!parseNumber(server.arg("target"),target)||target<1||target>2||
       (hasTime&&!parseNumber(server.arg("epoch"),epoch))||
       (pair&&(target!=2||!server.hasArg("rp_build")||!server.hasArg("c3_build")||
         !parseNumber(server.arg("rp_build"),rpBuild)||!rpBuild||!parseNumber(server.arg("c3_build"),c3Build)||!c3Build))){
      server.send(400,"application/json","{\"error\":\"invalid_target\"}");return;
    }
    if(c3Trial||uploadStarted||resetToken||c3RestartAt||!confirmRpHeld()){server.send(409,"application/json","{\"error\":\"hold_rp_before_update\"}");return;}
    if(pair&&(!readRpUpdateInfo()||bridgeReply.data.payload[0]!=2||bridgeReply.data.payload[1]!=0||bridgeReply.data.payload[2]!=0||get32(bridgeReply.data.payload+28)!=rpBuild)){
      server.send(409,"application/json","{\"error\":\"rp_build_not_confirmed\"}");return;
    }
    armRpBuild=rpBuild;armC3Build=c3Build;
    updateArmed=target;updateArmAt=millis();updateArmEpoch=epoch;route_ble::suspend(true);server.send(200,"application/json","{\"ok\":true,\"expires_seconds\":60}");
  });
  server.on("/api/update/rollback",HTTP_POST,[]{uint32_t target=0;if(!localOrigin()){server.send(403,"application/json","{\"error\":\"origin\"}");return;}
    if(server.args()!=1||!parseNumber(server.arg("target"),target)||target<1||target>2){server.send(400,"application/json","{\"error\":\"invalid_target\"}");return;}
    bool ok=!c3RestartAt&&confirmRpHeld()&&!uploadStarted&&!c3Trial;
    if(ok&&target==1)ok=transactUpdate(5);
    else if(ok){esp_app_desc_t description;ok=c3Previous&&esp_ota_get_partition_description(c3Previous,&description)==ESP_OK&&esp_ota_set_boot_partition(c3Previous)==ESP_OK;if(ok)c3RestartAt=millis()+500;}
    server.send(ok?200:409,"application/json",ok?"{\"ok\":true}":"{\"error\":\"rollback_unavailable_or_hold_required\"}");
  });
  server.on("/api/update",HTTP_POST,[]{String reply=uploadFinished?"{\"ok\":true,\"rebooting\":true}":String("{\"error\":\"")+uploadError+"\",\"received_bytes\":"+String(updateOffset)+",\"expected_bytes\":"+String(uploadHeader.size)+",\"rp_error\":"+String(uploadRpError)+",\"rp_result\":"+String(uploadRpResult)+"}";server.send(uploadFinished?200:409,"application/json",reply);},[]{auto& upload=server.upload();
    if(upload.status==UPLOAD_FILE_START){uploadOk=localOrigin()&&updateArmed&&uint32_t(millis()-updateArmAt)<=60000&&!uploadStarted&&confirmRpHeld();uploadError=uploadOk?"":"update_not_armed_or_hold_required";uploadFinished=false;updateHeaderUsed=0;updateOffset=0;uploadHeader={};uploadRpError=uploadRpResult=-1;}
    else if(upload.status==UPLOAD_FILE_WRITE){(void)updateBytes(upload.buf,upload.currentSize);}
    else if(upload.status==UPLOAD_FILE_END){if(finishUpdate())rememberUpdateTime();updateArmed=0;}
    else if(upload.status==UPLOAD_FILE_ABORTED){uploadFail("upload_aborted");updateArmed=0;}
  });
}
