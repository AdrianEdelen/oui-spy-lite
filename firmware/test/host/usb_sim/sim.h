/* sim.h - the Recon's tasks, clock and USB port on a computer, for tests of the code behind its USB-C
 * (lib/recon_shell/src/usb_host_link.cpp, pluto_link.cpp, sdr_link.cpp): FreeRTOS's tasks as threads of which one
 * runs at a time, a clock that moves only when all of them wait, and ESP-IDF 4.4.7's USB host library as its source
 * (usb_host.c, usbh.c, hub.c, hcd_dwc.c) says it behaves, with made-up devices on its cable.
 *
 * Every call of a stand-in is a place where another task may run; which one does is drawn from the test's seed, so
 * a run repeats exactly and other seeds try other orders. What a real library or board would have stopped at (a
 * device closed with a request out, the library taken down with a device there, a mutex taken twice) is a fault.
 */
#pragma once

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace sim {

extern double now;                                  /* us since power-up */
void start(uint32_t seed);                          /* the caller is the loop's task from here on */
void stop();                                        /* every other task is ended, wherever it waits */
void pass();                                        /* another task may run here */
bool wait(const std::function<bool()> &ready, double us);   /* true: ready; us < 0: however long it takes */
void at(double us, const std::function<void()> &f); /* done at that time, whatever runs */
uint32_t rnd(uint32_t n);                           /* 0 .. n - 1 */
int tasks();                                        /* those that live, without the loop's */
void freeze(const char *task, double us);           /* it does not get to run for that long (a busier one has its core) */

extern std::vector<std::string> faults;
void bad(const std::string &what);

/* a board's shortages and the port's other end, set by the tests */
extern int noTask, noInstall, noXfer;               /* that many of the next ones fail */
extern bool noPsram;
extern bool pc;                                     /* a computer is on the port */
extern int restarts;                                /* ESP.restart() so far */
extern std::string said;                            /* what went to Serial */
bool console();                                     /* the port is USB Serial/JTAG's: a computer would see it */
bool host();                                        /* ... the host library's */

/* What is plugged in. A transfer asked for at *t: the bytes moved (0 for a request done), *t set to when that is
 * over, or one of these. again: the same one, asked for before and still waiting. */
enum { PEND = -1, ERR = -2, GONE = -3 };
struct Dev {
    std::vector<uint8_t> dd, cd;                    /* its descriptors */
    virtual ~Dev() {}
    virtual void on() {}                            /* it has just been plugged in */
    virtual int bulk(uint8_t ep, uint8_t *b, int n, double *t, bool again) = 0;
    virtual int ctrl(const uint8_t *setup, double *t, bool again) = 0;
};
void plug(Dev *d);
void unplug();
Dev *plugged();

}  // namespace sim
