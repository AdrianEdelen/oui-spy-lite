// One host-side RX session. The caller serializes operations on a worker isolate.
#include <errno.h>
#include <unistd.h>
#define PLT_RX 2048
#define PLT_N_MAX 16384
#include "adsb.h"
#include "fm.h"
#include "../../../../firmware/oui-spy-recon-blue/lib/recon_shell/src/pluto_core.h"
#include "bench.h"
#ifdef __ANDROID__
#include <sys/ioctl.h>
#include <linux/usbdevice_fs.h>
#else
#include <dlfcn.h>
#endif
#define API __attribute__((visibility("default")))
typedef struct {
    plt_t radio;
    Bench bench;
    FmRx fm;
    plt_usb_t ep;
    plt_fft_t fft;
    int16_t iq[2*PLT_N_MAX+512];
    uint32_t power[PLT_N_MAX];
    int fd, claimed;
    char err[192];
#ifndef __ANDROID__
    void *lib,*session,*device;
    int (*init)(void **);
    void (*exit)(void *);
    void *(*open_device_with_vid_pid)(void *,uint16_t,uint16_t);
    void (*close)(void *);
    int (*claim_interface)(void *,int);
    int (*release_interface)(void *,int);
    int (*control_transfer)(void *,uint8_t,uint8_t,uint16_t,uint16_t,uint8_t *,uint16_t,unsigned);
    int (*bulk_transfer)(void *,unsigned char,unsigned char *,int,int *,unsigned);
#endif
} Rx;

static int control(Rx *r,int type,int req,int value,int index,uint8_t *buf,int len,unsigned ms) {
#ifdef __ANDROID__
    struct usbdevfs_ctrltransfer c = {type,req,value,index,len,ms,buf};
    return ioctl(r->fd,USBDEVFS_CONTROL,&c);
#else
    return r->control_transfer(r->device,type,req,value,index,buf,len,ms);
#endif
}
static int vendor(void *ctx,uint8_t req,uint16_t value,uint32_t ms) {
    Rx *r=ctx;
    return control(r,0x41,req,value,r->ep.intf,NULL,0,ms)<0 ? PLT_XFER : 0;
}
static int bulk(Rx *r,int ep,uint8_t *buf,int len,uint32_t ms) {
#ifdef __ANDROID__
    struct usbdevfs_bulktransfer b = {ep,len,ms,buf};
    int n=ioctl(r->fd,USBDEVFS_BULK,&b);
    return n>=0 ? n : errno==ENODEV ? PLT_GONE : errno==ETIMEDOUT ? PLT_TIMEOUT : PLT_XFER;
#else
    int n=0, rc=r->bulk_transfer(r->device,ep,buf,len,&n,ms);
    return rc==0 ? n : rc==-4 ? PLT_GONE : rc==-7 ? PLT_TIMEOUT : PLT_XFER;
#endif
}
static int send_usb(void *ctx,const uint8_t *b,int n,uint32_t ms) {
    Rx *r=ctx;
    return bulk(r,r->ep.out,(uint8_t *)b,n,ms);
}
static int recv_usb(void *ctx,uint8_t *b,int n,uint32_t ms) {
    Rx *r=ctx;
    return bulk(r,r->ep.in,b,n,ms);
}
static int error(Rx *r,int code) {
    char why[80];
    snprintf(r->err,sizeof r->err,"Pluto %s: %s",r->radio.at,plt_why(code,why,sizeof why));
    return -1;
}
API Rx *pu_new(void) {
    Rx *r=calloc(1,sizeof(Rx));
    if(r) r->fd=-1;
    return r;
}
API const char *pu_error(Rx *r) { return r->err; }
#define STOP(msg) do {snprintf(r->err,sizeof r->err,"%s",msg); return -1;} while(0)
API int pu_open(Rx *r,int fd) {
#ifdef __ANDROID__
    r->fd=fd;
    if(fd<0) STOP("Android USB permission required");
#else
    (void)fd;
#ifdef __APPLE__
    const char *paths[]={"@executable_path/../Frameworks/libusb-1.0.dylib","/opt/homebrew/lib/libusb-1.0.dylib","/usr/local/lib/libusb-1.0.dylib",NULL};
#else
    const char *paths[]={"libusb-1.0.so.0",NULL};
#endif
    for(int i=0;paths[i] && !r->lib;++i) r->lib=dlopen(paths[i],RTLD_LOCAL|RTLD_NOW);
    if(!r->lib) STOP("Install libusb 1.0 to use Pluto USB");
#define LOAD(x) if(!(r->x=dlsym(r->lib,"libusb_" #x))) STOP("Incomplete libusb installation")
    LOAD(init);LOAD(exit);LOAD(open_device_with_vid_pid);LOAD(close);
    LOAD(claim_interface);LOAD(release_interface);LOAD(control_transfer);LOAD(bulk_transfer);
    if(r->init(&r->session)<0) STOP("Cannot initialize libusb");
    r->device=r->open_device_with_vid_pid(r->session,PLT_VID,PLT_PID);
    if(!r->device) STOP("Pluto not accessible. Check USB data, power and device permissions.");
#endif
    uint8_t desc[4096];
    int n=control(r,0x80,6,0x0200,0,desc,sizeof desc,1500);
    if(n<9 || !plt_find_iio(desc,n,&r->ep) || (r->ep.mps!=64 && r->ep.mps!=512))
        STOP("No USB IIO interface on the Pluto");
#ifdef __ANDROID__
    unsigned int id=r->ep.intf;
    if(ioctl(fd,USBDEVFS_CLAIMINTERFACE,&id)<0) STOP("USB IIO interface is busy");
#else
    if(r->claim_interface(r->device,r->ep.intf)<0) STOP("USB IIO interface is busy");
#endif
    r->claimed=1;
    plt_io_t io={r,send_usb,recv_usb,vendor,r->ep.mps,8192};
    plt_init(&r->radio,&io,r->iq);
    if(!plt_fft_init(&r->fft,2048,malloc)) STOP("Cannot allocate FFT");
    int rc=plt_start(&r->radio);
    return rc<0 ? error(r,rc) : 0;
}
// One 64 KiB burst. Reuse the same IQ for the spectrum and audio.
API int pu_fm(Rx *r,int64_t hz,int gain,int narrow,int16_t *pcm,uint8_t *bins,int64_t *meta) {
    if(!r->claimed || !pcm || !bins || !meta) STOP("Audio receiver unavailable");
    r->radio.streaming=true;
#ifndef __ANDROID__
    r->radio.io.in_max=32768;
#endif
    plt_cfg_t cfg={hz,2400000,gain,PLT_N_MAX};
    int rc=plt_apply(&r->radio,&cfg);
    if(rc<0 || (rc=plt_burst(&r->radio))<0) return error(r,rc);
    if(r->radio.fs!=2400000) STOP("FM needs a 2.4 MHz sample rate");
    if(r->fft.n!=1024 && !plt_fft_size(&r->fft,1024)) STOP("Invalid FFT");
    meta[0]=r->radio.lo;meta[1]=r->radio.fs;meta[2]=r->radio.lo_min;meta[3]=r->radio.lo_max;
    meta[4]=r->radio.bw;meta[5]=r->radio.g_min;meta[6]=r->radio.g_max;
    meta[7]=plt_spectrum(&r->fft,r->iq,bins);
    return fm_decode(&r->fm,r->iq,PLT_N_MAX,narrow,r->radio.lo,pcm);
}
API int pu_frame(Rx *r,int64_t hz,int rate,int gain,int size,uint8_t *out,int64_t *meta) {
    if(!r->claimed || size<256 || size>2048 || (size & (size-1))) STOP("Invalid receiver or FFT size");
    r->radio.streaming=false;
    plt_cfg_t cfg={hz,rate,gain,size};
    int rc=plt_apply(&r->radio,&cfg);
    if(rc<0 || (rc=plt_burst(&r->radio))<0) return error(r,rc);
    if(r->fft.n!=size && !plt_fft_size(&r->fft,size)) STOP("Invalid FFT");
    meta[0]=r->radio.lo;meta[1]=r->radio.fs;meta[2]=r->radio.lo_min;meta[3]=r->radio.lo_max;
    meta[4]=r->radio.bw;meta[5]=r->radio.g_min;meta[6]=r->radio.g_max;
    meta[7]=plt_spectrum(&r->fft,r->iq,out);
    return size;
}
// Exactly 16 message slots per call. The host batches these off the UI thread.
API int pu_adsb(Rx *r,int gain,uint8_t *out) {
    if(!r->claimed) STOP("Connect Pluto first");
    r->radio.streaming=false;
    plt_cfg_t cfg={1090000000,4000000,gain,PLT_N_MAX};
    int rc=plt_apply(&r->radio,&cfg);
    if(rc<0) return error(r,rc);
    if(r->radio.lo!=cfg.lo || r->radio.fs!=cfg.fs) STOP("1090 MHz at 4 MS/s unavailable");
    if((rc=plt_burst(&r->radio))<0) return error(r,rc);
    return adsb_decode(r->iq,PLT_N_MAX,r->power,out,16);
}
API void pu_air_plot(Rx *r,uint8_t *out) {
    if(r->fft.n!=1024) plt_fft_size(&r->fft,1024);
    plt_spectrum(&r->fft,r->iq,out);
}
API int pu_bench_prepare(Rx *r,int pattern,int mhz){
    if(!r->claimed || bench_prepare(&r->radio,&r->bench,pattern,mhz))
        STOP("TX setup or muted-state verification failed");
    return 0;
}
API int pu_bench_push(Rx *r){
    if(bench_push(&r->radio,&r->bench))STOP("TX transfer failed");
    return 0;
}
API int pu_bench_stop(Rx *r){
    return bench_stop(&r->radio,&r->bench);
}
API void pu_free(Rx *r) {
    if(!r)return;
    if(r->claimed){
        pu_bench_stop(r);
        plt_stop(&r->radio);
        vendor(r,PLT_REQ_CLOSE,0,1000);
#ifdef __ANDROID__
        unsigned int id=r->ep.intf;
        ioctl(r->fd,USBDEVFS_RELEASEINTERFACE,&id);
#else
        r->release_interface(r->device,r->ep.intf);
#endif
    }
    if(r->fd>=0) close(r->fd);
#ifndef __ANDROID__
    if(r->device)r->close(r->device);
    if(r->session)r->exit(r->session);
    if(r->lib)dlclose(r->lib);
#endif
    free(r->fft.win);free(r->fft.cs);free(r->fft.sn);free(r->fft.rev);free(r->fft.z);free(r);
}
