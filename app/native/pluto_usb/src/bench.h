// Fixed bench signals for local USB only. Keep TX separate from the shared
// receive-only Recon core. No cyclic buffers or arbitrary sample input.
#pragma once
#define BENCH_DAC "cf-ad9361-dds-core-lpc"
#define BENCH_OFF PLT_PHY " OUTPUT altvoltage1 powerdown"
#define BENCH_GAIN PLT_PHY " OUTPUT voltage0 hardwaregain"
#define BENCH_LO PLT_PHY " OUTPUT altvoltage1 frequency"
#define BENCH_FS PLT_PHY " OUTPUT voltage0 sampling_frequency"
#define BENCH_N 16384
#define BENCH_RATE 4000000
enum { BENCH_SINE, BENCH_TWO, BENCH_STEP, BENCH_CHIRP, BENCH_SQUARE,
       BENCH_SAW, BENCH_TRIANGLE, BENCH_COUNT };
typedef struct { bool open,armed,live; } Bench;

// Periodic complex baseband at 125 kHz. Square, saw and triangle use
// a finite harmonic series. All patterns have a common peak ceiling.
static int bench_pattern(int16_t *iq,int pattern) {
    if(pattern<0 || pattern>=BENCH_COUNT)return -1;
    const double tau=6.283185307179586;
    for(int n=0;n<BENCH_N;n++){
        double a=tau*(n%32)/32., i=0,q=0;
        if(pattern==BENCH_TWO){
            i=.5*(cos(a)+cos(2*a)); q=.5*(sin(a)+sin(2*a));
        }else if(pattern>=BENCH_SQUARE){
            for(int k=1;k<=7;k++){
                if(pattern!=BENCH_SAW && !(k&1))continue;
                double weight=pattern==BENCH_TRIANGLE ? (k%4==1?1.:-1.)/(k*k) : 1./k;
                i+=weight*sin(k*a)/2.6;
            }
        }else{
            if(pattern==BENCH_STEP)a*=1+n/(BENCH_N/4);
            if(pattern==BENCH_CHIRP)a=tau*4*(double)n*n/(32*BENCH_N);
            i=cos(a); q=sin(a);
        }
        iq[2*n]=(int16_t)(round(512*i)*16);
        iq[2*n+1]=(int16_t)(round(512*q)*16);
    }
    return 0;
}
static int bench_set(plt_t *p,const char *attr,int64_t value) {
    double actual=0;
    if(plt_write_i(p,attr,value,PLT_SET_MS)<0 || plt_read_num(p,attr,&actual)<0)return -1;
    return actual==(double)value?0:-1;
}
static int bench_stop(plt_t *p,Bench *b) {
    if(!b->armed && !b->open)return 0;
    // Try both mute paths even after a transfer failed.
    int muted=bench_set(p,BENCH_OFF,1);
    int atten=plt_write(p,BENCH_GAIN,"-89.75",PLT_MS);
    int closed=0;
    if(b->open){
        closed=plt_cmd(p,"CLOSE " BENCH_DAC);
        if(!closed)closed=plt_answer(p,PLT_MS);
        if(!closed)b->open=false;
    }
    b->live=false;
    b->armed=muted!=0 || atten!=0;
    return b->armed || closed!=0 ? -1:0;
}
static int bench_prepare(plt_t *p,Bench *b,int pattern,int mhz) {
    if(!p->txoff || p->n || b->armed || b->open || (mhz!=915 && mhz!=2450) ||
       bench_pattern(p->iq,pattern))return -1;
    b->armed=true;
    if(bench_set(p,BENCH_OFF,1) || bench_set(p,BENCH_FS,BENCH_RATE) ||
       bench_set(p,BENCH_LO,(int64_t)mhz*1000000) ||
       bench_set(p,BENCH_GAIN,-60) || bench_set(p,BENCH_OFF,1))return -1;
    if(plt_cmd(p,"OPEN " BENCH_DAC " %u 00000003",BENCH_N) || plt_answer(p,PLT_MS))return -1;
    b->open=true;
    return 0;
}
static int bench_push(plt_t *p,Bench *b){
    if(!b->open || !b->armed)return -1;
    if(!b->live){
        if(bench_set(p,BENCH_OFF,0))return -1;
        b->live=true;
    }
    const int bytes=BENCH_N*4;
    if(plt_cmd(p,"WRITEBUF " BENCH_DAC " %d",bytes) || plt_answer(p,PLT_MS)!=0)return -1;
    for(int off=0;off<bytes;off+=8192){
        if(p->io.out(p->io.ctx,((uint8_t*)p->iq)+off,8192,PLT_MS)!=8192)return -1;
    }
    return plt_answer(p,PLT_MS)==bytes?0:-1;
}
