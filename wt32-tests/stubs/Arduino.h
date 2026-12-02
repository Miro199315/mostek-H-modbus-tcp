#pragma once
#include <stdint.h>
#include <stddef.h>
#include <algorithm>
inline uint32_t fakeNow=0;
inline uint32_t millis(){return fakeNow;}
template<class T> T constrain(T v,T lo,T hi){return std::max(lo,std::min(v,hi));}
inline void analogWrite(int,int){}
struct SerialStub {template<class... T> void printf(const char*,T...){} template<class T> void println(T){} };
inline SerialStub Serial;
