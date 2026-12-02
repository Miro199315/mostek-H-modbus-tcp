#include "../WT32_L298N_AS5600/motion.h"
#include <cassert>
#include <cstdio>
unsigned faults=0,arrivals=0;
void captureMotionFaultDiagnostic(uint16_t,const char*,const char*){++faults;}
void captureEncoderDiagnostic(bool){}
void captureMotionCompletion(){++arrivals;}
void good(uint16_t raw){EncoderReading s;s.valid=true;s.reason=0;s.raw=raw;applyEncoderReading(s,fakeNow);}
void bad(){applyEncoderReading(EncoderReading{},fakeNow);}
void command(const char* v){char b[32];strcpy(b,v);motionCommand(b);}
int main(){
 fakeNow=1000;calibrated=true;scaleSpan=100;good(0);command("5");updateFlap(fakeNow);assert(moving&&flapOutputPwm==255);
 // One or two bad readings cut PWM immediately; only fresh data can resume.
 fakeNow+=20;bad();assert(encoderRecovering&&moving&&!flapOutputPwm&&!motionFault);
 updateFlap(fakeNow);assert(!flapOutputPwm);fakeNow+=20;bad();assert(moving&&!motionFault);
 fakeNow+=20;good(1);updateFlap(fakeNow);assert(moving&&flapOutputPwm==255&&!encoderRecovering);
 // Three consecutive failures latch a stop. A good reading does not restart it.
 for(int i=0;i<3;i++){fakeNow+=20;bad();}
 assert(!moving&&!flapOutputPwm&&motionFault==1&&faults==1);
 fakeNow+=20;good(2);updateFlap(fakeNow);assert(!moving&&!flapOutputPwm&&motionFault==1);
 command("5");assert(moving&&!motionFault);updateFlap(fakeNow);assert(flapOutputPwm==255);
 // Arrival needs three different fresh snapshots at rest, never three loop calls.
 goalPosition=angle;position=angle;flapOff();settling=true;phaseStarted=fakeNow;
 assert(!confirmArrival(fakeNow));assert(!confirmArrival(fakeNow));assert(targetStableSamples==1);
 fakeNow+=20;good(2);assert(!confirmArrival(fakeNow));assert(moving);
 fakeNow+=20;good(2);assert(confirmArrival(fakeNow));assert(!moving&&flapAtTarget()&&arrivals==1);
 fakeNow+=101;assert(!flapAtTarget()&&!readEncoder());assert(Wire.calls==0);
 // Numeric match with power still on is never a completion acknowledgement.
 good(2);command("0");goalPosition=position;driveFull(1);assert(!confirmArrival(fakeNow));
 stopFlap();assert(!flapAtTarget());
 // Manual open-loop setup stays available without an encoder, bounded by its lease.
 manualJog=moving=true;jogAt=jogStarted=fakeNow;driveFull(1);bad();updateFlap(fakeNow);assert(moving&&flapOutputPwm==255);
 fakeNow+=501;updateFlap(fakeNow);assert(!moving&&!flapOutputPwm);
 puts("PASS motion recovery: PWM cut, bounded retry, latched stop, fresh stable completion, cached validation and manual lease");
}
