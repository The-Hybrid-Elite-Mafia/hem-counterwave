#include "engines/dereverb/RoomSplit.h"
#include "core/audio/WavFile.h"
#include <cstdio>
int main(int n,char**v){for(int i=1;i<n;++i){auto w=cw::readWav(v[i]);if(!w)continue;auto e=cw::dereverb::roomEvidence(w->audio);printf("%s share %.3f f%.2f l%.2f x%.2f p%.3f\n",v[i],e.roomShare,e.follows,e.late,e.filtered,e.follows*e.late*e.filtered);fflush(stdout);}}
