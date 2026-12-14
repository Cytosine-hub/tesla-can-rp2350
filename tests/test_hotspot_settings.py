"""Exercise hotspot credential storage and the dashboard form without hardware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HotspotSettingsTests(unittest.TestCase):
    def test_first_use_upgrade_migration_and_new_password_survive_restart(self):
        firmware = (ROOT / "firmware/esp32-c3/src/main.cpp").read_text()
        source = firmware[firmware.index("struct HotspotSettings"):firmware.index("static void loadStationSettings")]
        harness = r"""
#include "tesla_port/text_validation.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace tesla_port;

struct String : std::string {
  using std::string::string;
  void toCharArray(char* dest, size_t size) const {
    const auto count = std::min(size-1, length());
    std::memcpy(dest, data(), count);
    dest[count] = 0;
  }
};
static String ssid, apPassword, legacy;
static std::vector<char> stored;
static bool rejectWrite = false;

struct Preferences {
  bool begin(const char* name, bool readOnly) {return !std::strcmp(name,"tesla-port") && !readOnly;}
  void end() {}
  String getString(const char* key, const char*) {assert(!std::strcmp(key,"ap-pass"));return legacy;}
  size_t putString(const char* key, const String& value) {
    assert(!std::strcmp(key,"ap-pass"));legacy=value;return legacy.size();
  }
  size_t getBytesLength(const char* key) {assert(!std::strcmp(key,"ap-config"));return stored.size();}
  size_t getBytes(const char* key, void* data, size_t size) {
    if (getBytesLength(key) != size) return 0;
    std::memcpy(data, stored.data(), size);
    return size;
  }
  size_t putBytes(const char* key, const void* data, size_t size) {
    assert(!std::strcmp(key,"ap-config"));
    if (rejectWrite) return 0;
    const char* bytes = static_cast<const char*>(data);
    stored.assign(bytes, bytes+size);
    return size;
  }
};
"""
        cases = r"""
static constexpr auto defaultName = "TCAN";
static bool reboot() {ssid=defaultName;apPassword.clear();return loadHotspotSettings();}
int main() {
  // Upgrade from the old saved layout must reset exactly once.
  stored.assign(97, 'x');legacy="old-password";
  assert(reboot() && ssid == defaultName && apPassword == "admin123456");
  assert(hotspotPasswordRequired() && reboot() && hotspotPasswordRequired());
  const String generated = "new-password";
  const String newName = u8"车内网络";
  assert(saveHotspotSettings(newName, generated));
  assert(reboot() && ssid == newName && apPassword == generated && !hotspotPasswordRequired());
  assert(validHotspotName(String(32,'a')) && !validHotspotName(String(33,'a')));
  assert(!validHotspotName(String("a\0b",3)) && !validHotspotName("\xc0\xaf"));
  assert(!validHotspotPassword(String(7,'x')) && validHotspotPassword(String(63,'x')));
  assert(!validHotspotPassword(String(64,'x')));
  assert(saveHotspotSettings(defaultName, String(8,'!')));
  assert(reboot() && ssid == defaultName && apPassword == String(8,'!'));
  rejectWrite = true;
  assert(!saveHotspotSettings(newName, String(8,'x')));
  assert(reboot() && ssid == defaultName && apPassword == String(8,'!'));
  stored.clear();legacy.clear();
  assert(!reboot()); // Failed initial persistence cannot expose a partial setup.
  rejectWrite=false;
  assert(reboot() && hotspotPasswordRequired());
}
"""
        with tempfile.TemporaryDirectory() as directory:
            cpp, executable = Path(directory) / "hotspot.cpp", Path(directory) / "hotspot"
            cpp.write_text(harness + source + cases)
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-I",
                            str(ROOT / "common/include"), str(cpp), "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_dashboard_ap_form_keeps_existing_password_when_blank(self):
        page = (ROOT / "web/index.html").read_text()
        source = page[page.index("let hotspotEditable"):page.index("for (const button of document.querySelectorAll('[data-c3-reset]'))")]
        harness = r"""
const assert = require('node:assert/strict');
const document={hidden:false};
const fields = new Map();
const $ = id => {
  if (!fields.has(id)) fields.set(id,{value:'',disabled:true,addEventListener(){}});
  return fields.get(id);
};
const setText = (id,text) => $(id).textContent = text;
const event = {preventDefault() {}};
let firmwareTransfer=false, editable=false, reject=false, passwordRequired=false;
const writes=[];
async function readJson(path, body) {
  assert.equal(path,'/api/wifi/ap');
  if (!body) return {ssid:'TCAN',editable,password_change_required:passwordRequired};
  writes.push(body);
  if (reject) throw Error('hotspot_save_failed');
  return {ok:true,restarting:true};
}
"""
        cases = r"""
(async () => {
  await refreshHotspot();
  assert.equal($('hotspot-save').disabled,true);
  editable=true;
  await refreshHotspot();
  assert.equal($('hotspot-name').value,'TCAN');
  assert.equal($('hotspot-password').value,'');
  assert.equal($('hotspot-save').disabled,false);
  passwordRequired=true;
  await refreshHotspot();
  await saveHotspot(event);
  assert.equal(writes.length,0);
  $('hotspot-password').value='admin123456';
  await saveHotspot(event);
  assert.equal(writes.length,0);
  passwordRequired=false;
  $('hotspot-password').value='';
  await refreshHotspot();
  $('hotspot-name').value='中'.repeat(11);
  await saveHotspot(event);
  assert.equal(writes.length,0);
  $('hotspot-name').value='车内网络';
  reject=true;
  await saveHotspot(event);
  assert.equal($('hotspot-save').disabled,false);
  assert.match($('hotspot-message').textContent,/保存失败/);
  reject=false;
  await saveHotspot(event);
  assert.deepEqual(writes.at(-1),{ssid:'车内网络',password:''});
  assert.equal($('hotspot-save').disabled,true);
  assert.match($('hotspot-message').textContent,/重新连接「车内网络」/);
})().catch(error=>{console.error(error);process.exitCode=1;});
"""
        result = subprocess.run(["node", "-e", harness + source + cases], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
