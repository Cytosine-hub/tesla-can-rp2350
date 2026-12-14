// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <WebServer.h>
#include <sys/socket.h>
#include <cerrno>

// Arduino-ESP32's WebServer waits up to 5 s for the first byte from a
// speculative browser connection. Keep a small number of those sockets
// aside, without starting a second parser or interleaving any handlers.
class DashboardServer final : public WebServer {
 public:
  using WebServer::WebServer;

  void handleClient() override {
    const uint32_t now=millis();
    for(auto& asset:assets_)if(asset.data)advance(asset,now);
    reused_=false;
    Pending *freeSlot=nullptr,*oldest=nullptr;
    for(auto& p:waiting_){
      if(p.client.fd()>=0){
        if(ready(p.client,p.partial)){
          _currentClient=p.client;
          _statusChange=p.since;
          _currentStatus=HC_WAIT_READ;
          reused_=p.keep;
          p.client.stop(); // WiFiClient shares the socket with _currentClient.
          freeSlot=&p;
          break;
        }
        if(uint32_t(now-p.since)<(p.keep||p.partial?2000u:1000u) && p.client.connected()){
          if(!oldest || (oldest->keep && !p.keep) ||
             (oldest->keep==p.keep && uint32_t(now-p.since)>uint32_t(now-oldest->since)))oldest=&p;
          continue;
        }
        if(p.partial)++incompleteHeaders;
        p.client.stop();
      }
      if(!freeSlot)freeSlot=&p;
    }
    // Even with three speculative sockets, let an incoming real request
    // through immediately. Only replace a slot for another empty socket.
    if(_currentStatus==HC_NONE){
      _currentClient=_server.available();
      if(_currentClient.fd()>=0){
        _statusChange=now;
        _currentStatus=HC_WAIT_READ;
      }
    }
    // Do not call the synchronous readStringUntil on a short, partial
    // header. Leave parsing, request bodies and OTA to the pinned core.
    int partial=0;
    if(_currentStatus==HC_WAIT_READ && (reused_ || ready(_currentClient,partial)))
      WebServer::handleClient();
    if(_currentStatus==HC_WAIT_READ){
      if(!freeSlot){
        freeSlot=oldest;
        if(freeSlot->partial)++incompleteHeaders;
        freeSlot->client.stop();
      }
      freeSlot->client=_currentClient;
      freeSlot->since=_statusChange;
      freeSlot->keep=false;
      freeSlot->partial=partial;
      _currentClient.stop();
      _currentStatus=HC_NONE;
      ++deferred;
    }
    const uint32_t elapsed=millis()-now;
    if(elapsed>longestMs)longestMs=elapsed;
    if(elapsed>=500){++slow;lastSlow=now;}
  }

  // Only constant, flash-backed gzip arrays can outlive an HTTP handler.
  // Keep no heap copy and yield between chunks, including on backpressure.
  void sendAsset(const char* type,const uint8_t* data,size_t size){
    for(auto& a:assets_)if(!a.data){
      char header[192];
      const int n=snprintf(header,sizeof header,
        "HTTP/1.%u 200 OK\r\nContent-Type: %s\r\nContent-Encoding: gzip\r\nCache-Control: no-store\r\n"
        "Content-Length: %u\r\nConnection: close\r\n\r\n",_currentVersion==1?1u:0u,type,unsigned(size));
      if(n<=0 || size_t(n)>=sizeof header || ::send(_currentClient.fd(),header,n,MSG_DONTWAIT)!=n){
        ++assetFailures;return;
      }
      a.client=_currentClient;a.data=data;a.left=size;a.started=a.progress=millis();a.retry=false;
      return;
    }
    ++assetFailures;
    constexpr char busy[]="HTTP/1.1 503 Busy\r\nRetry-After: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    ::send(_currentClient.fd(),busy,sizeof busy-1,MSG_DONTWAIT);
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
      slot->partial=0;
    }
  }

  uint32_t deferred=0,slow=0,longestMs=0,lastSlow=0,assetFailures=0,incompleteHeaders=0;
  uint32_t statusReads=0,statusReused=0,statusWriteFailures=0;

 private:
  bool reused_=false;
  struct Pending { WiFiClient client; uint32_t since=0; int partial=0; bool keep=false; };
  Pending waiting_[3];
  struct Asset {
    WiFiClient client;
    const uint8_t* data=nullptr;
    size_t left=0;
    uint32_t started=0,progress=0,attempt=0;
    bool retry=false;
  } assets_[2];

  static bool ready(WiFiClient& client,int& partial){
    const int available=client.available();
    if(available<=0 || available==partial)return false;
    char buffer[1024];
    if(size_t(available)>sizeof buffer)return true;
    const int n=::recv(client.fd(),buffer,available,MSG_PEEK|MSG_DONTWAIT);
    // lwIP can expose just the first pbuf. Never discard a valid header
    // split across buffers or bytes already buffered by WiFiClient.
    if(n!=available)return true;
    for(int i=3;i<n;++i)if(buffer[i]=='\n' && buffer[i-1]=='\r' &&
        buffer[i-2]=='\n' && buffer[i-3]=='\r')return true;
    partial=n;
    return false;
  }

  void advance(Asset& a,uint32_t now){
    if(a.retry && uint32_t(now-a.attempt)<10)return;
    if(uint32_t(now-a.progress)<6000 && uint32_t(now-a.started)<20000){
      const int n=::send(a.client.fd(),reinterpret_cast<const char*>(a.data),
                         a.left>2920?2920:a.left,MSG_DONTWAIT);
      if(n>0){
        a.data+=n;a.left-=n;a.progress=now;a.retry=false;
        if(a.left)return;
      }else if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==ENOMEM || errno==ENOBUFS)){
        a.attempt=now;a.retry=true;return;
      }
    }
    if(a.left)++assetFailures;
    a.client.stop();a.data=nullptr;
  }
};
