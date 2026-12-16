// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "research_model.hpp"
#include "can_research_capture_pure.h"
#include "driver_monitor_capture_pure.h"
#include <cstdlib>
#include <memory>
#include <new>
namespace tesla_port {
enum class ResearchMode:uint8_t {Snapshot,Raw,AutoAlc,UlcConfirm,DriverMonitor,Timing};
struct ResearchRecord {uint32_t timestampMs=0,sourceMs=0,epoch=0;uint16_t id=0;uint8_t segment=0,bus=0,dlc=0,flags=0,kind=0,label=255;uint8_t data[8]{};};
static_assert(sizeof(ResearchRecord)==28);
struct ResearchSegment {uint32_t trigger=0,first=0,count=0,events=1;uint8_t label=255;bool truncated=false,complete=false;};
struct ResearchStatus {uint32_t session=1,seen=0,stored=0,archiveDropped=0,preOverwritten=0,filtered=0,autoRejected=0,autoMerged=0;uint16_t preCount=0;uint8_t segments=0,mode=0,autoBus=0;bool active=false,collecting=false,full=false,allocationFailed=false;};
// Core0-only bounded recorder. The RP target has no PSRAM: capacities are
// explicit and all truncation is observable. No flash, CAN or link I/O here.
template<size_t PreCapacity=1024,size_t ArchiveCapacity=8192> class ResearchCapture {
 public:
  void seedSession(uint32_t seed){if(!status_.active)status_.session=seed?seed:1;}
  void setIdleOptions(ResearchMode mode, uint8_t bus, uint16_t preMs, uint16_t postMs) {
    if (status_.active) return;
    status_.mode = uint8_t(mode);
    status_.autoBus = bus;
    preMs_ = preMs;
    postMs_ = postMs;
  }
  bool start(ResearchMode mode,uint32_t now,uint8_t autoBus=0,uint16_t preMs=2000,uint16_t postMs=5000){
    if(uint8_t(mode)>5||autoBus>2||preMs>5000||postMs>60000)return false;
    // Preserve a previous session (including a frozen export) until all
    // allocations needed by the new mode have succeeded.
    const bool hadStorage=bool(storage_);
    if(!storage_)storage_.reset(allocate<Storage>());
    if(!storage_){status_.allocationFailed=true;return false;}
    if(mode==ResearchMode::Snapshot){
      if(!latest_)latest_.reset(allocate<SnapshotCache>());
      if(!latest_){
        if(!hadStorage)storage_.reset();
        status_.allocationFailed=true;
        return false;
      }
      std::memset(latest_->seen,0,sizeof(latest_->seen));
    }else latest_.reset();
    const uint32_t session=status_.session+1;status_={};status_.session=session?session:1;status_.mode=uint8_t(mode);status_.autoBus=autoBus;status_.active=true;
    preMs_=mode==ResearchMode::UlcConfirm?3000:mode==ResearchMode::DriverMonitor?2000:preMs;
    postMs_=mode==ResearchMode::AutoAlc?2000:mode==ResearchMode::UlcConfirm?7000:mode==ResearchMode::DriverMonitor?5000:postMs;
    preHead_=0;started_=lastSnapshot_=now;segmentAt_=deadline_=0;snapshotPost_=0;alc_=researchAlcPersistenceInitialPure();lane_={};laneSeen_=false;
    for(auto& segment:segments_)segment={};
    return true;
  }
  bool release(){if(status_.active)return false;storage_.reset();status_.stored=status_.preCount=status_.segments=0;return true;}
  void stop(){
    status_.active=false;
    if(status_.collecting){segments_[status_.segments-1].complete=true;status_.collecting=false;}
    latest_.reset();  // Frozen export only reads the archive and segments.
  }
  bool reset(uint32_t now){const auto mode=ResearchMode(status_.mode);const bool active=status_.active;if(!start(mode,now,status_.autoBus,preMs_,postMs_))return false;if(!active)stop();return true;}
  bool mark(uint8_t label,uint32_t now,bool automatic=false){
    if(!storage_||!status_.active||status_.full||label>5)return false;
    if(status_.mode==uint8_t(ResearchMode::AutoAlc)&&label<2&&!automatic)return false;
    if(status_.collecting){if(automatic&&segments_[status_.segments-1].label<2){const uint32_t candidate=now+postMs_;if(int32_t(candidate-deadline_)>0)deadline_=candidate;++segments_[status_.segments-1].events;++status_.autoMerged;return true;}return false;}
    const unsigned limit=status_.mode==0?32:status_.mode==4?12:8;if(status_.segments>=limit){status_.full=true;return false;}
    auto& segment=segments_[status_.segments++];segment={};segment.trigger=now;segment.first=status_.stored;segment.label=label;segment.events=1;
    segmentAt_=now;deadline_=now+postMs_;snapshotPost_=0;status_.collecting=true;
    const uint32_t window=automatic?2000:status_.mode==0?preMs_:status_.mode==3?3000:status_.mode==4?2000:5000;
    const auto plan=researchRawCopyPlanPure(storage_->pre,PreCapacity,preHead_,status_.preCount,now,window,ArchiveCapacity-status_.stored);
    segment.truncated=plan.truncated||uint32_t(now-started_)<window||(status_.preOverwritten&&status_.preCount&&uint32_t(now-storage_->pre[preHead_].timestampMs)<window);
    for(uint32_t n=0;n<plan.count;++n)append(storage_->pre[(plan.ringStart+n)%PreCapacity]);
    if(status_.mode==0)snapshot(now,false);
    return true;
  }
  bool action(uint8_t action,uint32_t now){if(action==7)return reset(now);const uint8_t label=action==3?2:action==4?0:action==5?1:action==6?3:255;return label<4&&mark(label,now);}
  void observe(const CanFrame& f,uint32_t now){
    if(!status_.active||!storage_||!validFrame(f)||f.flags||f.id>0x7ff||!f.epoch)return;
    ++status_.seen;
    const bool targeted=status_.mode==3?!researchUlcConfirmTargetIdPure(f.id):status_.mode==4?!driver_monitor_capture_pure::targetFrame(f.bus,uint16_t(f.id)):false;
    if(targeted){++status_.filtered;return;}
    if(latest_){
      const size_t index=f.bus*kIdsPerBus+f.id;
      auto& entry=latest_->entries[index];
      entry.at=f.timestampMs;entry.epoch=f.epoch;
      std::memcpy(entry.data,f.data,8);
      latest_->dlc[index]=f.dlc;
      latest_->seen[index/32]|=uint32_t(1)<<(index%32);
      return;
    }
    const auto record=makeRecord(f,now,0);pre(record);if(status_.collecting)append(record);
    if(status_.mode==2&&f.bus==status_.autoBus){
      if(f.id==0x239){lane_=dasLane239DecodePure(f.data,f.dlc);laneSeen_=true;laneAt_=now;}
      if(f.id==0x399&&f.dlc>=7){const auto event=researchAlcPersistenceStepPure(alc_,das399ReadAlcPure(f.data,f.dlc),now,300);
        if(event.kind!=RESEARCH_ALC_NONE){const bool close=event.kind==RESEARCH_ALC_CLOSE;
          if(close||(laneSeen_&&uint32_t(now-laneAt_)<=1000&&dasLeftResearchLaneQualifiedPure(lane_)))mark(close?1:0,now,true);else ++status_.autoRejected;}}
    }
  }
  void proposal(const CanFrame& f,uint32_t now,bool accepted){proposalKind(f,now,accepted?2:3);}
  void proposalKind(const CanFrame& f,uint32_t now,uint8_t kind){if(!status_.active||!storage_||status_.mode!=5||!validFrame(f)||f.flags)return;auto record=makeRecord(f,now,kind);pre(record);if(status_.collecting)append(record);}
  void service(uint32_t now){
    if(!status_.active||!storage_)return;
    if(status_.mode==0&&uint32_t(now-lastSnapshot_)>=500){lastSnapshot_=now;snapshot(now,true);}
    if(!status_.collecting)return;
    if(status_.mode==0){constexpr uint32_t targets[]={500,1000,2000,5000,10000};while(snapshotPost_<5&&targets[snapshotPost_]<=postMs_&&uint32_t(now-segmentAt_)>=targets[snapshotPost_]){++snapshotPost_;snapshot(now,false);}}
    if(int32_t(now-deadline_)>=0){segments_[status_.segments-1].complete=true;status_.collecting=false;}
  }
  Packet metadata(uint16_t sequence)const{Packet p;p.type=PacketType::ResearchData;p.sequence=sequence;p.size=64;auto* d=p.payload;d[0]=1;d[1]=1;d[2]=status_.mode;d[3]=status_.active|(status_.collecting<<1)|(status_.full<<2)|(status_.allocationFailed<<3);
    const uint32_t fields[]={status_.session,status_.seen,status_.stored,status_.archiveDropped,status_.preOverwritten,status_.filtered,status_.autoRejected,status_.autoMerged,uint32_t(PreCapacity),uint32_t(ArchiveCapacity),uint32_t(memoryBytes())};
    for(unsigned n=0;n<11;++n)put32(d+4+4*n,fields[n]);
    put16(d+48,status_.preCount);d[50]=status_.segments;d[51]=status_.autoBus;return p;}
  bool page(uint32_t session,uint32_t index,uint16_t sequence,Packet& out,bool segments=false)const{
    const uint32_t total=segments?status_.segments:status_.stored;if(status_.active||!storage_||session!=status_.session||index>total)return false;
    Packet p;p.type=PacketType::ResearchData;p.sequence=sequence;const unsigned width=segments?24:28,count=total-index>8?8:total-index;p.size=20+count*width;auto* d=p.payload;d[0]=1;d[1]=segments?3:2;d[2]=count;d[3]=width;put32(d+4,session);put32(d+8,index);put32(d+12,total);
    for(unsigned n=0;n<count;++n){auto* row=d+20+n*width;
      if(segments){const auto& s=segments_[index+n];put32(row,s.trigger);put32(row+4,s.first);put32(row+8,s.count);put32(row+12,s.events);row[16]=s.label;row[17]=s.truncated|(s.complete<<1);}
      else{const auto& r=storage_->archive[index+n];put32(row,r.timestampMs);put32(row+4,r.sourceMs);put32(row+8,r.epoch);put16(row+12,r.id);row[14]=r.segment;row[15]=r.bus;row[16]=r.dlc;row[17]=r.flags;row[18]=r.kind;row[19]=r.label;std::memcpy(row+20,r.data,8);}}
    out=p;return true;
  }
  ResearchStatus status()const{return status_;}
  const ResearchSegment* segment(unsigned index)const{return index<status_.segments?segments_+index:nullptr;}
  bool record(uint32_t session,uint32_t index,ResearchRecord& out)const{if(!storage_||status_.active||session!=status_.session||index>=status_.stored)return false;out=storage_->archive[index];return true;}
  static constexpr size_t preCapacity=PreCapacity,archiveCapacity=ArchiveCapacity;
  size_t memoryBytes()const{return (storage_?sizeof(Storage):0)+(latest_?sizeof(SnapshotCache):0);}
 private:
  static constexpr size_t kIdsPerBus=2048,kIds=kBusCount*kIdsPerBus;
  struct Storage {ResearchRecord pre[PreCapacity],archive[ArchiveCapacity];};
  struct SnapshotCache {
    struct Entry {uint32_t at,epoch;uint8_t data[8];};
    Entry entries[kIds];
    uint8_t dlc[kIds];
    uint32_t seen[kIds/32];
  };
  // On the no-exceptions Pico build, nothrow operator new pulls in the
  // exception runtime. Construct in checked malloc storage instead.
  template<class T> static T* allocate(){
    void* p=std::malloc(sizeof(T));
    return p ? ::new(p) T : nullptr;
  }
  struct Free {
    template<class T> void operator()(T* p)const{p->~T();std::free(p);}
  };
  static ResearchRecord makeRecord(const CanFrame& f,uint32_t now,uint8_t kind){ResearchRecord r;r.timestampMs=now;r.sourceMs=f.timestampMs;r.epoch=f.epoch;r.id=uint16_t(f.id);r.bus=f.bus;r.dlc=f.dlc;r.flags=f.flags;r.kind=kind;std::memcpy(r.data,f.data,8);return r;}
  void pre(const ResearchRecord& r){if(status_.preCount<PreCapacity)storage_->pre[(preHead_+status_.preCount++)%PreCapacity]=r;else{storage_->pre[preHead_]=r;preHead_=(preHead_+1)%PreCapacity;++status_.preOverwritten;}}
  void append(ResearchRecord r){if(status_.stored==ArchiveCapacity){++status_.archiveDropped;status_.full=true;if(status_.segments)segments_[status_.segments-1].truncated=true;return;}r.segment=status_.segments;r.label=segments_[status_.segments-1].label;storage_->archive[status_.stored++]=r;++segments_[status_.segments-1].count;}
  void snapshot(uint32_t now,bool toPre){
    // Iterate only populated IDs, retaining the original bus/ID export order.
    for(size_t word=0;word<kIds/32;++word){
      for(uint32_t bits=latest_->seen[word];bits;bits&=bits-1){
        const size_t n=word*32+__builtin_ctz(bits);
        const auto& entry=latest_->entries[n];
        ResearchRecord r;
        r.timestampMs=now;r.sourceMs=entry.at;r.epoch=entry.epoch;r.kind=1;
        r.bus=n/kIdsPerBus;r.id=n%kIdsPerBus;r.dlc=latest_->dlc[n];
        std::memcpy(r.data,entry.data,8);
        if(toPre)pre(r);else append(r);
      }
    }
  }
  std::unique_ptr<Storage,Free> storage_;
  std::unique_ptr<SnapshotCache,Free> latest_;
  ResearchStatus status_{};ResearchSegment segments_[32]{};ResearchAlcPersistenceState alc_=researchAlcPersistenceInitialPure();DasLane239Decoded lane_{};
  uint32_t preHead_=0,started_=0,lastSnapshot_=0,segmentAt_=0,deadline_=0,laneAt_=0;uint16_t preMs_=2000,postMs_=5000;uint8_t snapshotPost_=0;bool laneSeen_=false;
};
}
