// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include <new>
#include <cstddef>
#include <type_traits>
namespace tesla_port {
// Fixed core0 completion storage. Callbacks contain copied proposal tokens;
// generation changes cancel them before a different module session can run.
class DeferredSink {
 public:
  using Submit=bool(*)(void*,const CanFrame&,uint32_t,uint32_t,uint8_t,uint32_t);
  using Revoke=void(*)(void*,uint16_t,uint32_t);
  using Barrier=void(*)(void*,uint32_t);
  void bind(Submit submit,Barrier barrier,void* owner,Revoke revoke=nullptr){submit_=submit;barrier_=barrier;owner_=owner;revoke_=revoke;}
  void revoke(uint16_t mask,uint32_t now){
    if(revoke_)revoke_(owner_,mask,token_);
    for(unsigned k=0;k<16;++k)if((mask&(1u<<k))&&slots_[k].active){auto& s=slots_[k];s.active=false;++rejected_;s.complete(s.storage,false,now);}
  }
  void generation(uint32_t value){generation_=value;for(auto& s:slots_)s.active=false;if(barrier_)barrier_(owner_,value);}
  void enable(bool enabled){enabled_=enabled&&submit_;}
  bool enabled()const{return enabled_;}
  bool busy(uint8_t kind)const{return kind<16&&slots_[kind].active;}
  void clearStatistics(){accepted_=rejected_=0;}
  uint32_t accepted()const{return accepted_;}uint32_t rejected()const{return rejected_;}
  template<class F> void send(uint8_t kind,const CanFrame& frame,uint32_t now,F callback){
    send(kind,frame,now,callback,now+80u);
  }
  template<class F> void send(uint8_t kind,const CanFrame& frame,uint32_t now,F callback,uint32_t deadline){
    // Absolute deadlines can wrap through zero. Never extend a module's window.
    const int32_t remaining=int32_t(deadline-now);
    if(remaining<0){++rejected_;callback(false,now);return;}
    if(remaining>80)deadline=now+80u;
    static_assert(std::is_trivially_copyable<F>::value&&std::is_trivially_destructible<F>::value,"fixed completion");
    static_assert(sizeof(F)<=192,"completion storage");
    if(!enabled_){callback(true,now);return;}
    if(kind>=16)return;
    auto& slot=slots_[kind];if(slot.active)return;
    if(!++token_)++token_;
    const uint32_t token=token_;slot.token=token;slot.active=true;
    new(slot.storage) F(callback);slot.complete=[](void* ptr,bool ok,uint32_t at){(*static_cast<F*>(ptr))(ok,at);};
    if(!submit_(owner_,frame,token,generation_,kind,deadline)){slot.active=false;++rejected_;callback(false,now);}
  }
  void complete(uint32_t token,uint32_t generation,bool accepted,uint32_t now){
    if(generation!=generation_)return;
    for(auto& slot:slots_)if(slot.active&&slot.token==token){slot.active=false;if(accepted)++accepted_;else ++rejected_;slot.complete(slot.storage,accepted,now);return;}
  }
 private:
  struct Slot{alignas(std::max_align_t) unsigned char storage[192]{};void(*complete)(void*,bool,uint32_t)=nullptr;uint32_t token=0;bool active=false;}slots_[16];
  Revoke revoke_=nullptr;Submit submit_=nullptr;Barrier barrier_=nullptr;void* owner_=nullptr;uint32_t generation_=0,token_=0,accepted_=0,rejected_=0;bool enabled_=false;
};
inline bool businessFrameAllowed(const CanFrame& f){if(!validFrame(f)||f.flags||!f.epoch)return false;
  switch(f.id){case 0x249:return f.dlc==4;
    case 0x678:return f.dlc==7;
    case 0x229:return f.dlc==3||f.dlc==8;
    case 0x331:return f.dlc==6;
    case 0x082:case 0x347:case 0x39b:case 0x238:case 0x293:case 0x334:case 0x339:case 0x370:case 0x399:case 0x3c2:case 0x3e9:case 0x3f8:case 0x3fd:case 0x7ff:return f.dlc==8;
    default:return false;}
}
}
