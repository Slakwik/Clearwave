#include "SpectralEngine.h"
#include <cmath>
#include <random>
#include <cstdio>
using namespace clarity;
int main(int argc,char**argv){
  int mode = argc>1? atoi(argv[1]):0; // 0: shimmer test, 1: pink noise + tones
  double sr=48000; SpectralEngine e; e.prepare(sr,512,2,argc>2?atoi(argv[2]):0);
  EngineParams p; std::mt19937 rng(1); std::normal_distribution<float> nd(0,1);
  std::vector<float> L(512),R(512); float* ch[2]={L.data(),R.data()};
  double t=0; float b0=0,b1=0,b2=0,b3=0,b4=0,b5=0,b6=0;
  std::vector<double> acc(16,0); int cnt=0;
  // birdies: random short sinusoid bursts at HF
  double bf=7000, bph=0; int blen=0;
  for(int blk=0;blk<400;++blk){
    for(int i=0;i<512;++i,t+=1/sr){
      float w=nd(rng);
      b0=0.99886f*b0+w*0.0555179f;b1=0.99332f*b1+w*0.0750759f;b2=0.96900f*b2+w*0.1538520f;b3=0.86650f*b3+w*0.3104856f;b4=0.55000f*b4+w*0.5329522f;b5=-0.7616f*b5-w*0.0168980f;
      float pink=(b0+b1+b2+b3+b4+b5+b6+w*0.5362f)*0.05f; b6=w*0.115926f;
      float s=0.1f*sin(2*M_PI*220*t)+0.05f*sin(2*M_PI*660*t)+0.03f*sin(2*M_PI*2200*t);
      s += pink;
      if(mode==0){
        if(blen<=0 && (rng()%4000)==0){ bf=4000+ (rng()%12000); blen=2000+rng()%3000; }
        if(blen>0){ bph+=2*M_PI*bf/sr; s+=0.01f*sin(bph)*sin(M_PI*blen/5000.0); --blen; }
        // watery HF: noise amplitude-modulated randomly in 6-14k
      }
      L[i]=R[i]=s*(argc>3?(float)atof(argv[3]):1.0f);
    }
    e.process(ch,2,512,p);
    if(blk>100){ ++cnt; int k=0; for(double f=125; f<=16000*1.01; f*=sqrt(2.0),++k) if(k<16) acc[k]+=e.reductionAt(f); }
  }
  int k=0; for(double f=125; f<=16000*1.01; f*=sqrt(2.0),++k) if(k<16) printf("%7.0f Hz: %.2f dB\n",f,acc[k]/cnt);
}
