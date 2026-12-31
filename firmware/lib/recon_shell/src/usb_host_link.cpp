/* usb_host_link.cpp - the Recon's display as USB host: a mesh detect (usb_link_core.h) or a PlutoSDR
 * (pluto_core.h) on its USB-C. Whatever is plugged in is told by what its descriptors say, so either may come, in
 * any order, whichever of the two the port was taken for.
 *
 * Two things ask for the port:
 *   `usblink on` (kept in NVS)  for a mesh detect: its console (its CDC port, ESP32-S3 USB Serial/JTAG) is opened,
 *                     asked with UL_ASK_LINE every 3 s, and every mesh frame it sends comes into this Recon's mesh
 *                     as if its own radio had heard it (mesh.h meshInjectUsbFrame): opened with the fleet key,
 *                     deduplicated against the air, shown on the screens and sent on to the phone, never relayed.
 *   the SDR           while its SOURCE is PLUTO (usblink_pluto_want): the Pluto's transfers go to pluto_link.cpp.
 *
 * While the Recon is the host the display's USB-C is no console and takes no firmware over USB: a computer on it
 * sees nothing. Never taken while a computer is on it (its start-of-frame packets, HWCDC::isPlugged): it waits. The
 * phone's Bluetooth console, the mesh and OTA stay as they are. `usblink off` gives the port back to USB
 * Serial/JTAG by restarting. Taken for the SDR alone, it goes back without one: once the SDR is done with it and
 * nothing has been plugged in for UHL_BACK_MS, the host library is taken down and the port's pins are handed to USB
 * Serial/JTAG again (give_back). The ROM's download mode (BOOT held at power-up) works whatever the setting.
 *
 * Power: the display's USB-C takes power, it never gives it (VBUS feeds the charger alone): what is plugged in
 * needs its own (a node's cells, a charger in a Pluto Nano's second port, or a USB-C OTG adapter with a power input
 * between the two). No hub: the host library takes one device. DTR and RTS are never touched: on a node's USB
 * Serial/JTAG they reset it.
 *
 * Tasks: "usblink" runs the host library and is the only one that opens, closes and mends. The loop asks the node;
 * the Pluto's own task (pluto_link.cpp) does its transfers one at a time and waits for each. s_lock is held for the
 * moment of a submit, and to say the device is going: after that nothing is sent to it, and it can be closed.
 *
 * Console: usblink            the state (a USBLINK line)
 *          usblink on|off     host on the display's USB-C (off restarts)
 */
#if !defined(BOARD_OUISPY_XIAO)

#include <Arduino.h>
#include <HWCDC.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>
#include <soc/rtc_cntl_struct.h>
#include <soc/usb_serial_jtag_struct.h>
#include <string.h>
#include <usb/usb_host.h>

#include "mesh.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */
#include "usb_host_link.h"
#include "usb_link_core.h"

#define UHL_NVS       "usblink"
#define UHL_WAIT_MS   3000u        /* a computer this long gone before the port is taken */
#define UHL_BACK_MS   2000u        /* not asked for and nothing plugged in this long: given back */
#define UHL_QUIET_MS  500u         /* ... and the library quiet this long: nothing is being set up on it */
#define UHL_AGAIN_MS  5000u        /* a library that would not start is tried again this often */
#define UHL_IN_SIZE   512          /* a node's IN transfer: 8 packets of 64 */
#define UHL_OUT_SIZE  64
#define UHL_RING      4096
#define UHL_PL_IN     4096         /* the Pluto's IN transfer: a burst of 1024 samples */
#define UHL_PL_OUT    128          /* ... and its longest line (PLT_LINE_MAX) */

enum { UHL_OFF, UHL_PC, UHL_WAIT, UHL_HOST, UHL_DEV, UHL_FAIL };
static const char *const k_state[] = { "off", "pc", "wait", "host", "device", "failed" };
enum { WHAT_NONE, WHAT_NODE, WHAT_PLUTO, WHAT_DFU, WHAT_OTHER, WHAT_NORAM };   /* the last: no RAM for its transfers */
static const char *const k_what[] = { "", "node", "pluto", "pluto dfu", "other", "no ram" };

static bool s_want;                         /* the setting */
static volatile bool s_sdr;                 /* the SDR asks for it */
static int s_state = UHL_OFF;               /* the loop's */
static bool s_installed;                    /* the host library has the port */
static uint32_t s_pcAt, s_idleAt, s_retryAt, s_failAt;
static usb_host_client_handle_t s_client;
static volatile bool s_running, s_stop;     /* the USB task; asked to end */

/* the device on the port: the USB task's, but for what is read under s_lock */
static SemaphoreHandle_t s_lock;
static usb_device_handle_t s_dev;
static volatile uint8_t s_what = WHAT_NONE;
static uint8_t s_newAddr, s_intf, s_mps = 64;
static bool s_claimed;
static volatile bool s_open;                /* may be sent to */
static volatile bool s_gone;
static volatile uint32_t s_plugs;           /* Plutos plugged in so far */
static uint32_t s_xferErr, s_mends;

/* a node's */
static StreamBufferHandle_t volatile s_ring;
static usb_transfer_t *s_in, *s_out;
static volatile bool s_outBusy;
static uint32_t s_inBytes, s_inLost;
static ul_rx_t s_rx;
static ul_peer_t s_peer;
static uint8_t s_nodeId[3];
static char s_nodeKind[UL_KIND_MAX + 1];
static uint32_t s_nodeFrames, s_injected, s_injFull;

/* the Pluto's: one transfer at a time */
static usb_transfer_t *s_pin, *s_pout, *s_pctl;
static SemaphoreHandle_t s_plDone, s_mended;
static volatile uint8_t s_mendEp;
static volatile bool s_ctlBusy;             /* a request still out: it cannot be taken back */
static uintptr_t s_plId;                    /* each transfer's own number (its context) ... */
static volatile uintptr_t s_plOver;         /* ... and that of the last one over */

static inline bool wanted(void) { return s_want || s_sdr; }

/* ------------------------------------------------------------------ the USB task */
static void inDone(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        if (t->actual_num_bytes > 0) {
            size_t put = xStreamBufferSend(s_ring, t->data_buffer, (size_t)t->actual_num_bytes, 0);
            s_inBytes += put;
            if (put < (size_t)t->actual_num_bytes) s_inLost += (uint32_t)t->actual_num_bytes - put;
        }
    } else if (t->status != USB_TRANSFER_STATUS_CANCELED) {
        s_xferErr++;
    }
    if (s_open && !s_gone && t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED) {
        t->num_bytes = UHL_IN_SIZE;
        if (usb_host_transfer_submit(t) != ESP_OK) s_xferErr++;
    }
}

static void outDone(usb_transfer_t *t)
{
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) s_xferErr++;
    s_outBusy = false;
}

/* One of the Pluto's is over: which one, as the next may be out by the time the word gets there. */
static void plDone(usb_transfer_t *t)
{
    const uintptr_t id = (uintptr_t)t->context;
    if (t == s_pctl) s_ctlBusy = false;
    s_plOver = id;
    xSemaphoreGive(s_plDone);
}

static void clientEvent(const usb_host_client_event_msg_t *m, void *)
{
    if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV) s_newAddr = m->new_dev.address;
    else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) s_gone = true;
}

/* The node's CDC data interface (class 0x0A) and its two bulk endpoints. */
static bool findCdc(const usb_config_desc_t *cfg, uint8_t *intf, uint8_t *in, uint8_t *out)
{
    int off = 0;
    const usb_standard_desc_t *d = (const usb_standard_desc_t *)cfg;
    bool inData = false;
    *in = *out = 0;
    while ((d = usb_parse_next_descriptor(d, cfg->wTotalLength, &off)) != nullptr) {
        if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            if (*in && *out) return true;
            const usb_intf_desc_t *i = (const usb_intf_desc_t *)d;
            inData = i->bInterfaceClass == 0x0A && i->bAlternateSetting == 0;
            if (inData) *intf = i->bInterfaceNumber;
            *in = *out = 0;
        } else if (inData && d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            const usb_ep_desc_t *e = (const usb_ep_desc_t *)d;
            if ((e->bmAttributes & 0x03) != USB_BM_ATTRIBUTES_XFER_BULK) continue;
            if (e->bEndpointAddress & USB_B_ENDPOINT_ADDRESS_EP_DIR_MASK) *in = e->bEndpointAddress;
            else *out = e->bEndpointAddress;
        }
    }
    return *in && *out;
}

static bool alloc(usb_transfer_t **t, size_t n) { return *t || usb_host_transfer_alloc(n, 0, t) == ESP_OK; }

/* What each kind needs, made when the first of it is plugged in. */
static bool nodeBuffers(void)
{
    if (!s_ring) s_ring = xStreamBufferCreate(UHL_RING, 1);
    return s_ring && alloc(&s_in, UHL_IN_SIZE) && alloc(&s_out, UHL_OUT_SIZE);
}
static bool plutoBuffers(void)
{
    return alloc(&s_pin, UHL_PL_IN) && alloc(&s_pout, UHL_PL_OUT) && alloc(&s_pctl, sizeof(usb_setup_packet_t) + 56);
}

static bool claim(uint8_t intf)
{
    s_intf = intf;
    s_claimed = usb_host_interface_claim(s_client, s_dev, intf, 0) == ESP_OK;
    return s_claimed;
}

static void aim(usb_transfer_t *t, uint8_t ep, usb_transfer_cb_t cb)
{
    t->device_handle = s_dev;
    t->bEndpointAddress = ep;
    t->callback = cb;
    t->context = nullptr;
}

/* Something was plugged in. It stays open whatever it is: only then does the library say when it goes. A Pluto is
 * looked for first: its network and serial interfaces would pass for a node's. */
static void openDevice(uint8_t addr)
{
    if (usb_host_device_open(s_client, addr, &s_dev) != ESP_OK) {
        s_dev = nullptr;
        return;
    }
    s_gone = s_claimed = s_outBusy = false;
    const usb_config_desc_t *cfg = nullptr;
    const usb_device_desc_t *dd = nullptr;
    plt_usb_t u;
    uint8_t intf = 0, in = 0, out = 0, what = WHAT_OTHER;
    if (usb_host_get_device_descriptor(s_dev, &dd) != ESP_OK) dd = nullptr;
    if (usb_host_get_active_config_descriptor(s_dev, &cfg) != ESP_OK) cfg = nullptr;
    if (cfg && plt_find_iio((const uint8_t *)cfg, cfg->wTotalLength, &u)) {
        if (!plutoBuffers()) {
            what = WHAT_NORAM;
        } else if (claim(u.intf)) {
            aim(s_pin, u.in, plDone);
            aim(s_pout, u.out, plDone);
            aim(s_pctl, 0, plDone);
            s_mps = (uint8_t)(u.mps > 64 ? 64 : u.mps);
            s_ctlBusy = false;
            s_plugs++;
            what = WHAT_PLUTO;
        }
    } else if (dd && dd->idVendor == PLT_VID && dd->idProduct == PLT_PID_DFU) {
        what = WHAT_DFU;
    } else if (cfg && findCdc(cfg, &intf, &in, &out)) {
        if (!nodeBuffers()) {
            what = WHAT_NORAM;
        } else if (claim(intf)) {
            aim(s_in, in, inDone);
            aim(s_out, out, outDone);
            what = WHAT_NODE;
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_what = what;
    s_open = s_claimed;
    xSemaphoreGive(s_lock);
    if (what == WHAT_NODE) {
        s_in->num_bytes = UHL_IN_SIZE;
        if (usb_host_transfer_submit(s_in) != ESP_OK) s_xferErr++;
    }
}

/* It was unplugged. The library has handed back every transfer by the time it says so; should one still be on its
 * way, the closing waits for the next pass (a device closed with a request out stops the library). */
static void closeDevice(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_open = false;
    xSemaphoreGive(s_lock);
    if (s_ctlBusy) return;
    if (s_claimed) {
        if (usb_host_interface_release(s_client, s_dev, s_intf) == ESP_ERR_INVALID_STATE) return;
        s_claimed = false;
    }
    if (usb_host_device_close(s_client, s_dev) != ESP_OK) return;
    s_dev = nullptr;
    s_outBusy = false;
    s_what = WHAT_NONE;
}

/* An endpoint whose transfer did not end, or ended badly: the transfer taken back, the pipe made ready again. Only
 * this task may (the library waits for its interrupt with the caller's own notification). */
static void mendNow(void)
{
    const uint8_t ep = s_mendEp;
    if (s_dev && s_claimed && !s_gone) {
        usb_host_endpoint_halt(s_dev, ep);
        usb_host_endpoint_flush(s_dev, ep);
        usb_host_client_handle_events(s_client, 0);              /* its callback, before the pipe runs again */
        if (!s_gone) usb_host_endpoint_clear(s_dev, ep);
        s_mends++;
    }
    s_mendEp = 0;
    xSemaphoreGive(s_mended);
}

static void usbTask(void *)
{
    uint32_t busyAt = millis();
    for (;;) {
        uint32_t flags;
        if (usb_host_lib_handle_events(0, &flags) == ESP_OK) busyAt = millis();
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
        if (s_mendEp) mendNow();
        if (s_dev && s_gone) closeDevice();
        if (!s_dev && s_newAddr) {
            const uint8_t a = s_newAddr;
            s_newAddr = 0;
            openDevice(a);
        }
        if (s_stop && !s_dev && !s_newAddr && millis() - busyAt > UHL_QUIET_MS) break;
    }
    s_running = false;
    vTaskDelete(nullptr);
}

/* ------------------------------------------------------------------ the Pluto's transfers, from its own task
 * ctx is the number of the plug they were handed out for (usblink_pluto): once that Pluto is pulled they all answer
 * PLT_GONE, with another one plugged in too. */
static inline bool there(void *ctx) { return s_open && s_what == WHAT_PLUTO && (uintptr_t)ctx == s_plugs; }

/* The word that transfer id is over, waited for ms. */
static bool plWait(uintptr_t id, uint32_t ms)
{
    const TickType_t t0 = xTaskGetTickCount(), most = pdMS_TO_TICKS(ms) + 1;
    for (TickType_t w = 0; w <= most; w = xTaskGetTickCount() - t0) {
        if (!xSemaphoreTake(s_plDone, most - w)) break;
        if (s_plOver == id) return true;
    }
    return false;
}

/* One transfer, until it is over or its time is up: the bytes moved, or a PLT_ error. */
static int plXfer(void *ctx, usb_transfer_t *t, uint32_t ms)
{
    const bool ctl = t == s_pctl;
    esp_err_t e = ESP_FAIL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool open = there(ctx), busy = s_ctlBusy;
    if (open && !busy) {
        t->context = (void *)++s_plId;
        if (ctl) s_ctlBusy = true;
        e = ctl ? usb_host_transfer_submit_control(s_client, t) : usb_host_transfer_submit(t);
        if (ctl && e != ESP_OK) s_ctlBusy = false;
    }
    xSemaphoreGive(s_lock);
    if (!open) return PLT_GONE;
    if (busy) return PLT_TIMEOUT;                                /* the request before is still out */
    int r = PLT_XFER;
    if (e == ESP_OK) {
        if (!plWait(s_plId, ms)) {
            if (ctl) return PLT_TIMEOUT;                         /* it stays out: s_ctlBusy */
            r = PLT_TIMEOUT;
        } else if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
            return ctl ? 0 : t->actual_num_bytes;
        } else if (t->status == USB_TRANSFER_STATUS_NO_DEVICE) {
            return PLT_GONE;
        }
    }
    s_xferErr++;
    if (!ctl) {                                                  /* the USB task sets the pipe right */
        xSemaphoreTake(s_mended, 0);
        s_mendEp = t->bEndpointAddress;
        usb_host_client_unblock(s_client);
        xSemaphoreTake(s_mended, pdMS_TO_TICKS(2000));
    }
    return there(ctx) ? r : PLT_GONE;
}

static int plOut(void *ctx, const uint8_t *p, int n, uint32_t ms)
{
    if (n < 1 || n > UHL_PL_OUT) return PLT_PROTO;
    if (!there(ctx)) return PLT_GONE;
    memcpy(s_pout->data_buffer, p, (size_t)n);
    s_pout->num_bytes = n;
    return plXfer(ctx, s_pout, ms);
}

static int plIn(void *ctx, uint8_t *p, int n, uint32_t ms)
{
    if (n > UHL_PL_IN) n = UHL_PL_IN;
    if (n < s_mps || n % s_mps) return PLT_PROTO;
    if (!there(ctx)) return PLT_GONE;
    s_pin->num_bytes = n;
    const int r = plXfer(ctx, s_pin, ms);
    if (r > 0) memcpy(p, s_pin->data_buffer, (size_t)r);
    return r;
}

static int plCtrl(void *ctx, uint8_t req, uint16_t value, uint32_t ms)
{
    if (!there(ctx)) return PLT_GONE;
    if (s_ctlBusy) return PLT_TIMEOUT;                           /* its buffer is the library's still */
    usb_setup_packet_t *s = (usb_setup_packet_t *)s_pctl->data_buffer;
    s->bmRequestType = 0x41;                                     /* to an interface, vendor, no data */
    s->bRequest = req;
    s->wValue = value;
    s->wIndex = s_intf;
    s->wLength = 0;
    s_pctl->num_bytes = sizeof *s;
    return plXfer(ctx, s_pctl, ms);
}

bool usblink_pluto(plt_io_t *io)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool is = s_open && s_what == WHAT_PLUTO;
    if (is) *io = { (void *)(uintptr_t)s_plugs, plOut, plIn, plCtrl, s_mps, UHL_PL_IN };
    xSemaphoreGive(s_lock);
    return is;
}

/* ------------------------------------------------------------------ the port taken and given back (the loop) */
/* The library's client and the task that runs both. */
static bool run(void)
{
    if (!s_client) {
        usb_host_client_config_t cc = {};
        cc.is_synchronous = false;
        cc.max_num_event_msg = 5;
        cc.async.client_event_callback = clientEvent;
        cc.async.callback_arg = nullptr;
        if (usb_host_client_register(&cc, &s_client) != ESP_OK || !s_client) return false;
        uint8_t a[2];
        int n = 0;                                               /* one that came while there was no client to tell */
        if (usb_host_device_addr_list_fill(2, a, &n) == ESP_OK && n > 0) s_newAddr = a[0];
    }
    s_stop = false;
    s_running = true;
    if (xTaskCreatePinnedToCore(usbTask, "usblink", 4096, nullptr, 5, nullptr, 0) != pdPASS) s_running = false;
    return s_running;
}

static void freeXfer(usb_transfer_t **t)
{
    if (*t) usb_host_transfer_free(*t);
    *t = nullptr;
}

/* The S3's USB pins to USB Serial/JTAG, as they are at power-up (hal/usb_phy_ll.h usb_phy_ll_int_jtag_enable, whose
 * header is not C++). */
static void pins_to_console(void)
{
    USB_SERIAL_JTAG.conf0.phy_sel = 0;
    USB_SERIAL_JTAG.conf0.pad_pull_override = 0;
    USB_SERIAL_JTAG.conf0.dp_pullup = 1;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 1;
    RTCCNTL.usb_conf.sw_usb_phy_sel = 0;
}

/* The port back to the console: the library down, then the pins to USB Serial/JTAG. From the loop alone, with the
 * task ended: the host's interrupt is freed on the core it was made on (core 1, install below). False, with the
 * library still up, when something is plugged in just now: run() carries on. The library stops the Recon when it is
 * taken down with a device half set up, and does not count such a one: it shows by the time the library's events
 * take, a quarter of a second to set one up and nothing without. */
static bool give_back(void)
{
    usb_host_lib_info_t i = {};
    uint32_t flags;
    if (usb_host_lib_info(&i) != ESP_OK || i.num_devices) return false;
    if (s_client && usb_host_client_deregister(s_client) != ESP_OK) return false;
    s_client = nullptr;
    const uint32_t t0 = millis();
    usb_host_lib_handle_events(0, &flags);                       /* "no clients left": it has to be read */
    if (millis() - t0 > 50 || usb_host_uninstall() != ESP_OK) return false;
    s_installed = false;
    pins_to_console();
    freeXfer(&s_in);
    freeXfer(&s_out);
    freeXfer(&s_pin);
    freeXfer(&s_pout);
    freeXfer(&s_pctl);
    if (s_ring) vStreamBufferDelete(s_ring);
    s_ring = nullptr;
    return true;
}

/* Takes the display's USB: the host library, its client and the task. */
static bool install(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_plDone) s_plDone = xSemaphoreCreateBinary();
    if (!s_mended) s_mended = xSemaphoreCreateBinary();
    if (!s_lock || !s_plDone || !s_mended) return false;
    usb_host_config_t hc = {};
    hc.skip_phy_setup = false;
    hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
    if (usb_host_install(&hc) != ESP_OK) return false;
    s_installed = true;
    if (run()) return true;
    give_back();
    return false;
}

/* ------------------------------------------------------------------ the loop */
static void sinkFrame(void *, const uint8_t *f, int len, int8_t rssi, uint8_t ch)
{
    if (len > 255) return;
    if (meshInjectUsbFrame(f, (uint8_t)len, rssi, ch)) s_injected++;
    else s_injFull++;
}

static void sinkHello(void *, const uint8_t id[3], uint32_t frames, const char *kind)
{
    bool was = s_peer.linked;
    ul_peer_hello(&s_peer, millis());
    memcpy(s_nodeId, id, 3);
    strlcpy(s_nodeKind, kind, sizeof s_nodeKind);
    s_nodeFrames = frames;
    if (!was && Serial)
        Serial.printf("USBLINK {\"event\":\"linked\",\"node\":\"%02X%02X%02X\",\"kind\":\"%s\"}\n", id[0], id[1], id[2], kind);
}

static const ul_sink_t s_sink = { sinkFrame, sinkHello, nullptr };

static void load(void)
{
    static bool loaded;
    if (loaded) return;
    loaded = true;
    Preferences p;
    p.begin(UHL_NVS, true);
    s_want = p.getBool("on", false);
    p.end();
    ul_rx_init(&s_rx, &s_sink);
    memset(&s_peer, 0, sizeof s_peer);
    s_state = s_want ? UHL_WAIT : UHL_OFF;
}

static void sendAsk(void)
{
    if (s_outBusy || !xSemaphoreTake(s_lock, 0)) return;
    if (s_open && s_what == WHAT_NODE) {
        static const char line[] = UL_ASK_LINE "\n";
        memcpy(s_out->data_buffer, line, sizeof line - 1);
        s_out->num_bytes = sizeof line - 1;
        s_outBusy = true;
        if (usb_host_transfer_submit(s_out) != ESP_OK) {
            s_outBusy = false;
            s_xferErr++;
        }
    }
    xSemaphoreGive(s_lock);
}

/* Every pass (app_blue.cpp shell_service_tick). */
void usblink_tick(void)
{
    load();
    const uint32_t now = millis();
    if (!s_installed) {
        const bool pc = HWCDC::isPlugged();
        if (pc) s_pcAt = now;                                    /* followed all the time: gone long ago, the port is taken at once */
        if (!wanted()) {
            s_state = UHL_OFF;
            return;
        }
        if (s_state == UHL_FAIL && now - s_failAt < UHL_AGAIN_MS) return;
        /* a computer on the port keeps it: the host waits for it to go */
        const bool failed = s_state == UHL_FAIL;
        s_state = pc ? UHL_PC : UHL_WAIT;
        if (pc || now - s_pcAt < UHL_WAIT_MS) return;
        if (!install()) {
            s_state = UHL_FAIL;
            s_failAt = now;
            if (Serial && !failed) Serial.println("[USBLINK] the USB host would not start");
            return;
        }
        s_idleAt = now;
    }
    /* what was plugged in or went */
    static uint8_t told = WHAT_NONE;
    const uint8_t what = s_what;
    s_state = what ? UHL_DEV : UHL_HOST;
    if (what != told) {
        if (Serial) Serial.printf("USBLINK {\"event\":\"%s\",\"what\":\"%s\"}\n", what ? "plugged" : "unplugged", k_what[what ? what : told]);
        told = what;
    }
    /* nobody asks for it and nothing is on it: the console's again */
    if (wanted() || what) s_idleAt = now;
    s_stop = !wanted() && !what && now - s_idleAt >= UHL_BACK_MS && now - s_retryAt >= UHL_BACK_MS;
    if (!s_running) {
        if (s_stop && give_back()) {
            s_stop = false;
            s_state = UHL_OFF;
            return;
        }
        s_retryAt = now;
        run();
    }
    if (what == WHAT_NODE) {
        uint8_t buf[256];
        for (int k = 0; k < 8; k++) {
            size_t n = xStreamBufferReceive(s_ring, buf, sizeof buf, 0);
            if (!n) break;
            ul_rx_feed(&s_rx, buf, (int)n);
        }
        if (ul_peer_tick(&s_peer, now)) sendAsk();
    } else {
        s_peer.linked = false;
    }
}

void usblink_pluto_want(bool on)
{
    if (on && !s_sdr && s_state == UHL_FAIL) s_state = UHL_WAIT;  /* asked again: tried again */
    s_sdr = on;
}

usblink_port_t usblink_port(void)
{
    if (s_installed) {
        switch (s_what) {
        case WHAT_PLUTO: return UHP_PLUTO;
        case WHAT_DFU: return UHP_DFU;
        case WHAT_NODE: return UHP_NODE;
        case WHAT_OTHER: return UHP_OTHER;
        case WHAT_NORAM: return UHP_FAIL;
        default: return UHP_NONE;
        }
    }
    return s_state == UHL_FAIL ? UHP_FAIL : s_state == UHL_PC ? UHP_PC : wanted() ? UHP_WAIT : UHP_OFF;
}

bool usblink_console(const String &verb, const String &rest)
{
    if (verb != "usblink") return false;
    load();
    String r = rest;
    r.trim();
    if (r == "on" || r == "off") {
        bool on = r == "on";
        Preferences p;
        p.begin(UHL_NVS, false);
        p.putBool("on", on);
        p.end();
        if (on) {
            if (s_state == UHL_FAIL) s_state = UHL_WAIT;
            s_want = true;
            Serial.println("OK usblink on (the display's USB-C becomes a host for a mesh detect: no console or USB "
                           "flashing on it until usblink off)");
        } else if (s_installed) {
            Serial.println("OK usblink off: restarting to give the USB-C back to the console");
            delay(200);
            ESP.restart();
        } else {
            s_want = false;
            Serial.println("OK usblink off");
        }
        return true;
    }
    if (r.length()) {
        Serial.println("ERR usage: usblink [on|off]");
        return true;
    }
    Serial.printf("USBLINK {\"role\":\"recon\",\"on\":%d,\"sdr\":%d,\"state\":\"%s\",\"what\":\"%s\",\"linked\":%d,\"node\":\"%02X%02X%02X\","
                  "\"kind\":\"%s\",\"nodeframes\":%lu,\"frames\":%lu,\"in\":%lu,\"full\":%lu,\"hellos\":%lu,\"links\":%lu,\"losses\":%lu,"
                  "\"bytes\":%lu,\"lost\":%lu,\"crc\":%lu,\"xfererr\":%lu,\"mends\":%lu,\"plutos\":%lu}\n",
                  s_want ? 1 : 0, s_sdr ? 1 : 0, k_state[s_state], k_what[s_what], s_peer.linked ? 1 : 0, s_nodeId[0], s_nodeId[1],
                  s_nodeId[2], s_nodeKind, (unsigned long)s_nodeFrames, (unsigned long)s_rx.frames, (unsigned long)s_injected,
                  (unsigned long)s_injFull, (unsigned long)s_rx.hellos, (unsigned long)s_peer.links, (unsigned long)s_peer.losses,
                  (unsigned long)s_inBytes, (unsigned long)s_inLost, (unsigned long)s_rx.p.crc_errors, (unsigned long)s_xferErr,
                  (unsigned long)s_mends, (unsigned long)s_plugs);
    return true;
}

#endif  // !BOARD_OUISPY_XIAO
