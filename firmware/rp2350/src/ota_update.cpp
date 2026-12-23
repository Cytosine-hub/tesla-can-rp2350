// SPDX-License-Identifier: GPL-3.0-or-later
#include "ota_update.hpp"
#include "can_driver.hpp"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/bootrom.h"
#include "pico/sha256.h"
#include "pico/flash.h"
#include "boot/picobin.h"
#include "boot/picoboot.h"
using namespace tesla_port;
namespace ota {
static uint8_t state=0,error=0;static bool capable=false;static uint32_t session=0,received=0,total=0,target=0,running=0;
#ifdef PORT_ENABLE_OTA
static bool halted=false;static uint32_t lastAt=0,rebootAt=0;
alignas(4) static uint8_t work[4096],block[512],first[256];static uint8_t readback[256];static uint16_t used=0;static uint32_t blocks=0,erased=0;static UpdateHeader header;static pico_sha256_state_t sha;
static int flash(uint32_t operation,uint32_t address,uint32_t size,uint8_t* data){
  if(!halted||!driver::held()||!bootrom_try_acquire_lock(BOOTROM_LOCK_FLASH_OP))return -1;
  int result=-1;const cflash_flags_t flags{(operation<<CFLASH_OP_LSB)|(CFLASH_SECLEVEL_VALUE_SECURE<<CFLASH_SECLEVEL_LSB)};
  rom_helper_flash_op_params_t p{flags,address,size,data,&result};const int safe=flash_safe_execute(rom_helper_flash_op,&p,500);bootrom_release_lock(BOOTROM_LOCK_FLASH_OP);return safe==PICO_OK?result:safe;
}
static void resume(){if(halted){driver::resetMaintenanceQueues();multicore_launch_core1(driver::core1Main);halted=false;}}
static bool fail(uint8_t code){error=code;state=3;pico_sha256_cleanup(&sha);resume();return false;}
static bool process(){const uint32_t index=blocks;if(!updateUf2Block(block,index,total/512))return fail(5);
  const uint32_t offset=index*256;if(offset>=1984*1024)return fail(5);
  if(offset%4096==0){if(flash(CFLASH_OP_VALUE_ERASE,target+offset,4096,nullptr))return fail(6);erased=offset+4096;}
  if(offset+256>erased)return fail(6);
  if(index==0)std::memcpy(first,block+32,256);
  else if(flash(CFLASH_OP_VALUE_PROGRAM,target+offset,256,block+32)||flash(CFLASH_OP_VALUE_READ,target+offset,256,readback)||std::memcmp(readback,block+32,256))return fail(6);
  ++blocks;return true;
}
#endif
bool active(){return state==1||state==2;}
#ifdef PORT_ENABLE_OTA
static constexpr uint32_t kSlots[]={0x10002000u,0x10200000u};
static constexpr uint8_t kBootSlotUnknown=13;
#endif
void bootHealth(){
#ifdef PORT_ENABLE_OTA
  // Before core1 launch: all TXD pins have already been driven recessive.
  capable=false;
  running=0;
  error=kBootSlotUnknown;
  if(rom_load_partition_table(work,sizeof(work),false)!=BOOTROM_OK)return;
  // rom_get_boot_info returns true on success and leaves info untouched on failure.
  // Require the boot partition and the physical XIP mapping to agree before buy.
  boot_info_t info{};
  if(!rom_get_boot_info(&info)||(info.partition!=0&&info.partition!=1))return;
  const uint32_t slot=kSlots[info.partition];
  if(rom_flash_runtime_to_storage_addr(0x10000000u)!=intptr_t(slot))return;
  running=slot;
  if((info.boot_type & ~BOOT_TYPE_CHAINED_FLAG)==BOOT_TYPE_FLASH_UPDATE){
    int result=-1;
    rom_helper_explicit_buy_params_t p{work,sizeof(work),&result};
    const int safe=flash_safe_execute(rom_helper_explicit_buy,&p,500);
    if(safe||result){error=1;return;}
  }
  error=0;
  capable=true;
#endif
}
Packet status(uint16_t seq,uint32_t boot,bool withVersion){
  Packet p;p.type=PacketType::UpdateState;p.sequence=seq;p.size=48;
  p.payload[0]=withVersion?2:1;p.payload[1]=state;p.payload[2]=error;p.payload[3]=capable?7:0;
  put32(p.payload+4,boot);put32(p.payload+8,session);put32(p.payload+12,received);
  put32(p.payload+16,total);put32(p.payload+20,target);put32(p.payload+24,running);
  put32(p.payload+28,PORT_BUILD_EPOCH);
  if(withVersion){
    constexpr uint8_t release[]={PORT_RELEASE_BYTES};
    static_assert(sizeof(release)==3);
    std::memcpy(p.payload+32,release,sizeof(release));
  }
  return p;
}
bool command(const UpdateRequest& r,uint32_t boot,uint32_t now){if(r.op==0||r.op==kReadUpdateVersion)return true;
  if(!capable&&error)return false; // Preserve the boot failure for diagnostics.
  if(r.boot!=boot||!driver::held()||!capable){error=11;return false;}
#ifdef PORT_ENABLE_OTA
  const int other=running==kSlots[0]?1:0;
  if(r.op==5){if(active())return false;target=kSlots[other];multicore_reset_core1();halted=true;state=2;rebootAt=now+300;return true;}
  if(r.op==1){if(active()||!readUpdateHeader(r.data,r.size,header)||header.target!=1){error=12;return false;}
    resident_partition_t part{};// ROM returns a nonnegative partition index on success, including B = 1.
    const int index=rom_get_uf2_target_partition(work,sizeof(work),0xe48bff59,&part);
    if(index<0){error=9;return false;}
    const uint32_t begin=(part.permissions_and_location&PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS)>>PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    const uint32_t end=(part.permissions_and_location&PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS)>>PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    if(index!=other||0x10000000u+begin*4096!=kSlots[other]||end!=begin+495||header.size/2>1984*1024){error=10;return false;}
    target=kSlots[other];
    multicore_reset_core1();halted=true;used=0;blocks=erased=received=0;total=header.size;session=r.session;error=0;state=1;lastAt=now;
    if(pico_sha256_try_start(&sha,SHA256_BIG_ENDIAN,false))return fail(4);
    return true;}
  if(r.session!=session||!active())return false;
  if(r.op==4){state=0;pico_sha256_cleanup(&sha);resume();return true;}
  if(state!=1)return false;
  if(r.op==2){if(r.offset!=received||r.size>total-received)return fail(3);pico_sha256_update_blocking(&sha,r.data,r.size);
    for(unsigned n=0;n<r.size;++n){block[used++]=r.data[n];if(used==512){used=0;if(!process())return false;}}received+=r.size;lastAt=now;return true;}
  if(r.op==3){if(received!=total||used||blocks!=total/512)return fail(3);sha256_result_t digest;pico_sha256_finish(&sha,&digest);if(std::memcmp(digest.bytes,header.sha,32))return fail(7);
    // Write the first 256-byte page only after the payload digest matches.
    if(flash(CFLASH_OP_VALUE_PROGRAM,target,256,first)||flash(CFLASH_OP_VALUE_READ,target,256,readback)||std::memcmp(readback,first,256))return fail(6);
    state=2;rebootAt=now+300;return true;}
#else
  (void)now;
#endif
  return false;
}
void service(uint32_t now){
#ifdef PORT_ENABLE_OTA
  if(state==1&&uint32_t(now-lastAt)>10000)fail(8);
  if(state==2&&rebootAt&&int32_t(now-rebootAt)>=0){rebootAt=0;
    // Success never returns; a rejected ROM reboot must not leave the CAN core halted forever.
    rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE|REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,100,target,0);
    error=14;state=3;resume();}
#else
  (void)now;
#endif
}
}
