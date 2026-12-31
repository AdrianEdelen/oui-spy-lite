// Receive-only FM. 2.4 MS/s complex input, 48 kHz mono PCM output.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
typedef struct {
    double i[4],q[4],last_i,last_q,dc,audio,lp[4],gain;
    int step, narrow;
    int64_t center;
} FmRx;

static int fm_decode(FmRx *s,const int16_t *iq,int count,int narrow,int64_t hz,int16_t *out) {
    if(s->center!=hz || narrow!=s->narrow) {
        memset(s,0,sizeof *s);
        s->center=hz;s->narrow=narrow;
    }
    int n=0;
    // Four cascaded low passes before the phase discriminator.
    const double k=narrow?.044:.396;
    for(int j=0;j<count;j++){
        double a=iq[2*j],b=iq[2*j+1];
        for(int z=0;z<4;z++){
            a=s->i[z]+=k*(a-s->i[z]);
            b=s->q[z]+=k*(b-s->q[z]);
        }
        if(++s->step%10)continue;
        double phase=atan2(b*s->last_i-a*s->last_q,a*s->last_i+b*s->last_q);
        s->last_i=a;s->last_q=b;
        s->dc+=.0015*(phase-s->dc);
        double v=(phase-s->dc)*(narrow?7.64:.509);
        // Voice low pass for weather, 75 us de-emphasis for US broadcast FM.
        s->audio+=(narrow?.25:.054)*(v-s->audio);
        v=s->audio;
        for(int z=0;z<4;z++)v=s->lp[z]+=(narrow?.17:.50)*(v-s->lp[z]);
        if(s->step==50){
            s->step=0;
            if(s->gain<1)s->gain+=.002;
            out[n++]=(int16_t)(13500*s->gain*tanh(v));
        }
    }
    return n;
}
