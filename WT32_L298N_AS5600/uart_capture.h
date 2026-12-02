#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <esp_attr.h>
#include <esp_cpu.h>
#include <esp_system.h>
#include <esp_app_desc.h>
#include <esp32-hal.h>
#include <hal/uart_hal.h>
#include <soc/uart_struct.h>
#define UART_RECORD_IRAM IRAM_ATTR
#include "uart_record.h"
#if !CONFIG_IDF_TARGET_ESP32 || !CONFIG_ESP_CONSOLE_UART || CONFIG_ESP_CONSOLE_UART_NUM != 0
#error "UART crash capture requires ESP32 with IDF panic console on UART0"
#endif
// The UART linker wrap is mandatory. Arduino already wraps the panic entry
// and exposes set_arduino_panic_handler; preserve that built-in handler.
extern "C" void IRAM_ATTR __wrap_uart_hal_write_txfifo(uart_hal_context_t*,const uint8_t*,uint32_t,uint32_t*);
extern "C" void __real_uart_hal_write_txfifo(uart_hal_context_t*,const uint8_t*,uint32_t,uint32_t*);
extern "C" void IRAM_ATTR uart_capture_panic_begin(arduino_panic_info_t*,void*);
namespace UartCapture {
RTC_NOINIT_ATTR volatile UartCrashRecord rtc;
DRAM_ATTR volatile bool panicking=false;
DRAM_ATTR uint8_t imageSha[32];
DRAM_ATTR volatile uint32_t currentBootId=0,lastLoopMs=0;
struct Ring {volatile uint32_t written;volatile uint8_t data[512];};
DRAM_ATTR Ring rings[2];
UartCrashRecord saved;
bool available=false,storageOK=false,importFailed=false;
Preferences storage;
inline IRAM_ATTR __attribute__((always_inline)) void record(const uint8_t* p,uint32_t n){
 if(panicking){for(uint32_t i=0;i<n;i++)uartRecordAppend(rtc,p[i]);return;}
 const unsigned core=esp_cpu_get_core_id();
 Ring& r=rings[core<2?core:0];
 for(uint32_t i=0;i<n;i++){
  const uint32_t at=__atomic_fetch_add(&r.written,1u,__ATOMIC_RELAXED);
  r.data[at%512]=p[i];
 }
}
void begin(){
 // Keep this reference even with section GC: absent linker wrapping must fail.
 __asm__ __volatile__("" :: "r"(&__wrap_uart_hal_write_txfifo) : "memory");
 const auto* app=esp_app_get_description();
 for(unsigned i=0;i<32;i++)imageSha[i]=app->app_elf_sha256[i];
 storageOK=storage.begin("flap-uart",false);
 set_arduino_panic_handler(uart_capture_panic_begin,nullptr);
 if(storageOK&&storage.getBytes("last",&saved,sizeof(saved))==sizeof(saved))available=uartRecordValid(saved);
 const auto reason=esp_reset_reason();
 const bool crash=reason==ESP_RST_PANIC||reason==ESP_RST_INT_WDT||reason==ESP_RST_TASK_WDT||reason==ESP_RST_WDT;
 if(crash&&rtc.magic==UART_CRASH_MAGIC){
  UartCrashRecord candidate;
  auto* dst=reinterpret_cast<uint8_t*>(&candidate);
  const auto* src=reinterpret_cast<const volatile uint8_t*>(&rtc);
  for(size_t i=0;i<sizeof(candidate);i++)dst[i]=src[i];
  if(uartRecordValid(candidate)){
   for(size_t i=candidate.length;i<UART_CRASH_CAPACITY;i++)candidate.text[i]=0;
   saved=candidate;available=true;
   const bool persisted=storageOK&&storage.putBytes("last",&saved,sizeof(saved))==sizeof(saved);
   importFailed=!persisted;
   if(persisted)rtc.magic=0;
  }else{importFailed=true;rtc.magic=0;}
 }else rtc.magic=0;
}
String report(){
 String out;out.reserve(6000);
 out+="WT32 UART / Backtrace\nFirmware rejestratora: 460 (v4.6)\n";
 out+="Zapis NVS: ";out+=storageOK?"dostepny\n":"niedostepny\n";
 if(importFailed)out+="UWAGA: nie udalo sie zweryfikowac lub utrwalic raportu RTC; nie odlaczaj zasilania przed pobraniem.\n";
 if(available){
  out+="\n=== OSTATNIA ZAPISANA PANIKA ===\nFirmware: ";out+=saved.firmware;
  out+="\nBoot ID: ";out+=saved.bootId;out+="; ostatni czas petli [ms]: ";out+=saved.lastLoopMs;
  out+="\nELF SHA256: ";
  const char hex[]="0123456789abcdef";
  for(unsigned i=0;i<32;i++){out+=hex[saved.elfSha[i]>>4];out+=hex[saved.elfSha[i]&15];}
  out+="\nBajty: ";out+=saved.length;out+="; odrzucone po zapelnieniu: ";out+=saved.dropped;out+="\n";
  out.concat(reinterpret_cast<const char*>(saved.text),saved.length);
 }else out+="\nBrak zapisanego raportu paniki z tej funkcji. Starszych restartow nie mozna odtworzyc.\n";
 out+="\n\n=== OSTATNIE WYJSCIE UART BIEZACEGO URUCHOMIENIA ===\n";
 for(unsigned c=0;c<2;c++){
  out+="\nRdzen ";out+=c;out+=" (ogon, kolejnosc miedzy rdzeniami nieokreslona):\n";
  const uint32_t end=__atomic_load_n(&rings[c].written,__ATOMIC_RELAXED);
  const uint32_t count=end<512?end:512;
  for(uint32_t j=0;j<count;j++)out+=char(rings[c].data[(end-count+j)%512]);
 }
 return out;
}
}
extern "C" void IRAM_ATTR uart_capture_panic_begin(arduino_panic_info_t*,void*){
 if(!UartCapture::panicking){
  uartRecordStart(UartCapture::rtc,460,UartCapture::imageSha);
  UartCapture::rtc.bootId=UartCapture::currentBootId;
  UartCapture::rtc.lastLoopMs=UartCapture::lastLoopMs;
  uartRecordFence();
  UartCapture::panicking=true;
 }
}
extern "C" void IRAM_ATTR __wrap_uart_hal_write_txfifo(uart_hal_context_t* hal,const uint8_t* buf,uint32_t size,uint32_t* written){
 __real_uart_hal_write_txfifo(hal,buf,size,written);
 if(hal->dev==&UART0&&written){
  const uint32_t count=*written<size?*written:size;
  UartCapture::record(buf,count);
 }
}
