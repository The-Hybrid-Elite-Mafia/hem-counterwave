#include "engines/dereverb/RoomSplit.h"
#include "core/audio/WavFile.h"
#include <chrono>
#include <cstdio>
#include <sys/resource.h>
int main(int n,char**v){auto w=cw::readWav(v[1]);auto&a=w->audio;size_t N=180*48000;cw::AudioBuffer x(2,N,48000);for(int c=0;c<2;++c)for(size_t i=0;i<N;++i)x.channel(c)[i]=a.channel(c)[i%a.frames()];auto t=std::chrono::steady_clock::now();auto e=cw::dereverb::roomEvidence(x);double d1=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();auto y=cw::dereverb::splitRoom(x);double d2=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count()-d1;rusage r;getrusage(RUSAGE_SELF,&r);printf("look %.0f s, repair %.0f s, memory %ld MB %f\n",d1,d2,r.ru_maxrss/1024,e.late);}
