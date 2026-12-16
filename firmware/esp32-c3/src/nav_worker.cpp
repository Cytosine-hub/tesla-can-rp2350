// SPDX-License-Identifier: GPL-3.0-or-later
#include "nav_worker.hpp"
#include "dashboard_power.hpp"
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
  // Allow a repeated advertisement when an earlier scan response was
  // missed. The matching callback latches only the first matching peer.
  scan->setScanCallbacks(&callbacks,true);
  scan->setActiveScan(true);
  scan->setInterval(80);
  scan->setWindow(32);
  scan->setMaxResults(0);
  initialized=true;
  return true;
}

bool stopRadio(){
  if(!initialized)return true;
  // deleteClient on a live connection queues a disconnect. The GAP
  // callback owns the client until completion. Stopping the host early
  // can leave our sole slot occupied and suppress the next advertisement.
  if(NimBLEDevice::getCreatedClientCount())return false;
  const bool stopped=NimBLEDevice::deinit(true);
  initialized=NimBLEDevice::isInitialized();
  if(stopped)route_ble::releaseRadio();
  return !initialized;
}

TickType_t serviceRadio(){
  if(route_ble::needsRadio()){
    route_ble::step(ensure());
    return pdMS_TO_TICKS(20);
  }
  route_ble::idle();
  return stopRadio()?portMAX_DELAY:pdMS_TO_TICKS(100);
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
  // Never start a new BLE session with station power saving forced off.
  if(!dashboardPower.restore())return false;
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
