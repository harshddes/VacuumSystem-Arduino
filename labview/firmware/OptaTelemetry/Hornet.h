#pragma once
#include <cmath>
#include <stdint.h>
#include <string.h>

// IGM402 binary framing. Control of the filament uses the qualified digital input.
namespace hornet {
constexpr uint8_t readIg=2, readCg1=3, readCg2=4, readStatus=0x15;
constexpr uint8_t readControlStatus=0x1c, readEmission=0x1b, readFilament=0x0c, readOverpressure=0x25;
constexpr uint8_t emission100uA=0x64, emission4mA=4;
constexpr float igMinTorr=5e-6f, igMaxTorr=0.05f; // 100 uA operating range.
constexpr uint16_t degasActive=1, filamentOn=2, dualConvection=0x400, frontPanel=0x800, quickVent=0x1000;
constexpr uint16_t faultMask=0x03f8;
// Host-side failures are above the two bytes supplied by the IGM402.
constexpr uint32_t startUnconfirmed=1UL<<16, feedbackLost=1UL<<17, profileMismatch=1UL<<18;
constexpr uint32_t alarmMask=faultMask|startUnconfirmed|feedbackLost|profileMismatch;
enum ReadingState { Unavailable, Pressure, NoSensor };

inline unsigned frameSize(uint8_t code) {
  switch (code) {
    case readStatus: case readEmission: case readFilament: return 5;
    case readControlStatus: return 6;
    case readOverpressure: return 8;
    case readIg: case readCg1: case readCg2: return 9;
    default: return 0;
  }
}

inline uint8_t checksum(const uint8_t* bytes, unsigned count) {
  uint8_t crc=0xff;
  for (unsigned i=0;i<count;++i) {
    crc^=bytes[i];
    for (unsigned bit=0;bit<8;++bit)
      crc=(crc&0x80) ? (crc<<1)^0x1d : crc<<1;
  }
  return crc;
}

inline unsigned query(uint8_t* frame, uint8_t address, uint8_t code) {
  const unsigned size=frameSize(code);
  if (!size) return 0;
  memset(frame,0,size);
  frame[0]=0x21;
  frame[1]=address;
  frame[2]=code;
  frame[size-1]=checksum(frame,size-1);
  return size;
}

inline bool validReply(const uint8_t* frame, unsigned size, uint8_t address, uint8_t code) {
  return size && size==frameSize(code) && frame[0]==0x2a && frame[1]==address &&
         frame[2]==code && frame[size-1]==checksum(frame,size-1);
}

inline bool decodeControlStatus(const uint8_t* frame,unsigned size,uint8_t address,uint16_t& status) {
  if (!validReply(frame,size,address,readControlStatus)) return false;
  status=uint16_t(frame[3]) | (uint16_t(frame[4])<<8);
  return true;
}

inline float binaryFloat(const uint8_t* data) {
  const uint32_t bits=uint32_t(data[0]) | (uint32_t(data[1])<<8) | (uint32_t(data[2])<<16) | (uint32_t(data[3])<<24);
  float value;
  static_assert(sizeof(value)==sizeof(bits),"Hornet readings use binary32");
  memcpy(&value,&bits,sizeof value);
  return value;
}

inline float decodeOverpressure(const uint8_t* frame,unsigned size,uint8_t address) {
  if (!validReply(frame,size,address,readOverpressure)) return 0;
  const float value=binaryFloat(frame+3);
  return std::isfinite(value) && value>0 && value<=igMaxTorr ? value : 0;
}

inline ReadingState decodePressure(const uint8_t* frame, unsigned size, uint8_t address,
                                   uint8_t code, float& torr) {
  if (frameSize(code)!=9 || !validReply(frame,size,address,code) || frame[3]!=0) return Unavailable;
  torr=binaryFloat(frame+4);
  if (!std::isfinite(torr) || torr<=0) return Unavailable;
  // The installed firmware returned this for an empty convection port on the bench.
  if (code!=readIg && std::fabs(torr-1100.f)<=1.f) return NoSensor;
  return torr<=(code==readIg ? igMaxTorr : 1000.f) ? Pressure : Unavailable;
}
}
