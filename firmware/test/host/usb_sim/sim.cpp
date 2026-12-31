/* sim.cpp - see sim.h */
#include "sim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include "Arduino.h"
#include "HWCDC.h"
#include "esp_heap_caps.h"
#include "rb_out_redirect.h"
#include "soc/rtc_cntl_struct.h"
#include "soc/usb_serial_jtag_struct.h"
#include "usb/usb_host.h"

/* ------------------------------------------------------------------ tasks and the clock */
struct SimTask {
    std::thread th;
    std::condition_variable cv;
    bool go = false, over = false, blocked = false;
    std::function<bool()> ready;
    double until = 0, frozen = 0;
    void (*fn)(void *) = nullptr;
    void *arg = nullptr;
    std::string name;
    uint32_t notes = 0;                             /* its notifications */
};
struct End {};                                      /* thrown where a task ends */

namespace sim {
double now = 1000;
std::vector<std::string> faults;
int noTask, noInstall, noXfer, restarts;
bool noPsram, pc;
std::string said;

static std::mutex m;
static std::vector<SimTask *> all;
static SimTask *cur, *loopTask;
static std::multimap<double, std::function<void()>> events;
static bool ending;
static uint32_t seed = 1;

void bad(const std::string &what)
{
    char t[40];
    snprintf(t, sizeof t, " (at %.3f s)", now / 1e6);
    faults.push_back(what + t);
}

uint32_t rnd(uint32_t n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return n ? seed % n : 0;
}

void at(double us, const std::function<void()> &f) { events.insert({ us, f }); }

/* The one to run next; the clock goes on only when every task waits. */
static SimTask *pick()
{
    for (;;) {
        while (!events.empty() && events.begin()->first <= now) {
            const std::function<void()> f = events.begin()->second;
            events.erase(events.begin());
            f();
        }
        std::vector<SimTask *> can;
        for (SimTask *t : all)
            if (!t->over && t->frozen <= now && (!t->blocked || t->until <= now || t->ready())) can.push_back(t);
        if (!can.empty()) return can[rnd((uint32_t)can.size())];
        double next = INFINITY;
        for (SimTask *t : all)
            if (!t->over && (t->frozen > now ? t->frozen : t->until) < next) next = t->frozen > now ? t->frozen : t->until;
        if (!events.empty() && events.begin()->first < next) next = events.begin()->first;
        if (next == INFINITY) {
            printf("FAIL every task waits for ever:");
            for (SimTask *t : all)
                if (!t->over) printf(" %s", t->name.c_str());
            printf("\n");
            fflush(stdout);
            _exit(3);
        }
        now = next;
    }
}

static void hand(SimTask *me, SimTask *n)
{
    std::unique_lock<std::mutex> l(m);
    cur = n;
    n->go = true;
    n->cv.notify_one();
    if (!me) return;
    me->cv.wait(l, [me] { return me->go; });
    me->go = false;
}

bool wait(const std::function<bool()> &ready, double us)
{
    SimTask *me = cur;
    if (ending && me != loopTask) throw End{};
    me->ready = ready;
    me->until = us < 0 ? INFINITY : now + us;
    me->blocked = true;
    SimTask *n = pick();
    if (n != me) hand(me, n);
    me->blocked = false;
    if (ending && me != loopTask) throw End{};
    return ready();
}

void pass()
{
    if (ending) return;
    now += 1;
    if (rnd(3)) return;
    SimTask *me = cur, *n = pick();
    if (n != me) hand(me, n);
    if (ending && me != loopTask) throw End{};
}

int tasks()
{
    int n = 0;
    for (SimTask *t : all) n += !t->over && t != loopTask;
    return n;
}

void freeze(const char *task, double us)
{
    for (SimTask *t : all)
        if (!t->over && t->name == task) t->frozen = now + us;
}

void start(uint32_t s)
{
    seed = s ? s * 2654435761u | 1u : 1u;
    cur = loopTask = new SimTask;
    loopTask->name = "loop";
    all.push_back(loopTask);
}

void stop()
{
    ending = true;
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i] != loopTask && !all[i]->over) hand(loopTask, all[i]);
    for (SimTask *t : all)
        if (t->th.joinable()) t->th.join();
}

static void body(SimTask *me)
{
    {
        std::unique_lock<std::mutex> l(m);
        me->cv.wait(l, [me] { return me->go; });
        me->go = false;
    }
    try {
        if (!ending) me->fn(me->arg);
        if (!ending) bad("the task " + me->name + " returned instead of deleting itself");
    } catch (End &) {
    }
    me->over = true;
    hand(nullptr, ending ? loopTask : pick());
}
}  // namespace sim

using sim::bad;

static double us(TickType_t t) { return t == portMAX_DELAY ? -1 : t * 1000.0; }

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t, void *arg, UBaseType_t, TaskHandle_t *out, BaseType_t)
{
    if (sim::noTask > 0) {
        sim::noTask--;
        return pdFAIL;
    }
    SimTask *t = new SimTask;
    t->fn = fn;
    t->arg = arg;
    t->name = name;
    sim::all.push_back(t);
    t->th = std::thread(sim::body, t);
    if (out) *out = t;
    sim::pass();
    return pdPASS;
}
void vTaskDelete(TaskHandle_t t)
{
    if (t) bad("a task deleted by another");
    throw End{};
}
void vTaskDelay(TickType_t t)
{
    sim::wait([] { return false; }, us(t));
}
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1234; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return sim::cur; }
TickType_t xTaskGetTickCount(void) { return (TickType_t)(sim::now / 1000); }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t t)
{
    SimTask *me = sim::cur;
    sim::wait([me] { return me->notes != 0; }, us(t));
    const uint32_t n = me->notes;
    if (n) me->notes = clear ? 0 : n - 1;
    return n;
}
BaseType_t xTaskNotifyGive(TaskHandle_t t)
{
    t->notes++;
    sim::pass();
    return pdPASS;
}

/* ------------------------------------------------------------------ semaphores, stream buffers */
struct SimSem {
    bool mutex, rec;
    int n;                                          /* a binary one's word; how deep a mutex is held */
    SimTask *owner;
};
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return new SimSem{ true, false, 0, nullptr }; }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return new SimSem{ true, true, 0, nullptr }; }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return new SimSem{ false, false, 0, nullptr }; }
void vSemaphoreDelete(SemaphoreHandle_t s) { delete s; }

static BaseType_t take(SemaphoreHandle_t s, TickType_t t, bool rec)
{
    if (!s) {
        bad("a semaphore that was never made is taken");
        return pdFALSE;
    }
    sim::pass();
    if (s->mutex) {
        if (s->rec != rec) bad("a mutex of the other kind");
        if (s->owner == sim::cur) {
            if (!rec) bad("a mutex taken twice by one task");
            s->n++;
            return pdTRUE;
        }
        if (s->owner && !t) return pdFALSE;
        if (s->owner && !sim::wait([s] { return !s->owner; }, us(t))) return pdFALSE;
        s->owner = sim::cur;
        s->n = 1;
        return pdTRUE;
    }
    if (!s->n && !t) return pdFALSE;
    if (!s->n && !sim::wait([s] { return s->n > 0; }, us(t))) return pdFALSE;
    s->n = 0;
    return pdTRUE;
}
static BaseType_t give(SemaphoreHandle_t s)
{
    if (!s) {
        bad("a semaphore that was never made is given");
        return pdFALSE;
    }
    if (s->mutex) {
        if (s->owner != sim::cur) bad("a mutex given back by a task that does not hold it");
        else if (--s->n == 0) s->owner = nullptr;
    } else {
        s->n = 1;
    }
    return pdTRUE;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { return take(s, t, false); }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    const BaseType_t r = give(s);
    sim::pass();
    return r;
}
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t t) { return take(s, t, true); }
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s) { return give(s); }     /* from destructors too: no place to end a task */

struct SimStream {
    size_t size, trig;
    std::deque<uint8_t> q;
};
StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t trigger) { return new SimStream{ size, trigger ? trigger : 1, {} }; }
void vStreamBufferDelete(StreamBufferHandle_t b) { delete b; }
size_t xStreamBufferSend(StreamBufferHandle_t b, const void *p, size_t n, TickType_t)
{
    sim::pass();
    const size_t k = b->size - b->q.size() < n ? b->size - b->q.size() : n;
    b->q.insert(b->q.end(), (const uint8_t *)p, (const uint8_t *)p + k);
    return k;
}
size_t xStreamBufferReceive(StreamBufferHandle_t b, void *p, size_t n, TickType_t t)
{
    sim::pass();
    if (b->q.empty() && t) sim::wait([b] { return b->q.size() >= b->trig; }, us(t));
    size_t k = 0;
    for (; k < n && !b->q.empty(); ++k) {
        ((uint8_t *)p)[k] = b->q.front();
        b->q.pop_front();
    }
    return k;
}

/* ------------------------------------------------------------------ the Arduino core */
uint32_t millis()
{
    sim::pass();
    return (uint32_t)(uint64_t)(sim::now / 1000);
}
uint32_t micros() { return (uint32_t)(uint64_t)sim::now; }
void delay(uint32_t ms) { vTaskDelay(ms); }
void *heap_caps_malloc(size_t n, unsigned caps) { return sim::noPsram && (caps & MALLOC_CAP_SPIRAM) ? nullptr : malloc(n); }
void *heap_caps_calloc(size_t a, size_t n, unsigned caps) { return sim::noPsram && (caps & MALLOC_CAP_SPIRAM) ? nullptr : calloc(a, n); }
SimEsp ESP;
void SimEsp::restart() { sim::restarts++; }
SimOut simOut;
size_t SimOut::write(const uint8_t *b, size_t n)
{
    sim::said.append((const char *)b, n);
    return n;
}

/* ------------------------------------------------------------------ the port and the host library */
volatile usb_serial_jtag_dev_t USB_SERIAL_JTAG = { { 0, 0, 1, 1 } };
volatile rtc_cntl_dev_t RTCCNTL = { { 0, 0 } };

struct SimUrb {
    usb_transfer_t t;                               /* first: the library's pointer is this one's */
    bool fly, ctl, asked;
    uint32_t gen, sum;                              /* what it held when it was handed over, if it goes out */
};
struct SimEp {
    uint8_t addr;
    int mps;
    bool halted = false, pending = false;
    SimUrb *cur = nullptr;
    std::deque<SimUrb *> done;
    int inflight = 0;
};
struct SimUsbDev {
    sim::Dev *d;
    bool gone = false, open = false;
    int intf = -1;
    std::map<uint8_t, SimEp> eps;
    SimUrb *ctl = nullptr;
};
struct SimUsbClient {
    usb_host_client_event_cb_t cb;
    void *arg;
    std::deque<usb_host_client_event_msg_t> msgs;
    std::deque<SimUrb *> ctl;
    std::deque<SimEp *> pend;
    bool sem = false, handling = false;
};

static sim::Dev *s_cable;
static uint32_t s_plugs;
static bool s_lib, s_conn, s_goneEv, s_step, s_free, s_setting, s_libSem, s_libBusy;
static uint32_t s_flags;
static SimUsbDev *s_devObj;
static SimUsbClient *s_cl;

namespace sim {
bool host() { return s_lib; }
bool console()
{
    return !s_lib && USB_SERIAL_JTAG.conf0.usb_pad_enable && USB_SERIAL_JTAG.conf0.dp_pullup && !USB_SERIAL_JTAG.conf0.phy_sel &&
           (!RTCCNTL.usb_conf.sw_hw_usb_phy_sel || !RTCCNTL.usb_conf.sw_usb_phy_sel);
}
Dev *plugged() { return s_cable; }
void plug(Dev *d)
{
    if (s_cable) unplug();
    s_cable = d;
    s_plugs++;
    d->on();
    if (s_lib && !s_devObj && !s_setting) s_conn = true;
}
void unplug()
{
    if (!s_cable) return;
    s_cable = nullptr;
    s_plugs++;
    if (s_lib && (s_setting || (s_devObj && !s_devObj->gone))) s_goneEv = true;
}
}  // namespace sim
bool HWCDC::isPlugged() { return sim::pc && sim::console(); }

const usb_standard_desc_t *usb_parse_next_descriptor(const usb_standard_desc_t *cur, uint16_t total, int *offset)
{
    if (*offset >= total) return nullptr;
    const int next = *offset + cur->bLength;
    if (!cur->bLength || next >= total) return nullptr;
    *offset = next;
    return (const usb_standard_desc_t *)((const uint8_t *)cur + cur->bLength);
}

static uint32_t sumOf(const SimUrb *u)
{
    uint32_t h = 2166136261u;
    if (u->ctl || !(u->t.bEndpointAddress & 0x80))
        for (int k = 0; k < u->t.num_bytes; ++k) h = (h ^ u->t.data_buffer[k]) * 16777619u;
    return h;
}

static void finish(SimUrb *u, usb_transfer_status_t st, int n)
{
    if (sumOf(u) != u->sum) bad("a transfer's bytes changed while the library had it");
    u->t.status = st;
    u->t.actual_num_bytes = n;
    if (u->ctl) {
        s_devObj->ctl = nullptr;
        s_cl->ctl.push_back(u);
    } else {
        SimEp &e = s_devObj->eps[u->t.bEndpointAddress];
        e.cur = nullptr;
        e.done.push_back(u);
        if (st == USB_TRANSFER_STATUS_ERROR || st == USB_TRANSFER_STATUS_STALL) e.halted = true;
        if (!e.pending) {
            e.pending = true;
            s_cl->pend.push_back(&e);
        }
    }
    s_cl->sem = true;
}

/* A transfer on the cable: the device does its part, or is asked again a millisecond later. */
static void kick(SimUrb *u, uint32_t gen)
{
    if (!u->fly || u->gen != gen || !s_devObj || s_devObj->gone || s_cable != s_devObj->d || s_goneEv) return;
    if (!u->ctl && s_devObj->eps[u->t.bEndpointAddress].halted) return;
    if (sumOf(u) != u->sum) bad("a transfer's bytes changed while the library had it");
    double t = sim::now;
    const int r = u->ctl ? s_cable->ctrl(u->t.data_buffer, &t, u->asked)
                         : s_cable->bulk(u->t.bEndpointAddress, u->t.data_buffer, u->t.num_bytes, &t, u->asked);
    u->asked = true;
    if (r == sim::PEND) {
        sim::at(sim::now + 1000, [u, gen] { kick(u, gen); });
        return;
    }
    if (r == sim::GONE) {
        sim::unplug();
        return;
    }
    sim::at(t > sim::now ? t : sim::now, [u, gen, r] {
        if (!u->fly || u->gen != gen || !s_devObj || s_devObj->gone || s_cable != s_devObj->d || s_goneEv) return;
        if (!u->ctl && s_devObj->eps[u->t.bEndpointAddress].halted) return;
        if (r == sim::ERR) finish(u, u->ctl ? USB_TRANSFER_STATUS_STALL : USB_TRANSFER_STATUS_ERROR, 0);
        else finish(u, USB_TRANSFER_STATUS_COMPLETED, u->ctl ? (int)sizeof(usb_setup_packet_t) : r);
    });
}

static void tell(usb_host_client_event_t e)
{
    if (!s_cl) return;
    usb_host_client_event_msg_t m;
    memset(&m, 0, sizeof m);
    m.event = e;
    if (e == USB_HOST_CLIENT_EVENT_NEW_DEV) m.new_dev.address = 1;
    else m.dev_gone.dev_hdl = s_devObj;
    s_cl->msgs.push_back(m);
    s_cl->sem = true;
}

static uint32_t rnd4() { return sim::rnd(4); }
static void lost(SimUrb *u, bool late)
{
    if (!late) {
        finish(u, USB_TRANSFER_STATUS_NO_DEVICE, 0);
        return;
    }
    const uint32_t gen = u->gen;
    sim::at(sim::now + sim::rnd(30000), [u, gen] {
        if (u->fly && u->gen == gen && s_devObj && (u->ctl ? s_devObj->ctl == u : s_devObj->eps[u->t.bEndpointAddress].cur == u))
            finish(u, USB_TRANSFER_STATUS_NO_DEVICE, 0);
    });
}

static bool libWork() { return s_conn || s_goneEv || s_step || s_free; }

esp_err_t usb_host_install(const usb_host_config_t *)
{
    sim::pass();
    if (s_lib) return ESP_ERR_INVALID_STATE;
    if (sim::noInstall > 0) {
        sim::noInstall--;
        return ESP_ERR_NO_MEM;
    }
    if (sim::pc) bad("the port taken with a computer on it");
    s_lib = true;
    s_conn = s_cable != nullptr;
    s_goneEv = s_step = s_free = s_setting = s_libSem = false;
    s_flags = 0;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 1;
    RTCCNTL.usb_conf.sw_usb_phy_sel = 1;
    return ESP_OK;
}

esp_err_t usb_host_uninstall(void)
{
    sim::pass();
    if (!s_lib || libWork() || s_flags || s_cl || s_libBusy) return ESP_ERR_INVALID_STATE;
    if (s_setting || s_devObj) bad("the host library taken down with a device on it: the Recon restarts");
    s_lib = false;
    s_setting = false;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 0;       /* usb_del_phy leaves the pins to nobody */
    return ESP_OK;
}

esp_err_t usb_host_lib_handle_events(TickType_t t, uint32_t *flags)
{
    sim::pass();
    if (flags) *flags = 0;
    if (!s_lib) {
        bad("the library's events asked for without the library");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_libBusy) bad("two tasks handle the library's events");
    if (!libWork() && !s_libSem && (!t || !sim::wait([] { return libWork() || s_libSem; }, us(t)))) return ESP_ERR_TIMEOUT;
    s_libSem = false;
    s_libBusy = true;
    while (libWork()) {
        sim::pass();
        if (s_goneEv) {
            s_goneEv = false;
            if (s_setting) {                        /* pulled while it was being set up */
                s_setting = false;
                s_step = false;
                if (s_cable) s_conn = true;
            } else if (s_devObj) {
                s_devObj->gone = true;
                /* every transfer out comes back, and then it is said to be gone: now and then the other way round,
                 * which the library does not promise against */
                const bool late = s_devObj->open && !rnd4();
                for (auto &e : s_devObj->eps) {
                    e.second.halted = true;
                    if (e.second.cur) lost(e.second.cur, late);
                }
                if (s_devObj->ctl) lost(s_devObj->ctl, late);
                if (s_devObj->open) tell(USB_HOST_CLIENT_EVENT_DEV_GONE);
                else s_free = true;
            }
        } else if (s_free) {
            s_free = false;
            delete s_devObj;
            s_devObj = nullptr;
            s_flags |= USB_HOST_LIB_EVENT_FLAGS_ALL_FREE;
            if (s_cable) s_conn = true;
        } else if (s_conn) {                        /* debounced and reset, in this very call */
            s_conn = false;
            sim::wait([] { return false; }, 280000);
            if (s_cable) {
                s_setting = true;
                const uint32_t id = s_plugs;
                sim::at(sim::now + 4000 + sim::rnd(40) * 1000.0, [id] {
                    if (s_setting && s_plugs == id) s_step = true;
                });
            }
        } else if (s_step) {                        /* its descriptors read, its configuration set */
            s_step = false;
            s_setting = false;
            s_devObj = new SimUsbDev;
            s_devObj->d = s_cable;
            tell(USB_HOST_CLIENT_EVENT_NEW_DEV);
        }
    }
    s_libBusy = false;
    if (flags) *flags = s_flags;
    s_flags = 0;
    return ESP_OK;
}

esp_err_t usb_host_lib_info(usb_host_lib_info_t *i)
{
    sim::pass();
    if (!s_lib) return ESP_ERR_INVALID_STATE;
    i->num_devices = s_devObj ? 1 : 0;
    i->num_clients = s_cl ? 1 : 0;
    return ESP_OK;
}

esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out)
{
    sim::pass();
    if (!s_lib) return ESP_ERR_INVALID_STATE;
    if (s_cl) bad("a second client");
    s_cl = new SimUsbClient;
    s_cl->cb = c->async.client_event_callback;
    s_cl->arg = c->async.callback_arg;
    *out = s_cl;
    return ESP_OK;
}

esp_err_t usb_host_client_deregister(usb_host_client_handle_t c)
{
    sim::pass();
    if (!c || c != s_cl) {
        bad("a client that is not there deregistered");
        return ESP_ERR_INVALID_ARG;
    }
    if (!c->pend.empty() || !c->ctl.empty() || c->handling || (s_devObj && s_devObj->open)) return ESP_ERR_INVALID_STATE;
    delete s_cl;
    s_cl = nullptr;
    s_flags |= USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS;
    s_libSem = true;
    return ESP_OK;
}

esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t t)
{
    sim::pass();
    if (!c || c != s_cl) {
        bad("the events of a client that is not there");
        return ESP_ERR_INVALID_ARG;
    }
    if (c->handling) bad("two tasks handle the client's events");
    if (!c->sem && (!t || !sim::wait([c] { return c->sem; }, us(t)))) return ESP_ERR_TIMEOUT;
    c->sem = false;
    c->handling = true;
    while (!c->pend.empty() || !c->ctl.empty() || !c->msgs.empty()) {
        while (!c->pend.empty()) {
            SimEp *e = c->pend.front();
            c->pend.pop_front();
            e->pending = false;
            int n = 0;
            while (!e->done.empty()) {
                SimUrb *u = e->done.front();
                e->done.pop_front();
                u->fly = false;
                sim::pass();
                u->t.callback(&u->t);
                n++;
            }
            e->inflight -= n;
            sim::pass();
        }
        while (!c->ctl.empty()) {
            SimUrb *u = c->ctl.front();
            c->ctl.pop_front();
            u->fly = false;
            sim::pass();
            u->t.callback(&u->t);
        }
        while (!c->msgs.empty()) {
            const usb_host_client_event_msg_t m = c->msgs.front();
            c->msgs.pop_front();
            c->cb(&m, c->arg);
        }
    }
    c->handling = false;
    return ESP_OK;
}

esp_err_t usb_host_client_unblock(usb_host_client_handle_t c)
{
    if (!c || c != s_cl) {
        bad("a client that is not there unblocked");
        return ESP_ERR_INVALID_ARG;
    }
    c->sem = true;
    sim::pass();
    return ESP_OK;
}

static bool known(usb_device_handle_t d, const char *what)
{
    if (d && d == s_devObj) return true;
    bad(std::string(what) + " of a device that is not there any more");
    return false;
}

esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out)
{
    sim::pass();
    if (!c || c != s_cl || !out) return ESP_ERR_INVALID_ARG;
    if (!s_devObj || addr != 1) return ESP_ERR_NOT_FOUND;
    if (s_devObj->gone || s_devObj->open) return ESP_ERR_INVALID_STATE;
    s_devObj->open = true;
    *out = s_devObj;
    return ESP_OK;
}

esp_err_t usb_host_device_close(usb_host_client_handle_t, usb_device_handle_t d)
{
    sim::pass();
    if (!known(d, "the closing")) return ESP_ERR_INVALID_ARG;
    if (!d->open) return ESP_ERR_NOT_FOUND;
    if (d->intf >= 0) return ESP_ERR_INVALID_STATE;
    if (d->ctl) bad("a device closed with a request out: the library stops");
    d->open = false;
    if (d->gone) s_free = true;
    return ESP_OK;
}

esp_err_t usb_host_device_addr_list_fill(int len, uint8_t *list, int *n)
{
    sim::pass();
    *n = s_devObj && len > 0 ? 1 : 0;
    if (*n) list[0] = 1;
    return ESP_OK;
}

esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out)
{
    if (!known(d, "the descriptor")) return ESP_ERR_INVALID_ARG;
    *out = (const usb_device_desc_t *)d->d->dd.data();
    return ESP_OK;
}
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out)
{
    if (!known(d, "the descriptor")) return ESP_ERR_INVALID_ARG;
    *out = (const usb_config_desc_t *)d->d->cd.data();
    return ESP_OK;
}

esp_err_t usb_host_interface_claim(usb_host_client_handle_t, usb_device_handle_t d, uint8_t intf, uint8_t alt)
{
    sim::pass();
    if (!known(d, "an interface")) return ESP_ERR_INVALID_ARG;
    if (!d->open || d->intf >= 0) return ESP_ERR_INVALID_STATE;
    int off = 0;
    const usb_config_desc_t *cfg = (const usb_config_desc_t *)d->d->cd.data();
    const usb_standard_desc_t *p = (const usb_standard_desc_t *)cfg;
    bool in = false, found = false;
    d->eps.clear();
    while ((p = usb_parse_next_descriptor(p, cfg->wTotalLength, &off)) != nullptr) {
        if (p->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *i = (const usb_intf_desc_t *)p;
            in = i->bInterfaceNumber == intf && i->bAlternateSetting == alt;
            found = found || in;
        } else if (in && p->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            const usb_ep_desc_t *e = (const usb_ep_desc_t *)p;
            SimEp &n = d->eps[e->bEndpointAddress];
            n.addr = e->bEndpointAddress;
            n.mps = e->wMaxPacketSize;
            n.halted = d->gone;
        }
    }
    if (!found) return ESP_ERR_NOT_FOUND;
    if (d->eps.size() + 1 > 8) {                    /* the S3's host has 8 channels, one is the device's own */
        d->eps.clear();
        return ESP_ERR_NO_MEM;
    }
    d->intf = intf;
    return ESP_OK;
}

esp_err_t usb_host_interface_release(usb_host_client_handle_t, usb_device_handle_t d, uint8_t intf)
{
    sim::pass();
    if (!known(d, "an interface")) return ESP_ERR_INVALID_ARG;
    if (d->intf != intf) return ESP_ERR_NOT_FOUND;
    for (auto &e : d->eps)
        if (e.second.inflight || e.second.pending) return ESP_ERR_INVALID_STATE;
    d->eps.clear();
    d->intf = -1;
    return ESP_OK;
}

static SimEp *epOf(usb_device_handle_t d, uint8_t ep)
{
    if (!known(d, "an endpoint")) return nullptr;
    auto i = d->eps.find(ep);
    if (i == d->eps.end()) {
        bad("an endpoint that is not claimed");
        return nullptr;
    }
    return &i->second;
}
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep)
{
    sim::pass();
    SimEp *e = epOf(d, ep);
    if (!e) return ESP_ERR_INVALID_ARG;
    e->halted = true;
    return ESP_OK;
}
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep)
{
    sim::pass();
    SimEp *e = epOf(d, ep);
    if (!e) return ESP_ERR_INVALID_ARG;
    if (!e->halted) return ESP_ERR_INVALID_STATE;
    if (e->cur) finish(e->cur, s_cable == d->d ? USB_TRANSFER_STATUS_CANCELED : USB_TRANSFER_STATUS_NO_DEVICE, 0);
    return ESP_OK;
}
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep)
{
    sim::pass();
    SimEp *e = epOf(d, ep);
    if (!e) return ESP_ERR_INVALID_ARG;
    if (!e->halted || d->gone || s_cable != d->d) return ESP_ERR_INVALID_STATE;
    e->halted = false;
    if (e->cur) kick(e->cur, e->cur->gen);
    return ESP_OK;
}

esp_err_t usb_host_transfer_alloc(size_t size, int, usb_transfer_t **out)
{
    sim::pass();
    if (sim::noXfer > 0) {
        sim::noXfer--;
        return ESP_ERR_NO_MEM;
    }
    SimUrb *u = new SimUrb;
    memset((void *)u, 0, sizeof *u);
    u->t.data_buffer = (uint8_t *)malloc(size);
    u->t.data_buffer_size = size;
    *out = &u->t;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t *t)
{
    if (!t) return ESP_OK;
    SimUrb *u = (SimUrb *)t;
    if (u->fly) bad("a transfer freed while it is out");
    free(t->data_buffer);
    delete u;
    return ESP_OK;
}

static void send(SimUrb *u)
{
    u->fly = true;
    u->asked = false;
    u->gen++;
    u->sum = sumOf(u);
    kick(u, u->gen);
}

esp_err_t usb_host_transfer_submit(usb_transfer_t *t)
{
    sim::pass();
    if (!t || !t->device_handle || !(t->bEndpointAddress & 15)) return ESP_ERR_INVALID_ARG;
    if (!known(t->device_handle, "a transfer")) return ESP_ERR_INVALID_ARG;
    SimUsbDev *d = t->device_handle;
    auto i = d->eps.find(t->bEndpointAddress);
    if (i == d->eps.end()) return ESP_ERR_NOT_FOUND;
    SimEp &e = i->second;
    if (t->num_bytes < 1 || (size_t)t->num_bytes > t->data_buffer_size) return ESP_ERR_INVALID_ARG;
    if ((t->bEndpointAddress & 0x80) && t->num_bytes % e.mps) return ESP_ERR_INVALID_ARG;
    SimUrb *u = (SimUrb *)t;
    if (u->fly) return ESP_ERR_NOT_FINISHED;
    if (e.halted) return ESP_ERR_INVALID_STATE;
    u->ctl = false;
    e.inflight++;
    e.cur = u;
    send(u);
    return ESP_OK;
}

esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t)
{
    sim::pass();
    if (!c || c != s_cl || !t || !t->device_handle || (t->bEndpointAddress & 15)) return ESP_ERR_INVALID_ARG;
    if (!known(t->device_handle, "a request")) return ESP_ERR_INVALID_ARG;
    SimUsbDev *d = t->device_handle;
    if (!d->open) bad("a request to a closed device");
    if (t->num_bytes < (int)sizeof(usb_setup_packet_t) || (size_t)t->num_bytes > t->data_buffer_size) return ESP_ERR_INVALID_ARG;
    SimUrb *u = (SimUrb *)t;
    if (u->fly) return ESP_ERR_NOT_FINISHED;
    if (d->gone) return ESP_ERR_INVALID_STATE;
    u->ctl = true;
    d->ctl = u;
    send(u);
    return ESP_OK;
}
