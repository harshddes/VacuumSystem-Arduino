#pragma once
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <LittleFileSystem.h>
#include <MBRBlockDevice.h>
#include <WiFi.h>
#include <hal/trng_api.h>
#include "EstClock.h"
#include "FaultHistory.h"
#include "Installation.h"

namespace opta_services {
inline uint32_t utcClock() {
  const auto now=time(nullptr);
  return maize::validUtc(now) ? uint32_t(now) : 0;
}

class FaultStore {
  struct StoredState {
    maize::FaultHistory history;
    uint32_t igOffSelected=0;
  };
  static constexpr const char* path="/maize/maize-faults-v2.bin";
  static constexpr const char* temporary="/maize/maize-faults-v2.tmp";
  mbed::LittleFileSystem fs{"maize"};
  rtos::Thread worker{osPriorityLow,4096};
  rtos::EventFlags changed;
  rtos::Mutex lock;
  StoredState pending;
  std::atomic<int> status{0};
  bool durable=false, dirty=false;
  uint32_t lastQueue=0;

  static int write(const StoredState& next) {
    FILE* file=fopen(temporary,"wb");
    if (!file) return -1;
    const bool written=fwrite(&next,sizeof next,1,file)==1;
    const bool closed=fclose(file)==0;
    return written && closed ? rename(temporary,path) : -1;
  }

  void writeLoop() {
    for (;;) {
      changed.wait_any(1);
      lock.lock();
      const auto next=pending;
      lock.unlock();
      status=write(next);
    }
  }

  void importHistory() {
    struct LegacyEvent { uint32_t timestamp,cause,request,tripped; };
    struct LegacyHistory { LegacyEvent entries[maize::faultHistoryCapacity]; uint32_t recorded,observedLatch; } saved;
    FILE* file=fopen("/maize/maize-faults-v1.bin","rb");
    if (!file) { if (errno!=ENOENT) status=-1; return; }
    const bool loaded=fread(&saved,sizeof saved,1,file)==1 && fgetc(file)==EOF && !ferror(file);
    const bool closed=fclose(file)==0;
    if (!loaded || !closed || saved.recorded>maize::faultHistoryCapacity) { status=-1; return; }
    history.recorded=saved.recorded;
    for (unsigned i=0;i<saved.recorded;i++) {
      const auto& e=saved.entries[i];
      history.entries[i]={e.timestamp,e.cause,e.request,e.tripped,0};
    }
    dirty=true;
  }
public:
  maize::FaultHistory history;
  bool igOffSelected=false;

  void begin() {
    // Opta QSPI partition 4 holds user data. Mount it without modifying its format.
    auto* flash=mbed::BlockDevice::get_default_instance();
    if (!flash) return;
    static mbed::MBRBlockDevice userData(flash,4);
    if (fs.mount(&userData)!=0) return;
    if (FILE* file=fopen(path,"rb")) {
      StoredState saved;
      const bool loaded=fread(&saved,sizeof saved,1,file)==1 && fgetc(file)==EOF && !ferror(file);
      const bool closed=fclose(file)==0;
      if (loaded && closed && saved.history.recorded<=maize::faultHistoryCapacity && saved.igOffSelected<=1) {
        history=saved.history;
        igOffSelected=saved.igOffSelected;
        history.observedLatch=0;
        history.observedHornet=0;
      } else status=-1;
    } else if (errno==ENOENT) importHistory();
    else status=-1;
    durable=worker.start(mbed::callback(this,&FaultStore::writeLoop))==osOK;
  }

  void observe(uint32_t utc,uint32_t latch,uint32_t rejected,uint32_t request,uint32_t hornet,bool operatorIgOff) {
    if (history.observe(utc,latch,rejected,request,hornet) || operatorIgOff!=igOffSelected) dirty=true;
    igOffSelected=operatorIgOff;
  }

  void service(uint32_t now) {
    const bool retry=status.load()!=0 && lastQueue && now-lastQueue>=5000;
    if (!durable || (!dirty && !retry) || !lock.trylock()) return;
    pending={history,igOffSelected};
    dirty=false;
    lastQueue=now;
    lock.unlock();
    changed.set(1);
  }

  const char* storageStatus() const {
    return durable && status.load()==0 ? "flash" : "flash error";
  }
};

class ClockSync {
  rtos::Thread worker{osPriorityLow,6144};
  std::atomic<uint32_t> receivedUtc{0};
  NetworkInterface* ethernet=nullptr;

  static uint32_t query(NetworkInterface* network) {
    if (!network) return 0;
    SocketAddress server, sender;
    if (network->gethostbyname(installation::timeServer,&server)!=NSAPI_ERROR_OK) return 0;
    server.set_port(123);
    UDPSocket socket;
    if (socket.open(network)!=NSAPI_ERROR_OK) return 0;
    socket.set_timeout(1200);

    uint8_t request[48]={0x23}; // SNTP v4 client.
    trng_t random{};
    size_t generated=0;
    trng_init(&random);
    const int entropy=trng_get_bytes(&random,request+40,8,&generated);
    trng_free(&random);
    if (entropy!=0 || generated!=8) return 0;
    if (socket.sendto(server,request,sizeof request)!=int(sizeof request)) return 0;
    uint8_t reply[68];
    const int count=socket.recvfrom(&sender,reply,sizeof reply);
    if (count<48 || sender!=server || (reply[0]&7)!=4 || (reply[0]>>6)==3 ||
        !reply[1] || reply[1]>15 || memcmp(reply+24,request+40,8)!=0) return 0;

    constexpr uint64_t ntpToUnix=2208988800ULL;
    uint64_t seconds=(uint32_t(reply[40])<<24)|(uint32_t(reply[41])<<16)|(uint32_t(reply[42])<<8)|reply[43];
    if (!seconds && !reply[44] && !reply[45] && !reply[46] && !reply[47]) return 0;
    if (seconds<ntpToUnix) seconds+=1ULL<<32; // NTP era 1 begins in 2036.
    const auto utc=seconds-ntpToUnix;
    return maize::validUtc(utc) ? uint32_t(utc) : 0;
  }

  void syncLoop() {
    for (;;) {
      NetworkInterface* network=ethernet;
      if (installation::timeWifiSsid[0]) {
        if (WiFi.status()!=WL_CONNECTED)
          WiFi.begin(installation::timeWifiSsid,installation::timeWifiPassphrase,ENC_TYPE_WPA2);
        network=WiFi.status()==WL_CONNECTED ? WiFi.getNetwork() : nullptr;
      }
      const auto utc=query(network);
      if (utc) receivedUtc=utc;
      rtos::ThisThread::sleep_for(std::chrono::seconds(utc?1800:60));
    }
  }

public:
  void begin(NetworkInterface* wired) {
    if (!installation::timeServer[0]) return;
    ethernet=wired;
    worker.start(mbed::callback(this,&ClockSync::syncLoop));
  }

  void service() {
    const auto utc=receivedUtc.exchange(0);
    if (utc) set_time(time_t(utc));
  }
};
}
