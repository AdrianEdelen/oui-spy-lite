#pragma once
/**
 * link_proto.h - C5VRX UART video link, protocol version 2.
 *
 * Shared by the receiver (main/uart_link.c), the display board
 * (tembed/src/main.cpp) and the host tests (test/host/). Header-only, C and
 * C++, nothing beyond the C library.
 *
 * Packets, both directions:
 *
 *     A5 5A | type | a | b | len | payload[len] | crc16 lo | crc16 hi
 *
 * CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over type .. payload. The
 * parser hunts for the magic, waits for the whole packet and checks the CRC;
 * after a bad packet it searches again from the byte after the rejected
 * magic, so a packet hidden inside a corrupted one is still found.
 *
 * Receiver -> display (a = frame counter):
 *   0x11 ROW, b = row 0..167. payload[0] is the row codec:
 *        0 RAW: 224 bytes of 8-bit luma (0 blanking .. 255 nominal white)
 *        1 NL:  near-lossless DPCM, every pixel within +/- delta of the
 *               grabbed value; see link_row_encode()
 *   0x10 INFO, b = 0, LINK_INFO_LEN bytes (layout: LINK_INFO_*). Sent after
 *        the rows of a frame, so it closes the frame; sent alone while there
 *        is no picture (no signal, scanning). Longer payloads are accepted,
 *        the extra bytes ignored.
 *   0x12 LINE (OUI SPY RECON BLUE extension), a = LINK_LINE_*, b = 0: one
 *        text line, no newline, for the display's USB serial. Sent by C5
 *        images other than C5VRX (sky-spy-c5); C5VRX sends only BAT (between
 *        frames), and displays without it ignore it. The scanner image
 *        (sky-spy-c5, the C5 co-scan) also sends binary kinds: FRAME, STAT
 *        (see below).
 * Display -> receiver:
 *   0x20 CMD, a = command (LINK_CMD_*), b = argument, no payload.
 *   0x22 SCAN (C5 co-scan, the scanner image only; C5VRX ignores it),
 *        a = LINK_SCAN_*, see below.
 *   0x24 FX (the NeoPixels' look, both images), a = LINK_FX_*, see below.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define LINK_VERSION       2u
#define LINK_W             224
#define LINK_H             168

#define LINK_MAGIC0        0xA5u
#define LINK_MAGIC1        0x5Au
#define LINK_T_INFO        0x10u
#define LINK_T_ROW         0x11u
#define LINK_T_CMD         0x20u
#define LINK_T_LINE        0x12u                    /* text line (OUI SPY RECON BLUE) */
/* S3 -> phone (OUI SPY RECON): ROTOR MIC live, while the phone asks `mic live <s> <span> bin`
 * (mic.cpp), a = LINK_MIC_*, b = the row's number, low byte. Every row, about 16 a second:
 *   ROW   payload: 1 (version), span Hz u16, the row's floor (a code), level dBFS i8, the rotor
 *         mark's frequency x 10 u16 (0: none), its harmonics found u16 (bit h-1), flags (1: the
 *         input clips), then the row's codes (2 a dB from -140 dBFS) across 0 .. span
 *   WAVE  payload: 1 (version), then the waveform's columns, each its lowest and highest
 *         sample as i8 (127 the full height), triggered and scaled as the Recon's screen */
#define LINK_T_MIC         0x30u
#define LINK_MIC_ROW       1u
#define LINK_MIC_WAVE      2u
/* S3 -> phone / Mac app (OUI SPY RECON and OUI SPY): TALK's voice (talk.cpp, talk_core.h), while the
 * app asks `talk app <s> [mic]`, a = LINK_VOICE_*, b = the frame's number, low byte. Payload: the
 * talker's node id (3 bytes; this device's own for MINE), then the talk body (talk_core.h: version
 * and codec, the over, the frame's number u16, flags, then for IMA ADPCM the decoder's state and
 * 400 samples of 8 kHz audio, two a byte, the first in the low nibble). The app plays them; its own
 * microphone goes back as `talk up <base64 body>` lines (talk.cpp). */
#define LINK_T_VOICE       0x31u
#define LINK_VOICE_HEARD   1u                       /* heard over the mesh: the floor's talker */
#define LINK_VOICE_MINE    2u                       /* this device's own microphone (never on the air) */
#define LINK_LINE_DRONE    1u                       /* a Sky Spy drone JSON object */
#define LINK_LINE_FRAME    2u                       /* a captured frame, binary: link_frame_hdr_t + bytes */
#define LINK_LINE_HIT      3u                       /* a filter match, JSON */
#define LINK_LINE_DEV      4u                       /* a device heard (survey, wardrive), JSON */
#define LINK_LINE_GPS      5u                       /* a GPS fix, JSON */
#define LINK_LINE_STAT     6u                       /* the scanner's state, JSON, every 2 s */
#define LINK_LINE_WDFRAME  7u                       /* wardrive: a beacon / probe response, binary as FRAME */
#define LINK_LINE_BAT      8u                       /* the battery, JSON, every 2 s: {"mv","min","max","usb"} (below) */
#define LINK_LINE_BLE      9u                       /* BLE advertising reports, binary: link_ble_rec_t + data, back to back */
#define LINK_LINE_SENSOR  10u                       /* a Grove sensor unit, JSON: what is plugged in, or a reading (grove.cpp) */
#define LINK_LINE_SIGGEN  11u                       /* SIGGEN, the test signal generator: what it sends, JSON (below) */
#define LINK_LINE_PROBE   12u                       /* a Wi-Fi probe request, binary: link_probe_t + the name asked for (below) */
#define LINK_LINE_DRONEX  13u                       /* just before a DRONE line: its drone's Location and System messages, binary: link_dronex_t (below) */
#define LINK_LINE_GROVE_TEXT 14u                    /* a serial unit on the Grove port (a Meshtastic node's TEXTMSG): one line it sent, raw UTF-8, no line end (grove_uart.cpp) */
#define LINK_LINE_THERMAL 15u                       /* a Grove thermal camera's picture, binary: link_thermal_t + pixel rows (below) */
#define LINK_LINE_NETSEEN 16u                       /* FREEDRIVER: an open network heard, JSON (LINK_SCAN_NET below) */
#define LINK_LINE_NETRES  17u                       /* FREEDRIVER: a check's result, JSON */
#define LINK_LINE_NETST   18u                       /* FREEDRIVER: the check's state, JSON */

/* ---- C5 co-scan (OUI SPY RECON). The C5 runs either C5VRX (FPV) or the
 * scanner image; the display picks the role. The C5 sniffs Wi-Fi 2.4 + 5 GHz
 * and 802.15.4, and BLE too when the display asks (LINK_SF_BLE): then every
 * BLE scan the display's modes and wardriver run is done here, and the S3's
 * own 2.4 GHz radio is left to the phone's link and the mesh.
 *
 * Display -> C5: 0x22 SCAN, a = op:
 *   ROLE        b = LINK_ROLE_*, payload link_scan_role_t (shorter: defaults)
 *   LIST_BEGIN  b = list id (LINK_LIST_*): the list that follows replaces it
 *   LIST_REC    records: type (LINK_LF_*), n, n bytes; several per packet
 *   LIST_END    payload: count u16, crc32 u32 of every record's bytes
 * The C5 reports its role and list crc in STAT; the display sends ROLE and
 * the list again whenever they differ (a C5 restart, a lost packet).
 *
 * C5 -> display: LINE packets (a = LINK_LINE_*):
 *   FRAME  link_frame_hdr_t, then bytes off .. off + n of the frame. Frames
 *          longer than one packet come in pieces, same id, in order.
 *          802.15.4 frames are the PSDU without the FCS.
 *   HIT    {"mac","rssi","ch","band":"2g|5g|154","fi":<record index>,
 *           "kind":"beacon|probe|mgmt|data|154","ssid"?,"eui"?}
 *   DEV    {"t":"wifi|154","mac","rssi","ch","band","ssid"?,"kind","eui"?}
 *   STAT   {"role","lcrc","fr","zb","hit","drop","ch","up",...}; "sg":1 and
 *          "net":1 say this image has SIGGEN and FREEDRIVER (absent: it is
 *          from before them)
 *   WDFRAME (wardrive) a beacon or probe response, framed as FRAME
 *   GPS    {"fix":0|1,"lat","lon","sats","hdop","spd","crs"} once a second, or
 *          {"gps":0} when the receiver sends nothing
 *   BLE    advertising reports exactly as the C5's controller gave them
 *          (link_ble_rec_t then len data bytes, several per packet), only
 *          while the role asks for BLE. STAT then carries "bon":1 ("bon":0
 *          from an image that can but does not scan BLE; absent: cannot).
 *   PROBE  a Wi-Fi probe request, while the role asks for them (LINK_SF_PROBES),
 *          whatever the role: link_probe_t, then the bytes of the network name it
 *          asked for (none: a wildcard probe, any network), one a packet. A device's
 *          ask for one network comes at most once every 2 s (a burst repeats it on
 *          every channel); the display's gate (probe_gate.h) decides what goes on
 *          to the phone. With each STAT, and at once on a ROLE that asks, a PROBE
 *          of LINK_PROBE_ON alone (one byte) says this image sends them: the
 *          display then takes probe requests from PROBE alone, none from DEV.
 *
 * SIGGEN, the scanner as a test signal generator (siggen_core.h says what it
 * sends): display -> C5 SCAN a = SIGGEN, b = 1 with a link_siggen_t, sent
 * again every second while it is wanted; b = 0 stop. The scanner restarts into
 * its test mode (no scanning: Espressif's RF test library has the radio) and
 * reports "role":5 in STAT and a SIGGEN line every second and on each change:
 *   SIGGEN {"tx":0|1,"seq","kind","ch","mhz","att","rate","duty","wave","lo","hi","pat","err","off","pw","rt"}
 * (lo .. hi: the MHz a carrier's waveform covers, both the frequency for a steady or pulsed one;
 * rt: the longest retune measured, microseconds).
 * It stops and restarts as the scanner on b = 0, on any ROLE, or when nothing
 * has come for 3 s (5 s after its start).
 */
#define LINK_T_SCAN          0x22u
#define LINK_SCAN_ROLE       1u
#define LINK_SCAN_LIST_BEGIN 2u
#define LINK_SCAN_LIST_REC   3u
#define LINK_SCAN_LIST_END   4u
#define LINK_SCAN_SIGGEN     5u
#define LINK_SCAN_NET        6u   /* FREEDRIVER: payload link_net_ask_t (below) */

#define LINK_ROLE_IDLE       0u   /* radio off */
#define LINK_ROLE_RID        1u   /* drone Remote ID (Sky Spy) */
#define LINK_ROLE_DETECT     2u   /* match the filter list, HIT lines */
#define LINK_ROLE_PCAP       3u   /* every frame, FRAME packets */
#define LINK_ROLE_SURVEY     4u   /* every device, DEV lines */
#define LINK_ROLE_SIGGEN     5u   /* the test signal generator (STAT only: asked for with LINK_SCAN_SIGGEN) */

/* What SIGGEN sends (siggen_core.h): the display's whole wish, every time. */
typedef struct __attribute__((packed)) {
    uint8_t  kind;        /* SG_CW, SG_WIFI, SG_BLE, SG_BTCW */
    uint8_t  ch;          /* Wi-Fi channel number, or Bluetooth LE RF channel 0-39 (2402 + 2 ch MHz) */
    uint8_t  att;         /* dB under the kind's most power: 0 .. sg_att_max(kind), its least */
    uint8_t  rate;        /* SG_WIFI: index in k_sg_wifi_rate; SG_BLE: 0 1M, 1 2M, 2 Coded S8, 3 Coded S2 */
    uint8_t  duty;        /* SG_WIFI: the gap between frames, SG_GAP_* (0 1 ms, 1 none, 2 10 ms, 3 100 ms);
                           * SG_CW pulse: the on fraction, index in k_sg_pduty_pct */
    uint8_t  seq;         /* the display's count of wishes: the SIGGEN line says which one it sends */
    /* added later: a shorter wish has these 0, the carrier steady on its place */
    uint16_t mhz;         /* SG_CW / SG_WIFI: any whole MHz the SDR receives instead of a channel (ch 0);
                           * 0: the channel */
    uint8_t  wave;        /* SG_CW: SG_WAVE_* (steady, pulse, square, sine, sawtooth, triangle, hop) */
    uint8_t  width;       /* SG_CW square .. hop: index in k_sg_width_mhz, the band round the frequency */
    uint8_t  period;      /* SG_CW but steady: index in k_sg_period_ms, one cycle (hop: each frequency) */
    uint8_t  pat;         /* SG_BLE: SG_PAT_*, the payload */
} link_siggen_t;

#define LINK_BAND_2G         0x01u
#define LINK_BAND_5G         0x02u
#define LINK_BAND_154        0x04u
#define LINK_BAND_ALL        0x07u

#define LINK_FT_MGMT         0x01u
#define LINK_FT_CTRL         0x02u
#define LINK_FT_DATA         0x04u

typedef struct __attribute__((packed)) {
    uint8_t  bands;       /* LINK_BAND_* */
    uint8_t  ft;          /* LINK_FT_* (PCAP) */
    uint16_t snap;        /* PCAP: bytes kept of a data/ctrl frame (management frames whole) */
    uint8_t  lock;        /* 2.4 GHz channel to stay on (PCAP locked), 0 = hop */
    uint16_t hop2g;       /* 2.4 GHz channels to visit, bit 0 = channel 1 */
    uint16_t dwell;       /* ms per Wi-Fi channel (802.15.4 channels get half) */
    uint8_t  flags;       /* LINK_SF_* (added later: a shorter ROLE payload means 0) */
} link_scan_role_t;

#define LINK_SF_WARDRIVE     0x01u /* also wardrive, whatever the role: the whole band plan,
                                    * every access point's beacon (WDFRAME, once per BSSID per
                                    * 2 s) and every 802.15.4 device (DEV) */
#define LINK_SF_BLE          0x02u /* also scan BLE, whatever the role: BLE packets */
#define LINK_SF_BLE_PASSIVE  0x04u /* ...without scan requests (the display's scan is passive) */
#define LINK_SF_PROBES       0x08u /* also every probe request heard, whatever the role: PROBE
                                    * packets (a scanner before them ignores the bit) */

/* One probe request (LINE PROBE), then the network name's bytes (0-32). A shorter payload is
 * LINK_PROBE_ON alone: the image sends them (above). */
typedef struct __attribute__((packed)) {
    uint8_t  sa[6];       /* who asks: the frame's transmitter address, as on air */
    int8_t   rssi;
    uint8_t  ch;          /* the Wi-Fi channel it was heard on, 1-14 / 36-177 */
} link_probe_t;
#define LINK_PROBE_ON        1u

/* One piece of a Grove thermal camera's frame (LINE THERMAL, grove.cpp; thermal_img.h packs and
 * puts them back together): w x h pixels, one byte each, 0 at lo and 255 at hi, in pieces of whole
 * rows that each fit a packet. A frame's pieces share seq and come in row order, the last flagged.
 * The frame's readings ride in every piece. Temperatures are hundredths of a degree C. */
typedef struct __attribute__((packed)) {
    uint8_t  addr;        /* the camera's I2C address */
    uint8_t  chip;        /* LINK_THERMAL_* */
    uint8_t  seq;         /* the frame's number, wrapping */
    uint8_t  w, h;        /* the picture: 32 x 24 (MLX90640), 8 x 8 (AMG8833) */
    uint8_t  y0, rows;    /* this piece: rows y0 .. y0 + rows - 1 */
    uint8_t  flags;       /* LINK_THERMAL_LAST */
    int16_t  lo, hi;      /* the coldest and the hottest pixel: byte 0 and byte 255 */
    int16_t  ctr;         /* the centre's temperature (its four middle pixels) */
    int16_t  amb;         /* the surroundings, as the camera estimates them; INT16_MIN: none */
} link_thermal_t;
#define LINK_THERMAL_LAST     0x01u
#define LINK_THERMAL_MLX90640 1u   /* M5Stack Unit Thermal, Seeed's Grove MLX90640: 32 x 24, I2C 0x33 */
#define LINK_THERMAL_THERMAL2 2u   /* M5Stack Unit Thermal2 (an MLX90640 behind its own MCU): 32 x 24, I2C 0x32 */
#define LINK_THERMAL_AMG8833  3u   /* Panasonic Grid-EYE (Seeed's Grove AMG8833): 8 x 8, I2C 0x68 / 0x69 */

/* One BLE advertising report (LINE BLE), then len data bytes. */
typedef struct __attribute__((packed)) {
    uint8_t  addr[6];     /* least significant byte first (NimBLE's ble_addr_t.val) */
    uint8_t  addr_type;   /* 0 public, 1 random */
    uint8_t  evt;         /* HCI report type: 0 ADV_IND, 1 DIRECT_IND, 2 SCAN_IND, 3 NONCONN_IND, 4 SCAN_RSP */
    int8_t   rssi;
    uint8_t  len;         /* 0..31 */
} link_ble_rec_t;

/* ---- TALK on the C5 (the scanner image, OUI SPY RECON): the walkie-talkie's radio. The S3 keeps
 * the microphone, the screen and the fleet key: it seals each voice frame as a mesh frame (mesh.cpp,
 * AES-256-GCM) and hands the C5 the sealed bytes to send; the C5 never sees the key or the voice.
 * Both ways, type LINK_T_TALK, a = LINK_TALK_*:
 *   ON     S3 -> C5, b = the 2.4 GHz channel (1-13), payload link_talk_on_t. The C5 stops its scan
 *          (no hop, no sniffing, its BLE scans paused), parks on the channel and starts ESP-NOW at
 *          the Long Range rate (250 kbps, as the mesh). Sent again every second while TALK wants
 *          it: with none for 3 s the C5 goes back to its scan.
 *   OFF    S3 -> C5: back to the scan now.
 *   TX     S3 -> C5, b = the frame's number (low byte), payload: a sealed frame (64..250 bytes),
 *          sent at once as an ESP-NOW broadcast.
 *   RX     C5 -> S3, b = the channel, payload: rssi (i8, dBm), then the frame as heard (only with
 *          LINK_TALK_F_RX: on the mesh's own channel the S3's radio hears the voice itself).
 *   STATE  C5 -> S3, every 500 ms while on, and at once on a change: link_talk_state_t. */
#define LINK_T_TALK          0x23u
#define LINK_TALK_ON         1u
#define LINK_TALK_OFF        2u
#define LINK_TALK_TX         3u
#define LINK_TALK_RX         4u
#define LINK_TALK_STATE      5u
#define LINK_TALK_F_RX       0x01u  /* ON: pass every frame heard on the channel to the S3 */

typedef struct __attribute__((packed)) {
    uint8_t  flags;       /* LINK_TALK_F_* */
} link_talk_on_t;

typedef struct __attribute__((packed)) {
    uint8_t  on;          /* parked on the channel with ESP-NOW up */
    uint8_t  ch;
    uint8_t  lr;          /* the Long Range rate was taken (1), refused (0) */
    uint8_t  err;         /* the last failure: 0 none, 1 ESP-NOW init, 2 peer, 3 channel */
    uint32_t tx;          /* frames sent (send callback ok) */
    uint32_t txfail;      /* refused by the driver or the send callback said no */
    uint32_t rx;          /* frames heard */
    uint32_t rxdrop;      /* heard but not passed on (the queue to the link full) */
    uint16_t air_us;      /* esp_now_send to its send callback, mean of the last second */
    uint16_t air_max_us;  /* and the longest */
    /* added: esp_err_t of each step in (0 ok; a shorter STATE from an older C5 leaves them 0) */
    int16_t  e_proto;     /* Long Range into 2.4 GHz's protocols */
    int16_t  e_chan;      /* esp_wifi_set_channel, the last */
    int16_t  e_rate;      /* esp_now_set_peer_rate_config (then the older rate call, if that refused) */
    int16_t  e_send;      /* the last esp_now_send */
    int16_t  e_band;      /* esp_wifi_set_band_mode: 2.4 GHz only while TALK has the radio */
    int16_t  e_start;     /* esp_wifi_start, when Wi-Fi said it was not started (-1: not needed) */
    int16_t  e_init;      /* esp_now_init */
    int16_t  e_peer;      /* esp_now_add_peer (the broadcast peer) */
    int16_t  e_mode;      /* esp_wifi_set_mode(STA), when the scan had none (-1: not needed) */
    uint8_t  mode0;       /* the Wi-Fi mode TALK found (0 none, 1 STA, 2 AP, 3 both) */
    uint8_t  band;        /* the band mode read back (1 2.4 GHz only, 3 both) */
    uint8_t  proto;       /* 2.4 GHz's protocols read back (1 b, 2 g, 4 n, 8 LR, 0x40 ax) */
    uint8_t  pad;
} link_talk_state_t;

/* ---- FREEDRIVER on the C5 (the scanner image; netcheck.cpp, netcheck_core.h): the open networks it
 * hears (no Privacy bit, no RSN or WPA element), what their beacons say of the internet (802.11u
 * Interworking, element 107: the Internet bit, ASRA = a portal or terms page before access) and, only
 * while the display asks, whether each really reaches the internet. S3 -> C5: SCAN, a = NET, payload
 * link_net_ask_t, sent every second while the display wants it (the FREEDRIVER screen or the app's page
 * is open, or its check is on, or a person pressed one network's CHECK NOW), and once with no flags when
 * the check is switched off; with none for 3.5 s, or none asked, the C5 stops listening and checking (a
 * check under way gives the radio back at its next step). The C5 checks only in the SURVEY, DETECT and RID
 * roles (RID, Sky Spy: not while it follows a drone), never while TALK, SIGGEN or an
 * update has the radio (TALK takes it back from a check at once). A scanner that has this says "net":1
 * in every STAT; one from before it knows no NET, says nothing, and is asked nothing.
 *
 * A check: the strongest open, named network heard lately, at least min_rssi loud, whose last
 * check is older than retry_min (a join or DHCP that failed: 5 minutes at most), one at a time, the
 * scan on between checks for 4 s and for as long as the last one took, if longer; with LINK_NET_F_SIDE
 * (the checks run beside a wardrive, or beside anything else with FREEDRIVER itself not open here or in the
 * app) for 8 s and three times as long as the last one took: at most a quarter of the time goes into them.
 * One that cost a moment alone (its network no longer heard) is followed after 2 s. Those whose beacon
 * does not vouch for the internet (its Internet bit 0: the standard's "unspecified", not "no") come
 * after the rest, then those that name a portal, and other access points of a name checked in the last
 * ten minutes last. LINK_NET_F_ONE (a person pressed that network's CHECK NOW): one[] alone, before all
 * of those, whatever its signal and its last check, a check of another under way cut short for it.
 *
 * A wardrive or a Detector goes on through a check. The hop stands still, on the network's channel, but
 * the sniffer goes on there for beacons, probes and the other management frames, and so does the BLE scan,
 * its window smaller while joined; BLE alone stops, under two seconds at a time, for the listen and the join
 * themselves. The hop goes on where it was after. (Until 2026-12-12 all of it stopped for the whole check,
 * 4 to 14 s in which a wardrive on the road heard nothing.)
 * A check begins with a listen: the network's own beacon, on its channel, within half a second or so, or it
 * is out of reach and nothing is sent. It then has the time that speed leaves it (nc_limits): standing or on
 * foot three tries to join, 9 s for an address and 16 s for the pages; moving, some 60 m of the way, 3.5 to
 * 9 s in all, one try to join; speed not said or not known, 6 s beside a wardrive, else as standing. Over
 * that, it ends as "nojoin" with "why" "drove past it" (speed not known: "no answer in time"): nothing
 * was learned of the network, what was known of it stands, and it is tried again after a minute (two, four,
 * then five, while that goes on).
 * The station joins
 * with a fresh random address (locally administered, its maker's part random too, made for this join only:
 * no join without it) and a random name of an ordinary kind as its DHCP host name, new for each join
 * (netcheck_core.h nc_join_name); takes a lease; asks the lease's DNS server for example.com and
 * fetches http://example.com/ with nothing but Host and Connection: close. Its page: INTERNET. A redirect
 * or another page in its place: PORTAL (the host the redirect or the page sends to). If that told nothing,
 * connectivitycheck.gstatic.com/generate_204 the same way (204, or 200 with no body, is its answer), and
 * since some portals let that host through, captive.apple.com/hotspot-detect.html has to agree. DNS or
 * HTTP silent: NO UPLINK (a public name answered with a local address counts as a portal). Then a DHCP
 * release, the station leaves, its address goes back.
 * Nothing is submitted to a portal, nothing of a page is kept. RFC 8910's DHCP option 114 cannot be
 * read here: the C5's lwIP asks for a fixed list of options and has no hook for others.
 *
 * C5 -> S3, LINE packets, JSON (SSIDs as hex, BSSIDs as 12 hex digits):
 *   NETSEEN  an open network, once per BSSID per 10 s while asked:
 *            {"b":"<bssid>","s":"<ssid hex>","ch":<channel>,"r":<dBm>,"iw":<the element's options octet, -1 none>}
 *   NETRES   a check's result: NETSEEN's fields and "res":"inet|portal|nouplink|nojoin|nodhcp",
 *            "h":"<portal host>" (portal), "ms":<how long it took>, "why":"<what went wrong>",
 *            "dh":1 (the network's DNS answered a public name with a local address), "t":<tries to join>
 *   NETST    every 2 s while asked, and on each change: {"st":"off|listen|idle|join|dhcp|dns|http|busy|mac|fault",
 *            "b","s" (the network being checked),"n":<checks done>,"open":<open networks heard>,
 *            "q":<due for a check now>,"e":"<the last failure of the C5's own>","t":<join: which try>}
 *            listen: asked to list only; idle: nothing due; busy: the role or the radio is not free;
 *            mac: a fresh address was refused; fault: another step of the C5's own failed ("e" says
 *            which): no checks for a minute after either */
#define LINK_NET_F_LIST      0x01u  /* send NETSEEN lines */
#define LINK_NET_F_CHECK     0x02u  /* run the checks */
#define LINK_NET_F_FORGET    0x04u  /* forget every check (all due again) */
#define LINK_NET_F_FORGET1   0x08u  /* forget the check of forget[] (due again) */
#define LINK_NET_F_ONE       0x10u  /* check one[] now, and, without F_CHECK, nothing else */
#define LINK_NET_F_SIDE      0x20u  /* the checks run beside something else: the scan three quarters of the time
                                     * at least (a C5 from before it: half) */
#define LINK_NET_SPEED_NONE  0xffu  /* speed: not known */
typedef struct __attribute__((packed)) {
    uint8_t  flags;       /* LINK_NET_F_* */
    int8_t   min_rssi;    /* check only networks at least this loud (dBm) */
    uint16_t retry_min;   /* check a network again only this many minutes after its last check */
    uint8_t  forget[6];   /* LINK_NET_F_FORGET1: the BSSID */
    uint8_t  one[6];      /* LINK_NET_F_ONE: the BSSID (an ask without it: a display from before it) */
    uint8_t  speed;       /* how fast this Recon moves, m/s rounded up, from the GPS fix in use; LINK_NET_SPEED_NONE
                           * not known (an ask without it, from a display before it, is read as that; a C5
                           * from before it takes the bytes it knows) */
} link_net_ask_t;

#define LINK_LIST_FILTERS    1u

#define LINK_LF_OUI          0u   /* 3 bytes: Wi-Fi transmitter / BSSID, 802.15.4 EUI-64 top bytes */
#define LINK_LF_MAC          1u   /* 6 bytes */
#define LINK_LF_SSID         2u   /* SSID substring, case-insensitive (beacons and probes) */

#define LINK_PHY_WIFI        0u
#define LINK_PHY_154         1u

typedef struct __attribute__((packed)) {
    uint8_t  phy;         /* LINK_PHY_* */
    uint8_t  ch;          /* Wi-Fi 1-14 / 36-177, or 802.15.4 11-26 */
    int8_t   rssi;
    uint8_t  rate;        /* Wi-Fi rate as the C5 reports it, 0 for 802.15.4 */
    uint16_t id;          /* frame number (mod 65536) */
    uint16_t cap;         /* bytes of the frame sent in all */
    uint16_t orig;        /* the frame's length on air */
    uint16_t off;         /* where this piece starts */
} link_frame_hdr_t;

/* DRONEX: what a DRONE line has no room for (its JSON is near the link's 255 bytes with a 20-character
 * ID). The C5 sends it just before the DRONE line of the same report: the drone's own Location and
 * System messages as Remote ID encodes them (ASTM F3411, 25 bytes each), so the display has the fix's
 * time, speed, direction, height, positions to 1e-7 degrees and the System message's time. The DRONE
 * line stays as it was (USB readers use it); a display that knows no DRONEX ignores it. */
#define LINK_DRONEX_VER    1u
#define LINK_DRONEX_LOC    0x01u                    /* loc is an encoded Location message */
#define LINK_DRONEX_SYS    0x02u                    /* sys is an encoded System message */
typedef struct __attribute__((packed)) {
    uint8_t ver;          /* LINK_DRONEX_VER */
    uint8_t mac[6];       /* the DRONE line's "mac", in the order it prints */
    uint8_t has;          /* LINK_DRONEX_* */
    uint8_t loc[25];
    uint8_t sys[25];
} link_dronex_t;

#define LINK_HEADER        6                        /* magic, type, a, b, len */
#define LINK_OVERHEAD      8                        /* header + crc16 */
#define LINK_PAYLOAD_MAX   255
#define LINK_PKT_MAX       (LINK_OVERHEAD + LINK_PAYLOAD_MAX)

/* Row codecs (ROW payload[0]). */
#define LINK_CODEC_RAW     0u
#define LINK_CODEC_NL      1u
#define LINK_ROW_MAX       (1 + LINK_W)             /* longest row payload */
#define LINK_NL_ESC        12                       /* unary cut-off of the Rice code */
#define LINK_NL_DELTA_MAX  15

/* INFO payload. */
#define LINK_INFO_LEN      20
#define LINK_INFO_VERSION  0    /* LINK_VERSION */
#define LINK_INFO_ROWS     1    /* rows captured in this frame (0: no picture) */
#define LINK_INFO_FLAGS    2    /* LINK_F_* */
#define LINK_INFO_MHZ      3    /* 2 bytes, little endian */
#define LINK_INFO_GAIN     5    /* RF gain index */
#define LINK_INFO_ERROR    6    /* LINK_E_* */
#define LINK_INFO_FIELDS   7    /* fields used */
#define LINK_INFO_GRAB_MS  8    /* 2 bytes */
#define LINK_INFO_LINE_NS  10   /* 2 bytes: line period in ns - 60000 */
#define LINK_INFO_CHANNEL  12   /* band * 8 + channel - 1, bands R A B E F L; 0xff unknown */
#define LINK_INFO_LOCKS    13   /* +1 each time a scan locks onto video */
#define LINK_INFO_POWER    14   /* mean I^2 + Q^2 of the samples (4-bit units) */
#define LINK_INFO_CLIP     15   /* % of samples at full scale */
#define LINK_INFO_DELTA    16   /* NL delta of this frame's rows, 0xff raw */
#define LINK_INFO_JITTER   17   /* rms sync-edge error, 4 ns units */
#define LINK_INFO_LATE     18   /* rows lost to CPU lateness, saturating */
#define LINK_INFO_NOSYNC   19   /* rows without a sync edge, saturating */

#define LINK_F_PAL         0x01u
#define LINK_F_VIDEO       0x02u
#define LINK_F_MODE_SHIFT  2    /* 2 bits: LINK_MODE_* */
#define LINK_F_SCANNING    0x10u
#define LINK_F_SMOOTHING   0x20u
#define LINK_F_SURVEY      0x40u   /* the scan is a full sweep (LINK_CMD_SURVEY), not stop-on-first */
#define LINK_F_HOP         0x80u   /* the scan is a hop (LINK_CMD_HOP): rows are raw, unsynced pictures */

#define LINK_E_NONE        0u
#define LINK_E_NO_HSYNC    1u
#define LINK_E_NO_VSYNC    2u   /* no vertical interval found */
#define LINK_E_LOST        3u   /* lost horizontal sync */
#define LINK_E_TIMEOUT     4u
#define LINK_E_OTHER       5u
#define LINK_E_LOST_VSYNC  6u
#define LINK_E_OFF_CARRIER 7u   /* sweep: sync found, but the carrier belongs to a neighbouring channel */

/* Picture modes: how the receiver trades quality against frame rate. */
#define LINK_MODE_AUTO     0u   /* NL, delta chosen per frame to fit the link at full frame rate */
#define LINK_MODE_FINE     1u   /* NL, delta 1 (visually lossless), lower frame rate */
#define LINK_MODE_RAW      2u   /* 8-bit rows, about 10 fps at 4 Mbaud */
#define LINK_MODE_COUNT    3u

/* Commands (CMD a). */
#define LINK_CMD_SCAN_START   1u
#define LINK_CMD_SCAN_STOP    2u
#define LINK_CMD_CHANNEL_STEP 3u   /* b: int8 steps, skipping untunable channels */
#define LINK_CMD_MODE         4u   /* b: LINK_MODE_* */
#define LINK_CMD_SMOOTHING    5u   /* b: 0 off, 1 on */
#define LINK_CMD_CHANNEL_SET  6u   /* b: channel index */
#define LINK_CMD_HOP          8u   /* hop channel by channel, a raw picture of each, stop on the first with video */
#define LINK_CMD_SURVEY       7u   /* sweep every channel (an INFO per channel) until a pass finds video, then tune the strongest */
#define LINK_CMD_HUNT         9u   /* b: 1 the receiver goes back to scanning after 5 s without a picture (default), 0 it stays */
#define LINK_CMD_AGC          10u  /* b: 1 calm gain control (smoothed input level, default), 0 fast (per frame) */
#define LINK_CMD_IDLE         11u  /* b: 1 no video: stop grabbing, send no ROW / INFO (the display has the C5 scanning or FPV closed), 0 video again (default) */
#define LINK_CMD_LED          12u  /* b: the status NeoPixels' brightness, 0 off, 1 low, 2 medium (default), 3 high; kept in the C5's NVS */
/* payload r, g, b (b 0): the NeoPixels show this colour now, already at the display's LED level
 * (a boot clip's colours from displays before 12-08; boot_art.cpp now sends its boot look as an FX
 * SCENE, feedback_boot); 0, 0, 0 gives them back, and so do 2 s without one.
 * The scanner image (sky-spy-c5) and C5VRX from the FX looks on; older C5VRX images ignore it. */
#define LINK_CMD_RGB          13u
/* payload the text (at most GU_SEND_MAX, grove_uart_core.h), b an id the display picks: the scanner
 * sends it to the serial unit on the Grove port as it is (no line end; a Meshtastic node in TEXTMSG
 * mode puts it on the mesh as a text message), at least GU_GAP_MS after the one before, and answers
 * with a SENSOR line {"s":"uart","sent":<bytes>,"id":b} once it has gone, or {"s":"uart","err":..,"id":b}
 * (a MIDI unit takes no text). C5VRX ignores it. */
#define LINK_CMD_GROVE_TX     14u
/* payload a short text command for the Grove port's units (sky-spy-c5 grove.cpp grove_ctl), b 0:
 *   "tare"        the weight unit: what is on it now reads 0; answered {"s":"scales","tare":1|0}
 *                 (or "err":"no weight unit")
 *   "baud <rate>" the serial unit talks at this rate (a UnitV2: 115200), one of grove_uart_core.h's;
 *                 answered {"s":"uart","baud":<rate now, 0 with no serial unit>}
 *   "thermal <rate> <noise>"  M5Stack's Thermal2: its refresh (0x0B, 0 = a subpage every 2 s .. 6 = 32 a
 *                 second; never faster than the bus carries) and noise filter (0x0C, 0-15), set on the
 *                 unit from its next step; not answered (the display sends it again every few seconds
 *                 while the frames come; thermal_stat says what is set)
 *   "relay [@ch] <0-15>"      the 4Relay unit's relays (bit 0 relay 1), each light with its relay
 *   "dac [@ch] <mV> [<mV2>]"  the DAC unit (0-3300) or DAC2 (0-10000, both outputs; 0-10 V written first)
 *   "servo [@ch] <1-8> <deg>" an 8Servos pin made a servo (mode 3) and set, 0-180
 *   "roller [@ch] off|spd <rpm>|pos <deg>"  the Roller485 in I2C: off; speed mode at rpm (-2100..2100);
 *                 position mode to deg (-36000..36000); on
 *       [@ch]: the unit on that PaHub channel; without it the port's own, else the first behind a hub.
 *       Done: not answered, the unit read again at once (its reading says it). Refused or not taken:
 *       {"s":"grove","err":<why>} ("no 4relay unit", "mv 0-3300", "bad channel", "not taken" ...)
 *   "show <l1>|<l2>|<l3>"     the small screens' text (OLED, Mini OLED, LCD), each line as large as fits;
 *                 not answered (the display sends it again every 5 s; each screen's line has its "txt")
 *   "clock <text>"            the Digi-Clock's text, up to 9 characters; not answered
 *   "mode auto|laser-rx|laser-tx|synth|midi"   the port's mode: M5Stack's Laser RX / TX, which cannot be
 *                             found by themselves, and its Unit Synth / Unit MIDI told of instead of found;
 *                             the S3 sends it every 5 s; not answered (the port's line says it)
 *   "laser on|off|blink <ms>|link on|off"   the Laser TX: steady, blinking (50-10000 ms), or its pin lent
 *                             to a serial link at 9600 (GROVE_TX then sends over the beam)
 *   "synth on <note> [<vel>]|off <note>|note <note> [<vel>] [<ms>]|drum <note> [<vel>]"   the Unit Synth's
 *                             or the Unit MIDI's synthesizer played: a key (0-127, 60 = C4) struck (vel 1-127,
 *                             100; it ends by itself after 10 s), let go, struck for ms (20-10000, 400), a drum
 *   "synth prog <1-128>|vol <0-100>|reverb <0-8>|thru on|off|stop"   ... its instrument (General MIDI's), its
 *                             volume in %, its reverb (0 none), whether the MIDI unit passes on what is played
 *                             in, every sound stopped. Done: not answered (its "synth" reading says what is set)
 * anything else is answered {"s":"grove","err":"unknown"}. C5VRX and older scanner images ignore it. */
#define LINK_CMD_GROVE_CTL    15u
/* payload r, g, b (b 0): FLASHLIGHT (app_flashlight.cpp, torch_core.h). The back NeoPixel (LED2) shows
 * this colour as it is, at full scale: LINK_CMD_LED's level does not scale it, but level 0 (the
 * display's LED switch off) darkens it with every other light. It holds over every look and one-shot
 * while the front plays its look as before. The
 * display sends it again every second while the light is on; LINK_TORCH_HOLD_MS without one, or
 * 0, 0, 0, gives the back to its look. The scanner and C5VRX take it; older images and ESP-SDR ignore
 * it. */
#define LINK_CMD_TORCH        16u
#define LINK_TORCH_HOLD_MS    3000u

/* ---- The NeoPixels' look (fx_core.h: LED1 on the front, LED2 on the back), display -> C5, the
 * scanner and C5VRX alike. The C5 animates them itself from a few bytes:
 *   0x24 FX, b = 0, a = LINK_FX_SCENE: payload fx_scene_pack() (FX_SCENE_LEN): each side's
 *        pattern, colours, period and phase for the screen in front; sent on every change and
 *        again every few seconds (a C5 that restarted has it back at once).
 *        a = LINK_FX_EVENT: payload fx_event_pack() (FX_EVENT_LEN): a one-shot over it (a tap, a
 *        page, a mode opening, a detection).
 * Brightness stays LINK_CMD_LED's. ESP-SDR speaks its own protocol: the Recon's build (FX in its
 * CAPS) takes the same payloads and the level as its FX lines (sdr_link.cpp), the upstream build
 * has no lights. A C5 darkens the LEDs before it switches images (they hold their last colour
 * otherwise). An image
 * that predates FX ignores it: the scanner then flashes for hits, C5VRX shows its status.
 *
 * BAT (C5 -> display, LINK_LINE_BAT), every 2 s from the scanner and C5VRX: {"mv","min","max",
 * "usb"}: the mean of 16 readings of the battery pad and their extremes, mV, and "usb" 1 while a
 * USB host talks to the C5's own USB-C (its start-of-frame packets), 0 when none; as the host
 * comes or goes, a line at once (within 0.2 s) with "chg":1 too. C5VRX adds "src":"vrx" (it runs,
 * streaming or not: the display counts it as C5VRX's sign of life). The display works out the
 * rest (batt_core.h). The Recon's ESP-SDR sends the same JSON (no "chg": its every 2 s only) with
 * "src":"sdr" as a BAT line of its own protocol once it has had an FX line (sdr_link.cpp); the
 * upstream build none: the display holds the last. */
#define LINK_T_FX             0x24u
#define LINK_FX_SCENE         1u
#define LINK_FX_EVENT         2u

/* ------------------------------------------------------------------ CRC */

static const uint16_t k_link_crc16[256] = {
    0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50a5, 0x60c6, 0x70e7,
    0x8108, 0x9129, 0xa14a, 0xb16b, 0xc18c, 0xd1ad, 0xe1ce, 0xf1ef,
    0x1231, 0x0210, 0x3273, 0x2252, 0x52b5, 0x4294, 0x72f7, 0x62d6,
    0x9339, 0x8318, 0xb37b, 0xa35a, 0xd3bd, 0xc39c, 0xf3ff, 0xe3de,
    0x2462, 0x3443, 0x0420, 0x1401, 0x64e6, 0x74c7, 0x44a4, 0x5485,
    0xa56a, 0xb54b, 0x8528, 0x9509, 0xe5ee, 0xf5cf, 0xc5ac, 0xd58d,
    0x3653, 0x2672, 0x1611, 0x0630, 0x76d7, 0x66f6, 0x5695, 0x46b4,
    0xb75b, 0xa77a, 0x9719, 0x8738, 0xf7df, 0xe7fe, 0xd79d, 0xc7bc,
    0x48c4, 0x58e5, 0x6886, 0x78a7, 0x0840, 0x1861, 0x2802, 0x3823,
    0xc9cc, 0xd9ed, 0xe98e, 0xf9af, 0x8948, 0x9969, 0xa90a, 0xb92b,
    0x5af5, 0x4ad4, 0x7ab7, 0x6a96, 0x1a71, 0x0a50, 0x3a33, 0x2a12,
    0xdbfd, 0xcbdc, 0xfbbf, 0xeb9e, 0x9b79, 0x8b58, 0xbb3b, 0xab1a,
    0x6ca6, 0x7c87, 0x4ce4, 0x5cc5, 0x2c22, 0x3c03, 0x0c60, 0x1c41,
    0xedae, 0xfd8f, 0xcdec, 0xddcd, 0xad2a, 0xbd0b, 0x8d68, 0x9d49,
    0x7e97, 0x6eb6, 0x5ed5, 0x4ef4, 0x3e13, 0x2e32, 0x1e51, 0x0e70,
    0xff9f, 0xefbe, 0xdfdd, 0xcffc, 0xbf1b, 0xaf3a, 0x9f59, 0x8f78,
    0x9188, 0x81a9, 0xb1ca, 0xa1eb, 0xd10c, 0xc12d, 0xf14e, 0xe16f,
    0x1080, 0x00a1, 0x30c2, 0x20e3, 0x5004, 0x4025, 0x7046, 0x6067,
    0x83b9, 0x9398, 0xa3fb, 0xb3da, 0xc33d, 0xd31c, 0xe37f, 0xf35e,
    0x02b1, 0x1290, 0x22f3, 0x32d2, 0x4235, 0x5214, 0x6277, 0x7256,
    0xb5ea, 0xa5cb, 0x95a8, 0x8589, 0xf56e, 0xe54f, 0xd52c, 0xc50d,
    0x34e2, 0x24c3, 0x14a0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
    0xa7db, 0xb7fa, 0x8799, 0x97b8, 0xe75f, 0xf77e, 0xc71d, 0xd73c,
    0x26d3, 0x36f2, 0x0691, 0x16b0, 0x6657, 0x7676, 0x4615, 0x5634,
    0xd94c, 0xc96d, 0xf90e, 0xe92f, 0x99c8, 0x89e9, 0xb98a, 0xa9ab,
    0x5844, 0x4865, 0x7806, 0x6827, 0x18c0, 0x08e1, 0x3882, 0x28a3,
    0xcb7d, 0xdb5c, 0xeb3f, 0xfb1e, 0x8bf9, 0x9bd8, 0xabbb, 0xbb9a,
    0x4a75, 0x5a54, 0x6a37, 0x7a16, 0x0af1, 0x1ad0, 0x2ab3, 0x3a92,
    0xfd2e, 0xed0f, 0xdd6c, 0xcd4d, 0xbdaa, 0xad8b, 0x9de8, 0x8dc9,
    0x7c26, 0x6c07, 0x5c64, 0x4c45, 0x3ca2, 0x2c83, 0x1ce0, 0x0cc1,
    0xef1f, 0xff3e, 0xcf5d, 0xdf7c, 0xaf9b, 0xbfba, 0x8fd9, 0x9ff8,
    0x6e17, 0x7e36, 0x4e55, 0x5e74, 0x2e93, 0x3eb2, 0x0ed1, 0x1ef0,
};

static inline uint16_t link_crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFFu;
    while (n-- > 0) c = (uint16_t)((c << 8) ^ k_link_crc16[(uint8_t)((c >> 8) ^ *p++)]);
    return c;
}

/* ------------------------------------------------------------------ packets */

/* Complete a packet whose payload is already at pkt + LINK_HEADER. Returns
 * the packet size. */
static inline int link_packet_seal(uint8_t *pkt, uint8_t type, uint8_t a, uint8_t b, int len)
{
    pkt[0] = LINK_MAGIC0;
    pkt[1] = LINK_MAGIC1;
    pkt[2] = type;
    pkt[3] = a;
    pkt[4] = b;
    pkt[5] = (uint8_t)len;
    uint16_t c = link_crc16(pkt + 2, 4 + len);
    pkt[LINK_HEADER + len] = (uint8_t)(c & 0xffu);
    pkt[LINK_HEADER + len + 1] = (uint8_t)(c >> 8);
    return LINK_OVERHEAD + len;
}

/* Build a packet in out (at least len + LINK_OVERHEAD bytes). */
static inline int link_packet(uint8_t *out, uint8_t type, uint8_t a, uint8_t b, const uint8_t *payload, int len)
{
    if (len > 0) memmove(out + LINK_HEADER, payload, (size_t)len);
    return link_packet_seal(out, type, a, b, len);
}

typedef void (*link_packet_cb_t)(void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *payload, int len);

typedef struct {
    uint8_t  q[2 * LINK_PKT_MAX];   /* unparsed bytes */
    int      n;
    uint32_t packets;               /* good packets */
    uint32_t crc_errors;            /* complete candidates with a bad CRC */
    uint32_t skipped;               /* bytes skipped while hunting for a magic */
} link_parser_t;

static inline void link_parser_init(link_parser_t *p)
{
    memset(p, 0, sizeof(*p));
}

/* Feed received bytes; cb runs for every packet with a good CRC. */
static inline void link_parser_feed(link_parser_t *p, const uint8_t *data, int n, link_packet_cb_t cb, void *ctx)
{
    while (n > 0) {
        int take = (int)sizeof(p->q) - p->n;
        if (take > n) take = n;
        memcpy(p->q + p->n, data, (size_t)take);
        p->n += take;
        data += take;
        n -= take;

        int s = 0;
        for (;;) {
            while (s < p->n && !(p->q[s] == LINK_MAGIC0 && (s + 1 == p->n || p->q[s + 1] == LINK_MAGIC1))) {
                s++;
                p->skipped++;
            }
            if (s + LINK_HEADER > p->n) break;                      /* header incomplete */
            int len = p->q[s + 5];
            int size = LINK_OVERHEAD + len;
            if (s + size > p->n) break;                             /* packet incomplete */
            const uint8_t *k = p->q + s;
            uint16_t c = link_crc16(k + 2, 4 + len);
            if ((uint8_t)(c & 0xffu) == k[LINK_HEADER + len] && (uint8_t)(c >> 8) == k[LINK_HEADER + len + 1]) {
                p->packets++;
                if (cb) cb(ctx, k[2], k[3], k[4], k + LINK_HEADER, len);
                s += size;
            } else {
                p->crc_errors++;
                s += 1;                                             /* look inside it for the next magic */
            }
        }
        if (s > 0) {
            memmove(p->q, p->q + s, (size_t)(p->n - s));
            p->n -= s;
        }
    }
}

/* ------------------------------------------------------------------ rows */

/* NL row codec. Pixel 0 is sent as is; every later pixel x is predicted by
 * the reconstructed pixel x - 1, the prediction error quantized with step
 * 2 delta + 1 (so the reconstruction is within +/- delta of the input;
 * delta 0 is lossless) and the quantized error qe mapped to u = 2 qe
 * (qe >= 0) or -2 qe - 1 and written as a Rice code with parameter k: the
 * quotient u >> k in unary (that many 0 bits, then a 1), then the k low bits
 * of u; a quotient of LINK_NL_ESC or more is written as LINK_NL_ESC 0 bits
 * and u in 9 bits. The encoder picks k from the rows before.
 *
 * Payload: [0] LINK_CODEC_NL, [1] delta | k << 4, [2] pixel 0, then the
 * codes, most significant bit first, zero-padded to a byte. A row the code
 * would make longer than RAW is sent RAW. */

typedef struct {
    int16_t  step;          /* reconstruction step qe (2 delta + 1) */
    uint16_t code;          /* u = 2 qe or -2 qe - 1 */
} link_nl_entry_t;

typedef struct {
    int      delta;         /* -1: RAW */
    int      k;             /* Rice parameter of the next row (from the rows before) */
    link_nl_entry_t t[511]; /* by prediction error e at [e + 255] */
    uint8_t  clamp[320];    /* reconstruction r at [r + 32], clamped to 0..255 */
} link_encoder_t;

static inline void link_encoder_set_delta(link_encoder_t *e, int delta)
{
    if (delta > LINK_NL_DELTA_MAX) delta = LINK_NL_DELTA_MAX;
    e->delta = delta;
    if (e->k < 0 || e->k > 7) e->k = 2;
    if (delta < 0) return;
    const int q = 2 * delta + 1;
    for (int d = -255; d <= 255; ++d) {
        int qe = d >= 0 ? (d + delta) / q : -((-d + delta) / q);
        e->t[d + 255].step = (int16_t)(qe * q);
        e->t[d + 255].code = (uint16_t)(qe >= 0 ? 2 * qe : -2 * qe - 1);
    }
    for (int r = -32; r < 288; ++r) e->clamp[r + 32] = (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
}

/* Rice parameter for n codes summing to sum: the smallest k with
 * n 2^k >= 0.6 sum (within 0.3 % of the best k on real frames; JPEG-LS uses
 * 1.0, 6 % worse here). */
static inline int link_rice_k(uint32_t n, uint32_t sum)
{
    int k = 0;
    while (k < 7 && ((5u * n) << k) < 3u * sum) k++;
    return k;
}

/* Encode one LINK_W-pixel row into out (LINK_ROW_MAX bytes); returns the
 * payload length. rec, if not NULL, receives what the display will show.
 * Runs inside the receiver's grab loop, so it is a single pass with table
 * lookups: the Rice parameter comes from the previous row (1.5 % larger
 * than the best one per row on real frames). */
static inline int link_row_encode(link_encoder_t *e, const uint8_t *px, uint8_t *out, uint8_t *rec)
{
    if (e->delta >= 0) {
        const int k = e->k;
        const uint32_t one = 1u << k, mask = one - 1u;
        out[0] = LINK_CODEC_NL;
        out[1] = (uint8_t)(e->delta | (k << 4));
        out[2] = px[0];
        uint8_t *p = out + 3;
        uint8_t *const limit = out + LINK_ROW_MAX - 4;     /* room for one more code (<= 21 bits) */
        uint32_t acc = 0u, sum = 0u;
        int n = 0, r = px[0], x = 1;
        if (rec) rec[0] = px[0];
        for (; x < LINK_W && p < limit; ++x) {
            const link_nl_entry_t t = e->t[px[x] - r + 255];
            r = e->clamp[r + t.step + 32];
            if (rec) rec[x] = (uint8_t)r;
            const uint32_t v = t.code;
            sum += v;
            const uint32_t h = v >> k;
            if (h < (uint32_t)LINK_NL_ESC) {
                const int bits = (int)h + 1 + k;
                acc = (acc << bits) | one | (v & mask);
                n += bits;
            } else {
                acc = (acc << (LINK_NL_ESC + 9)) | v;      /* LINK_NL_ESC zero bits, then u in 9 bits */
                n += LINK_NL_ESC + 9;
            }
            while (n >= 8) {
                n -= 8;
                *p++ = (uint8_t)(acc >> n);
            }
        }
        e->k = link_rice_k((uint32_t)(x - 1), sum);
        if (x == LINK_W) {
            if (n > 0) *p++ = (uint8_t)(acc << (8 - n));
            return (int)(p - out);
        }
    }
    out[0] = LINK_CODEC_RAW;
    memcpy(out + 1, px, LINK_W);
    if (rec) memcpy(rec, px, LINK_W);
    return 1 + LINK_W;
}

/* Decode a row payload into px (LINK_W pixels). False for a malformed row
 * (px may then be partly written). */
static inline bool link_row_decode(const uint8_t *in, int len, uint8_t *px)
{
    if (len < 1) return false;
    if (in[0] == LINK_CODEC_RAW) {
        if (len < 1 + LINK_W) return false;
        memcpy(px, in + 1, LINK_W);
        return true;
    }
    if (in[0] != LINK_CODEC_NL || len < 3) return false;
    const int delta = in[1] & 15, k = (in[1] >> 4) & 7, q = 2 * delta + 1;
    const uint8_t *p = in + 3, *end = in + len;
    uint32_t acc = 0u;          /* next bits, left aligned */
    int n = 0;                  /* valid bits in acc */
    int r = in[2];
    px[0] = (uint8_t)r;
    for (int x = 1; x < LINK_W; ++x) {
        while (n <= 24 && p < end) {
            acc |= (uint32_t)*p++ << (24 - n);
            n += 8;
        }
        int z = acc ? __builtin_clz(acc) : 32;
        unsigned v;
        if (z < LINK_NL_ESC) {
            int need = z + 1 + k;
            if (need > n) return false;                 /* out of data */
            v = ((unsigned)z << k) | (k ? (acc << (z + 1)) >> (32 - k) : 0u);
            acc = need < 32 ? acc << need : 0u;
            n -= need;
        } else {
            int need = LINK_NL_ESC + 9;
            if (need > n) return false;
            v = (acc << LINK_NL_ESC) >> (32 - 9);
            acc <<= need;
            n -= need;
        }
        int qe = (v & 1u) ? -(int)((v + 1u) >> 1) : (int)(v >> 1);
        r += qe * q;
        if (r < 0) r = 0;
        if (r > 255) r = 255;
        px[x] = (uint8_t)r;
    }
    return true;
}

/* ------------------------------------------------------------------ channels */

/* "R6" etc. for a channel index (band * 8 + channel - 1, bands R A B E F L). */
static inline void link_channel_name(uint8_t index, char name[3])
{
    static const char k_bands[] = "RABEFL";
    if (index >= 48u) {
        name[0] = '-';
        name[1] = '-';
    } else {
        name[0] = k_bands[index / 8u];
        name[1] = (char)('1' + index % 8u);
    }
    name[2] = '\0';
}
