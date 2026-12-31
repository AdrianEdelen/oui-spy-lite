// Link as a libusb test double. Uses the same IIO responder as the firmware tests.
#include <cassert>
#include <algorithm>
#include "fake_pluto.h"
#include "usb_desc.h"
static FakePluto radio;
extern "C" {
int libusb_init(void **ctx) { *ctx=&radio; radio.mps=512; return 0; }
void libusb_exit(void *) { assert(!radio.pipe && radio.misuse.empty()); }
void *libusb_open_device_with_vid_pid(void *ctx,uint16_t v,uint16_t p) {return v==PLT_VID && p==PLT_PID ? ctx:nullptr;}
void libusb_close(void *) {}
int libusb_claim_interface(void *,int i){return i==5?0:-1;}
int libusb_release_interface(void *,int i){return i==5?0:-1;}
int libusb_control_transfer(void *,uint8_t type,uint8_t req,uint16_t value,uint16_t idx,uint8_t *b,uint16_t n,unsigned ms){
    if(type==0x80 && req==6 && value==0x0200){
        auto d=plutoDesc(512);
        assert(n>=d.size());
        memcpy(b,d.data(),d.size());
        return (int)d.size();
    }
    assert(idx==5 && type==0x41);
    return radio.ctrl(req,value,ms);
}
int libusb_bulk_transfer(void *,unsigned char ep,unsigned char *buf,int n,int *actual,unsigned ms){
    assert(ep==0x86 || ep==4);
    *actual=ep==4?radio.out(buf,n,ms):radio.in(buf,n,ms);
    return *actual<0?-1:0;
}
}
