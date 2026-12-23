"""Run the RP2350 settings journal against simulated NOR flash and reboots."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <cassert>
#include <cstring>
#include <cstdint>

constexpr uint32_t FLASH_PAGE_SIZE = 256, FLASH_SECTOR_SIZE = 4096;
constexpr uint32_t PICO_FLASH_SIZE_BYTES = 4 * 1024 * 1024, XIP_BASE = 0x10000000;
constexpr uint32_t BOOTROM_LOCK_FLASH_OP = 1, CFLASH_OP_LSB = 0;
constexpr uint32_t CFLASH_SECLEVEL_LSB = 8, CFLASH_SECLEVEL_VALUE_SECURE = 1;
constexpr uint32_t CFLASH_ASPACE_LSB = 16, CFLASH_ASPACE_VALUE_STORAGE = 0;
constexpr uint32_t CFLASH_OP_VALUE_ERASE = 1, CFLASH_OP_VALUE_PROGRAM = 2, CFLASH_OP_VALUE_READ = 3;
constexpr int PICO_OK = 0;
struct cflash_flags_t {uint32_t flags;};
struct rom_helper_flash_op_params_t {
  cflash_flags_t flags;
  uintptr_t addr;
  uint32_t size;
  uint8_t* buf;
  int* res;
};
static uint8_t flash[2 * FLASH_SECTOR_SIZE];
static unsigned programs, erases;
static bool tearProgram, failReadback, unreadable;
static bool bootrom_try_acquire_lock(unsigned) {return true;}
static void bootrom_release_lock(unsigned) {}
static int flash_safe_execute(void(*operation)(void*), void* params, unsigned) {
  operation(params);
  return PICO_OK;
}
static void rom_helper_flash_op(void* opaque) {
  const auto& p = *static_cast<rom_helper_flash_op_params_t*>(opaque);
  const auto offset = p.addr - (XIP_BASE + 4088 * 1024);
  assert(offset + p.size <= sizeof(flash));
  auto* data = flash + offset;
  *p.res = 0;
  switch (p.flags.flags & 0xff) {
    case CFLASH_OP_VALUE_ERASE:
      assert(p.size == FLASH_SECTOR_SIZE && offset % FLASH_SECTOR_SIZE == 0);
      std::memset(data, 0xff, p.size);
      ++erases;
      break;
    case CFLASH_OP_VALUE_PROGRAM:
      assert(p.size == FLASH_PAGE_SIZE && offset % FLASH_PAGE_SIZE == 0);
      for (unsigned n = 0; n < (tearProgram ? 80 : p.size); ++n) {
        assert(data[n] == 0xff);
        data[n] &= p.buf[n];
      }
      ++programs;
      *p.res = tearProgram ? -1 : 0;
      tearProgram = false;
      break;
    case CFLASH_OP_VALUE_READ:
      if (failReadback || unreadable) {
        failReadback = false;
        *p.res = -1;
      } else {
        std::memcpy(p.buf, data, p.size);
      }
      break;
  }
}

#include "console_settings.cpp"

static console::Settings reboot() {
  console::sequence = console::attemptedSequence = 0;
  console::activeSector = console::usedPages[0] = console::usedPages[1] = 0;
  console::verified = {};
  console::writable = true;
  console::unverifiedWrite = false;
  return console::load();
}

int main() {
  using namespace tesla_port;
  std::memset(flash, 0xff, sizeof(flash));
  const auto defaults = reboot();
  assert(!defaults.can.silent && defaults.can.modes[0] == Mode::Vehicle);
  assert(defaults.advanced[AdvancedField::ServiceRestoreMode]==0 && defaults.advanced[AdvancedField::ServiceRestoreBurst]==0);
  auto s = defaults;
  s.can.setSilent(true);
  tearProgram = true;
  assert(!console::save(s));
  assert(reboot().can.silent);

  s.can.setSilent(false);
  s.can.modes[0] = Mode::Disabled;
  s.can.modes[2] = Mode::Silent;
  s.can.bitrates[1] = 250000;
  s.businessConfigured = s.capture = s.journal = s.logger = s.research = true;
  s.loggerMask = 5;
  s.researchMode = 3;
  s.researchBus = 2;
  s.researchPre = 3500;
  s.researchPost = 6000;
  s.profile = Profile::YL399;
  s.business[BusinessField::Vehicle] = VEHICLE_MODEL_3_HIGHLAND;
  s.business[BusinessField::Turn] = 1;
  s.business[BusinessField::PreviewMask] = featureBit(Feature::AutoBlinker)|featureBit(Feature::ServiceSettings);
  s.advanced[AdvancedField::ManualBlinker] = 1;
  s.advanced[AdvancedField::ServiceRestoreMode] = 2;
  s.advanced[AdvancedField::ServiceRestoreBurst] = 1;
  assert(console::save(s));
  auto restored = reboot();
  assert(!restored.can.silent && restored.can.bitrates[1] == 250000);
  assert(restored.can.modes[0] == Mode::Disabled && restored.can.modes[2] == Mode::Silent);
  assert(restored.profile == Profile::YL399 && restored.capture && restored.journal);
  assert(restored.logger && restored.loggerMask == 5 && restored.research && restored.researchBus == 2);
  assert(restored.researchMode == 3 && restored.researchPre == 3500 && restored.researchPost == 6000);
  assert(restored.businessConfigured && restored.business[BusinessField::PreviewMask] == s.business[BusinessField::PreviewMask]);
  assert(restored.advanced[AdvancedField::ManualBlinker] == 1);
  assert(restored.advanced[AdvancedField::ServiceRestoreMode]==2 && restored.advanced[AdvancedField::ServiceRestoreBurst]==1);

  // The raw six-byte cache lives in the CRC-protected flash-only area.
  s.advanced[AdvancedField::ServiceRestoreWake]=1;
  auto config=s.business.configuration();s.serviceCache.valid=true;s.serviceCache.vehicle=config.vehicle;s.serviceCache.turn=config.turnSignal;
  std::memcpy(s.serviceCache.buses,config.buses,3);
  for(unsigned n=0;n<6;++n)s.serviceCache.data[n]=uint8_t(0x24+n);
  assert(console::save(s));const auto cachePrograms=programs;
  assert(console::save(s)&&programs==cachePrograms);
  restored=reboot();assert(restored.serviceCache.same(s.serviceCache));
  auto refreshed=s;refreshed.serviceCache.data[1]^=0x20;
  assert(console::save(refreshed));assert(reboot().serviceCache.same(refreshed.serviceCache));
  assert(console::save(s)); // restore baseline for the identity/disable cases below
  auto badRoute=s;badRoute.serviceCache.buses[1]=2;assert(console::save(badRoute));
  assert(!reboot().serviceCache.valid);assert(console::save(s));
  auto disabled=s;disabled.advanced[AdvancedField::ServiceRestoreWake]=0;assert(console::save(disabled));
  assert(!reboot().serviceCache.valid);s=disabled;s.serviceCache={};
  // Older records migrate the decoder only, preserving driving settings.
  console::Page legacyPage;
  assert(console::encode(s,legacyPage));
  legacyPage.data[19]=0;put32(legacyPage.data+4,123);
  put32(legacyPage.data+console::kCrcOffset,crc32(legacyPage.data,console::kCrcOffset));
  console::Settings migrated;
  assert(console::decode(legacyPage,migrated));
  assert(migrated.profile==Profile::Automatic && migrated.business[BusinessField::Vehicle]==VEHICLE_MODEL_3_HIGHLAND);
  assert(migrated.business[BusinessField::PreviewMask]==s.business[BusinessField::PreviewMask] && !migrated.can.silent);
  auto autoSettings=s;autoSettings.profile=Profile::Automatic;
  assert(console::save(autoSettings)&&reboot().profile==Profile::Automatic);
  assert(console::save(s));
  const auto before = programs;
  assert(console::save(s) && programs == before);
  // A programmed page with a failed verification must not outrank the retry.
  failReadback = true;
  s.profile = Profile::Unknown;
  assert(!console::save(s));
  s.profile = Profile::YL399;
  assert(console::save(s));
  assert(reboot().profile == Profile::YL399);

  for (unsigned n = 0; n < 45; ++n) {
    s.researchPost = 6000 + n;
    assert(console::save(s));
  }
  assert(erases > 0 && reboot().researchPost == 6044);
  while (console::usedPages[console::activeSector] < console::kPagesPerSector) {
    ++s.researchPost;
    assert(console::save(s));
  }
  tearProgram = true;
  const auto lastGood = s.researchPost++;
  assert(!console::save(s));
  assert(reboot().researchPost == lastGood);

  auto reset = defaults;
  reset.businessConfigured = true;
  assert(console::save(reset));
  restored = reboot();
  assert(!restored.can.silent && !restored.capture && !restored.advanced.armed());
  assert(restored.businessConfigured && restored.business[BusinessField::Vehicle] == 0);
  unreadable = true;
  assert(reboot().can.silent && !console::save(reset));
}
"""


class ConsoleSettingsTests(unittest.TestCase):
    def test_flash_reboot_rollover_and_interrupted_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            for header in ('hardware/address_mapped.h', 'hardware/flash.h',
                           'pico/bootrom.h', 'pico/flash.h'):
                stub = path / header
                stub.parent.mkdir(exist_ok=True)
                stub.touch()
            source = path / 'test.cpp'
            source.write_text(HARNESS)
            exe = path / 'test'
            includes = ('common/include', 'firmware/rp2350/include', 'firmware/rp2350/src',
                        'third_party/p4can')
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-I', tmp,
                            *(arg for folder in includes for arg in ('-I', str(ROOT / folder))),
                            str(source), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
