// SPDX-License-Identifier: GPL-3.0-or-later
#include "nav_worker.hpp"
#include "route_ble.hpp"
#include <NimBLEDevice.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace nav_worker {
namespace {
QueueHandle_t commands=nullptr;
std::atomic<bool> initialized{false},resetOk{false};
std::atomic<uint32_t> completedToken{0};

class ScanCallbacks final : public NimBLEScanCallbacks {
  void onDiscovered(const NimBLEAdvertisedDevice* device) override {
    route_ble::advertisement(device);
  }
  void onResult(const NimBLEAdvertisedDevice* device) override {
    route_ble::advertisement(device);
  }
};
ScanCallbacks callbacks;

bool ensure(){
  if(initialized)return true;
  if(!NimBLEDevice::init("TeslaPort-Navigation"))return false;
  NimBLEDevice::setSecurityAuth(true,false,true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  auto* scan=NimBLEDevice::getScan();
  scan->setScanCallbacks(&callbacks,false);
  scan->setActiveScan(true);
  scan->setMaxResults(0);
  initialized=true;
  return true;
}

void stopRadio(){
  if(!initialized)return;
  const bool stopped=NimBLEDevice::deinit(true);
  initialized=NimBLEDevice::isInitialized();
  if(stopped)route_ble::releaseRadio();
}

TickType_t serviceRadio(){
  if(route_ble::needsRadio()){
    route_ble::step(ensure());
    return pdMS_TO_TICKS(20);
  }
  route_ble::idle();
  stopRadio();
  return portMAX_DELAY;
}

void run(void*){
  TickType_t wait=portMAX_DELAY;
  while(true){
    Request req{};
    if(xQueueReceive(commands,&req,wait)==pdTRUE){
      switch(req.op){
        case Op::Wake: break;
        case Op::Pair:
        case Op::Forget:
          route_ble::command(req.vin,req.op==Op::Forget);
          break;
        case Op::FactoryReset:
          route_ble::shutdown();
          // Also clear bonds left by older firmware on an explicit factory reset.
          resetOk.store(ensure() && NimBLEDevice::deleteAllBonds(),std::memory_order_relaxed);
          stopRadio();
          completedToken.store(req.token,std::memory_order_release);
          break;
      }
    }
    wait=serviceRadio();
  }
}
} // namespace

// Only the Arduino loop enqueues work. All GATT calls stay on the worker.
bool request(const Request& req){
  if(!commands){
    commands=xQueueCreate(3,sizeof(Request));
    if(!commands)return false;
    if(xTaskCreate(run,"nav-worker",12288,nullptr,1,nullptr)!=pdPASS){
      vQueueDelete(commands);
      commands=nullptr;
      return false;
    }
  }
  return xQueueSend(commands,&req,0)==pdTRUE;
}
bool radioActive(){return initialized.load();}
bool completed(uint32_t token,bool& ok){
  if(!token || completedToken.load(std::memory_order_acquire)!=token)return false;
  ok=resetOk.load(std::memory_order_relaxed);
  return true;
}
} // namespace nav_worker
