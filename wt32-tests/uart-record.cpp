#include "../WT32_L298N_AS5600/uart_record.h"
#include <cassert>
#include <cstring>
#include <cstdio>
int main(){
 UartCrashRecord r{};uint8_t sha[32]={1,2,3};
 assert(!uartRecordValid(r));uartRecordStart(r,450,sha);assert(!uartRecordValid(r));
 const char* text="Guru Meditation Error: Interrupt wdt timeout on CPU1\nBacktrace: 0x40080000:0x3ffb0000\n";
 for(const char* c=text;*c;c++)uartRecordAppend(r,*c);
 assert(uartRecordValid(r)&&r.length==strlen(text)&&r.elfSha[2]==3);
 UartCrashRecord persisted=r;assert(uartRecordValid(persisted));
 persisted.text[2]^=1;assert(!uartRecordValid(persisted));
 persisted=r;persisted.length=UART_CRASH_CAPACITY+1;assert(!uartRecordValid(persisted));
 for(unsigned i=0;i<5000;i++)uartRecordAppend(r,'x');
 assert(r.length==UART_CRASH_CAPACITY&&r.dropped>0&&uartRecordValid(r));
 uartRecordStart(r,450,sha);uartRecordAppend(r,'a');
 r.crc^=1;assert(!uartRecordValid(r));
 puts("PASS UART record: bounded panic text, ELF identity, reset/import CRC validation and explicit truncation");
}
