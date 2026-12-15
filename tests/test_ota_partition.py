"""Exercise the actual RP OTA command with controlled ROM partition results."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
class OtaPartitionTests(unittest.TestCase):
    def test_boot_and_update_partition_guards(self):
        source = (ROOT/'firmware/rp2350/src/ota_update.cpp').read_text()
        command = source[source.index('bool active()'):source.index('void service(')]
        harness = r"""
#include "tesla_port/update_model.hpp"
#include <cassert>
#include <initializer_list>
using namespace tesla_port;
#define PORT_ENABLE_OTA
#define PORT_BUILD_EPOCH 1797139321u
#define PORT_RELEASE_BYTES 3,12,255
#define PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS 0x1fff
#define PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB 0
#define PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS 0x3ffe000
#define PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB 13
struct resident_partition_t {uint32_t permissions_and_location;};
static bool held=true,capable=true,halted=false;
namespace driver {bool held(){return ::held;}void core1Main(){}}
static uint8_t work[4096],block[512],first[256],readback[256];
static uint32_t running=0x10002000,target,session,received,total,lastAt,rebootAt,blocks,erased;
static unsigned used,state,error,resets;
static int sha,romResult=1;
static uint32_t sector=512,span=495;
static UpdateHeader header;
// Pico SDK 2.3.0 returns true on success. On failure it leaves info untouched.
struct boot_info_t { int8_t partition; uint8_t boot_type; };
static constexpr int BOOTROM_OK=0, BOOT_TYPE_FLASH_UPDATE=4, BOOT_TYPE_CHAINED_FLAG=0x80;
static int tableResult,bootRead=1,buyResult,safeResult;
static boot_info_t info{0,0};
static intptr_t mapped;
static unsigned buys;
static int rom_load_partition_table(uint8_t*,size_t,bool){return tableResult;}
static intptr_t rom_flash_runtime_to_storage_addr(uintptr_t address){
 assert(address==0x10000000);return mapped;
}
static int rom_get_boot_info(boot_info_t* out){if(bootRead)*out=info;return bootRead;}
struct rom_helper_explicit_buy_params_t{uint8_t* buffer;size_t size;int* res;};
static void rom_helper_explicit_buy(void* arg){
 ++buys;*static_cast<rom_helper_explicit_buy_params_t*>(arg)->res=buyResult;
}
static int flash_safe_execute(void (*fn)(void*),void* arg,int){
 if(!safeResult)fn(arg);return safeResult;
}
static void multicore_reset_core1(){++resets;}
static int rom_get_uf2_target_partition(uint8_t*,size_t,uint32_t,resident_partition_t* p){
 p->permissions_and_location=sector|((sector+span)<<13);return romResult;
}
#define SHA256_BIG_ENDIAN 0
#define CFLASH_OP_VALUE_PROGRAM 1
#define CFLASH_OP_VALUE_READ 2
static int pico_sha256_try_start(int*,int,bool){return 0;}
static void pico_sha256_cleanup(int*){}
static void pico_sha256_update_blocking(int*,const uint8_t*,size_t){}
struct sha256_result_t {uint8_t bytes[32];};
static void pico_sha256_finish(int*,sha256_result_t*){}
static bool fail(unsigned e){error=e;state=3;return false;}
static bool process(){return true;}
static int flash(int,uint32_t,size_t,uint8_t*){return 0;}
static void resume(){}
"""
        cases=r"""
int main(){
 UpdateRequest query;
 const auto p=updateRequestPacket(kReadUpdateVersion,0,0,0,nullptr,0,1);
 assert(readUpdateRequest(p,query)&&query.op==kReadUpdateVersion);
 held=capable=false;
 assert(command(query,123,1)&&!resets&&!state&&!error);
 auto reply=status(1,123,true);
 assert(updateStateValid(reply)&&reply.payload[0]==2&&!reply.payload[3]);
 assert(get32(reply.payload+28)==PORT_BUILD_EPOCH);
 assert(reply.payload[32]==3&&reply.payload[33]==12&&reply.payload[34]==255);
 reply.payload[35]=1;assert(!updateStateValid(reply));
 auto legacy=status(2,123,false);
 assert(updateStateValid(legacy)&&legacy.payload[0]==1);
 for(unsigned i=32;i<48;++i)assert(legacy.payload[i]==0);
 legacy.payload[32]=1;assert(!updateStateValid(legacy));
 for(int i:{2,3,4,8,12}){auto bad=p;bad.payload[i]=1;assert(!readUpdateRequest(bad,query));}
 auto bad=p;bad.size++;assert(!readUpdateRequest(bad,query));
 bad=p;bad.payload[1]=7;assert(!readUpdateRequest(bad,query));
 held=capable=true;
 uint8_t h[64]{};std::memcpy(h,"TPFW",4);std::memcpy(h+4,kProjectUpdateId,16);
 h[20]=h[21]=h[22]=1;put32(h+24,512);put32(h+60,crc32(h,60));
 UpdateRequest r{1,123,9,0,64,h};
 UpdateRequest rollback{5,123};
 const uint32_t slots[]={0x10002000,0x10200000};
 auto blocked=[&](){
   const auto before=buys,previousResets=resets;
   bootHealth();
   const auto packet=status(7,123,true);
   assert(updateStateValid(packet)&&packet.payload[3]==0&&packet.payload[2]==13);
   assert(!capable&&!get32(packet.payload+24)&&buys==before);
   assert(!command(r,123,80)&&!command(rollback,123,80));
   assert(error==13&&resets==previousResets&&!active());
 };
 for(int slot:{0,1}){
   mapped=slots[slot];info={int8_t(slot),BOOT_TYPE_FLASH_UPDATE};
   bootRead=0;blocked();
   mapped=-1;blocked();
   bootRead=1;blocked();
   mapped=slots[1-slot];blocked();
   mapped=slots[slot];tableResult=-1;blocked();tableResult=0;
   for(int other:{-1,2}){info.partition=int8_t(other);blocked();}
   info={int8_t(slot),0};bootHealth();
   assert(capable&&running==slots[slot]&&!error);
   assert(command(rollback,123,90)&&target==slots[1-slot]);
   state=0;rebootAt=0;halted=false;
   const auto before=buys;
   info.boot_type=BOOT_TYPE_FLASH_UPDATE | BOOT_TYPE_CHAINED_FLAG;
   bootHealth();
   assert(buys==before+1&&capable&&!error&&running==slots[slot]);
   buyResult=-1;bootHealth();assert(!capable&&error==1);buyResult=0;
   assert(!command(r,123,80)&&!command(rollback,123,80)&&error==1);
   safeResult=-1;bootHealth();assert(!capable&&error==1);safeResult=0;
 }
 resets=0;info={0,0};mapped=slots[0];bootHealth();
 assert(command(r,123,100)&&target==0x10200000&&resets==1&&state==1&&error==0);
 state=0;info={1,0};mapped=slots[1];bootHealth();romResult=0;sector=2;
 assert(command(r,123,101)&&target==0x10002000&&resets==2);
 state=0;romResult=-5;
 assert(!command(r,123,102)&&error==9&&resets==2);
 state=0;romResult=1;sector=512;
 assert(!command(r,123,103)&&error==10&&resets==2);
 sector=2; // Correct address, wrong partition index.
 assert(!command(r,123,103)&&error==10&&resets==2);
 romResult=0;
 for(int invalidSpan:{-2,494,496}){
   span=invalidSpan;
   assert(!command(r,123,103)&&error==10&&resets==2);
 }
 span=495;sector=100;
 assert(!command(r,123,104)&&error==10&&resets==2);
 state=0;held=false;
 assert(!command(r,123,105)&&error==11&&resets==2);
}
"""
        with tempfile.TemporaryDirectory() as d:
            src=Path(d)/'test.cpp';out=Path(d)/'test'
            src.write_text(harness+command+cases)
            subprocess.run(['c++','-std=c++17','-I',str(ROOT/'common/include'),str(src),'-o',str(out)],check=True)
            subprocess.run([str(out)],check=True)

    def test_partition_failure_message_and_controls(self):
        html=(ROOT/'web/index.html').read_text()
        controls=html[html.index('function updateControls()'):html.index('function renderWiFi(')]
        js=r"""
const assert=require('node:assert/strict');
const fields={}, $=key=>fields[key]??={dataset:{}};
const wifiControls=()=>{},updateHotspotControls=()=>{};
const current={boot_id:17},systemState={supported:true,boot_id:17,hold:true};
const fresh=true,maintenanceBusy=false,otaReading=false,firmwareTransfer=false;
const otaState={supported:true,rp_capabilities:0,c3_rollback_available:true};
$('update-target').value='1';
$('update-file').files=[{}];
""" + controls + r"""
for(const [err,message] of [[13,/无法确认.*启动分区/],[1,/试运行确认失败/],[undefined,/未读到/],[0,/尚未安装 A\/B/]]){
 otaState.rp_error=err;
 updateControls();
 assert.match($('update-info').textContent,message);
 assert.ok($('update-upload').disabled && $('update-rollback').disabled);
}
otaState.rp_error=13;
$('update-target').value='2';
updateControls();
assert.ok(!$('update-upload').disabled && !$('update-rollback').disabled);
otaState.rp_capabilities=7;otaState.rp_error=0;
$('update-target').value='1';
updateControls();
assert.ok(!$('update-upload').disabled && !$('update-rollback').disabled);
"""
        subprocess.run(['node','-e',js],check=True)

    def test_display_uses_reported_versions(self):
        html=(ROOT/'web/index.html').read_text()
        funcs=html[html.index('function firmwareVersion('):html.index('async function refreshOta(')]
        js="const assert=require('node:assert/strict');const fields={};function setText(k,v){fields[k]=v;}\n"+funcs+r"""
const stamp=Date.UTC(2026,11,12,15,59,59)/1000;
renderFirmwareVersions({c3_version:'0.2.0',c3_build_epoch:stamp,c3_updated_epoch:stamp+2,
 rp_version:'1.12.3',rp_build_epoch:stamp,rp_capabilities:0});
assert.equal(fields['c3-version'],'v0.2.0');
assert.equal(fields['rp-version'],'v1.12.3');
assert.equal(fields['c3-time'],'更新时间 · 2026-12-13 00:00:01（北京时间）');
assert.equal(fields['rp-time'],'构建时间 · 2026-12-12 23:59:59（北京时间）');
for(const field of ['c3-version','rp-version','c3-time','rp-time'])
 assert.equal(fields['about-'+field],fields[field]);
assert.equal(firmwareTime(stamp-1,stamp),fields['rp-time']);
assert.equal(firmwareTime(-1,1e18),'');
renderFirmwareVersions({rp_capabilities:7,rp_build_epoch:stamp});
assert.equal(fields['rp-version'],'旧版未提供版本号');
assert.match(fields['rp-time'],/^构建时间/);
renderFirmwareVersions({c3_build_epoch:1796904000,rp_capabilities:7});
assert.equal(fields['rp-version'],'旧版未提供版本号');
assert.equal(fields['rp-time'],'');
renderFirmwareVersions({rp_capabilities:0});
assert.equal(fields['rp-version'],'未读到主控版本');
renderFirmwareVersions(null);
assert.equal(fields['about-c3-version'],'读取失败');
assert.equal(fields['about-c3-time'],'');
"""
        subprocess.run(['node','-e',js],check=True)
