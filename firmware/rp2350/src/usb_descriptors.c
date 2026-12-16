// SPDX-License-Identifier: GPL-3.0-or-later
#include "tusb.h"
#include "pico/unique_id.h"
#include <string.h>
// TinyUSB example VID/PID, for local prototypes only, not commercial products.
static const tusb_desc_device_t device = {
  .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
  .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
  .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = 64, .idVendor = 0xcafe, .idProduct = 0x4011,
  .bcdDevice = 0x0001, .iManufacturer = 1, .iProduct = 2,
  .iSerialNumber = 3, .bNumConfigurations = 1,
};
uint8_t const* tud_descriptor_device_cb(void) { return (uint8_t const*)&device; }
static const uint8_t configuration[] = {
  TUD_CONFIG_DESCRIPTOR(1, 2, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN, 0, 100),
  TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
};
uint8_t const* tud_descriptor_configuration_cb(uint8_t index) { (void)index; return configuration; }
uint16_t const* tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
  (void)langid;
  static uint16_t desc[64]; static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
  if (!index) { desc[0] = (TUSB_DESC_STRING << 8) | 4; desc[1] = 0x0409; return desc; }
  if (index > 4) return NULL;
  pico_get_unique_board_id_string(serial, sizeof(serial));
  const char* strings[] = {"", "Tesla CAN RP2350", "Three-bus CAN bench bridge", serial, "Control"};
  size_t count = strlen(strings[index]); if (count > 63) count = 63;
  for (size_t i = 0; i < count; ++i) desc[1 + i] = strings[index][i];
  desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * count + 2)); return desc;
}
