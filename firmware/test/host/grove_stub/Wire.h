// Host stand-in for Arduino's Wire (test/host/grove_bus_test.cpp): a bus of made-up chips. A chip
// answers only on the wiring it is plugged into (its SDA pin) and, behind a PaHub, only while the
// hub's channel is on; everything else NACKs, as an empty port does.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct FakeChip {
    uint8_t addr = 0;
    int sda = 8;        // the wiring it answers on: 8 M5Stack (SDA on yellow), 9 Seeed
    int hubCh = -1;     // behind the PaHub on this channel; -1: on the port itself
    virtual ~FakeChip() {}
    // a write: its bytes; stop false when a repeated start (a read) follows. False: NACK.
    virtual bool write(const uint8_t *b, int n, bool stop) = 0;
    // a read of n bytes: how many it gives
    virtual int read(uint8_t *b, int n) = 0;
    // answering its address now (false: busy measuring, or still starting: a NACK)
    virtual bool here() { return true; }
    virtual void general_call() {}   // address 0 on the bus (the ATECC608's wake: SDA held low)
    int hold = 0;       // holding SDA low (a transfer cut short as it was plugged in): the clocks on SCL it waits for
};

class TwoWire {
public:
    bool begin(int sda, int scl, uint32_t hz);
    void end();
    void setTimeOut(uint16_t) {}
    bool setClock(uint32_t hz);
    void beginTransmission(uint8_t a);
    size_t write(uint8_t b);
    size_t write(const uint8_t *b, size_t n);
    uint8_t endTransmission(bool stop = true);
    size_t requestFrom(uint8_t a, size_t n, bool stop = true);
    int read();
    int available();
    // the test's view
    bool on = false;
    int sda = -1, scl = -1;
    uint32_t hz = 0;
    uint32_t transfers = 0;
private:
    uint8_t txa = 0, tx[160], rx[160];
    int ntx = 0, nrx = 0, irx = 0;
};
extern TwoWire Wire;
