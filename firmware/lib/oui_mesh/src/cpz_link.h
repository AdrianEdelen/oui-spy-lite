#pragma once
#include <stdint.h>
#include <string.h>

// The normal mesh envelope supplies encryption and replay checking. These
// tokens additionally bind retries to one USB session and one local text field.
namespace cpzlink {
enum : uint8_t { Ping=1, Focus=2, Edit=3, Reply=4 };
enum : uint8_t { Idle=0, Ready=1, Applied=2, Refused=3 };
struct __attribute__((packed)) Frame {
    uint8_t version, op, target[3];
    uint32_t session, seq, grant;
    uint8_t value;
    bool valid() const {
        if (version!=1 || !session || !seq) return false;
        switch (op) {
        case Ping: case Focus: return !grant && !value;
        case Edit: return grant && (value==8 || (value>=32 && value<=126));
        case Reply: return value<=Refused;
        default: return false;
        }
    }
};
static_assert(sizeof(Frame)==18,"wire format");
struct Receiver {
    uint32_t session, last, seen, grant;
    uint8_t peer[3], result;
    bool live(uint32_t now) const { return session && now-seen<2500; }
    void disarm() { grant=0; }
    void reset() { *this=Receiver{}; }
    template<typename Apply>
    bool accept(const uint8_t *id,const Frame &f,uint32_t now,Apply apply) {
        if (!f.valid() || f.op==Reply) return false;
        if (f.op==Ping) {
            if (session==f.session && !memcmp(peer,id,3) && f.seq>last) reset();
            return true;
        }
        if (!live(now)) reset();
        if (session && (session!=f.session || memcmp(peer,id,3))) return false;
        if (!session) {
            if (f.op!=Focus) return false;
            session=f.session;
            memcpy(peer,id,3);
        }
        if (f.seq<last) return false;
        if (f.seq==last) return true; // re-ack only, never extend the lease
        seen=now;
        last=f.seq;
        if (f.op==Focus) result=Ready;
        else result=(grant && grant==f.grant && apply(f.value)) ? Applied : Refused;
        return true;
    }
};
}
