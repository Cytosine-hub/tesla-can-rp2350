// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tesla_port/update_model.hpp"
namespace ota {
void bootHealth();
bool active();
bool command(const tesla_port::UpdateRequest&,uint32_t boot,uint32_t now);
tesla_port::Packet status(uint16_t sequence,uint32_t boot,bool withVersion);
void service(uint32_t now);
}
