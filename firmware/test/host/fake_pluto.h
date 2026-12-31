/* fake_pluto.h - a made-up PlutoSDR for the host tests: its USB as the packets go (a transfer ends at a short
 * packet or when it is full, nothing follows an answer of whole packets), iiod behind it, and an AD936x with
 * some carriers on the air. Written from iiod v0.25's grammar, operations and USB daemon (parser.y, lexer.l,
 * ops.c, usbd.c) and the AD9361 driver's attributes, as pluto_core.h was; what a real one would choke on is
 * kept in misuse, so a test sees it. No hardware proved any of it yet: where the real Nano answers otherwise,
 * this is what changes first.
 */
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../../lib/recon_shell/src/pluto_core.h"

struct FakeCarrier {
    double hz;
    double lsb;                 /* at the converter with 0 dB of gain */
};

struct FakePluto {
    typedef std::vector<uint8_t> Bytes;

    /* ---- the cable and the daemon */
    int mps = 64;
    bool plugged = true;
    double upAt = 0;            /* the daemon answers from this time on (us) */
    bool dead = false;          /* its USB side ended: a request it had to refuse */
    int ops = 0;                /* transfers so far */
    int unplugAt = -1;          /* pulled as this one begins */
    double us = 0;              /* the clock */
    int quietAt = -1;           /* it hangs at this command, until its pipe is opened again */
    bool hung = false;
    int junkAt = -1;            /* this command's answer is garbage */
    bool dribble = false;       /* samples in 2-byte writes (another program has other channels open) */
    bool lumps = false;         /* a whole answer in one write, as a buffered daemon might */
    int blockMax = 0;           /* samples a block holds at most: a READBUF then comes in several */
    int shortAt = -1;           /* this READBUF brings half, then says so */
    int refuseRead = 0;         /* READBUFs refused with -110 from now on */
    double openUs = 300;        /* what opening a pipe takes: its old thread has to end first */
    std::set<std::string> lacks;          /* attributes this firmware has not */
    std::map<std::string, int> refuses;   /* attributes whose WRITE answers this */
    std::vector<std::string> misuse, log;
    int cmds = 0, reads = 0;

    bool pipe = false;
    std::deque<Bytes> inq;      /* the daemon's writes, each its own transfer */
    Bytes part;                 /* an OUT transfer that has not ended */
    bool wantData = false;
    size_t wantLen = 0;
    std::string wantKey;        /* "" the channel or device was not there */
    int wantErr = 0;

    /* ---- the radio */
    bool has_phy = true, has_cap = true;
    std::string version = "0.25.v0.25 ";
    double lo = 2400000000.0, loMin = 70e6, loMax = 6e9;
    double fs = 30720000, bw = 18000000, bwCap = 56000000;
    double fsMax = 61440000;
    bool fir = false;
    bool manual = false;
    double gain = 30;
    bool tx = true;             /* its transmitter's oscillator runs: a former program left it on */
    double txAtt = -10;
    std::string calib = "auto";
    int txCal = 0;              /* transmitter calibrations run (each switches it on for a moment) */
    double decim = 1;           /* the capture core's divide by 8, left on */
    int kbufs = 4;
    std::vector<FakeCarrier> air;
    double dc = 25, noise = 1.2;
    uint32_t rng = 12345;

    bool buf = false;
    int bufN = 0;
    struct Block {
        double lo, fs, t;
        Bytes b;
    };
    std::deque<Block> held;     /* the kernel's blocks, caught and waiting: all of them are queued at OPEN */
    bool out1 = false;          /* one of them is in the daemon's hands, queued again by the next READBUF */

    void bad(const std::string &w) { misuse.push_back(w); }

    /* ---------------------------------------------------------------- the air */
    double rnd()
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng / 4294967296.0;
    }
    double gauss() { return sqrt(-2.0 * ::log(rnd() + 1e-12)) * cos(6.283185307 * rnd()); }

    Block capture()
    {
        Block k;
        k.lo = lo;
        k.fs = fs / decim;
        k.t = us;
        const double g = pow(10.0, (manual ? gain : 30) / 20.0);
        std::vector<double> ph;
        for (size_t c = 0; c < air.size(); ++c) ph.push_back(6.283185307 * rnd());
        for (int n = 0; n < bufN; ++n) {
            double i = dc + noise * gauss(), q = -dc / 2 + noise * gauss();
            for (size_t c = 0; c < air.size(); ++c) {
                const double f = air[c].hz - lo;
                if (fabs(f) >= k.fs / 2) continue;
                const double a = 6.283185307 * f * n / k.fs + ph[c];
                i += air[c].lsb * g * cos(a);
                q += air[c].lsb * g * sin(a);
            }
            const double v[2] = { i, q };
            for (int s = 0; s < 2; ++s) {
                const int x = (int)lround(v[s] > 2047 ? 2047 : v[s] < -2048 ? -2048 : v[s]);
                k.b.push_back((uint8_t)(x & 255));
                k.b.push_back((uint8_t)((x >> 8) & 255));
            }
        }
        us += bufN * 1e6 / k.fs;
        return k;
    }

    /* ---------------------------------------------------------------- its attributes */
    double gMax() const { return lo <= 1.3e9 ? 73 : lo <= 4e9 ? 71 : 62; }
    double gMin() const { return lo <= 1.3e9 ? -1 : lo <= 4e9 ? -3 : -10; }
    static std::string num(double v)
    {
        char t[40];
        snprintf(t, sizeof t, "%.0f", v);
        return t;
    }

    /* an attribute's value, or an errno in *err */
    std::string get(const std::string &k, int *err)
    {
        *err = 0;
        if (lacks.count(k)) {
            *err = -2;
            return "";
        }
        char t[96];
        if (k == "ad9361-phy O altvoltage0 frequency") return num(lo);
        if (k == "ad9361-phy O altvoltage0 frequency_available") return "[" + num(loMin) + " 1 " + num(loMax) + "]";
        if (k == "ad9361-phy O altvoltage1 powerdown") return tx ? "0" : "1";
        if (k == "ad9361-phy I voltage0 sampling_frequency") return num(fs);
        if (k == "ad9361-phy I voltage0 sampling_frequency_available") return "[" + num(fir ? 520833 : 2083333) + " 1 " + num(fsMax) + "]";
        if (k == "ad9361-phy I voltage0 rf_bandwidth") return num(bw);
        if (k == "ad9361-phy I voltage0 rf_bandwidth_available") return "[200000 1 56000000]";
        if (k == "ad9361-phy I voltage0 gain_control_mode") return manual ? "manual" : "slow_attack";
        if (k == "ad9361-phy I voltage0 hardwaregain") {
            snprintf(t, sizeof t, "%.6f dB", manual ? gain : 30.0);
            return t;
        }
        if (k == "ad9361-phy I voltage0 hardwaregain_available") {
            snprintf(t, sizeof t, "[%.0f 1 %.0f]", gMin(), gMax());
            return t;
        }
        if (k == "ad9361-phy O voltage0 hardwaregain") {
            snprintf(t, sizeof t, "%.6f dB", txAtt);
            return t;
        }
        if (k == "ad9361-phy calib_mode") return calib;
        if (k == "cf-ad9361-lpc I voltage0 sampling_frequency") return num(fs / decim);
        *err = -2;
        return "";
    }

    /* what a bandwidth or rate change does to the transmitter */
    void calibrate()
    {
        us += 2000;
        if (calib != "manual_tx_quad") txCal++;
    }

    int set(const std::string &k, const std::string &v)
    {
        if (lacks.count(k)) return -2;
        if (refuses.count(k)) return refuses[k];
        char *e;
        const double x = strtod(v.c_str(), &e);
        const bool isnum = e != v.c_str() && !*e;
        if (k == "ad9361-phy O altvoltage0 frequency") {
            if (!isnum || x < loMin || x > loMax) return -22;
            lo = x;
            us += 900;
            if (manual && gain > gMax()) gain = gMax();
        } else if (k == "ad9361-phy O altvoltage1 powerdown") {
            if (!isnum) return -22;
            tx = x == 0;
        } else if (k == "ad9361-phy O voltage0 hardwaregain") {
            if (!isnum || x > 0 || x < -89.75) return -22;
            txAtt = x;
        } else if (k == "ad9361-phy calib_mode") {
            if (v != "auto" && v != "manual" && v != "manual_tx_quad") return -22;
            calib = v;
        } else if (k == "ad9361-phy I voltage0 sampling_frequency") {
            if (!isnum || x > fsMax || x < (fir ? 520833 : 2083333)) return -22;
            if (fir && x > 15360000) return -22;             /* the FIR left on bounds it */
            fs = x;
            calibrate();
        } else if (k == "ad9361-phy I voltage0 rf_bandwidth") {
            if (!isnum || x < 200000 || x > 56000000) return -22;
            bw = x > bwCap ? bwCap : x;                       /* an AD9363: no word, 20 MHz */
            calibrate();
        } else if (k == "ad9361-phy in_out_voltage_filter_fir_en" || k == "ad9361-phy I voltage0 filter_fir_en" ||
                   k == "ad9361-phy O voltage0 filter_fir_en") {
            if (!isnum) return -22;
            if (fir && x == 0 && fs < 2083333) return -22;    /* too slow without it */
            fir = x != 0;
        } else if (k == "ad9361-phy I voltage0 gain_control_mode") {
            if (v != "manual" && v != "slow_attack" && v != "fast_attack" && v != "hybrid") return -22;
            manual = v == "manual";
        } else if (k == "ad9361-phy I voltage0 hardwaregain") {
            if (!isnum || x < gMin() || x > gMax()) return -22;
            if (!manual) return -22;
            gain = x;
        } else if (k == "cf-ad9361-lpc I voltage0 sampling_frequency") {
            if (!isnum) return -22;
            decim = fabs(x - fs / 8) < 1 ? 8 : 1;
        } else {
            return -2;
        }
        return (int)v.size();
    }

    /* ---------------------------------------------------------------- the daemon */
    void say(const std::string &s)
    {
        if (lumps && !inq.empty()) inq.back().insert(inq.back().end(), s.begin(), s.end());
        else inq.push_back(Bytes(s.begin(), s.end()));
    }
    void sayInt(long v) { say(std::to_string(v) + "\n"); }
    void sayErr() { sayInt(-22); }                             /* a syntax error */

    bool dev(const std::string &d) const { return (has_phy && d == "ad9361-phy") || (has_cap && d == "cf-ad9361-lpc"); }
    bool chan(const std::string &d, const std::string &io, const std::string &c) const
    {
        if (d == "ad9361-phy") return (io == "O" && (c == "altvoltage0" || c == "altvoltage1" || c == "voltage0")) || (io == "I" && c == "voltage0");
        return d == "cf-ad9361-lpc" && io == "I" && (c == "voltage0" || c == "voltage1");
    }

    void samples(const Bytes &b, size_t from, size_t n)
    {
        if (!dribble) {
            say(std::string(b.begin() + (long)from, b.begin() + (long)(from + n)));
            return;
        }
        for (size_t i = 0; i < n; i += 2) inq.push_back(Bytes(b.begin() + (long)(from + i), b.begin() + (long)(from + i + 2)));
    }

    void command(const std::string &l)
    {
        const int at = cmds++;
        log.push_back(l);
        us += 60;
        if (at == quietAt) {
            hung = true;
            return;
        }
        if (at == junkAt) {
            static const char *const k[] = { "%$#\n", "99999999999\n", "\n", "-22x\n", "12 34\n", "ad9361" };
            say(k[(unsigned)(rnd() * 6) % 6]);
            return;
        }
        std::vector<std::string> w(1);
        for (char c : l) {
            if (c == ' ' || c == '\t') {
                if (!w.back().empty()) w.push_back("");
            } else {
                w.back() += c;
            }
        }
        if (w.back().empty()) w.pop_back();
        if (w.empty()) return;                                 /* an empty line: nothing at all */
        if (w[0] == "VERSION" && w.size() == 1) {
            say(version + "\n");
            return;
        }
        if (w[0] == "TIMEOUT" && w.size() == 2) {
            sayInt(0);
            return;
        }
        if ((w[0] == "READ" || w[0] == "WRITE") && w.size() >= 3) {
            const bool wr = w[0] == "WRITE";
            size_t i = 2;
            std::string io, ch;
            if (w[i] == "INPUT" || w[i] == "OUTPUT") {
                io = w[i] == "INPUT" ? "I" : "O";
                if (w.size() < 5) {
                    sayErr();
                    return;
                }
                ch = w[3];
                i = 4;
            }
            if (w.size() != i + (wr ? 2 : 1)) {
                sayErr();
                return;
            }
            const std::string key = w[1] + (io.empty() ? "" : " " + io + " " + ch) + " " + w[i];
            const bool there = dev(w[1]), chOk = io.empty() || (there && chan(w[1], io, ch));
            if (!wr) {
                if (!there || !chOk) {
                    sayInt(there ? -6 : -19);
                    return;
                }
                int err;
                const std::string v = get(key, &err);
                if (err) {
                    sayInt(err);
                    return;
                }
                const std::string z = v + std::string("\n") + std::string(1, '\0');   /* the kernel's newline, the string's end */
                sayInt((long)z.size());
                say(z + "\n");
                return;
            }
            if (io.empty() && !there) {                        /* no such device: the value is never read */
                sayInt(-19);
                bad("a WRITE to a device that is not there: its value would be read as a command");
                return;
            }
            wantData = true;
            wantLen = (size_t)atol(w[i + 1].c_str());
            wantKey = key;
            wantErr = there ? (chOk ? 0 : -6) : -19;
            return;
        }
        if (w[0] == "SET" && w.size() == 4 && w[2] == "BUFFERS_COUNT") {
            if (!dev(w[1])) sayInt(-19);
            else {
                if (!buf) kbufs = atoi(w[3].c_str());
                sayInt(0);
            }
            return;
        }
        if (w[0] == "OPEN" && w.size() == 4) {
            if (!dev(w[1])) sayInt(-19);
            else if (w[3].size() != 8) sayInt(-22);
            else if (buf) sayInt(-16);
            else {
                buf = true;
                bufN = atoi(w[2].c_str());
                if (blockMax && bufN > blockMax) bufN = blockMax;
                if (w[3] != "00000003") bad("a channel mask other than I and Q of the first receiver");
                for (int b = 0; b < kbufs; ++b) held.push_back(capture());
                out1 = false;
                sayInt(0);
            }
            return;
        }
        if (w[0] == "CLOSE" && w.size() == 2) {
            sayInt(!dev(w[1]) ? -19 : buf ? 0 : -6);
            if (dev(w[1])) {
                buf = false;
                held.clear();
            }
            return;
        }
        if (w[0] == "READBUF" && w.size() == 3) {
            const int rd = reads++;
            if (!dev(w[1])) {
                sayInt(-19);
                return;
            }
            if (!buf) {
                sayInt(-9);
                return;
            }
            if (refuseRead > 0) {
                refuseRead--;
                us += 1e6;
                sayInt(-110);
                return;
            }
            long nb = atol(w[2].c_str());
            if (nb < 4) {
                sayInt(0);
                return;
            }
            bool first = true;
            while (nb >= 4) {
                /* the block handed out last is queued again and caught anew, then the oldest comes back: with one
                 * kernel buffer always a fresh one, but for the first after OPEN; with more, up to that many old */
                if (out1) held.push_back(capture());
                const Block blk = held.front();
                held.pop_front();
                out1 = true;
                long n = (long)blk.b.size() < nb ? (long)blk.b.size() : nb;
                if (rd == shortAt) n = n / 2 / 4 * 4;
                sayInt(n);
                if (first) say("00000003\n");
                first = false;
                samples(blk.b, 0, (size_t)n);
                nb -= n;
                if (rd == shortAt) {
                    sayInt(0);
                    return;
                }
            }
            return;
        }
        sayErr();
    }

    /* one OUT transfer ended: what the daemon's read gives it */
    void took()
    {
        Bytes d;
        d.swap(part);
        if (wantData) {
            wantData = false;
            if (d.size() != wantLen) {
                bad("a WRITE's value of another length than it said");
                sayInt(-22);
                return;
            }
            const std::string v(d.begin(), d.end());
            const int r = wantErr ? wantErr : set(wantKey, v);
            us += 150;
            log.push_back("= " + v);
            sayInt(r);
            return;
        }
        std::string l(d.begin(), d.end());
        const size_t nl = l.find('\n');
        if (nl == std::string::npos || nl + 1 != l.size()) {
            bad("an OUT transfer that is not one line");
            sayErr();
            return;
        }
        l.erase(nl);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!inq.empty()) bad("a command before the last answer was read");
        command(l);
    }

    /* ---------------------------------------------------------------- the transfers */
    bool step()
    {
        if (ops++ == unplugAt) plugged = false;
        us += 50;
        return plugged;
    }
    bool listening() const { return pipe && !dead && !hung && us >= upAt; }

    int out(const uint8_t *p, int n, uint32_t ms)
    {
        if (!step()) return PLT_GONE;
        if (!listening()) {
            us += ms * 1000.0;
            return PLT_TIMEOUT;
        }
        part.insert(part.end(), p, p + n);
        if (n % mps == 0) {
            bad("an OUT transfer of whole packets: the daemon waits for its end");
            return n;
        }
        took();
        return n;
    }

    int in(uint8_t *p, int n, uint32_t ms)
    {
        if (n <= 0 || n % mps) bad("an IN transfer that is not whole packets");
        if (!step()) return PLT_GONE;
        if (!pipe || dead) {
            us += ms * 1000.0;
            return PLT_TIMEOUT;
        }
        int got = 0;
        while (got < n) {
            if (inq.empty()) {                                 /* never an empty packet after whole ones */
                if (got) bad("an IN transfer larger than what comes: it never ends");
                us += ms * 1000.0;
                return PLT_TIMEOUT;
            }
            Bytes &f = inq.front();
            const int k = (int)f.size() < mps ? (int)f.size() : mps;
            if (k > n - got) {
                bad("a packet larger than the transfer's room");
                return PLT_XFER;
            }
            memcpy(p + got, f.data(), (size_t)k);
            got += k;
            us += k * 0.9;
            f.erase(f.begin(), f.begin() + k);
            if (f.empty()) inq.pop_front();
            if (k < mps) break;
        }
        return got;
    }

    int ctrl(uint8_t req, uint16_t value, uint32_t ms)
    {
        if (!step()) return PLT_GONE;
        if (dead || us < upAt) {
            us += ms * 1000.0;
            return PLT_TIMEOUT;
        }
        if (req == PLT_REQ_RESET || (req == PLT_REQ_CLOSE && value == 0)) {
            pipe = false;
        } else if (req == PLT_REQ_OPEN && value < 3) {
            if (value) bad("a pipe other than the first");
            pipe = value == 0;
            hung = wantData = false;
            part.clear();
            inq.clear();
            buf = false;                                       /* the pipe's old thread closed what it had open */
            held.clear();
            us += openUs - 300;
        } else {
            dead = true;
            bad("a request the daemon refuses: its USB side ends");
            return PLT_XFER;
        }
        us += 300;
        return 0;
    }

    /* the Pluto unplugged and plugged in again: it starts anew, as it does when its power goes with the cable */
    void replug(double startUs = 0)
    {
        plugged = true;
        unplugAt = -1;
        dead = hung = pipe = wantData = buf = false;
        held.clear();
        kbufs = 4;
        part.clear();
        inq.clear();
        tx = true;
        calib = "auto";
        manual = false;
        fs = 30720000;
        bw = 18000000;
        lo = 2400000000.0;
        upAt = us + startUs;
    }

    static int o_(void *c, const uint8_t *p, int n, uint32_t ms) { return ((FakePluto *)c)->out(p, n, ms); }
    static int i_(void *c, uint8_t *p, int n, uint32_t ms) { return ((FakePluto *)c)->in(p, n, ms); }
    static int c_(void *c, uint8_t r, uint16_t v, uint32_t ms) { return ((FakePluto *)c)->ctrl(r, v, ms); }
    plt_io_t io(int in_max = 4096)
    {
        plt_io_t t;
        t.ctx = this;
        t.out = o_;
        t.in = i_;
        t.ctrl = c_;
        t.mps = mps;
        t.in_max = in_max;
        return t;
    }
};
