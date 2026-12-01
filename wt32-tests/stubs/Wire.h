#pragma once
#include <stdint.h>
struct WireStub {
 unsigned calls=0;
 void beginTransmission(int){++calls;}
 void write(uint8_t){}
 int endTransmission(bool){return 0;}
 uint8_t requestFrom(uint8_t,uint8_t n){return n;}
 int read(){return 0;}
};
inline WireStub Wire;
