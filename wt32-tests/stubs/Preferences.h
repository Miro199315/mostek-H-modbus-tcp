#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
class Preferences {
public:
 bool begin(const char*,bool){return true;}
 void end(){}
 size_t getBytes(const char*,void*,size_t){return 0;}
 size_t putBytes(const char*,const void*,size_t n){return n;}
};

