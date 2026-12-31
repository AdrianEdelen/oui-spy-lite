#include <assert.h>
#include "../src/receiver.c"

typedef struct {
    char reply[64], attr[128], value[32];
    int remaining, blocks, mute, gain;
    bool mismatch, short_write;
} Sim;

static int send_sim(void *ctx,const uint8_t *buf,int n,uint32_t ms){
    Sim *s=ctx;
    (void)ms;
    if(s->remaining){
        assert(!s->mute && n==8192);
        if(s->short_write){s->remaining=0; return n-1;}
        s->remaining-=n;
        if(!s->remaining){s->blocks++; strcpy(s->reply,"65536\n");}
        return n;
    }
    char cmd[180]={0};
    assert(n>0 && n<(int)sizeof(cmd));
    memcpy(cmd,buf,n);
    cmd[strcspn(cmd,"\r\n")]=0;
    if(*s->attr){
        assert(n<(int)sizeof(s->value));
        strcpy(s->value,cmd);
        if(!strcmp(s->attr,BENCH_OFF)){
            s->mute=atoi(cmd);
            assert(s->mute || s->gain==-60);
        }
        if(!strcmp(s->attr,BENCH_GAIN)){
            s->gain=atoi(cmd);
            if(s->mismatch)strcpy(s->value,"0");
        }
        *s->attr=0;
        snprintf(s->reply,sizeof s->reply,"%d\n",n);
    }else if(!strncmp(cmd,"WRITE ",6)){
        *strrchr(cmd,' ')=0;
        assert(strlen(cmd+6)<sizeof(s->attr));
        strcpy(s->attr,cmd+6);
    }else if(!strncmp(cmd,"READ ",5)){
        snprintf(s->reply,sizeof s->reply,"%zu\n%s\n",strlen(s->value),s->value);
    }else{
        if(!strcmp(cmd,"OPEN " BENCH_DAC " 16384 00000003")) assert(s->mute && s->gain==-60);
        else if(!strcmp(cmd,"WRITEBUF " BENCH_DAC " 65536"))s->remaining=65536;
        else {assert(!strcmp(cmd,"CLOSE " BENCH_DAC));assert(s->mute && s->gain==-89);}
        strcpy(s->reply,"0\n");
    }
    return n;
}
static int recv_sim(void *ctx,uint8_t *buf,int n,uint32_t ms){
    Sim *s=ctx;
    (void)ms;
    int len=strlen(s->reply);
    assert(len && n>=len);
    memcpy(buf,s->reply,len);
    *s->reply=0;
    return len;
}
int main(void){
    Sim sim={.mute=1};
    plt_io_t io={&sim,send_sim,recv_sim,NULL,512,8192};
    int16_t iq[BENCH_N*2];
    plt_t p;
    plt_init(&p,&io,iq);
    Bench b={0};
    assert(bench_prepare(&p,&b,0,915)<0);
    p.txoff=true;
    assert(bench_prepare(&p,&b,0,1090)<0);
    assert(bench_prepare(&p,&b,BENCH_COUNT,915)<0);
    unsigned seen[BENCH_COUNT];
    for(int k=0;k<BENCH_COUNT;k++){
        assert(!bench_prepare(&p,&b,k,k%2?915:2450) && sim.mute);
        unsigned hash=1;
        int peak=0;
        for(int j=0;j<2*BENCH_N;j++){
            assert(!(iq[j]%16) && abs(iq[j])<=8192);
            if(abs(iq[j])>peak)peak=abs(iq[j]);
            hash=hash*31u+(unsigned)iq[j];
        }
        assert(peak>2000);
        for(int j=0;j<k;j++)assert(seen[j]!=hash);
        seen[k]=hash;
        assert(!bench_push(&p,&b) && !bench_push(&p,&b));
        assert(!bench_stop(&p,&b) && sim.mute && !b.open);
        assert(bench_push(&p,&b)<0);
    }
    sim.mismatch=true;
    assert(bench_prepare(&p,&b,0,915)<0 && sim.mute);
    assert(!bench_stop(&p,&b));
    sim.mismatch=false;
    sim.short_write=true;
    assert(!bench_prepare(&p,&b,0,915));
    assert(bench_push(&p,&b)<0);
    assert(!bench_stop(&p,&b) && sim.mute && sim.blocks==14);
    puts("Seven bench waveforms and simulated USB checks passed");
}
