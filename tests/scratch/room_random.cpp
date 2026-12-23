#include "tests/qa_harness/KeepGate.cpp"
#include "engines/dereverb/RoomSplit.h"
using namespace qa; using namespace qa::cw;
int main(int ac,char**av){int S=ac>1?atoi(av[1]):4;double fs=48000,sec=10;struct J{int k;double lv;int s;};std::vector<J>js;
 for(int s=0;s<S;++s){for(int k=0;k<4;++k)for(double lv:{-9.,3.,1e9})js.push_back({k,lv,s});
  for(double lv:{-10.,-3.})for(int m=0;m<4;++m)js.push_back({10+m,lv,s});}
 std::atomic<int>next{0};std::mutex mx;auto w=[&]{for(int i=next++;i<(int)js.size();i=next++){auto j=js[i];uint64_t seed=100+j.s*13;auto b=gen::musicBed(fs,sec,seed,false,j.s%2?132:96);Signal x=b.mix;
  if(j.k<10){Signal d=widePart(j.k,fs,sec,seed+60);if(j.lv<100){setLevel(d,gen::rmsLinear(x)*pow(10,j.lv/20));add(x,d);}else x=d;}
  else{int m=j.k-10;if(m==1)x=b.stems[2];if(m==2)x=b.stems[3];if(m==3){Signal d=widePart(j.s%4,fs,sec,seed+60);setLevel(d,gen::rmsLinear(x)*pow(10,-9/20.));add(x,d);}double t60=(double[]){.8,1.2,2.,.5}[j.s%4];gen::addReverbTail(x,t60,j.lv,seed+5);}
  ::cw::AudioBuffer a(2,x.frames(),fs);for(int c=0;c<2;++c)for(size_t q=0;q<x.frames();++q)a.channel(c)[q]=x[c][q];auto e=::cw::dereverb::roomEvidence(a);std::lock_guard<std::mutex>l(mx);
  const char*n[]={"pad","gtr","chorus","bv","","","","","","","ROOM-mix","ROOM-vox","ROOM-drums","ROOM-mix+wide"};printf("%-14s lv %6.0f s%d share %.3f follows %.2f late %.2f filt %.3f %s\n",n[j.k],j.lv>100?99.:j.lv,j.s,e.roomShare,e.follows,e.late,e.filtered,e.roomShare>=.05&&e.follows>=.45&&e.late>=.5?"ROOM":"-");}};
 std::vector<std::thread>t;for(int k=0;k<4;++k)t.emplace_back(w);for(auto&q:t)q.join();}
