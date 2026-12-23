// SPDX-License-Identifier: GPL-3.0-or-later
#include "console_settings.hpp"
#include "hardware/address_mapped.h"
#include "hardware/flash.h"
#include "pico/bootrom.h"
#include "pico/flash.h"

namespace console {
namespace {
constexpr uint32_t kSettingsOffset = 4088 * 1024;
constexpr uint32_t kMagic = 0x31535054;  // TPS1
constexpr size_t kBusinessOffset = 24;
constexpr size_t kAdvancedOffset = kBusinessOffset + kBusinessSettingsSize;
// Flash-only cache in the unused tail of the AdvancedSettings area. The
// 128-byte UART contract retains zero reserved bytes.
constexpr size_t kServiceCacheOffset=kAdvancedOffset+112;
constexpr size_t kServiceCacheSize=12;
constexpr uint8_t kServiceCacheMarker=0xa1;
static_assert(kAdvancedUsedBytes<=112);
static_assert(kServiceCacheOffset+kServiceCacheSize<=kAdvancedOffset+kAdvancedSettingsSize);
constexpr size_t kCrcOffset = FLASH_PAGE_SIZE - 4;
constexpr unsigned kPagesPerSector = FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE;
static_assert(kAdvancedOffset + kAdvancedSettingsSize <= kCrcOffset);
static_assert(PICO_FLASH_SIZE_BYTES >= kSettingsOffset + 2 * FLASH_SECTOR_SIZE);

struct Page {
  alignas(4) uint8_t data[FLASH_PAGE_SIZE]{};
};

Page verified;
uint32_t sequence = 0, attemptedSequence = 0;
unsigned activeSector = 0, usedPages[2]{};
bool writable = true, unverifiedWrite = false;

bool flashOp(uint32_t operation, unsigned sector, unsigned page, uint8_t* data) {
  if (!bootrom_try_acquire_lock(BOOTROM_LOCK_FLASH_OP)) return false;
  const cflash_flags_t flags{(operation << CFLASH_OP_LSB) |
      (CFLASH_SECLEVEL_VALUE_SECURE << CFLASH_SECLEVEL_LSB) |
      (CFLASH_ASPACE_VALUE_STORAGE << CFLASH_ASPACE_LSB)};
  const uintptr_t address = XIP_BASE + kSettingsOffset + sector * FLASH_SECTOR_SIZE + page * FLASH_PAGE_SIZE;
  int result = -1;
  rom_helper_flash_op_params_t params{flags, address,
      operation == CFLASH_OP_VALUE_ERASE ? FLASH_SECTOR_SIZE : FLASH_PAGE_SIZE, data, &result};
  // This firmware is copy_to_ram, including the core1 IRQ and can2040 paths.
  // The SDK leaves core1 running while core0 temporarily takes Flash offline.
  const int safe = flash_safe_execute(rom_helper_flash_op, &params, 500);
  bootrom_release_lock(BOOTROM_LOCK_FLASH_OP);
  return safe == PICO_OK && result == 0;
}

bool encode(const Settings& s, Page& page) {
  auto* d = page.data;
  put32(d, kMagic);
  for (unsigned bus = 0; bus < kBusCount; ++bus) {
    d[8 + bus] = uint8_t(s.can.modes[bus]);
    d[11 + bus] = s.can.bitrates[bus] / 125000;
  }
  d[14] = uint8_t(s.profile);
  d[15] = s.can.silent | (s.capture << 1) | (s.journal << 2) |
      (s.logger << 3) | (s.research << 4) | (s.businessConfigured << 5);
  d[16] = s.loggerMask;
  d[17] = s.researchMode;
  d[18] = s.researchBus;
  d[19] = 1;  // Model-linked observer version; older records migrate once.
  put16(d + 20, s.researchPre);
  put16(d + 22, s.researchPost);
  if(!writeBusinessSettings(s.business,d+kBusinessOffset,kBusinessSettingsSize)||
     !writeAdvancedSettings(s.advanced,d+kAdvancedOffset,kAdvancedSettingsSize))return false;
  const auto config=s.business.configuration();
  if(s.advanced[AdvancedField::ServiceRestoreWake]&&(config.preview&featureBit(Feature::ServiceSettings))&&
     ServiceWakeReplay::supported(config)&&s.serviceCache.matches(config)){
    auto* cache=d+kServiceCacheOffset;
    cache[0]=kServiceCacheMarker;cache[1]=s.serviceCache.vehicle;cache[2]=s.serviceCache.turn;
    std::memcpy(cache+3,s.serviceCache.buses,3);std::memcpy(cache+6,s.serviceCache.data,6);
  }
  return true;
}

bool decode(const Page& page, Settings& s) {
  const auto* d = page.data;
  if (get32(d) != kMagic || !get32(d + 4) || get32(d + kCrcOffset) != crc32(d, kCrcOffset) ||
      d[14] > uint8_t(Profile::Automatic) || d[19] > 1 || d[15] > 63 || !d[16] || d[16] > 7 ||
      d[17] > 5 || d[18] >= kBusCount || get16(d + 20) > 5000 || get16(d + 22) > 60000)
    return false;
  for (unsigned bus = 0; bus < kBusCount; ++bus) {
    if (d[8 + bus] > uint8_t(Mode::Vehicle) || !validBitrate(d[11 + bus] * 125000u))
      return false;
    s.can.modes[bus] = Mode(d[8 + bus]);
    s.can.bitrates[bus] = d[11 + bus] * 125000u;
  }
  s.profile = Profile(d[14]);
  s.can.silent = d[15] & 1;
  s.capture = d[15] & 2;
  s.journal = d[15] & 4;
  s.logger = d[15] & 8;
  s.research = d[15] & 16;
  s.businessConfigured = d[15] & 32;
  s.loggerMask = d[16];
  s.researchMode = d[17];
  s.researchBus = d[18];
  s.researchPre = get16(d + 20);
  s.researchPost = get16(d + 22);
  const auto* cache=d+kServiceCacheOffset;
  if(cache[0]!=0&&cache[0]!=kServiceCacheMarker)return false;
  if(!cache[0])for(size_t n=1;n<kServiceCacheSize;++n)if(cache[n])return false;
  uint8_t advanced[kAdvancedSettingsSize];std::memcpy(advanced,d+kAdvancedOffset,sizeof advanced);
  std::memset(advanced+kServiceCacheOffset-kAdvancedOffset,0,kServiceCacheSize);
  const bool valid=readBusinessSettings(d+kBusinessOffset,kBusinessSettingsSize,s.business)&&
      readAdvancedSettings(advanced,sizeof advanced,s.advanced);
  s.serviceCache={};
  const auto config=s.business.configuration();
  if(valid&&cache[0]==kServiceCacheMarker&&s.advanced[AdvancedField::ServiceRestoreWake]&&
     (config.preview&featureBit(Feature::ServiceSettings))&&ServiceWakeReplay::supported(config)){
    ServiceRestoreCache candidate;candidate.valid=true;candidate.vehicle=cache[1];candidate.turn=cache[2];
    std::memcpy(candidate.buses,cache+3,3);std::memcpy(candidate.data,cache+6,6);
    if(candidate.matches(config))s.serviceCache=candidate;
  }
  if(valid && d[19]==0 && s.businessConfigured) s.profile=Profile::Automatic;
  return valid;
}

bool erased(const Page& page) {
  for (const auto byte : page.data)
    if (byte != 0xff) return false;
  return true;
}
}

Settings load() {
  Settings settings;
  for (unsigned sector = 0; sector < 2; ++sector) {
    for (unsigned index = 0; index < kPagesPerSector; ++index) {
      Page page;
      if (!flashOp(CFLASH_OP_VALUE_READ, sector, index, page.data)) {
        writable = false;
        break;
      }
      if (erased(page)) continue;
      usedPages[sector] = index + 1;
      const uint32_t candidate = get32(page.data + 4);
      Settings parsed;
      if ((!sequence || int32_t(candidate - sequence) > 0) && decode(page, parsed)) {
        sequence = candidate;
        activeSector = sector;
        verified = page;
        settings = parsed;
      }
    }
  }
  if (!writable || (!sequence && (usedPages[0] || usedPages[1])))
    settings.can.setSilent(true);
  attemptedSequence = sequence;
  return settings;
}

bool save(const Settings& settings) {
  Page page;
  if (!writable || !encode(settings, page)) return false;
  if (sequence && !unverifiedWrite && !std::memcmp(page.data + 8, verified.data + 8, kCrcOffset - 8))
    return true;
  const uint32_t next = attemptedSequence == UINT32_MAX ? 1 : attemptedSequence + 1;
  put32(page.data + 4, next);
  put32(page.data + kCrcOffset, crc32(page.data, kCrcOffset));
  unsigned sector = activeSector;
  if (usedPages[sector] == kPagesPerSector) {
    sector ^= 1;
    // Keep the sector containing the latest verified record until its
    // replacement is committed and read back in the other sector.
    if (usedPages[sector] && !flashOp(CFLASH_OP_VALUE_ERASE, sector, 0, nullptr)) return false;
    usedPages[sector] = 0;
  }
  const unsigned index = usedPages[sector]++;
  Page check;
  attemptedSequence = next;
  unverifiedWrite = true;
  if (!flashOp(CFLASH_OP_VALUE_PROGRAM, sector, index, page.data) ||
      !flashOp(CFLASH_OP_VALUE_READ, sector, index, check.data) ||
      std::memcmp(check.data, page.data, sizeof(page.data)))
    return false;
  sequence = next;
  activeSector = sector;
  verified = page;
  unverifiedWrite = false;
  return true;
}
}
