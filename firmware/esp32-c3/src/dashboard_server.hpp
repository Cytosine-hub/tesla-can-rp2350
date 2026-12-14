// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <WebServer.h>
#include <sys/socket.h>

// Arduino-ESP32's WebServer waits up to 5 s for the first byte from a
// speculative browser connection. Keep a small number of those sockets
// aside, without starting a second parser or interleaving any handlers.
class DashboardServer final : public WebServer {
 public:
  using WebServer::WebServer;

  void handleClient() override {
    const uint32_t now=millis();
    reused_=false;
    Pending *freeSlot=nullptr,*oldest=nullptr;
    for(auto& p:waiting_){
      if(p.client.fd()>=0){
        if(p.client.available()){
          _currentClient=p.client;
          _statusChange=p.since;
          _currentStatus=HC_WAIT_READ;
          reused_=p.keep;
          p.client.stop(); // WiFiClient shares the socket with _currentClient.
          freeSlot=&p;
          break;
        }
        if(uint32_t(now-p.since)<(p.keep?2000u:1000u) && p.client.connected()){
          if(!oldest || (oldest->keep && !p.keep) ||
             (oldest->keep==p.keep && uint32_t(now-p.since)>uint32_t(now-oldest->since)))oldest=&p;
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
      freeSlot->keep=false;
      _currentClient.stop();
      _currentStatus=HC_NONE;
      ++deferred;
    }
    const uint32_t elapsed=millis()-now;
    if(elapsed>longestMs)longestMs=elapsed;
    if(elapsed>=500)++slow;
  }

  // The pinned WebServer unconditionally closes every response. Retain
  // only small, bodyless HTTP/1.1 status GETs in the existing socket pool.
  // A subsequent request still goes through the ordinary parser and ACLs.
  void sendDashboard(const String& json){
    ++statusReads;
    if(reused_)++statusReused;
    const String connection=header("Connection");
    Pending* slot=nullptr;
    if(_currentVersion==1 && (!connection.length() || connection.equalsIgnoreCase("keep-alive")) &&
       !hasHeader("Content-Length") && !hasHeader("Transfer-Encoding")){
      unsigned count=0;
      for(auto& p:waiting_){
        if(p.client.fd()<0)slot=&p;
        else if(p.keep)++count;
      }
      if(count>=2)slot=nullptr;
    }
    // A single nonblocking write prevents a stalled phone from holding up
    // UART receive or another dashboard. Discard a short response and close.
    char reply[896];
    const int n=snprintf(reply,sizeof reply,
        "HTTP/1.%u 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n"
        "Content-Length: %u\r\nConnection: %s\r\n\r\n",
        _currentVersion==1?1u:0u,unsigned(json.length()),slot?"keep-alive":"close");
    if(n<=0 || size_t(n)+json.length()>sizeof reply){++statusWriteFailures;return;}
    memcpy(reply+n,json.c_str(),json.length());
    const size_t size=n+json.length();
    if(::send(_currentClient.fd(),reply,size,MSG_DONTWAIT)!=int(size)){
      ++statusWriteFailures;
      return;
    }
    if(slot){
      slot->client=_currentClient;
      slot->since=millis();
      slot->keep=true;
    }
  }

  uint32_t deferred=0,slow=0,longestMs=0;
  uint32_t statusReads=0,statusReused=0,statusWriteFailures=0;

 private:
  bool reused_=false;
  struct Pending { WiFiClient client; uint32_t since=0; bool keep=false; };
  Pending waiting_[3];
};
