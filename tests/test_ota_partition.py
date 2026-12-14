"""Exercise the actual RP OTA command with controlled ROM partition results."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
class OtaPartitionTests(unittest.TestCase):
    def test_begin_accepts_b_and_rejects_invalid_destinations(self):
        source = (ROOT/'firmware/rp2350/src/ota_update.cpp').read_text()
        command = source[source.index('Packet status('):source.index('void service(')]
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
static uint32_t sector=512;
static UpdateHeader header;
static bool active(){return state==1||state==2;}
static void multicore_reset_core1(){++resets;}
static int rom_get_uf2_target_partition(uint8_t*,size_t,uint32_t,resident_partition_t* p){
 p->permissions_and_location=sector|((sector+495)<<13);return romResult;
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
 assert(command(r,123,100)&&target==0x10200000&&resets==1&&state==1&&error==0);
 state=0;running=0x10200000;romResult=0;sector=2;
 assert(command(r,123,101)&&target==0x10002000&&resets==2);
 state=0;romResult=-5;
 assert(!command(r,123,102)&&error==9&&resets==2);
 state=0;romResult=1;sector=512;
 assert(!command(r,123,103)&&error==10&&resets==2);
 state=0;sector=100;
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
