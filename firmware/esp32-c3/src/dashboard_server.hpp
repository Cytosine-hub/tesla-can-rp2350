// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <WebServer.h>

// Arduino-ESP32's WebServer waits up to 5 s for the first byte from a
// speculative browser connection. Keep a small number of those sockets
// aside, without starting a second parser or interleaving any handlers.
class DashboardServer final : public WebServer {
 public:
  using WebServer::WebServer;

  void handleClient() override {
    const uint32_t now=millis();
    Pending *freeSlot=nullptr,*oldest=nullptr;
    for(auto& p:waiting_){
      if(p.client.fd()>=0){
        if(p.client.available()){
          _currentClient=p.client;
          _statusChange=p.since;
          _currentStatus=HC_WAIT_READ;
          p.client.stop(); // WiFiClient shares the socket with _currentClient.
          freeSlot=&p;
          break;
        }
        if(uint32_t(now-p.since)<1000 && p.client.connected()){
          if(!oldest || uint32_t(now-p.since)>uint32_t(now-oldest->since))oldest=&p;
          continue;
        }
        p.client.stop();
      }
      if(!freeSlot)freeSlot=&p;
    }
    // Even with three speculative sockets, let an incoming real request
    // through immediately. Only replace a slot for another empty socket.
    WebServer::handleClient();
    // In the pinned core HC_WAIT_READ survives handleClient only if no
    // bytes were read. Body reception and OTA keep the core's own timeouts.
    if(_currentStatus==HC_WAIT_READ){
      if(!freeSlot){
        freeSlot=oldest;
        freeSlot->client.stop();
      }
      freeSlot->client=_currentClient;
      freeSlot->since=_statusChange;
      _currentClient.stop();
      _currentStatus=HC_NONE;
      ++deferred;
    }
    const uint32_t elapsed=millis()-now;
    if(elapsed>longestMs)longestMs=elapsed;
    if(elapsed>=500)++slow;
  }

  uint32_t deferred=0,slow=0,longestMs=0;

 private:
  struct Pending { WiFiClient client; uint32_t since=0; };
  Pending waiting_[3];
};
