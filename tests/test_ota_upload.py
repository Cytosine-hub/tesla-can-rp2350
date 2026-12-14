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
static uint32_t updateOffset,updateSession,c3RestartAt;
static UpdateHeader uploadHeader;
static struct {bool received,acknowledged;int code;Packet data;} bridgeReply;
static int c3Ota;
struct Partition {uint32_t address=0,size=1966080;};
static Partition part;
static const Partition* c3Target=&part;
static unsigned commits,aborts;
static int rejectedOp=-1;
static bool transactUpdate(int op,uint32_t=0,uint32_t=0,const uint8_t* =nullptr,size_t=0){
  if(op==3)++commits;
  bridgeReply.received=bridgeReply.acknowledged=true;bridgeReply.data.type=PacketType::UpdateState;bridgeReply.data.payload[2]=op==rejectedOp?6:0;
  bridgeReply.code=op==rejectedOp?1:0;return op!=rejectedOp;
}
static void updateAbort(){++aborts;uploadStarted=false;bridgeReply.received=false;bridgeReply.acknowledged=false;}
static uint32_t esp_random(){return 9;}
static uint32_t millis(){return 100;}
static constexpr int ESP_OK=0;
static const Partition* esp_ota_get_next_update_partition(void*){return &part;}
static const Partition* esp_ota_get_running_partition(){return &part;}
static int esp_ota_begin(const Partition*,uint32_t,int*){return 0;}
static int esp_ota_write(int,const uint8_t*,size_t){return 0;}
static int esp_ota_end(int){return 0;}
static int esp_partition_read(const Partition*,uint32_t,uint8_t*,uint32_t){return 0;}
static int esp_ota_set_boot_partition(const Partition*){return 0;}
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
 void end(){}
};
"""
        cases = r"""
static void reset(){
 uploadOk=true;uploadStarted=uploadFinished=bridgeReply.received=bridgeReply.acknowledged=false;
 uploadError.clear();uploadRpError=uploadRpResult=-1;updateOffset=0;updateHeaderUsed=0;
 uploadHeader={};updateArmed=1;commits=aborts=0;rejectedOp=-1;
}
static void start(){
 uint8_t h[64]{};std::memcpy(h,"TPFW",4);std::memcpy(h+4,kProjectUpdateId,16);
 h[20]=h[21]=h[22]=1;put32(h+24,512);put32(h+60,crc32(h,60));
 assert(updateBytes(h,64)&&uploadStarted);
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
