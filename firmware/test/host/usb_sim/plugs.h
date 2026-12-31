/* plugs.h - what the tests plug into the made-up port (sim.h): a Pluto (fake_pluto.h), a mesh detect, others. */
#pragma once

#include <deque>
#include <functional>

#include "../fake_pluto.h"
#include "../usb_desc.h"
#include "sim.h"
#include "usb_link_core.h"

struct PlutoPlug : sim::Dev {
    FakePluto f;
    double boot = 0;                                /* us from plugging it in until its daemon answers */
    double lag = 0;                                 /* us more a command: a slow one, for long tests */
    PlutoPlug()
    {
        dd = deviceDesc(PLT_VID, PLT_PID);
        cd = plutoDesc();
    }
    void on() override
    {
        f.us = sim::now;
        f.replug(boot);
    }
    int run(double *t, bool again, const std::function<int()> &op)
    {
        if (again) f.ops--;                         /* the same transfer still */
        if (f.us < sim::now) f.us = sim::now;
        const double was = f.us;
        const int r = op();
        if (r == PLT_TIMEOUT) {
            f.us = was;
            return sim::PEND;
        }
        if (r == PLT_GONE) return sim::GONE;
        if (r == PLT_XFER) return sim::ERR;
        *t = f.us;
        return r;
    }
    int bulk(uint8_t ep, uint8_t *b, int n, double *t, bool again) override
    {
        if (ep == 0x86) return run(t, again, [&] { return f.in(b, n, 0); });
        if (ep == 0x04)
            return run(t, again, [&] {
                const int r = f.out(b, n, 0);
                if (r > 0) f.us += lag;
                return r;
            });
        sim::bad("a transfer on another of the Pluto's endpoints");
        return sim::ERR;
    }
    int ctrl(const uint8_t *s, double *t, bool again) override
    {
        if (s[0] != 0x41 || s[4] != 5 || s[5] || s[6] || s[7]) sim::bad("a request that is not for the IIO interface");
        return run(t, again, [&] { return f.ctrl(s[1], (uint16_t)(s[2] | s[3] << 8), 0); });
    }
};

/* A mesh detect: asked, it says hello every second and hands on the frames the test gives it, console lines
 * between them. */
struct NodePlug : sim::Dev {
    ul_node_t st;
    std::deque<uint8_t> q;
    std::string line;
    std::vector<std::vector<uint8_t>> give;         /* frames to hand on, one every gapMs */
    size_t given = 0;
    double next = 0, hello = 0;
    int gapMs = 40;
    uint32_t asks = 0;
    NodePlug()
    {
        dd = deviceDesc(0x303A, 0x1001);
        cd = nodeDesc();
        memset(&st, 0, sizeof st);
    }
    void on() override
    {
        memset(&st, 0, sizeof st);
        q.clear();
        line.clear();
    }
    void work()
    {
        static const uint8_t id[3] = { 0xA1, 0xB2, 0xC3 };
        uint8_t p[LINK_PKT_MAX];
        if (!st.on) return;
        if (sim::now >= hello) {
            hello = sim::now + UL_HELLO_MS * 1000.0;
            const int n = ul_hello(p, id, (uint32_t)given, "test node");
            q.insert(q.end(), p, p + n);
            static const char t[] = "[mesh] a console line\r\n";
            q.insert(q.end(), t, t + sizeof t - 1);
        }
        if (given < give.size() && sim::now >= next) {
            next = sim::now + gapMs * 1000.0;
            const std::vector<uint8_t> &f = give[given++];
            const int n = ul_frame(p, f.data(), (int)f.size(), -50, 4);
            q.insert(q.end(), p, p + n);
        }
    }
    int bulk(uint8_t ep, uint8_t *b, int n, double *t, bool) override
    {
        *t = sim::now + 100;
        if (ep == 0x01) {
            line.append((const char *)b, (size_t)n);
            size_t k;
            while ((k = line.find('\n')) != std::string::npos) {
                if (line.substr(0, k) == UL_ASK_LINE) {
                    ul_node_ask(&st, (uint32_t)(sim::now / 1000));
                    asks++;
                } else {
                    sim::bad("a line the node does not know: " + line.substr(0, k));
                }
                line.erase(0, k + 1);
            }
            return n;
        }
        if (ep != 0x81) {
            sim::bad("a transfer on another of the node's endpoints");
            return sim::ERR;
        }
        work();
        if (q.empty()) return sim::PEND;
        int k = 0;
        for (; k < n && !q.empty(); ++k) {
            b[k] = q.front();
            q.pop_front();
        }
        return k;
    }
    int ctrl(const uint8_t *, double *, bool) override
    {
        sim::bad("a request to a node: DTR and RTS are not to be touched");
        return sim::ERR;
    }
};

struct DeadPlug : sim::Dev {                        /* nothing is ever asked of it */
    DeadPlug(int vid, int pid, const V &c)
    {
        dd = deviceDesc(vid, pid);
        cd = c;
    }
    int bulk(uint8_t, uint8_t *, int, double *, bool) override
    {
        sim::bad("a transfer to something that is neither a node nor a Pluto");
        return sim::ERR;
    }
    int ctrl(const uint8_t *, double *, bool) override
    {
        sim::bad("a request to something that is neither a node nor a Pluto");
        return sim::ERR;
    }
};
