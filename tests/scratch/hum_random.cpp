#include <algorithm>
#include "engines/hum/SteadyHum.h"
#include <cstdio>
#include <cmath>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
std::vector<double> rd(const char*p){std::ifstream f(p,std::ios::binary);std::vector<float>q;f.seekg(0,std::ios::end);q.resize(f.tellg()/4);f.seekg(0);f.read((char*)q.data(),q.size()*4);std::vector<double>x(q.size()/2);for(size_t i=0;i<x.size();++i)x[i]=q[2*i];return x;}
int main(int ac,char**av){int S=ac>1?atoi(av[1]):12;if(ac<3){puts("hum_random <songs per case> <full mix .f32 from the harness --dump> [same]");return 2;}auto mix=rd(av[2]);bool same=ac>3;
 struct C{const char*n;double note,gap,dec;};C cs[]={{"8s/.2",8,.2,0},{"8s/.05",8,.05,0},{"3s/.05",3,.05,0},{"14s/.1",14,.1,0},{"5s/.02",5,.02,0},{"808 4s",4,0,1.5}};
 std::atomic<int> next{0};std::mutex m;struct J{int c,s,f,l;};std::vector<J>js;for(int c=0;c<6;++c)for(int s=0;s<S;++s)js.push_back({c,s,s%4,s%3});
 int bad[6]={},hum=0,humn=0,sus[6]={};for(int s=0;s<S*3;++s)js.push_back({-1,s,s%4,s%3});
 auto w=[&]{for(int i=next++;i<(int)js.size();i=next++){auto j=js[i];std::mt19937 g(1000+j.s*7+j.c*131);std::uniform_real_distribution<double>u(0,2*M_PI);double fs=48000;auto x=mix;double off=u(g);
  double f=(double[]){60,120,100,50}[j.f],lv=(double[]){.008,.03,.1}[j.l];double f0=(f==60||f==120)?60:50;
  // random music offset: rotate
  {size_t k=size_t(off/7*x.size());std::rotate(x.begin(),x.begin()+k,x.end());}
  if(j.c>=0){auto&c=cs[j.c];for(double a=0;a<29.9;a+=c.note+c.gap){double p=same?0.:u(g),b=std::min(30.,a+c.note);for(size_t q=a*fs;q<std::min(x.size(),size_t(b*fs));++q){double t=q/fs,v=t-a,e=std::max(0.,std::min({1.,v/.01,(b-a-v)/.02}))*(c.dec?exp(-v/c.dec):1);for(int h=1;h<=4;++h)x[q]+=lv*e/h*sin(2*M_PI*f*h*t+p*h);}}}
  else{double p=u(g),lv2=(double[]){.004,.012,.05}[j.l];double ph=0;for(size_t q=0;q<x.size();++q){ph+=2*M_PI*(f0+.015*sin(2*M_PI*q/fs/50+p))/fs;double a[]={1,.5,.35,.2,.12};for(int h=1;h<=5;++h)x[q]+=lv2*a[h-1]*sin(h*ph+p*h);}}
  auto r=cw::hum::findSteadyHum(x,fs,f0);std::lock_guard l(m);if(j.c>=0){bad[j.c]+=r.isHum();sus[j.c]+=r.isSteady();if(r.isSteady()){printf("  EAT %s f%.0f lv%.3f seed%d proven%d swing%.2f miss%.2f short%d step%.2f/%d note%d",cs[j.c].n,f,lv,j.s,r.proven,r.swing,r.missingSec,r.shortBreaks,r.step,r.stepVoices,r.isNote);for(size_t k=0;k<r.harmonics.size();++k)printf(" h%d/%.0f",r.harmonics[k],r.snr[k]);puts("");}}else{++humn;hum+=r.isHum();printf("  HUM  f%.0f l%d proven%d note%d swing%.2f miss%.2f short%d step%.2f/%d\n",f0,j.l,r.proven,r.isNote,r.swing,r.missingSec,r.shortBreaks,r.step,r.stepVoices);}}};
 std::vector<std::thread>t;for(int k=0;k<4;++k)t.emplace_back(w);for(auto&q:t)q.join();
 for(int c=0;c<6;++c)printf("%s eaten %d steady %d of %d\n",cs[c].n,bad[c],sus[c],S);printf("hum found %d of %d\n",hum,humn);}
