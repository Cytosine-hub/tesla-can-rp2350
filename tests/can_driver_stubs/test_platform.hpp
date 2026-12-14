// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
using uint = unsigned;
constexpr uint GPIO_OUT=1, GPIO_IN=0, GPIO_FUNC_SIO=5;
constexpr uint PIO0_IRQ_0=10, PIO1_IRQ_0=11, PIO2_IRQ_0=12, clk_sys=0;
void gpio_put(uint,bool);
void gpio_set_dir(uint,bool);
void gpio_set_function(uint,uint);
void gpio_init(uint);
void gpio_pull_up(uint);
bool gpio_get(uint);
void irq_set_enabled(uint,bool);
void irq_set_priority(uint,uint);
void irq_set_exclusive_handler(uint,void(*)());
uint32_t clock_get_hz(uint);
uint32_t save_and_disable_interrupts();
void restore_interrupts(uint32_t);
uint64_t get_absolute_time();
uint32_t to_ms_since_boot(uint64_t);
uint64_t time_us_64();
void tight_loop_contents();
