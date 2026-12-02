#pragma once
#include <stdint.h>
#include <stddef.h>
#ifndef UART_RECORD_IRAM
#define UART_RECORD_IRAM
#endif
constexpr uint32_t UART_CRASH_MAGIC=0x55415235;
constexpr uint32_t UART_CRASH_FORMAT=1;
constexpr size_t UART_CRASH_CAPACITY=4096;
struct UartCrashRecord {
 uint32_t magic,format,firmware,length,crc,dropped,bootId,lastLoopMs;
 uint8_t elfSha[32];
 uint8_t text[UART_CRASH_CAPACITY];
};
inline UART_RECORD_IRAM __attribute__((always_inline)) void uartRecordFence(){
#if defined(__XTENSA__)
 __asm__ __volatile__("memw" ::: "memory");
#else
 __asm__ __volatile__("" ::: "memory");
#endif
}
inline UART_RECORD_IRAM __attribute__((always_inline)) uint32_t uartCrcByte(uint32_t crc,uint8_t b){
 crc^=b;for(unsigned i=0;i<8;i++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));return crc;
}
inline UART_RECORD_IRAM __attribute__((always_inline)) void uartRecordStart(volatile UartCrashRecord& r,uint32_t fw,const uint8_t* elf){
 r.magic=0;r.format=UART_CRASH_FORMAT;r.firmware=fw;r.length=0;r.crc=0xffffffffu;r.dropped=0;r.bootId=0;r.lastLoopMs=0;
 for(unsigned i=0;i<32;i++)r.elfSha[i]=elf[i];
 uartRecordFence();r.magic=UART_CRASH_MAGIC;uartRecordFence();
}
inline UART_RECORD_IRAM __attribute__((always_inline)) void uartRecordAppend(volatile UartCrashRecord& r,uint8_t b){
 const uint32_t n=r.length;
 if(n>=UART_CRASH_CAPACITY){if(r.dropped!=0xffffffffu)r.dropped++;return;}
 r.text[n]=b;r.crc=uartCrcByte(r.crc,b);
 uartRecordFence();r.length=n+1;uartRecordFence();
}
inline bool uartRecordValid(const UartCrashRecord& r){
 if(r.magic!=UART_CRASH_MAGIC||r.format!=UART_CRASH_FORMAT||r.firmware<450||r.firmware>9999||!r.length||r.length>UART_CRASH_CAPACITY)return false;
 uint32_t crc=0xffffffffu;for(uint32_t i=0;i<r.length;i++)crc=uartCrcByte(crc,r.text[i]);return crc==r.crc;
}
