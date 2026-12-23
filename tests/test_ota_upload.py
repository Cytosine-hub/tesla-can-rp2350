"""Run the C3 upload handlers with fake UART, flash and digest operations."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class OtaUploadTests(unittest.TestCase):
    def test_failure_cause_and_commit_boundary(self):
        source = (ROOT / "firmware/esp32-c3/src/ota_http.inc").read_text()
        handlers = source[source.index("static bool uploadFail("):source.index("static void setupTrial(")]
        harness = r"""
#include "tesla_port/update_model.hpp"
#include <cassert>
#include <string>
using namespace tesla_port;
using String=std::string;
static bool uploadOk,uploadStarted,uploadFinished;
static String uploadError;
static int uploadRpError,uploadRpResult,uploadSha;
static uint8_t updateHeaderBytes[64],updateArmed;
static size_t updateHeaderUsed;
static uint32_t updateOffset,updateSession,c3RestartAt,armRpBuild,armC3Build,reportedBuild=456;
struct PairResumePlan{uint32_t slot,rpBuild,c3Build;};
static PairResumePlan persisted{};
static bool canPersist=true,rpHeld=true;
static unsigned bootSelections=0;
static bool clearPairResume(){persisted={};return true;}
static UpdateHeader uploadHeader;
static struct {bool received,acknowledged;int code;Packet data;} bridgeReply;
static int c3Ota;
struct Partition {uint32_t address=0,size=1966080;};
static Partition part{0x20000,1966080},current{0x10000,1966080};
static const Partition* c3Target=&part;
static unsigned commits,aborts;
static int rejectedOp=-1;
static bool transactUpdate(int op,uint32_t=0,uint32_t=0,const uint8_t* =nullptr,size_t=0){
  if(op==3)++commits;
  bridgeReply.received=bridgeReply.acknowledged=true;bridgeReply.data.type=PacketType::UpdateState;bridgeReply.data.payload[2]=op==rejectedOp?6:0;
  bridgeReply.code=op==rejectedOp?1:0;return op!=rejectedOp;
}
static void updateAbort(){++aborts;uploadStarted=false;bridgeReply.received=false;bridgeReply.acknowledged=false;}
static bool confirmRpHeld(){return rpHeld;}
static bool readRpUpdateInfo(){bridgeReply.data.payload[0]=2;bridgeReply.data.payload[1]=bridgeReply.data.payload[2]=0;put32(bridgeReply.data.payload+28,reportedBuild);return true;}
static uint32_t esp_random(){return 9;}
static uint32_t millis(){return 100;}
static constexpr int ESP_OK=0;
static const Partition* esp_ota_get_next_update_partition(void*){return &part;}
static const Partition* esp_ota_get_running_partition(){return &current;}
static int esp_ota_begin(const Partition*,uint32_t,int*){return 0;}
static int esp_ota_write(int,const uint8_t*,size_t){return 0;}
static int esp_ota_end(int){return 0;}
static int esp_partition_read(const Partition*,uint32_t,uint8_t*,uint32_t){return 0;}
static int esp_ota_set_boot_partition(const Partition*){++bootSelections;return 0;}
static void mbedtls_sha256_init(int*){}
static void mbedtls_sha256_starts_ret(int*,int){}
static void mbedtls_sha256_update_ret(int*,const uint8_t*,size_t){}
static void mbedtls_sha256_finish_ret(int*,uint8_t* out){std::memset(out,0,32);}
static void mbedtls_sha256_free(int*){}
static void delay(int){}
struct Preferences {
 bool begin(const char*,bool){return true;}
 int putUInt(const char*,uint32_t){return 4;}
 int putBool(const char*,bool){return 1;}
 size_t putBytes(const char*,const void* plan,size_t len){if(!canPersist)return 0;assert(len==sizeof(persisted));std::memcpy(&persisted,plan,len);return len;}
 bool isKey(const char*){return persisted.slot!=0;}
 bool remove(const char*){return clearPairResume();}
 void end(){}
};
"""
        cases = r"""
static void reset(){
 uploadOk=true;uploadStarted=uploadFinished=bridgeReply.received=bridgeReply.acknowledged=false;
 uploadError.clear();uploadRpError=uploadRpResult=-1;updateOffset=0;updateHeaderUsed=0;
 uploadHeader={};updateArmed=1;commits=aborts=0;rejectedOp=-1;armRpBuild=armC3Build=0;reportedBuild=456;rpHeld=canPersist=true;bootSelections=0;persisted={};
}
static void start(){
 uint8_t h[64]{};std::memcpy(h,"TPFW",4);std::memcpy(h+4,kProjectUpdateId,16);
 h[20]=h[21]=h[22]=1;put32(h+24,512);put32(h+60,crc32(h,60));
 assert(updateBytes(h,64)&&uploadStarted);
}
static void startC3(bool paired){
 updateArmed=2;if(paired){armRpBuild=456;armC3Build=123;}
 uint8_t h[64]{};std::memcpy(h,"TPFW",4);std::memcpy(h+4,kProjectUpdateId,16);
 h[20]=2;h[21]=2;h[22]=1;put32(h+24,1024);put32(h+60,crc32(h,60));
 uint8_t body[1024]{};assert(updateBytes(h,64)&&updateBytes(body,sizeof(body)));
}
int main(){
 reset();uploadOk=false;uploadError="update_not_armed_or_hold_required";
 assert(!finishUpdate()&&uploadError=="update_not_armed_or_hold_required"&&!commits&&!aborts);
 reset();uint8_t bad[64]{};assert(!updateBytes(bad,64));
 assert(!finishUpdate()&&uploadError=="wrong_board_or_header"&&!commits);
 reset();rejectedOp=1;uint8_t h[64]{};std::memcpy(h,"TPFW",4);
 std::memcpy(h+4,kProjectUpdateId,16);h[20]=h[21]=h[22]=1;put32(h+24,512);put32(h+60,crc32(h,60));
 assert(!updateBytes(h,64));assert(!finishUpdate());
 assert(uploadError=="rp_begin_rejected_partition_or_hold"&&uploadRpError==6&&uploadRpResult==1&&!commits);
 reset();start();rejectedOp=2;uint8_t body[512]{};
 assert(!updateBytes(body,512));assert(!finishUpdate());
 assert(uploadError=="rp_chunk_rejected"&&uploadRpError==6&&uploadRpResult==1&&!commits);
 assert(!uploadFail("upload_aborted")&&uploadError=="rp_chunk_rejected"&&uploadRpError==6);
 reset();assert(updateBytes(body,10));assert(!finishUpdate()&&uploadError=="image_incomplete"&&!commits);
 reset();start();assert(updateBytes(body,224));
 assert(!finishUpdate()&&uploadError=="image_incomplete"&&updateOffset==224&&uploadHeader.size==512&&!commits);
 reset();start();assert(updateBytes(body,512));uploadHeader.sha[0]=1;
 assert(!finishUpdate()&&uploadError=="image_digest"&&!commits);
 reset();start();assert(updateBytes(body,512));rejectedOp=3;
 assert(!finishUpdate()&&uploadError=="rp_commit_failed"&&commits==1&&!uploadFinished);
 reset();start();assert(updateBytes(body,512));assert(finishUpdate());
 assert(commits==1&&uploadFinished&&!uploadStarted&&!updateArmed&&uploadError.empty());
 reset();startC3(true);reportedBuild=999;
 assert(!finishUpdate()&&uploadError=="rp_build_not_confirmed"&&!bootSelections&&!persisted.slot);
 reset();startC3(true);rpHeld=false;
 assert(!finishUpdate()&&!bootSelections&&!persisted.slot);
 reset();startC3(true);canPersist=false;
 assert(!finishUpdate()&&uploadError=="c3_boot_selection_failed"&&!bootSelections);
 reset();startC3(true);assert(finishUpdate()&&bootSelections==1);
 assert(persisted.slot==part.address&&persisted.rpBuild==456&&persisted.c3Build==123);
 reset();startC3(false);persisted={part.address,1,2};assert(finishUpdate()&&bootSelections==1&&!persisted.slot);
}
"""
        with tempfile.TemporaryDirectory() as folder:
            src = Path(folder) / "ota.cpp"
            binary = Path(folder) / "ota"
            src.write_text(harness + handlers + cases)
            subprocess.run([shutil.which("c++") or "c++", "-std=c++17",
                            "-I", str(ROOT / "common/include"), str(src), "-o", str(binary)],
                           check=True, capture_output=True, text=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
