// ETC2 encoder check (src/nx/nx_etc2.h): a decoder written from the format spec, PSNR on synthetic blocks.
// g++ -O2 -std=c++17 tools/nx/tests/etc2.cpp -o etc2 && ./etc2
#include "../../../src/nx/nx_etc2.h"
#include <cstdio>
#include <cmath>
#include <random>
using namespace nxetc2;
static uint64_t be(const uint8_t *b){uint64_t w=0;for(int i=0;i<8;i++)w=w<<8|b[i];return w;}
static void decode(const uint8_t *blk, uint8_t out[16][4]){
  uint64_t a=be(blk), c=be(blk+8);
  int base=a>>56, m=(a>>52)&15, t=(a>>48)&15;
  for(int x=0;x<4;x++)for(int y=0;y<4;y++){int i=x*4+y;int s=(a>>(45-3*i))&7;out[y*4+x][3]=clamp255(base+kEacTables[t][s]*m);}
  int diff=(c>>33)&1, flip=(c>>32)&1, b[2][3];
  for(int k=0;k<3;k++){int sh=56-8*k;int v=(c>>sh)&255;
    if(diff){int q=v>>3;int d=v&7; if(d>=4)d-=8; int q2=q+d; if(q2<0||q2>31){printf("DIFF OVERFLOW\n");} b[0][k]=expand5(q);b[1][k]=expand5(q2);}
    else{b[0][k]=expand4(v>>4);b[1][k]=expand4(v&15);}}
  int tb[2]={int((c>>37)&7),int((c>>34)&7)};
  for(int x=0;x<4;x++)for(int y=0;y<4;y++){int bit=x*4+y;int idx=((c>>(16+bit))&1)<<1|((c>>bit)&1);
    int h=flip?(y>=2):(x>=2); int a_=kEtcTables[tb[h]][0],b_=kEtcTables[tb[h]][1]; int mod=idx==0?a_:idx==1?b_:idx==2?-a_:-b_;
    for(int k=0;k<3;k++)out[y*4+x][k]=clamp255(b[h][k]+mod);}
}
int main(){std::mt19937 r(1);double se=0,sa=0;long n=0;double sk[4]={0};long nk[4]={0};
 for(int it=0;it<20000;it++){uint8_t px[16][4];int kind=it%4;
  int c0[4],c1[4];for(int k=0;k<4;k++){c0[k]=r()%256;c1[k]=r()%256;}
  for(int i=0;i<16;i++){float f=(kind==0)?0:(i%4)/3.0f; if(kind==3)f=(r()%100)/100.0f; for(int k=0;k<4;k++){int v=int(c0[k]*(1-f)+c1[k]*f); if(kind==2) v+=int(r()%21)-10; px[i][k]=clamp255(v);} if(it%5==0)px[i][3]=255;}
  uint8_t blk[16],out[16][4];encodeRgba(px,blk);decode(blk,out);
  for(int i=0;i<16;i++){for(int k=0;k<3;k++){int d=out[i][k]-px[i][k];se+=d*d;sk[kind]+=d*d;nk[kind]++;} int d=out[i][3]-px[i][3];sa+=d*d;} n+=16;}
 for(int k=0;k<4;k++)printf("kind %d: %.1f dB\n",k,10*log10(255.0*255/(sk[k]/nk[k])));
 double mse=se/(n*3), msa=sa/n; printf("color PSNR %.1f dB, alpha PSNR %.1f dB\n",10*log10(255.0*255/mse),10*log10(255.0*255/msa));
 // constant alpha exact
 uint8_t px[16][4];for(int i=0;i<16;i++){px[i][0]=10;px[i][1]=200;px[i][2]=30;px[i][3]=255;} uint8_t blk[16],o[16][4];encodeRgba(px,blk);decode(blk,o);
 printf("flat block: %d %d %d %d\n",o[5][0],o[5][1],o[5][2],o[5][3]);}
