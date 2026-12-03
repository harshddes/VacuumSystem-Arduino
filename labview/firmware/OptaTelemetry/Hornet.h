#pragma once
#include <cmath>
#include <stdint.h>
#include <string.h>

// IGM402 binary framing. Control of the filament uses the qualified digital input.
namespace hornet {
constexpr uint8_t readIg=2, readCg1=3, readCg2=4, readStatus=0x15;
constexpr float igMinTorr=5e-6f, igMaxTorr=0.05f; // 100 uA operating range.
enum ReadingState { Unavailable, Pressure, NoSensor };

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
  unsigned size=code==readStatus ? 5 : 9;
  memset(frame,0,size);
  frame[0]=0x21;
  frame[1]=address;
  frame[2]=code;
  frame[size-1]=checksum(frame,size-1);
  return size;
}

inline bool validReply(const uint8_t* frame, unsigned size, uint8_t address, uint8_t code) {
  return size==(code==readStatus ? 5u : 9u) && frame[0]==0x2a && frame[1]==address &&
         frame[2]==code && frame[size-1]==checksum(frame,size-1);
}

inline ReadingState decodePressure(const uint8_t* frame, unsigned size, uint8_t address,
                                   uint8_t code, float& torr) {
  if (!validReply(frame,size,address,code) || frame[3]!=0) return Unavailable; // Qualified Torr setting.
  uint32_t bits=uint32_t(frame[4]) | (uint32_t(frame[5])<<8) | (uint32_t(frame[6])<<16) | (uint32_t(frame[7])<<24);
  static_assert(sizeof(float)==sizeof(bits),"Hornet readings use binary32");
  memcpy(&torr,&bits,sizeof torr);
  if (!std::isfinite(torr) || torr<=0) return Unavailable;
  // The installed firmware returned this for an empty convection port on the bench.
  if (code!=readIg && std::fabs(torr-1100.f)<=1.f) return NoSensor;
  return torr<=(code==readIg ? igMaxTorr : 1000.f) ? Pressure : Unavailable;
}
}
