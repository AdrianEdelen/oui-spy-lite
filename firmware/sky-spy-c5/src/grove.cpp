/**
 * grove.cpp - what is on the Recon's Grove port, found by itself. See grove.h.
 *
 * Looking: first whether a serial unit is there (grove_uart_probe: a UART's TX holds its line up
 * against the C5's weakest drive, an I2C unit's pull-ups cannot, and then against the C5's pull-down,
 * which a line with nothing on it cannot), before anything else touches the port, so a serial
 * unit's RX never hears I2C. With none, the port is opened as I2C (100 kHz) one wiring
 * at a time, M5Stack's first (SDA on yellow, GPIO8) then Seeed's (SDA on white, GPIO9), and every
 * address 0x08-0x77 is asked for an ACK. Each answer is told apart by what the chip says about
 * itself (an ID register, a serial number with its CRC, a reset value): an address alone is shared
 * by too many parts; one not told apart yet is asked again at every look. With nothing there the
 * port is looked at every 3 s; with I2C units, every 30 s (a unit added). After any failed read the
 * serial look comes first (a serial unit plugged in where an I2C unit was hears at most that one
 * read), then whether the chip still answers its address: if not (pulled out, another unit in its
 * place) the port is looked at at once. A unit that fails three reads in a row (reset by a dip in
 * its supply) is told apart and set up again. A chip left holding SDA low (a unit going in or out
 * mid-transfer) is clocked free before the bus is taken (bus_free).
 *
 * M5Stack's PaHub (a PCA9548A) on the port: each of its six channels is opened alone in turn and
 * looked behind, so every unit on it is found, named and read as its own, two of the same kind on
 * two channels included. A unit at the hub's own address behind it cannot be reached (M5Stack's
 * ENV III has its QMP6988 at 0x70, the hub's default: the hub wants moving to another address), nor
 * one at the address of a unit on the port itself. Each read opens that unit's channel.
 *
 * A serial unit (grove_uart.cpp; a Meshtastic node's TEXTMSG port above all): each line it sends
 * goes to the S3 as it comes (LINE GROVE_TEXT), the S3's messages go to it (CMD GROVE_TX). It is
 * gone when its TX drops for 1.5 s, or when the line is no longer driven (looked at every 2 s
 * while it is quiet: an I2C unit put in its place holds the line up with its pull-up), and the
 * port is looked at at once. M5Stack's UnitV2 camera is told by its
 * lines (unitv2_core.h): what its function finds goes to the S3 as a compact SENSOR reading, five
 * times a second at most, and never as text.
 *
 * MIDI (midi_core.h): M5Stack's Unit Synth only listens, so after the serial look and before any I2C
 * its wiring is asked for (grove_uart_synth), twice 0.3 s apart; its MIDI input is then driven open
 * drain, and low while nothing goes out means it was pulled out. Its Unit MIDI is a serial unit whose
 * rate is MIDI's, named by the first note it sends; until then nothing is sent to it (it could be a
 * Meshtastic node, which puts what it hears on the mesh). Either can also be told of (PORT MODE). Their
 * synthesizer never answers: the instrument, the volume and the reverb are kept here, sent when the
 * unit gets power, and said to the S3 as a reading, as is what is played in.
 *
 * Reading: every 2 s what changes slowly (SGP30 every second: its baseline wants that; SCD4x when
 * its 5 s measurement is ready), a few times a second what a hand moves (distance, the joystick,
 * an IR thermometer, motion, a weight), each value checked (a CRC or PEC where the chip sends one,
 * a plausible range always) before it is sent. A reading as before goes again only every 2 s.
 * The TVOC unit's SGP30 says 400 / 0, whatever the air, for 15 s after it is set up: those 15 s its
 * line says how long until a reading instead ("warmup", seconds left), and carries none.
 * Blocking: a read takes a few ms of I2C and at most 20 ms of conversion wait in loop(); the
 * slower ones (the sonic unit's 120 ms, the ADC's 9 ms, the SCD4x's restart) are started on one
 * pass and read on a later one. The BLE reports and the link ride it out in their rings.
 *
 * The thermal cameras stream instead, read by a task of their own (th_task), not by loop(). Unit
 * Thermal (an MLX90640): its calibration is read from its EEPROM once, its refresh set to 16
 * subpages a second (its own default is 2), and each subpage is read whole as it lands (832 words,
 * about 40 ms of the bus at 400 kHz, inside the 62 ms before the next one), worked out
 * (mlx90640_core.c) and sent to the S3 as a frame in LINE THERMAL pieces (thermal_img.h): 16
 * pictures a second, each with half its pixels new (the camera's chess pattern). Thermal2 (an
 * MLX90640 behind its own ESP32) hands over temperatures: set as M5Stack's own demo sets it (32
 * subpages a second, noise filter 8, auto refresh; written only where the unit differs, since it
 * keeps them in its flash), each subpage read as it comes and merged, a frame after each. Both
 * cameras' older half is filled in where the scene moved (thermal_chess_fill, as M5's demo does).
 * The frames go to the S3 ahead of everything else the C5 sends (grove_out). While a camera is on
 * the port the bus runs at 400 kHz, when everything else on it can; at 100 kHz the MLX90640 is set
 * to 4 a second, what that bus keeps up with. The task takes the bus's lock for each step and sleeps
 * between subpages; loop()'s own Grove work takes the lock only when it is free, so loop() waits on
 * no camera transfer. A camera streaming alone on the port is not looked past every 30 s (a look
 * stops the bus for a subpage or two); a failed read still sends the look in at once.
 */
#include "grove.h"
#include "../../lib/recon_shell/src/ms_time.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#endif

#include "grove_uart.h"
#include "grove_uart_core.h"
#include "link_proto.h"
#include "mlx90640_core.h"
#include "thermal_img.h"
#include "unitv2_core.h"
#include "pms_core.h"
#include "asr_core.h"
#include "midi_core.h"
#include "mono_core.h"
#include "icon_eye.h"
#include "tof/VL53L0X.h"                             /* Pololu's, MIT (tof/README.md) */
#include "tof/VL53L1X.h"
#include "../../lib/oui_mesh/src/grove_radar.h"   /* the radar kit's block, as the kit packs it */

#define PIN_Y      8          /* J2.1 yellow */
#define PIN_W      9          /* J2.2 white */
#define LOOK_MS    3000UL     /* nothing there: look again this often */
#define RELOOK_MS  30000UL    /* something there: look for more this often */
#define READ_MS    2000UL     /* what changes slowly */
#define FAST_MS    250UL      /* what a hand moves */
#define SAME_MS    2000UL     /* a reading as before goes again this often */
#define REPORT_MS  10000UL    /* what is there, again (the S3 may have restarted) */
#define MAX_DEV    16
#define ID_TRIES   4          /* a chip not told apart is asked again, LOOK_MS apart, until asked this often:
                               * one still starting when first asked (the NCIR's MLX90614 reads 0 for its
                               * first quarter second; Thermal2's ESP32 and the STM32 units take longer)
                               * is named a few seconds on */
#define HUB_CHS    6          /* M5Stack's PaHub brings out six of the PCA9548A's eight channels */
#define DIRECT     0xFF       /* Dev.ch: on the port itself, not behind a hub */
#define WARM_MS    15000L     /* the SGP30 says 400 / 0, whatever the air, this long after its IAQ init */
#define MLX_EMS    0.95f      /* emissivity: skin, most building materials, paint, wood */
#define MLX_TR     (-8.0f)    /* reflected temperature = the camera's own Ta - 8 (Melexis, open air) */
#define MLX_FAST   5          /* the MLX90640's refresh at 400 kHz (control register 0x800D bits 9:7): 16 subpages
                               * a second, 62 ms apart; a subpage is read in about 40 ms there. 6 (32 a second)
                               * would want the bus at about 1 MHz, which a Grove lead's pull-ups do not give */
#define MLX_SLOW   3          /* ... at 100 kHz (another unit on the bus is a 100 kHz part): 4 a second, its
                               * 150 ms read inside the 250 ms */
#define MLX_WORDS  64         /* words a transfer: Wire's 128-byte buffer whole */
#define TH_EARLY   5          /* a subpage due: its flag asked for from this many ms before */
#define TH_SLICE   256        /* pixel indexes worked out a step (a subpage's 384 pixels in three) */
#define TH_NOTE_MS 10000UL    /* the cameras' numbers (th_note) this often while one streams */
#define TH_IDLE_MS 500UL      /* loop() away this long (SIGGEN, an update coming in): the task leaves the bus */
#define T2_POLL_MS 2          /* Thermal2 asked whether a frame is loaded this often (32 a second: 31 ms apart) */
#define T2_FAST    6          /* Thermal2's refresh at 400 kHz (register 0x0B): 32 subpages a second, as M5Stack's
                               * SmoothDraw demo sets it; a subpage's 784 bytes take about 18 ms there. 7 (64)
                               * wants 800 kHz for the pixels, which M5 warns a Grove lead does not carry well */
#define T2_SLOW    4          /* ... at 100 kHz: 8 a second, its 70 ms read inside the 125 ms */
#define T2_NOISE   8          /* Thermal2's noise filter (0x0C, 0-15), as M5's demo: changes under about half a
                               * degree ignored, any larger one passed on at once (a dead band, no delay) */
#define T2_ASK_MS  300        /* Thermal2 without a frame this long: one asked for (0x6E = 0). With auto refresh
                               * it loads the next once the last is read to its end; a read cut short (a noisy
                               * lead) would leave it waiting for that end for good */
#define CAM_MS     200UL      /* the UnitV2's findings to the S3 at most this often */
#define LIST_MAX   150        /* the report's chip list: what fits one link packet beside the rest of its line */

static_assert(GU_LINE_MAX <= LINK_PAYLOAD_MAX, "a serial unit's line piece fits one link packet");

enum Chip : uint8_t {
    CH_UNKNOWN, CH_SHT3X, CH_SHT4X, CH_BMP280, CH_BME280, CH_QMP6988, CH_DHT12, CH_SGP30, CH_SCD4X, CH_BH1750,
    CH_MLX90614, CH_VL53L0X, CH_TCS34725, CH_MPU6886, CH_QMC5883L, CH_ADS1115, CH_BM8563, CH_PAJ7620, CH_BME68X,
    CH_MR60, CH_VL53L1X, CH_NCIR2, CH_PAHUB, CH_SONIC, CH_JOYSTICK, CH_ADS1100, CH_EEPROM,
    CH_MLX90640, CH_MLX90641, CH_THERMAL2, CH_STHS34PF80, CH_MAX3010X, CH_SCALES, CH_KMETER,
    /* M5Stack's units the Recon drives or shows on (grove-m5) */
    CH_4RELAY, CH_MCP4725, CH_GP8413, CH_8SERVOS, CH_ROLLER, CH_SH1107, CH_SSD1315, CH_GLASS, CH_SSD1309, CH_UNITLCD, CH_ATECC608,
    CH_PCA9554, CH_DIGICLOCK,
};
static const char *const k_chip[] = {
    "i2c", "sht30", "sht40", "bmp280", "bme280", "qmp6988", "dht12", "sgp30", "scd40", "bh1750",
    "mlx90614", "vl53l0x", "tcs34725", "mpu6886", "qmc5883l", "ads1115", "bm8563", "paj7620", "bme688",
    "mr60", "vl53l1x", "ncir2", "pahub", "sonic", "joystick", "ads1100", "eeprom",
    "mlx90640", "mlx90641", "thermal2", "sths34pf80", "max30100", "scales", "kmeter",
    "4relay", "mcp4725", "gp8413", "8servos", "roller", "sh1107", "ssd1315", "glass", "ssd1309", "unitlcd", "atecc608",
    "pca9554", "digiclock",
};
static_assert(sizeof(k_chip) / sizeof(k_chip[0]) == CH_DIGICLOCK + 1, "a name for every chip");

struct Bmp {
    uint16_t T1;
    int16_t T2, T3;
    uint16_t P1;
    int16_t P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t H1, H3;
    int16_t H2, H4, H5;
    int8_t H6;
};
struct Qmp {
    float a0, a1, a2, b00, bt1, bt2, bp1, b11, bp2, b12, b21, bp3;
};
enum Meter : uint8_t { METER_NONE, METER_V, METER_A };   /* an ADS1115 alone, or M5Stack's Vmeter / Ameter */
struct Ads {
    uint8_t meter;
    uint8_t ee;            /* the meter's EEPROM, its calibration in it */
    float k;               /* that calibration: 1 without */
};
/* What the Recon set a unit to that it cannot read back (DAC2), and how far a screen's picture has gone. */
struct Out {
    uint16_t mv[2];        /* DAC2: each output, mV, as last set */
    bool set;              /* ... set since it was found (its range then written: 0-10 V) */
    uint16_t drawn;        /* a screen: the text's hash on it, or being put on it */
    uint16_t part;         /* ... the next page (OLED) or rectangle (LCD) to send; 0xFFFF: all sent */
};
struct Dev {
    uint8_t addr;
    uint8_t ch;            /* DIRECT, or the PaHub channel it is behind */
    Chip chip;
    uint8_t fails;
    uint8_t tries;         /* times it was told apart (ID_TRIES) */
    bool ready;
    uint8_t stage;         /* a read in two steps (sonic, ADC, the SCD4x's restart): 1 once the first is done */
    uint32_t readAt;
    uint32_t stageAt;      /* when the first step was */
    uint32_t okAt;         /* SCD4x, VL53L1X: its last reading (or its start); SGP30: its IAQ init */
    uint32_t flatAt;       /* SGP30: reading 400 / 0 since */
    uint16_t seq;          /* the radar kit: the block last sent on */
    uint16_t hash;         /* the others: the line last sent */
    uint32_t sentAt;       /* ... and when */
    union {
        Bmp bmp;
        Qmp qmp;
        Ads ads;
        Out out;
    } cal;
};

/* The thermal camera's stream: its calibration, the subpage being read and worked out, the last
 * temperature of every pixel. The cameras' task's (th_task) while it is set up, the bus's lock held
 * for each step; loop() sets it up and frees it, under that lock too. */
struct Mlx {
    mlx_params_t p;
    uint16_t frame[MLX_FRAME_WORDS];
    float t[MLX_PIX];
    mlx_frame_t f;
    uint8_t addr, ch, step, sub;
    uint8_t code;                        /* its refresh as set (MLX_FAST, MLX_SLOW, or less: cap) */
    uint8_t cap;                         /* the most it is set to: lowered when reads keep landing across the next subpage */
    uint8_t tries, mixed;                /* subpages read, and read across the next one's landing, of the last 16 */
    uint8_t empty;                       /* asked for the flag and not there, this wait */
    uint8_t sure;                        /* the subpage being read: its flag caught as it came */
    uint16_t off;
    uint32_t subs;                       /* subpages worked out since its refresh was set */
    uint32_t okAt;                       /* it answered */
    uint32_t seenAt;                     /* the subpage being read: its flag seen */
    uint32_t dueFrom;                    /* the next subpage's due time counts from here (0: not known, ask every ms) */
    uint32_t goodAt;                     /* the last subpage read whole: its flag seen */
    uint32_t readUs, mathUs;             /* the subpage being read: since its flag (micros), its arithmetic so far */
    float was[MLX_PIX / 2];              /* its half's last readings, then how far each moved (thermal_chess_fill) */
    float out[MLX_PIX];                  /* the frame sent: t, the older half filled in where the scene moved */
};
enum { MLX_RATE, MLX_WAIT, MLX_READ, MLX_CALC };

/* M5Stack's Unit Thermal2: an MLX90640 behind its own ESP32, which works the temperatures out
 * itself and hands over one subpage a frame (M5's M5Unit-Thermal2 library and the unit's own
 * firmware): 0x6E refresh control (bit 0: a frame is loaded) and the subpage; 0x70 16 bytes of
 * statistics, then 384 pixel words; every temperature little-endian, raw = (C + 64) x 128. */
struct T2 {
    float t[MLX_PIX];
    float d[MLX_PIX / 2];                /* how far each pixel of the subpage read moved (thermal_chess_fill) */
    float out[MLX_PIX];                  /* the frame sent: t, the older half filled in where the scene moved */
    uint8_t buf[16 + 768];
    uint8_t addr, ch, step, sub;
    uint8_t rate;                        /* its refresh as set (0x0B: 0 = half a subpage a second ... 7 = 64) */
    uint8_t noise;                       /* its noise filter as set (0x0C) */
    uint8_t gen;                         /* the settings asked for (s_t2Gen) it was set to */
    uint16_t off;
    uint32_t okAt, readUs, hz;           /* hz: the bus's clock its refresh was set for */
    uint32_t gotAt;                      /* a frame loaded, or one asked for */
    bool ask;                            /* frames not loaded by themselves (its auto refresh not taken): each one
                                          * asked for once the last is read (0x6E = 0), as M5's library does then */
};
enum { T2_CONF, T2_WAIT, T2_READ };

/* A frame for the S3, handed from the cameras' task to loop() (th_put, th_out): two of them, the
 * newest waiting while the other goes, so a frame is never written as it is sent. */
struct ThOut {
    link_thermal_t hdr;
    uint8_t px[MLX_PIX];
    uint8_t piece;                       /* the next piece to send */
    volatile uint8_t st;
    uint32_t putUs;                      /* made (micros): its wait to go counts from here */
};
enum { OUT_FREE, OUT_FILL, OUT_READY, OUT_SEND };

/* The cameras' numbers since the last note (th_note): the C5's half of where a frame's time goes. */
struct ThNums {
    uint32_t subs;                       /* subpages read whole and worked out */
    uint32_t lost;                       /* subpages the camera made that were not read whole */
    uint32_t mixed;                      /* ... of them read across the next one's landing */
    uint32_t made, dropped, sent;        /* frames: made; replaced by a newer before they went; sent */
    uint32_t readUs, readMax, reads;     /* a subpage's read, from its flag to its last word */
    uint32_t mathUs, mathMax, maths;     /* its arithmetic */
    uint32_t queueUs, queueMax;          /* a frame's wait from made to its last piece handed to the link */
    int16_t lo, hi, amb;                 /* the last frame's */
};

static Dev s_dev[MAX_DEV];
static int s_ndev;
static int8_t s_sda = -1, s_scl = -1;    /* the wiring that answered; -1: none */
static bool s_paused, s_bus;
static uint32_t s_lookAt, s_reportAt;
static char s_unit[32];
static char s_chUnit[HUB_CHS][24];       /* behind a PaHub: each channel's unit ("" none) */
static bool s_relook;                    /* a unit failed three reads in a row: look now */
static bool s_retry;                     /* a chip not told apart yet: look again in LOOK_MS */
static bool s_suspect;                   /* a read failed: a serial unit may be there now */
static uint8_t s_failAddr, s_failCh;     /* ... the device's address and channel */
static uint8_t s_hub;                    /* the PaHub's address; 0: none on the port */
static int16_t s_hubMask = -1;           /* its channels open, as last written; -1 not known */
static uint32_t s_hz = 100000;           /* the bus's clock: 400 kHz while a thermal camera is on it */
static Mlx *s_mlx;
static T2 *s_t2;
/* Thermal2's settings as the display asks (grove_ctl "thermal"; thermal_opts.h on the S3): its refresh
 * (0xFF none asked: the fastest the bus carries) and noise filter. Written in loop(), read in the cameras'
 * task: the two values first, then s_t2Gen, so a step that sees a new generation sees them too. */
static volatile uint8_t s_t2Rate = 0xFF, s_t2Noise = T2_NOISE, s_t2Gen;
static ThOut *s_out;                     /* the two frames, made with the cameras' task, kept */
static ThNums s_tn;
static uint8_t s_thSeq;                  /* the frames' sequence */
static uint32_t s_noteAt;
static volatile uint32_t s_tickAt;       /* loop()'s last grove_tick: the cameras' task works only while it comes */
static bool s_uart;                      /* a serial unit is on the port, and heard (grove_uart.cpp) */
static int8_t s_urx = -1, s_utx = -1;    /* ... the C5's RX and TX for it */
static uint32_t s_ubaud = GU_BAUD_DEFAULT;   /* its rate, kept: plugged in again, it is likely the same unit */
static bool s_umesh;                     /* it sent a Meshtastic line ("Name: text") */
static bool s_ucam;                      /* it sent a UnitV2's line, or a UnitV's (s_ucamV) */
static bool s_ucamV;                     /* ... a UnitV's: its V-Function firmware's "FUNC" line (unitv2_core.h uv_parse) */
static uv2_t s_cam;                      /* ... its newest findings */
static bool s_camDue;                    /* ... not sent yet */
static uint32_t s_camAt;                 /* ... when the last went */
static uint16_t s_camHash;
static bool s_upms;                      /* it sent a PM2.5 unit's frame (pms_core.h) */
static bool s_uasr;                      /* it sent an ASR unit's frame (asr_core.h) */
static pms_rx_t s_pmsRx;
static asr_rx_t s_asrRx;
static uint16_t s_pmsHash;               /* the dust line last sent, and when */
static uint32_t s_pmsAt;
static uint32_t s_asrHeard;              /* the ASR unit's commands heard since it was plugged in */

/* The port's mode (grove_ctl "mode"): AUTO looks for I2C and serial units by themselves; M5Stack's
 * Laser RX and Laser TX cannot be found that way (the RX's output idles high with its beam, as a
 * serial unit's TX does; the TX has only an input), so the Recon is told which is there. The Unit Synth
 * is found, and the Unit MIDI once it hears a note: told of, they are there from the start. */
enum PortMode : uint8_t { PM_AUTO, PM_LASER_RX, PM_LASER_TX, PM_SYNTH, PM_MIDI, PM_KEY };
static uint8_t s_pmode = PM_AUTO;
static bool s_laserUp;                   /* its pin set up for the mode (again after a pause) */
static bool s_beam, s_beamRaw;           /* Laser RX: the beam as debounced; the level last read */
static uint32_t s_beamRawAt;             /* ... since when that level */
static uint32_t s_brk, s_brkAt, s_brkMs; /* ... breaks seen, the last's start, the one before's length */
static uint32_t s_laserSentAt;
static uint16_t s_laserHash;
static bool s_txOn = true;               /* Laser TX: on (between blinks: the blink's state) */
static uint16_t s_blinkMs;               /* ... blinking with this period; 0 steady */
static uint32_t s_blinkAt;
static bool s_link;                      /* ... a serial link over the beam (grove_uart at LASER_BAUD) */

/* MIDI: the Unit Synth and the Unit MIDI (midi_core.h). */
#define SYN_AGAIN_MS  300UL    /* the Synth's wiring seen: asked once more this much later (a plug going in shows all sorts) */
#define SYN_LOW_MS    100UL    /* its MIDI input low this long with nothing going out: pulled out */
#define SYN_WHITE_MS  2000UL   /* ... and white asked this often whether there is still nothing on it */
#define MIDI_READY_MS 500UL    /* the synthesizer takes MIDI this long after it gets power (the SAM2695's datasheet) */
#define MIDI_HOLDS    16       /* notes struck on the Recon or in the app, held at once */
#define MIDI_HOLD_MS  10000UL  /* ... each at most this long: its letting go may never come (the app gone) */
#define MIDI_AGAIN_MS 3000UL   /* a Synth told of may have been out: after this long with nothing sent, all that is set goes again first */
#define MIDI_SENSE_MS 1000UL   /* active sensing (one every 300 ms) stopped this long: the keyboard is gone */
#define MIDI_LINE_MS  100UL    /* what is played in goes to the S3 this often at most */
#define MIDI_KEYS     16       /* ... with the keys held, up to this many */
#define MIDI_WET      90       /* how much goes through a reverb that is on, of 127 */
static bool s_synth;                     /* the Synth is on the port: yellow is its MIDI input, white goes nowhere */
static uint32_t s_synAgain;              /* its wiring was seen then: asked again before it is taken (0: no) */
static uint32_t s_synLow, s_synWhite;    /* its input low since (0: high); white last asked */
static bool s_synSaid;                   /* the console has said why a line like it was not taken */
static bool s_umidi;                     /* the serial unit sent MIDI, or it was told of (PORT MODE) */
static bool s_mOut;                      /* the MIDI unit told of is not plugged in */
struct MidiOut {                         /* what the Recon plays, and what is set on the synthesizer */
    uint8_t prog = 1, vol = 60, rev = 0;   /* the instrument (1-128), the volume (%), the reverb (0 none, 1-8) */
    bool thru = true;                      /* the MIDI unit: what comes in goes on to its synthesizer and its MIDI OUT */
    bool set = false;                      /* the unit has them */
    uint32_t from = 0;                     /* ... and can take them from then on */
    uint32_t at = 0;                       /* something last went to it */
    struct Held {
        bool on;
        uint8_t ch, note;
        uint32_t until;
    } held[MIDI_HOLDS] = {};
    uint16_t hash = 0;                     /* its line last sent, and when */
    uint32_t sentAt = 0;
};
static MidiOut s_mo;
struct MidiIn {                          /* what is played in (the MIDI unit) */
    midi_rx_t rx = {};
    midi_tempo_t tempo = {};
    uint32_t at = 0;                       /* a byte last came */
    bool sense = false;                    /* it sends active sensing */
    uint32_t down[4] = {}, hit[4] = {};    /* the keys held, and those struck since the last line, a bit each */
    uint8_t ch = 0;                        /* the last message's channel, 1-16, and its words */
    char msg[28] = "";
    uint16_t hash = 0;
    uint32_t sentAt = 0;
};
static MidiIn s_mi;
static VL53L0X s_tof0;                   /* M5Stack's ToF unit */
static VL53L1X s_tof1;                   /* ... and ToF4M */

/* The bus's lock: Wire, the port's pins and what is known of them, the hub's channels, the cameras'
 * state, between the cameras' task and loop(). TH_ENTER / TH_EXIT: the frames' hand-over and the
 * numbers, a few instructions at a time. On the host (test/host/grove_bus_test.cpp) there is no task:
 * th_host() runs its steps from grove_tick. */
#ifdef ESP_PLATFORM
static StaticSemaphore_t s_mxBuf;
static SemaphoreHandle_t s_mx;
static portMUX_TYPE s_thMux = portMUX_INITIALIZER_UNLOCKED;
#define TH_ENTER() portENTER_CRITICAL(&s_thMux)
#define TH_EXIT() portEXIT_CRITICAL(&s_thMux)
static bool bus_take(uint32_t ms) { return xSemaphoreTake(s_mx, ms ? pdMS_TO_TICKS(ms) : 0) == pdTRUE; }
static void bus_give(void) { xSemaphoreGive(s_mx); }
#else
#define TH_ENTER()
#define TH_EXIT()
static bool bus_take(uint32_t) { return true; }
static void bus_give(void) {}
#endif

/* at within ms of now: before it, or just after (the cameras' task stamps its times with a later
 * millis() than loop()'s pass began with). */
static bool lately(uint32_t now, uint32_t at, uint32_t ms) { return (int32_t)(now - at) < (int32_t)ms; }

/* ------------------------------------------------------------- out */
static void send_line(const char *j, int n)
{
    if (n <= 0) return;
    if (n > LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
    uint8_t pkt[LINK_PKT_MAX];
    int m = link_packet(pkt, LINK_T_LINE, LINK_LINE_SENSOR, 0, (const uint8_t *)j, n);
    if (m > 0) Serial0.write(pkt, m);
    Serial.printf("[GROVE] %.*s\n", n, j);
}

/* A serial unit's line, as it came, to the S3 (one longer than a packet in pieces, cut between
 * characters). What it says stays off the C5's USB log: only that a line came, and its length. */
static void send_text(const char *line, int n)
{
    if (n <= 0) return;
    uint8_t pkt[LINK_PKT_MAX];
    for (int at = 0, k; (k = gu_text_piece(line + at, n - at)) > 0; at += k) {
        int m = link_packet(pkt, LINK_T_LINE, LINK_LINE_GROVE_TEXT, 0, (const uint8_t *)line + at, k);
        if (m > 0) Serial0.write(pkt, m);
    }
    Serial.printf("[GROVE] a line from the serial unit, %d bytes\n", n);
}

/* A thermal frame's piece (LINE THERMAL): binary, so nothing of it on the C5's own console (th_note
 * says how the frames go there every 10 s). */
static void send_piece(const uint8_t *b, int n)
{
    uint8_t pkt[LINK_PKT_MAX];
    int m = link_packet(pkt, LINK_T_LINE, LINK_LINE_THERMAL, 0, b, n);
    if (m > 0) Serial0.write(pkt, m);
}

/* ------------------------------------------------------------- I2C */
#define OD_PULLUP (OUTPUT_OPEN_DRAIN | PULLUP)   /* open drain, the C5's pull-up on too (a unit may have none) */

/* A chip left holding SDA low (a unit plugged in or pulled out mid-transfer, a glitch as it went in)
 * lets no START through, and Wire neither notices nor clears it: an address then looks unanswered,
 * or the bus busy. So before the bus is taken, SDA low with SCL high is clocked out, up to nine
 * clocks at about 100 kHz until the chip lets go, and a STOP ends whatever it thought was going on.
 * An idle bus (both lines high) is left as it is; with SCL held low there is nothing to clock. */
static void bus_free(int sda, int scl)
{
    pinMode(sda, INPUT_PULLUP);
    pinMode(scl, INPUT_PULLUP);
    delayMicroseconds(5);
    if (digitalRead(sda) || !digitalRead(scl)) return;
    digitalWrite(scl, HIGH);                    /* the level each line takes once it is an output: let go */
    digitalWrite(sda, HIGH);
    pinMode(scl, OD_PULLUP);
    for (int i = 0; i < 9 && !digitalRead(sda); i++) {
        digitalWrite(scl, LOW);
        delayMicroseconds(5);
        digitalWrite(scl, HIGH);
        delayMicroseconds(5);
    }
    digitalWrite(scl, LOW);                     /* the STOP: SDA low while SCL is low, let go while it is high */
    delayMicroseconds(5);
    pinMode(sda, OD_PULLUP);
    digitalWrite(sda, LOW);
    delayMicroseconds(5);
    digitalWrite(scl, HIGH);
    delayMicroseconds(5);
    digitalWrite(sda, HIGH);
    delayMicroseconds(5);
    Serial.printf("[GROVE] the bus was held (SDA low on GPIO%d): clocked free, %s\n", sda, digitalRead(sda) ? "now idle" : "still held");
    pinMode(sda, INPUT_PULLUP);
    pinMode(scl, INPUT_PULLUP);
}

static void th_cut(void);

static void bus(int sda, int scl)
{
    th_cut();                                   /* a camera's subpage half read: let go */
    if (s_bus) Wire.end();
    bus_free(sda, scl);
    s_bus = Wire.begin(sda, scl, s_hz);
    Wire.setTimeOut(25);
    s_hubMask = -1;                             /* the hub's channels: written again before they are used */
}

static void bus_clock(uint32_t hz)
{
    if (hz == s_hz) return;
    s_hz = hz;
    if (s_bus) Wire.setClock(hz);
}

static bool present(uint8_t a)
{
    Wire.beginTransmission(a);
    return Wire.endTransmission(true) == 0;
}

static bool wr(uint8_t a, const uint8_t *b, int n)
{
    Wire.beginTransmission(a);
    Wire.write(b, n);
    return Wire.endTransmission(true) == 0;
}

static bool wr1(uint8_t a, uint8_t v) { return wr(a, &v, 1); }

static bool wr2(uint8_t a, uint16_t cmd)
{
    uint8_t b[2] = { (uint8_t)(cmd >> 8), (uint8_t)cmd };
    return wr(a, b, 2);
}

static bool wreg(uint8_t a, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };
    return wr(a, b, 2);
}

static bool rd(uint8_t a, uint8_t *b, int n)
{
    if ((int)Wire.requestFrom(a, (size_t)n, true) != n) return false;
    for (int i = 0; i < n; i++) b[i] = (uint8_t)Wire.read();
    return true;
}

static bool rdreg(uint8_t a, uint8_t reg, uint8_t *b, int n)
{
    Wire.beginTransmission(a);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;   /* a repeated start, as these chips want */
    return rd(a, b, n);
}

/* Chips with 16-bit register numbers (the VL53L1X, the MLX90640): the high byte first. */
static bool rdreg16(uint8_t a, uint16_t reg, uint8_t *b, int n)
{
    Wire.beginTransmission(a);
    Wire.write((uint8_t)(reg >> 8));
    Wire.write((uint8_t)reg);
    if (Wire.endTransmission(false) != 0) return false;
    return rd(a, b, n);
}

/* The MLX90640's words: n of them from reg on, MLX_WORDS a transfer (Wire holds 128 bytes). */
static bool mlx_rd(uint8_t a, uint16_t reg, uint16_t *w, int n)
{
    uint8_t b[2 * MLX_WORDS];
    while (n > 0) {
        int k = n > MLX_WORDS ? MLX_WORDS : n;
        if (!rdreg16(a, reg, b, 2 * k)) return false;
        for (int i = 0; i < k; i++) w[i] = (uint16_t)(b[2 * i] << 8 | b[2 * i + 1]);
        w += k;
        reg = (uint16_t)(reg + k);
        n -= k;
    }
    return true;
}

static bool mlx_wr(uint8_t a, uint16_t reg, uint16_t v)
{
    uint8_t b[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, (uint8_t)(v >> 8), (uint8_t)v };
    return wr(a, b, 4);
}

/* The hub's channel ch opened alone (DIRECT: every channel closed), unless it already is. With no
 * hub, only DIRECT is there to open. */
static bool hub_select(uint8_t ch)
{
    if (!s_hub) return ch == DIRECT;
    int16_t m = ch == DIRECT ? 0 : (int16_t)(1 << ch);
    if (m == s_hubMask) return true;
    if (!wr1(s_hub, (uint8_t)m)) {
        s_hubMask = -1;
        return false;
    }
    s_hubMask = m;
    return true;
}

/* Sensirion's CRC-8 (polynomial 0x31, start 0xFF) over each 16-bit word. */
static uint8_t crc8(const uint8_t *d, int n)
{
    uint8_t c = 0xFF;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x31) : (uint8_t)(c << 1);
    }
    return c;
}

static bool words_ok(const uint8_t *b, int nwords)
{
    for (int i = 0; i < nwords; i++)
        if (crc8(b + 3 * i, 2) != b[3 * i + 2]) return false;
    return true;
}

static uint16_t be16(const uint8_t *b) { return (uint16_t)(b[0] << 8 | b[1]); }
static int16_t le16s(const uint8_t *b) { return (int16_t)(b[0] | b[1] << 8); }
static int32_t le32s(const uint8_t *b)
{
    return (int32_t)((uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24);
}

/* An MLX90614 word: SMBus read word, checked by its PEC (CRC-8, polynomial 0x07, start 0, over the
 * whole exchange: address and write, the command, address and read, the two bytes). */
static bool mlx_word(uint8_t a, uint8_t cmd, uint16_t *v)
{
    uint8_t b[3];
    if (!rdreg(a, cmd, b, 3)) return false;
    const uint8_t m[5] = { (uint8_t)(a << 1), cmd, (uint8_t)(a << 1 | 1), b[0], b[1] };
    uint8_t c = 0;
    for (int i = 0; i < 5; i++) {
        c ^= m[i];
        for (int k = 0; k < 8; k++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x07) : (uint8_t)(c << 1);
    }
    if (c != b[2]) return false;
    *v = (uint16_t)(b[0] | b[1] << 8);
    return true;
}

/* M5Stack's STM32 units (Weight I2C, Mini Scales, KMeterISO): 0xFE their firmware's version, 0xFF
 * the address they answer at. */
static bool m5_stm32(uint8_t a)
{
    uint8_t v, at;
    return rdreg(a, 0xFE, &v, 1) && v != 0 && v != 0xFF && rdreg(a, 0xFF, &at, 1) && at == a;
}

/* Register reg of the chip at a, one byte. A PCA9548A there (M5Stack's PaHub, 0x70-0x77) has no
 * registers: a byte written to it is its channel mask, and a byte read is that mask. So the
 * register's own number coming back is the hub, whose mask is then put back as it was.
 * 1: *v is the register; 0: no answer; -1: the hub. */
static int ask_safe(uint8_t a, uint8_t reg, uint8_t *v)
{
    uint8_t was;
    bool had = rd(a, &was, 1);
    if (!rdreg(a, reg, v, 1)) return 0;
    if (had && *v == reg) {
        wr1(a, was);
        return -1;
    }
    return 1;
}

static uint16_t hash16(const char *s, int n)
{
    uint32_t h = 2166136261u;                   /* FNV-1a */
    for (int i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return (uint16_t)(h ^ h >> 16);
}

/* --------------------------------------------------------- the ID unit (ATECC608B) */
/* Microchip's CRC-16 (poly 0x8005, the bits low first), as its packets carry it, little-endian. */
static uint16_t atecc_crc(const uint8_t *d, int n)
{
    uint16_t crc = 0;
    for (int i = 0; i < n; i++)
        for (uint8_t bit = 1; bit; bit = (uint8_t)(bit << 1)) {
            bool in = (d[i] & bit) != 0, top = (crc >> 15) != 0;
            crc = (uint16_t)(crc << 1);
            if (in != top) crc ^= 0x8005;
        }
    return crc;
}

/* Woken: a general call (address 0) at 100 kHz holds SDA low the 60 us it wants; then 1.5 ms. Its
 * answer, 04 11 33 43, says so (or nothing, when it was awake already). */
static bool atecc_wake(uint8_t a)
{
    Wire.beginTransmission(0x00);               /* no one answers: that is the point */
    Wire.endTransmission(true);
    delayMicroseconds(1500);
    uint8_t b[4];
    return rd(a, b, 4) && b[0] == 0x04 && b[1] == 0x11 && b[2] == 0x33 && b[3] == 0x43;
}

/* Its serial number (18 hex characters into sn, NULL: only asked): woken, its config zone's first 32
 * bytes read (Read, 32 bytes, zone 0), the serial's fixed bytes (01 23 ... 01: every ATECC608) and the
 * answer's CRC good; then put to sleep. */
static bool atecc_sn(uint8_t a, char *sn)
{
    atecc_wake(a);
    uint8_t cmd[8] = { 0x03, 0x07, 0x02, 0x80, 0x00, 0x00, 0, 0 };
    uint16_t c = atecc_crc(cmd + 1, 5);
    cmd[6] = (uint8_t)c;
    cmd[7] = (uint8_t)(c >> 8);
    if (!wr(a, cmd, 8)) return false;
    delay(5);                                   /* a Read takes 1 ms at most */
    uint8_t r[35];
    bool ok = rd(a, r, 35) && r[0] == 35 && atecc_crc(r, 33) == (uint16_t)(r[33] | r[34] << 8);
    wr1(a, 0x01);                               /* asleep (its watchdog would, 1.3 s on) */
    if (!ok) return false;
    const uint8_t *d = r + 1;
    if (!(d[0] == 0x01 && d[1] == 0x23 && d[12] == 0x01)) return false;
    if (sn) {
        static const char k_hex[] = "0123456789ABCDEF";
        const uint8_t s9[9] = { d[0], d[1], d[2], d[3], d[8], d[9], d[10], d[11], d[12] };
        for (int i = 0; i < 9; i++) {
            sn[2 * i] = k_hex[s9[i] >> 4];
            sn[2 * i + 1] = k_hex[s9[i] & 15];
        }
        sn[18] = 0;
    }
    return true;
}

/* --------------------------------------------------------- telling apart */
static Chip identify(uint8_t a)
{
    uint8_t b[9];
    int r;
    switch (a) {
    case 0x44: case 0x45: case 0x46:
        if (wr2(a, 0xF32D) && (delay(2), rd(a, b, 3)) && words_ok(b, 1)) return CH_SHT3X;   /* its status word */
        if (wr1(a, 0x89) && (delay(2), rd(a, b, 6)) && words_ok(b, 2)) return CH_SHT4X;     /* its serial */
        return CH_UNKNOWN;
    case 0x76: case 0x77:
        r = ask_safe(a, 0xD0, b);
        if (r < 0) return CH_PAHUB;
        if (r > 0) {
            if (b[0] == 0x58) return CH_BMP280;
            if (b[0] == 0x60) return CH_BME280;
            if (b[0] == 0x61) return CH_BME68X;
        }
        return CH_UNKNOWN;
    case 0x70: case 0x56:
        r = ask_safe(a, 0xD1, b);
        if (r < 0) return CH_PAHUB;
        if (r > 0 && b[0] == 0x5C) return CH_QMP6988;
        return CH_UNKNOWN;
    case 0x71: case 0x72: case 0x74: case 0x75:   /* a PaHub strapped elsewhere: nothing else of M5Stack's sits here */
        return ask_safe(a, 0xA5, b) < 0 ? CH_PAHUB : CH_UNKNOWN;
    case 0x5C:                                  /* DHT12 (ENV I) or a BH1750 strapped high */
        for (int i = 0; i < 3; i++) {           /* a DHT12 now and then answers mid-update: asked three times */
            if (i) delay(20);
            if (rdreg(a, 0x00, b, 5) && (uint8_t)(b[0] + b[1] + b[2] + b[3]) == b[4] && b[0] <= 100 && b[4]) return CH_DHT12;
        }
        return wr1(a, 0x01) ? CH_BH1750 : CH_UNKNOWN;
    case 0x23:
        return wr1(a, 0x01) ? CH_BH1750 : CH_UNKNOWN;
    case 0x58:
        /* the TVOC unit's SGP30: its feature set, a good word of product type 0 (bits 15-12) and version
         * 0x20 on, Sensirion's own check (Adafruit's library, which M5Stack's example uses, wants 0x002x).
         * Ready 10 ms on at most (delay(12): 11 to 12 ms), and one still at it says nothing: read again
         * a moment later. Asked twice: a chip just powered, a word spoilt on the wire */
        for (int i = 0; i < 2; i++) {
            if (i) delay(5);
            if (!wr2(a, 0x202F)) continue;
            delay(12);
            bool got = rd(a, b, 3);
            if (!got) {
                delay(5);
                got = rd(a, b, 3);
            }
            if (got && words_ok(b, 1) && (be16(b) >> 12) == 0 && be16(b) >= 0x0020) return CH_SGP30;
        }
        return CH_UNKNOWN;
    case 0x62:
        wr2(a, 0x3F86);                         /* a running measurement first stopped: only then does it answer */
        delay(500);
        if (wr2(a, 0x3682) && (delay(2), rd(a, b, 9)) && words_ok(b, 3)) return CH_SCD4X;
        return CH_UNKNOWN;
    case 0x5A: {
        /* the NCIR unit's MLX90614: its object temperature, its PEC good (twice: one bad word on a long
         * wire is no reason to call it something else). Never command 0xFF: that puts it to sleep */
        for (int i = 0; i < 2; i++) {
            uint16_t raw;
            if (mlx_word(a, 0x07, &raw) && raw && !(raw & 0x8000)) {
                float t = raw * 0.02f - 273.15f;
                if (t > -70 && t < 380) return CH_MLX90614;
            }
        }
        /* the TMOS PIR unit's STHS34PF80: its WHO_AM_I, 0xD3 (ST's register map) */
        if (rdreg(a, 0x0F, b, 1) && b[0] == 0xD3) return CH_STHS34PF80;
        /* NCIR2: a microcontroller in front of its sensor, registers of its own (M5Unit-NCIR2): its
         * emissivity, 0.1-1.0 of 65535, at 0x10, the object's temperature at 0x00, both little-endian */
        if (rdreg(a, 0x10, b, 2) && (uint16_t)(b[0] | b[1] << 8) >= 6553 && rdreg(a, 0x00, b, 2)) {
            int t = le16s(b);
            if (t > -7000 && t < 38000) return CH_NCIR2;
        }
        return CH_UNKNOWN;
    }
    case 0x29:
        if (rdreg(a, 0xC0, b, 2) && b[0] == 0xEE && b[1] == 0xAA) return CH_VL53L0X;   /* its model ID and type */
        if (rdreg(a, 0x80 | 0x12, b, 1) && (b[0] == 0x44 || b[0] == 0x4D)) return CH_TCS34725;
        if (rdreg16(a, 0x010F, b, 2) && b[0] == 0xEA && b[1] == 0xCC) return CH_VL53L1X;   /* its model at 0x010F */
        return CH_UNKNOWN;
    case 0x33: {                                /* the thermal camera: control register 1, its reserved bits clear */
        uint16_t ctl;                           /* (its EEPROM tells an MLX90640 from Seeed's 16 x 12 MLX90641: mlx_setup) */
        if (mlx_rd(a, 0x800D, &ctl, 1) && !(ctl & 0xE002)) return CH_MLX90640;
        return CH_UNKNOWN;
    }
    case 0x32:                                  /* Thermal2: its device ID, 0x90 0x64 */
        if (rdreg(a, 0x04, b, 2) && b[0] == 0x90 && b[1] == 0x64) return CH_THERMAL2;
        return CH_UNKNOWN;
    case 0x26:                                  /* Weight I2C, Mini Scales: an HX711 behind an STM32 */
        if (m5_stm32(a)) return CH_SCALES;
        /* the 4Relay unit: an STM32 too, but no version or address register (M5Unit-RELAY): its mode
         * register (0x10) has one bit, and its relay register (0x11) reads back. Read only */
        if (rdreg(a, 0x10, b, 1) && b[0] <= 1 && rdreg(a, 0x11, b + 1, 1)) return CH_4RELAY;
        return CH_UNKNOWN;
    case 0x60:                                  /* the DAC unit's MCP4725: five bytes read as they are (no pointer) */
        if (rd(a, b, 5)) return CH_MCP4725;    /* (no ID: nothing else of M5Stack's sits at 0x60) */
        return CH_UNKNOWN;
    case 0x59:
        /* the DAC2 unit's GP8413 has no read at all (its datasheet; DFRobot_GP8XXX, M5's example): any
         * write to it changes an output, so it is named by its answer alone and nothing is written
         * until the Recon is asked to set it ("dac"). (Sensirion's SGP40 / SGP41 sit here too: none
         * of M5Stack's units, and a GP8413's write is never sent to one unasked.) */
        return CH_GP8413;
    case 0x25:                                  /* the 8Servos unit (V1): its address read back, every pin's mode 0-5 */
        if (!(rdreg(a, 0xFF, b, 1) && b[0] == 0x25)) return CH_UNKNOWN;
        for (int i = 0; i < 8; i++)
            if (!rdreg(a, (uint8_t)i, b, 1) || b[0] > 5) return CH_UNKNOWN;
        return CH_8SERVOS;
    case 0x64:                                  /* Roller485 / RollerCAN in I2C: its address read back, its product type */
        if (rdreg(a, 0xFF, b, 1) && b[0] == 0x64 && rdreg(a, 0xF4, b + 1, 1) && (b[1] == 1 || b[1] == 2)) return CH_ROLLER;
        return CH_UNKNOWN;
    case 0x3C:
        /* the OLED unit's SH1107: its status (a NOP command first, 0xE3, so the read is a status
         * read) has its ID, 000111, in the low six bits. The Mini OLED's SSD1315 has none: anything
         * else at 0x3C is taken for it (0xE3 is a NOP to it too) */
        if (wreg(a, 0x00, 0xE3) && rd(a, b, 1) && (b[0] & 0x3F) == 0x07) return CH_SH1107;
        return CH_SSD1315;
    case 0x3D: {                                /* Glass STM32 firmware register. Glass2 can be strapped here. */
        if (!rdreg(a, 0xFE, b, 1)) return CH_SSD1309;
        return b[0] && b[0] != 0xFF && rdreg(a, 0xFE, b + 1, 1) && b[0] == b[1] ? CH_GLASS : CH_UNKNOWN;
    }
    case 0x3E:                                  /* the LCD unit: its READ_ID, 77 89 00 <its version> */
        if (rdreg(a, 0x04, b, 4) && b[0] == 0x77 && b[1] == 0x89) return CH_UNITLCD;
        return CH_UNKNOWN;
    case 0x35:                                  /* the ID unit's ATECC608B: woken, and its serial number's fixed bytes */
        return atecc_sn(a, nullptr) ? CH_ATECC608 : CH_UNKNOWN;
    case 0x27:
        /* EXT.IO's PCA9554: no ID, no auto-increment. Polarity (register 2) is 0 from power-up and
         * nothing here writes it; two bytes read from one register are that register twice. (A
         * PCF8574 here takes the register's number as its pins for a moment: none of M5Stack's.) */
        if (rdreg(a, 0x02, b, 2) && b[0] == 0x00 && b[1] == 0x00 && rdreg(a, 0x03, b, 2) && b[0] == b[1]) return CH_PCA9554;
        return CH_UNKNOWN;
    case 0x30:                                  /* the Digi-Clock unit: an STM32, its firmware version at 0xFE */
        if (rdreg(a, 0xFE, b, 1) && b[0] != 0 && b[0] != 0xFF) return CH_DIGICLOCK;
        return CH_UNKNOWN;
    case 0x66:                                  /* KMeterISO: a thermocouple's MAX31855 behind an STM32 */
        return m5_stm32(a) ? CH_KMETER : CH_UNKNOWN;
    case 0x68: case 0x69:
        if (rdreg(a, 0x75, b, 1) && b[0] == 0x19) return CH_MPU6886;
        return CH_UNKNOWN;
    case 0x0D:
        if (rdreg(a, 0x0D, b, 1) && b[0] == 0xFF) return CH_QMC5883L;
        return CH_UNKNOWN;
    case 0x48: case 0x49: case 0x4A: case 0x4B:
        /* ADS1115 (alone, or in the Vmeter / Ameter): its comparator thresholds keep their reset
         * values (nothing here writes them), or its config does */
        if (rdreg(a, 0x02, b, 2) && be16(b) == 0x8000 && rdreg(a, 0x03, b, 2) && (be16(b) == 0x7FFF || be16(b) == 0x7FF0))
            return CH_ADS1115;
        if (rdreg(a, 0x01, b, 2) && be16(b) == 0x8583) return CH_ADS1115;
        /* ADS1100 (the ADC unit) has no registers: a byte written is its config, and three read are its
         * result and that config. The last byte written above, 0x01, so comes back */
        if (rd(a, b, 3) && (b[2] & 0x7F) == 0x01) return CH_ADS1100;
        return CH_UNKNOWN;
    case 0x51:
        /* the RTC unit (HYM8563, as BM8563 / PCF8563): the control bits that always read 0 do. The
         * Ameter's EEPROM sits here too: told apart in look(), by the ADS1115 beside it */
        if (rdreg(a, 0x00, b, 2) && !(b[0] & 0x57) && !(b[1] & 0xE0)) return CH_BM8563;
        return CH_UNKNOWN;
    case 0x52:                                  /* the Joystick unit: X, Y and its button, three bytes */
        if (rd(a, b, 3) && b[2] <= 1) return CH_JOYSTICK;
        return CH_UNKNOWN;
    case 0x57:
        /* the heart unit (MAX30100 / MAX30102): its part ID at 0xFF, and a register beside it that
         * says something else (the sonic unit has no registers: every read is its last distance) */
        if (rdreg(a, 0xFF, b, 1) && (b[0] == 0x11 || b[0] == 0x15) && rdreg(a, 0x06, b + 1, 1) && b[1] != b[0])
            return CH_MAX3010X;
        /* the Sonic I2C unit: its last distance, three bytes; a blank EEPROM (24Cxx share the address) reads all ones */
        if (rd(a, b, 3) && !(b[0] == 0xFF && b[1] == 0xFF && b[2] == 0xFF)) return CH_SONIC;
        return CH_UNKNOWN;
    case GROVE_RADAR_ADDR: {                    /* the radar kit (grove_radar.h): its block, whole and good */
        uint8_t blk[GROVE_RADAR_LEN];
        grove_radar_t rr;
        if (rd(a, blk, GROVE_RADAR_LEN) && grove_radar_unpack(blk, &rr)) return CH_MR60;
        return CH_UNKNOWN;
    }
    case 0x73: {
        r = ask_safe(a, 0xEF, b);               /* the gesture sensor's bank register; a PaHub's echo */
        if (r < 0) return CH_PAHUB;
        wreg(a, 0xEF, 0x00);                    /* register bank 0 */
        if (rdreg(a, 0x00, b, 2) && b[0] == 0x20 && b[1] == 0x76) return CH_PAJ7620;
        return CH_UNKNOWN;
    }
    }
    return CH_UNKNOWN;
}

/* An ADS1115 at 0x49 with an EEPROM at 0x53 is the Vmeter, at 0x48 with one at 0x51 the Ameter
 * (M5Unit-METER). */
static void ads_meter(Dev &d)
{
    Ads &m = d.cal.ads;
    m.meter = METER_NONE;
    m.ee = 0;
    m.k = 1;
    uint8_t ee = d.addr == 0x49 ? 0x53 : d.addr == 0x48 ? 0x51 : 0;
    if (ee && present(ee)) {
        m.meter = d.addr == 0x49 ? METER_V : METER_A;
        m.ee = ee;
    }
}

/* ------------------------------------------------------------- set up */
static bool bmp_setup(Dev &d)
{
    uint8_t c[26];
    if (!rdreg(d.addr, 0x88, c, 24)) return false;
    Bmp &k = d.cal.bmp;
    k.T1 = (uint16_t)(c[0] | c[1] << 8);
    k.T2 = le16s(c + 2);
    k.T3 = le16s(c + 4);
    k.P1 = (uint16_t)(c[6] | c[7] << 8);
    k.P2 = le16s(c + 8);
    k.P3 = le16s(c + 10);
    k.P4 = le16s(c + 12);
    k.P5 = le16s(c + 14);
    k.P6 = le16s(c + 16);
    k.P7 = le16s(c + 18);
    k.P8 = le16s(c + 20);
    k.P9 = le16s(c + 22);
    if (d.chip == CH_BME280) {
        uint8_t h[7];
        if (!rdreg(d.addr, 0xA1, &k.H1, 1) || !rdreg(d.addr, 0xE1, h, 7)) return false;
        k.H2 = le16s(h);
        k.H3 = h[2];
        k.H4 = (int16_t)((int8_t)h[3] * 16 | (h[4] & 0x0F));
        k.H5 = (int16_t)((int8_t)h[5] * 16 | (h[4] >> 4));
        k.H6 = (int8_t)h[6];
        wreg(d.addr, 0xF2, 0x01);               /* humidity x1, before ctrl_meas takes it */
    }
    wreg(d.addr, 0xF5, 0xA0);                   /* 1 s between measurements, no filter */
    return wreg(d.addr, 0xF4, 0x27);            /* temperature x1, pressure x1, normal mode */
}

static bool qmp_setup(Dev &d)
{
    uint8_t o[25];
    if (!rdreg(d.addr, 0xA0, o, 25)) return false;
    auto s20 = [](int32_t v) { return (v & 0x80000) ? v - 0x100000 : v; };
    auto s16 = [](const uint8_t *p) { return (int16_t)(p[0] << 8 | p[1]); };
    Qmp &q = d.cal.qmp;
    /* the OTP words and their conversion factors (QMP6988 datasheet, 4.3) */
    q.a0 = s20((int32_t)(o[18] << 12 | o[19] << 4 | (o[24] & 0x0F))) / 16.0f;
    q.b00 = s20((int32_t)(o[0] << 12 | o[1] << 4 | (o[24] >> 4))) / 16.0f;
    q.a1 = -6.30E-03f + 4.30E-04f * s16(o + 20) / 32767.0f;
    q.a2 = -1.90E-11f + 1.20E-10f * s16(o + 22) / 32767.0f;
    q.bt1 = 1.00E-01f + 9.10E-02f * s16(o + 2) / 32767.0f;
    q.bt2 = 1.20E-08f + 1.20E-06f * s16(o + 4) / 32767.0f;
    q.bp1 = 3.30E-02f + 1.90E-02f * s16(o + 6) / 32767.0f;
    q.b11 = 2.10E-07f + 1.40E-07f * s16(o + 8) / 32767.0f;
    q.bp2 = -6.30E-10f + 3.50E-10f * s16(o + 10) / 32767.0f;
    q.b12 = 2.90E-13f + 7.60E-13f * s16(o + 12) / 32767.0f;
    q.b21 = 2.10E-15f + 1.20E-14f * s16(o + 14) / 32767.0f;
    q.bp3 = 1.30E-16f + 7.90E-17f * s16(o + 16) / 32767.0f;
    wreg(d.addr, 0xF1, 0x02);                   /* IIR filter 2 */
    return wreg(d.addr, 0xF4, (1 << 5) | (3 << 2) | 3);   /* temperature x1, pressure x4, normal mode */
}

/* The meter's calibration for the gain read at (+-2.048 V, M5Unit-METER's default): in its EEPROM
 * from 0xD0, eight bytes a gain; the first five XOR to the sixth; then wanted / measured, each
 * 16 bits big-endian. */
static float meter_k(uint8_t ee)
{
    uint8_t b[8];
    if (!rdreg(ee, 0xD0 + 2 * 8, b, 8) || (uint8_t)(b[0] ^ b[1] ^ b[2] ^ b[3] ^ b[4]) != b[5]) return 1;
    uint16_t hope = be16(b + 1), actual = be16(b + 3);
    if (!actual) return 1;
    float k = (float)hope / actual;
    return k > 0.5f && k < 2.0f ? k : 1;
}

static bool th_start(void);

/* The thermal camera: its EEPROM read (at 400 kHz, as Melexis allows) into the frame buffer and its
 * calibration taken from it; its refresh is set by the cameras' task (MLX_RATE). An EEPROM that is
 * no MLX90640's names the part instead: Seeed's 16 x 12 MLX90641 (named, not read yet), or nothing
 * known. */
static bool mlx_setup(Dev &d)
{
    if (!th_start()) return false;              /* tried again at its next read */
    if (!s_mlx || s_mlx->addr != d.addr || s_mlx->ch != d.ch) {
        free(s_mlx);
        s_mlx = (Mlx *)calloc(1, sizeof(Mlx));
        if (!s_mlx) return false;                /* tried again at its next read */
        s_mlx->addr = d.addr;
        s_mlx->ch = d.ch;
    }
    Mlx &m = *s_mlx;
    uint32_t hz = s_hz;
    bus_clock(400000);
    bool ok = mlx_rd(d.addr, 0x2400, m.frame, MLX_EE_WORDS);
    bus_clock(hz);
    if (!ok) return false;
    if (mlx_extract(m.frame, &m.p) != 0) {
        d.chip = (m.frame[0x0A] & 0x0040) ? CH_MLX90641 : CH_UNKNOWN;
        free(s_mlx);
        s_mlx = nullptr;
        return true;
    }
    for (int i = 0; i < MLX_PIX; i++) m.t[i] = NAN;
    m.step = MLX_RATE;
    m.cap = 7;
    m.code = 0;
    m.subs = 0;
    m.tries = m.mixed = 0;
    m.dueFrom = m.goodAt = 0;
    m.okAt = millis() ? millis() : 1;
    return true;
}

/* Thermal2: set by its first step (T2_CONF) as M5Stack's SmoothDraw demo sets it: refresh, noise
 * filter, auto refresh, the whole frame for its statistics, its own LED, buzzer and alarms off. */
static bool t2_setup(Dev &d)
{
    if (!th_start()) return false;
    if (!s_t2 || s_t2->addr != d.addr || s_t2->ch != d.ch) {
        free(s_t2);
        s_t2 = (T2 *)calloc(1, sizeof(T2));
        if (!s_t2) return false;
        s_t2->addr = d.addr;
        s_t2->ch = d.ch;
    }
    for (int i = 0; i < MLX_PIX; i++) s_t2->t[i] = NAN;
    s_t2->step = T2_CONF;
    s_t2->okAt = millis() ? millis() : 1;
    return true;
}

/* The cameras gone (the bus's lock held): their streams, and their 13 KB, too. */
static void th_drop(bool mlx, bool t2)
{
    if (mlx) {
        free(s_mlx);
        s_mlx = nullptr;
    }
    if (t2) {
        free(s_t2);
        s_t2 = nullptr;
    }
}

/* The bus had for something else (a look, a pause; the bus's lock held): a subpage half read is let
 * go, and the next one's flag asked for afresh. One read whole and being worked out goes on. */
static void th_cut(void)
{
    if (s_mlx && s_mlx->step == MLX_READ) {
        s_mlx->step = MLX_WAIT;
        s_mlx->dueFrom = 0;
    }
    if (s_t2 && s_t2->step == T2_READ) s_t2->step = T2_WAIT;
}

/* ------------------------------------------------------------- the small screens */
/* What the Recon puts on them (grove_ctl "show", "clock"): its lines, '|' between. Until it says. */
#define SHOW_MAX   100
#define PAGE_MS    20         /* a screen being drawn: its next page (OLED) or rectangles (LCD) this soon */
#define LCD_RECTS  24         /* the LCD unit's rectangles a pass (its command buffer holds 255 commands) */
#ifdef ESP_PLATFORM
#include <Preferences.h>
#endif
// Match the S3 mapping. Only local text needs rotating, live pixels already arrived oriented.
static uint8_t glassMount = 2;
static void glass_mount_set(uint8_t turn) {
    if (turn > 3 || turn == glassMount) return;
#ifdef ESP_PLATFORM
    Preferences prefs;
    if (!prefs.begin("glass", false)) return;
    const bool saved = prefs.putUChar("mount", turn) == 1;
    prefs.end();
    if (!saved) return;  // retry on the next display heartbeat
#endif
    glassMount = turn;
}
static char s_show[SHOW_MAX] = "OUI SPY|RECON";
static char s_clockText[16] = "----";
static uint8_t s_fb[128 * 64 / 8];       /* the picture of the OLED being drawn (one at a time: the first) */

static uint16_t show_hash(const char *t) { return hash16(t, (int)strlen(t)); }

/* A command block to an OLED controller: its control byte 0x00 first. */
static bool oled_cmds(uint8_t a, const uint8_t *c, int n)
{
    uint8_t b[32];
    if (n > (int)sizeof b - 1) return false;
    b[0] = 0x00;
    memcpy(b + 1, c, (size_t)n);
    return wr(a, b, n + 1);
}

/* Glass display frames arrive in eight ordered pages. A dropped packet never
 * replaces the last complete picture. Expire back to text if the S3 goes away. */
static uint8_t s_frame[1024], s_stageFrame[1024], s_frameSeq, s_nextPage;
static uint32_t s_frameAt, lcdAt;
// Keep Grove I/O outside the link parser. Retry a busy controller on the next
// loop, restarting the window if either half of the pixel transfer failed.
struct LcdRow { uint8_t y, x, n, data[240]; };
static LcdRow lcdQueue[16];
static unsigned lcdHead, lcdCount, lcdDone, lcdLost;
static uint32_t lcdLast;
// A complete map takes eight small UART packets. Keep the active image
// immutable while writing, replace older waiting images instead of queuing.
struct PanelMap {
    uint8_t staging[1024], next[1024], active[1024], shown[1024];
    uint8_t seq, page, line;
    bool waiting, drawing, valid;
    uint32_t received, frames;
};
static PanelMap panel;
static void lcd_reset() {
    lcdHead=lcdCount=lcdAt=0;
    panel.waiting=panel.drawing=panel.valid=false;
    panel.page=8;
}
static void lcd_map_page(const uint8_t *p) {
    if (!s_bus || s_paused) return;
    if (!p[2]) { panel.seq=p[1]; panel.page=0; }
    if (p[1]!=panel.seq || p[2]!=panel.page || panel.page>=8) return;
    memcpy(panel.staging+128*panel.page,p+3,128);
    if (++panel.page<8) return;
    if (!lcdAt || millis()-lcdAt>=2000) panel.valid=false;
    memcpy(panel.next,panel.staging,1024);
    panel.waiting=true;
    panel.received=millis();
    lcdCount=0;
}
static void lcd_enqueue(int x,int y,const uint8_t *data,int n) {
    if (s_paused || !s_bus || y>=135 || n<1 || x+n>240) return;
    bool found=false;
    for(int i=0;i<s_ndev;i++) if(s_dev[i].chip==CH_UNITLCD) found=true;
    if(!found) return;
    if (panel.waiting || panel.drawing || panel.valid) lcd_reset();
    if(lcdCount==16) { ++lcdLost; return; }
    LcdRow &r=lcdQueue[(lcdHead+lcdCount++)%16];
    r.y=y; r.x=x; r.n=n; memcpy(r.data,data,n);
    lcdLast=millis();
}
static bool lcd_write(Dev &d,const LcdRow &r,int height=1) {
    uint8_t space=0;
    if(!hub_select(d.ch) || !rdreg(d.addr,0x09,&space,1) || space<(height==2?6:4)) return false;
    const uint8_t end=r.x+r.n-1;
    int runs=1;
    for(int i=1;i<r.n && runs<=4;i++) runs+=r.data[i]!=r.data[i-1];
    if(runs<=4) {
        for(int i=0,j;i<r.n;i=j) {
            for(j=i+1;j<r.n && r.data[j]==r.data[i];j++) {}
            uint8_t c[]={0x69,uint8_t(r.x+i),r.y,uint8_t(r.x+j-1),uint8_t(r.y+height-1),r.data[i]};
            if(!wr(d.addr,c,6)) return false;
        }
        return true;
    }
    uint8_t col[]={0x2A,r.x,end}, row[]={0x2B,r.y,uint8_t(r.y+height-1)};
    if(!wr(d.addr,col,3) || !wr(d.addr,row,3)) return false;
    // Unit LCD WRITE_RLE_8: (count, RGB332) pairs. Keep photographic
    // rows raw when compression would grow them or exceed one transaction.
    uint8_t pixels[121]={0x49};
    int used=1;
    for(int i=0,j;i<r.n;i=j) {
        if(used+2>121 || used+2>=r.n+1) { used=0; break; }
        for(j=i+1;j<r.n && r.data[j]==r.data[i];j++) {}
        pixels[used++]=j-i;
        pixels[used++]=r.data[i];
    }
    if(used) {
        if (height==2 && used<=61) {
            memcpy(pixels+used,pixels+1,used-1);
            return wr(d.addr,pixels,used*2-1);
        }
        for(int i=0;i<height;++i) if(!wr(d.addr,pixels,used)) return false;
        return true;
    }
    pixels[0]=0x41;
    for(int i=0;i<height;++i) for(int x=0;x<r.n;x+=120) {
        int n=r.n-x>120?120:r.n-x;
        memcpy(pixels+1,r.data+x,n);
        if(!wr(d.addr,pixels,n+1)) return false;
    }
    return true;
}
static bool lcd_map_step(Dev &d) {
    if (!panel.drawing) {
        if (!panel.waiting) return false;
        panel.waiting=false;
        if (panel.valid && lcdAt && millis()-lcdAt<2000 && !memcmp(panel.shown,panel.next,1024)) {
            lcdAt=millis();
            return false;
        }
        memcpy(panel.active,panel.next,1024);
        panel.drawing=true;
        panel.line=0;
        if (!panel.valid) {
            // The 2:1 map leaves seven rows above and eight below.
            uint8_t clear[]={0x69,0,0,239,6,0};
            if (!hub_select(d.ch) || !wr(d.addr,clear,6)) { panel.drawing=false; panel.waiting=true; return false; }
            clear[2]=127; clear[4]=134;
            if (!wr(d.addr,clear,6)) { panel.drawing=false; panel.waiting=true; return false; }
        }
    }
    while (panel.line<64) {
        int y=panel.line, mask=1<<(y&7);
        const uint8_t *src=panel.active+(y/8)*128, *old=panel.shown+(y/8)*128;
        int left=0,right=127;
        if (panel.valid) {
            while(left<=right && !((src[left]^old[left])&mask)) ++left;
            if(left>right) { ++panel.line; continue; }
            while(right>left && !((src[right]^old[right])&mask)) --right;
        }
        // Inverse nearest-neighbour boundaries, identical to the S3 fallback.
        const int top=(y*120+31)/64, height=((y+1)*120+31)/64-top;
        LcdRow &r=lcdQueue[0]; // no regular rows while a map owns the panel
        r.y=7+top;
        r.x=(left*240+63)/128;
        r.n=((right+1)*240+63)/128-r.x;
        for(int x=0;x<r.n;x++) {
            const int mx=(2*(x+r.x)+1)*128/480, dx=mx-64, dy=y-32;
            r.data[x]=!(src[mx]&mask) ? 0 : dx*dx+dy*dy<=25 ? 0xfc : 0x1f;
        }
        if (!lcd_write(d,r,height)) return false;
        lcdDone+=height;
        ++panel.line;
        return true;
    }
    memcpy(panel.shown,panel.active,1024);
    ++panel.frames;
    panel.valid=true;
    panel.drawing=false;
    return false;
}
bool grove_lcd_pending() { return lcdCount || panel.waiting || panel.drawing; }
static void lcd_flush() {
    if (panel.drawing || panel.waiting) {
        if (!s_bus || millis()-panel.received>2000) { lcd_reset(); return; }
        for (int i=0;i<s_ndev;i++) {
            Dev &d=s_dev[i];
            if (!d.ready || d.chip!=CH_UNITLCD) continue;
            uint32_t start=micros();
            while (lcd_map_step(d)) {
                lcdAt=millis();
                d.cal.out.part=0xffff; d.cal.out.drawn=0;
                if (micros()-start>=2000) break;
            }
            return;
        }
        lcd_reset();
        return;
    }
    if(!lcdCount) return;
    if(!s_bus || millis()-lcdLast>500) { lcdLost+=lcdCount; lcdCount=0; return; }
    for(int i=0;i<s_ndev;i++) {
        Dev &d=s_dev[i];
        if(!d.ready || d.chip!=CH_UNITLCD) continue;
        uint32_t begin=micros();
        do {
            const LcdRow &a=lcdQueue[lcdHead], &b=lcdQueue[(lcdHead+1)%16];
            int n=lcdCount>=2 && b.y==a.y+1 && b.x==a.x && b.n==a.n && !memcmp(a.data,b.data,a.n) ? 2 : 1;
            if(!lcd_write(d,a,n)) return;
            lcdHead=(lcdHead+n)%16; lcdCount-=n; lcdDone+=n;
            lcdAt=millis();
            d.cal.out.part=0xffff; d.cal.out.drawn=0;
        } while(lcdCount && micros()-begin<2000);
        return;
    }
}
static char s_frameTitle[24];
static uint32_t glassClockAt;
static bool glass_panel(const Dev &d) {
    return d.chip == CH_GLASS || d.chip == CH_SSD1309 || d.chip == CH_SSD1315;
}
// The S3 refreshes an explicit clock selection every two seconds.
// During cold start or a display restart, show the eye instead of stale UTC.
static bool glass_eye(const Dev &d) {
    return glass_panel(d) && (!glassClockAt || millis()-glassClockAt > 3500) &&
        (!strcmp(s_show,"OUI SPY|RECON") || !strncmp(s_show,"RECON|",6));
}
static void glass_rx(const uint8_t *p)
{
    if (!p[2]) { s_frameSeq = p[1]; s_nextPage = 0; }
    if (p[1] != s_frameSeq || p[2] != s_nextPage || s_nextPage >= 8) return;
    memcpy(s_stageFrame + 128 * s_nextPage, p + 3, 128);
    if (++s_nextPage != 8) return;
    /* Never restart a slow display partway through an image. */
    for (int i = 0; i < s_ndev; ++i) {
        const Dev &d = s_dev[i];
        if ((d.chip == CH_GLASS || d.chip == CH_SSD1309 || d.chip == CH_SSD1315 || d.chip == CH_SH1107)
            && d.ready && d.cal.out.part > 0 && d.cal.out.part != 0xFFFF &&
            s_frameAt && millis() - s_frameAt < 3500) return;
    }
    memcpy(s_frame, s_stageFrame, sizeof s_frame);
    memcpy(s_frameTitle, p + 131, sizeof s_frameTitle - 1);
    glassClockAt = 0;
    s_frameAt = millis();
}
static bool glass_live(const Dev &d)
{
    return (d.chip == CH_GLASS || d.chip == CH_SSD1309 || d.chip == CH_SSD1315 || d.chip == CH_SH1107)
        && s_frameAt && millis() - s_frameAt < (glass_panel(d) && strcmp(s_frameTitle,"BOOT") ? 1800u : 4500u);
}
static uint16_t screen_hash(const Dev &d)
{
    if (glass_live(d)) return hash16((const char *)s_frame, sizeof s_frame);
    return show_hash(glass_eye(d) ? "BOOT|EYE" : s_show) ^ (glass_panel(d) ? glassMount : 0);
}

/* M5GFX Panel_M5UnitGlass stores one vertical byte per column. Commit only after page 7. */
static bool glass_page(const Dev &d, const uint8_t *src, int page)
{
    if (d.chip == CH_GLASS) {
        for (int x = 0; x < 128; x++) {
            const uint8_t b[] = {0x90, (uint8_t)x, 0, src[x]};
            if (!wr(d.addr, b, sizeof b)) return false;
        }
        const uint8_t draw[] = {0xB0, 0, (uint8_t)(8 * page), 128, 8, 1};
        if (!wr(d.addr, draw, sizeof draw)) return false;
        if (page != 7) return true;
        delay(5);
        return wreg(d.addr, 0x10, 1);
    }
    const uint8_t c[] = {0x21, 0, 127, 0x22, (uint8_t)page, (uint8_t)page};
    if (!oled_cmds(d.addr, c, sizeof c)) return false;
    uint8_t data[65] = {0x40};
    for (int x = 0; x < 128; x += 64) {
        memcpy(data + 1, src + x, 64);
        if (!wr(d.addr, data, sizeof data)) return false;
    }
    return true;
}

/* The OLED unit's SH1107 and the Mini OLED's SSD1315 set up as M5GFX sets them (its init lists). */
static bool oled_setup(Dev &d)
{
    static const uint8_t k_sh1107[] = { 0xAE, 0x40, 0xEE, 0x20, 0xDC, 0x00, 0xD5, 0x50, 0xA8, 0x7F, 0xD3, 0x00, 0xAD, 0x8B,
                                        0xA0, 0xC0, 0xD9, 0x20, 0xDB, 0x35, 0xA4, 0x81, 0x80, 0xDA, 0x12, 0xA6, 0xAF };
    static const uint8_t k_ssd1315[] = { 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x20, 0x00, 0xA0, 0xC0, 0xDB,
                                         0x10, 0xA4, 0x2E, 0x8D, 0x14, 0xAF, 0x81, 0x80, 0xD9, 0x11, 0xDA, 0x12, 0xA6 };
    d.cal.out.drawn = 0;
    d.cal.out.part = 0;
    return d.chip == CH_SH1107 ? oled_cmds(d.addr, k_sh1107, sizeof k_sh1107) : oled_cmds(d.addr, k_ssd1315, sizeof k_ssd1315);
}

/* The text as a picture for this screen: the OLED unit is 128 x 64 on its side (M5GFX's window, 64 x
 * 128 at column 32), the Mini OLED 72 x 40. */
static void oled_render(const Dev &d, mono_t *m)
{
    m->fb = s_fb;
    if (glass_eye(d)) {
        m->w = 128;
        m->h = 64;
        memset(s_fb,0,sizeof s_fb);
        for (int y=0; y<ICON_EYE_H; ++y) for (int x=0; x<ICON_EYE_W; ++x) {
            if (k_icon_eye[y*ICON_EYE_W+x] >= 7)
                mono_fill(m,(128-ICON_EYE_W)/2+x,(64-ICON_EYE_H)/2+y,1,1);
        }
        return;
    }
    m->w = d.chip == CH_SSD1315 ? 72 : 128;
    m->h = d.chip == CH_SSD1315 ? 40 : 64;
    mono_render(m, s_show);
}

/* Shared 0x3C text fits the Mini window. Clear the rest of Glass2 as well. */
static bool oled_page(const Dev &d, const mono_t *m, int p)
{
    if (d.chip == CH_GLASS || d.chip == CH_SSD1309 || d.chip == CH_SSD1315) {
        uint8_t row[128] = {};
        const int left = (128 - m->w) / 2;
        const bool flipX = glassMount == 1 || glassMount == 2;
        if (p * 8 < m->h) for (int x = 0; x < m->w; ++x)
            for (int k = 0; k < 8; ++k) {
                const int y = p * 8 + k;
                if (mono_px(m, flipX ? m->w-1-x : x, glassMount >= 2 ? m->h-1-y : y))
                    row[left + x] |= 1u << k;
            }
        return glass_page(d, row, p);
    }
    uint8_t b[65] = {0x40};
    for (int x = 0; x < 64; x++)
        for (int k = 0; k < 8; k++)
            if (mono_px(m, p * 8 + k, 63 - x)) b[x + 1] |= 1u << k;
    const uint8_t c[] = {(uint8_t)(0xB0 | p), 0x12, 0};
    return oled_cmds(d.addr, c, 3) && wr(d.addr, b, sizeof b);
}

/* The LCD unit (240 x 135 turned, its own commands, M5GFX's Panel_M5UnitLCD): each block of the text a
 * filled rectangle (0x69: x0 y0 x1 y1 and an RGB332 colour), sent LCD_RECTS a pass from the one after
 * the last sent. */
struct LcdPass {
    uint8_t a;
    int skip, sent;
    bool ok;
};
static void lcd_rect(void *ctx, int x, int y, int w, int h)
{
    LcdPass *p = (LcdPass *)ctx;
    if (p->skip > 0) {
        p->skip--;
        return;
    }
    if (!p->ok || p->sent >= LCD_RECTS) {
        p->sent++;                              /* counted: more to come */
        return;
    }
    const uint8_t c[6] = { 0x69, (uint8_t)x, (uint8_t)y, (uint8_t)(x + w - 1), (uint8_t)(y + h - 1), 0xFF };
    p->ok = wr(p->a, c, 6);
    p->sent++;
}

/* One step of putting the text on a screen: true while there is more to send. */
static bool screen_step(Dev &d, bool *ok)
{
    Out &o = d.cal.out;
    if (d.chip==CH_UNITLCD && lcdAt && millis()-lcdAt<4500) return false;
    uint16_t h = screen_hash(d);
    if (h != o.drawn) {                         /* new text: from the top */
        o.drawn = h;
        o.part = 0;
    }
    if (o.part == 0xFFFF) return false;
    *ok = true;
    if (d.chip == CH_UNITLCD) {
        uint8_t free = 0;
        if (!rdreg(d.addr, 0x09, &free, 1)) return *ok = false;
        if (free < LCD_RECTS + 2) return true;  /* still drawing the last: next pass */
        if (o.part == 0) {                      /* cleared, black */
            const uint8_t c[6] = { 0x69, 0, 0, 239, 134, 0x00 };
            if (!wr(d.addr, c, 6)) return *ok = false;
        }
        LcdPass p = { d.addr, o.part, 0, true };
        mono_draw(s_show, 240, 135, lcd_rect, &p);
        if (!p.ok) return *ok = false;
        o.part = p.sent > LCD_RECTS ? (uint16_t)(o.part + LCD_RECTS) : 0xFFFF;
        return o.part != 0xFFFF;
    }
    mono_t m;
    int pages = d.chip == CH_SH1107 ? 16 : 8;
    if (glass_live(d) && d.chip == CH_SH1107) {
        mono_t app = {s_frame, 128, 64};
        if (!oled_page(d, &app, o.part)) return *ok = false;
    } else if (glass_live(d)) {
        if (!glass_page(d, s_frame + 128 * o.part, o.part)) return *ok = false;
    } else {
        oled_render(d, &m);
        if (!oled_page(d, &m, o.part)) return *ok = false;
    }
    o.part = o.part + 1 >= pages ? 0xFFFF : (uint16_t)(o.part + 1);
    return o.part != 0xFFFF;
}

/* The text a JSON line can carry as it is: quotes, backslashes and control characters as spaces. */
static void plain(char *t)
{
    for (; *t; t++)
        if (*t == '"' || *t == '\\' || (uint8_t)*t < 0x20) *t = ' ';
}

#include "paj7620_regs.h"

static bool gesture_begin(uint8_t a)
{
    // Only after identifying the chip. A PaHub can share this address.
    for (const auto &r : paj_initialize)
        if (!wreg(a, r[0], r[1])) return false;
    for (const auto &r : paj_gesture)
        if (!wreg(a, r[0], r[1])) return false;
    uint8_t flags[2];
    return rdreg(a, 0x43, flags, 2);  // clear startup flags
}

// M5Stack's U127 orientation with the library's default vertical flip.
static const char *gesture_name(uint16_t bits)
{
    static const char *const names[] = {
        "UP", "DOWN", "LEFT", "RIGHT", "FORWARD", "BACKWARD", "CLOCKWISE", "COUNTERCLOCKWISE", "WAVE"
    };
    bits &= 0x1ff;
    if (bits & 0x100) return names[8];
    if (bits & 0xf0) bits &= 0xf0;  // prefer depth and rotation to accompanying swipes
    if (!bits || (bits & (bits - 1))) return nullptr;
    return names[__builtin_ctz((unsigned)bits)];
}

static bool setup_dev(Dev &d)
{
    uint32_t now = millis();
    d.stage = 0;
    switch (d.chip) {
    case CH_PAJ7620: return gesture_begin(d.addr);
    case CH_BMP280: case CH_BME280: return bmp_setup(d);
    case CH_QMP6988: return qmp_setup(d);
    case CH_SGP30:                              /* IAQ init (10 ms at most): 400 / 0 for its first 15 s */
        d.flatAt = 0;
        d.okAt = now;
        return wr2(d.addr, 0x2003) && (delay(11), true);
    case CH_SCD4X:                              /* stopped, whatever it was doing, and started half a second on (read_dev) */
        wr2(d.addr, 0x3F86);
        d.stage = 1;
        d.stageAt = d.okAt = now;
        return true;
    case CH_BH1750: return wr1(d.addr, 0x01) && wr1(d.addr, 0x10);                /* on, 1 lx, continuous */
    case CH_TCS34725:
        wreg(d.addr, 0x80 | 0x01, 0xD5);        /* 101 ms integration */
        wreg(d.addr, 0x80 | 0x0F, 0x01);        /* gain 4x */
        wreg(d.addr, 0x80 | 0x00, 0x01);        /* on */
        delay(3);
        return wreg(d.addr, 0x80 | 0x00, 0x03); /* on and measuring */
    case CH_MPU6886:
        wreg(d.addr, 0x6B, 0x80);               /* reset */
        delay(20);
        wreg(d.addr, 0x6B, 0x01);               /* the best clock */
        wreg(d.addr, 0x1C, 0x10);               /* +-8 g */
        return wreg(d.addr, 0x1B, 0x18);        /* +-2000 deg/s */
    case CH_QMC5883L:
        wreg(d.addr, 0x0B, 0x01);               /* set / reset period, as the datasheet asks */
        return wreg(d.addr, 0x09, 0x1D);        /* continuous, 200 Hz, 8 G, oversampling 512 */
    case CH_VL53L0X:
        s_tof0.setBus(&Wire);
        s_tof0.setTimeout(50);
        if (!s_tof0.init()) return false;
        s_tof0.startContinuous(0);              /* back to back, ~33 ms each */
        return s_tof0.last_status == 0;
    case CH_VL53L1X:
        s_tof1.setBus(&Wire);
        s_tof1.setTimeout(50);
        if (!s_tof1.init()) return false;
        s_tof1.setDistanceMode(VL53L1X::Long);  /* up to 4 m, as M5Stack's ToF4M example */
        s_tof1.setMeasurementTimingBudget(50000);
        s_tof1.startContinuous(50);
        d.okAt = now;
        return s_tof1.last_status == 0;
    case CH_ADS1100: return wr1(d.addr, 0x0C);  /* continuous, 8 a second (16 bits), gain 1 */
    case CH_ADS1115:
        d.cal.ads.k = d.cal.ads.meter ? meter_k(d.cal.ads.ee) : 1;
        return true;
    case CH_MLX90640: return mlx_setup(d);
    case CH_THERMAL2: return t2_setup(d);
    case CH_STHS34PF80: return wreg(d.addr, 0x20, 0x15);   /* CTRL1: block data update, 4 Hz (presence and motion run at it) */
    case CH_SH1107: case CH_SSD1315: case CH_SSD1309: return oled_setup(d);
    case CH_GLASS:
        d.cal.out = {};
        /* M5Stack UNIT_GLASS setup: reset both inversions and clear the buffer. */
        return wreg(d.addr, 0x60, 0) && wreg(d.addr, 0xA0, 0) && wreg(d.addr, 0, 1);
    case CH_UNITLCD:                            /* landscape, reduced initial backlight load */
        d.cal.out.drawn = 0;
        d.cal.out.part = 0;
        return wreg(d.addr, 0x22, 96) && wreg(d.addr, 0x36, 1);
    case CH_DIGICLOCK:
        d.cal.out.drawn = 0;
        return wreg(d.addr, 0x30, 8);           /* brightness 0-8 */
    default: return true;                       /* nothing to set up, or named only */
    }
}

/* ------------------------------------------------------------- reading */
static bool fmt_ok(int n, size_t cap) { return n > 0 && (size_t)n < cap; }

/* The radar kit's reading as a line: what it knows, nothing it does not (grove_radar.h). Its length, or 0
 * when it would not fit. pre: the line's start ({"s":"mr60","a":110, and its hub channel). */
static int radar_line(const grove_radar_t *r, const char *pre, char *j, size_t cap)
{
    int n = 0;
#define ADD(...)                                                     \
    do {                                                             \
        int k = snprintf(j + n, cap - (size_t)n, __VA_ARGS__);       \
        if (k < 0 || (size_t)(n + k) >= cap) return 0;               \
        n += k;                                                      \
    } while (0)
    ADD("%s,\"id\":\"%02X%02X%02X\",\"pres\":%d", pre, r->id[0], r->id[1], r->id[2], r->pres > 0 ? 1 : 0);
    if (!isnan(r->dist)) ADD(",\"dist\":%.2f", r->dist);
    if (!isnan(r->hr)) ADD(",\"hr\":%.0f", r->hr);
    if (!isnan(r->br)) ADD(",\"br\":%.0f", r->br);
    if (r->n >= 0) ADD(",\"n\":%d", r->n);
    if (r->lux >= 0) ADD(",\"lux\":%ld", (long)r->lux);
    if (r->ntg > 0) {
        ADD(",\"tg\":[");
        for (int i = 0; i < r->ntg; i++) ADD("%s[%.2f,%.2f,%.2f]", i ? "," : "", r->tg[i][0], r->tg[i][1], r->tg[i][2]);
        ADD("]");
    }
    ADD(",\"rng\":%.1f,\"fov\":%.0f,\"vr\":%.1f}", r->rng, r->fov, r->vr);
#undef ADD
    return n;
}

/* How often each is read (a two-step read's second step: when its answer is ready). */
static uint32_t every(const Dev &d)
{
    switch (d.chip) {
    case CH_MR60: return 100;                   /* the radar kit: ten a second */
    case CH_PAJ7620: return 30;
    case CH_JOYSTICK: return 100;
    case CH_SONIC: return d.stage ? 120 : FAST_MS;   /* its answer 120 ms after it is asked (M5Unit-Sonic) */
    case CH_ADS1115: return d.stage ? 10 : 500;      /* a conversion at 128 a second: 8 ms */
    case CH_SCD4X: return d.stage ? 100 : READ_MS;
    case CH_VL53L0X: case CH_VL53L1X: case CH_MPU6886: case CH_QMC5883L: case CH_TCS34725: case CH_STHS34PF80:
    case CH_SCALES:
        return FAST_MS;
    case CH_MLX90614: case CH_NCIR2: case CH_KMETER: return 500;
    case CH_SH1107: case CH_SSD1315: case CH_SSD1309:
        if (glass_live(d) && (d.cal.out.part != 0xFFFF || d.cal.out.drawn != screen_hash(d))) return s_ndev == 1 ? 2 : 12;
        return d.cal.out.part != 0xFFFF || d.cal.out.drawn != screen_hash(d) ? PAGE_MS : 1000;
    case CH_GLASS: case CH_UNITLCD:
        if (d.chip==CH_UNITLCD && lcdAt && millis()-lcdAt<4500) return 1000;
        return d.cal.out.part != 0xFFFF || d.cal.out.drawn != screen_hash(d) ? PAGE_MS : 1000;
    case CH_4RELAY: case CH_PCA9554: case CH_8SERVOS: case CH_ROLLER: return 500;
    case CH_ATECC608: return 5000;              /* woken each time: no more than it needs */
    case CH_SGP30: case CH_BM8563: case CH_ADS1100: case CH_MLX90640: case CH_THERMAL2: return 1000;
    default: return READ_MS;
    }
}

/* Two BCD digits, or -1 past hi. */
static int bcd(uint8_t v, int hi)
{
    int t = v >> 4, o = v & 0x0F;
    return t > 9 || o > 9 || t * 10 + o > hi ? -1 : t * 10 + o;
}

/* One reading of d, sent as a line. True: read, or nothing due yet; false: a failure. */
static bool read_dev(Dev &d, uint32_t now, char *j, size_t cap)
{
    uint8_t b[14];
    int a = d.addr, n = 0;
    char pre[48];                               /* {"s":"sht30","a":68 and, behind a hub, its channel */
    if (d.ch == DIRECT) snprintf(pre, sizeof pre, "{\"s\":\"%s\",\"a\":%d", k_chip[d.chip], a);
    else snprintf(pre, sizeof pre, "{\"s\":\"%s\",\"a\":%d,\"ch\":%d", k_chip[d.chip], a, d.ch);
    switch (d.chip) {
    case CH_SHT3X:
    case CH_SHT4X: {
        bool four = d.chip == CH_SHT4X;
        if (!(four ? wr1(a, 0xFD) : wr2(a, 0x2400))) return false;
        delay(four ? 10 : 16);
        if (!rd(a, b, 6) || !words_ok(b, 2)) return false;
        float t = -45 + 175.0f * be16(b) / 65535.0f;
        float h = four ? -6 + 125.0f * be16(b + 3) / 65535.0f : 100.0f * be16(b + 3) / 65535.0f;
        if (h < 0) h = 0;
        if (h > 100) h = 100;
        n = snprintf(j, cap, "%s,\"t\":%.2f,\"h\":%.1f}", pre, t, h);
        break;
    }
    case CH_BMP280:
    case CH_BME280: {
        bool hum = d.chip == CH_BME280;
        uint8_t m;
        if (!rdreg(a, 0xF4, &m, 1)) return false;
        if ((m & 3) != 3) {                     /* out of normal mode: reset by a dip in its supply */
            d.ready = false;                    /* set up again on the next read */
            return false;
        }
        if (!rdreg(a, 0xF7, b, hum ? 8 : 6)) return false;
        const Bmp &k = d.cal.bmp;
        int32_t adcP = (int32_t)(b[0] << 12 | b[1] << 4 | b[2] >> 4), adcT = (int32_t)(b[3] << 12 | b[4] << 4 | b[5] >> 4);
        if (adcT == 0x80000) return false;      /* not measured yet */
        /* Bosch's integer compensation (BMP280 / BME280 datasheets) */
        int32_t v1 = ((((adcT >> 3) - ((int32_t)k.T1 << 1))) * k.T2) >> 11;
        int32_t v2 = (((((adcT >> 4) - (int32_t)k.T1) * ((adcT >> 4) - (int32_t)k.T1)) >> 12) * k.T3) >> 14;
        int32_t tf = v1 + v2;
        float t = ((tf * 5 + 128) >> 8) / 100.0f;
        int64_t p1 = (int64_t)tf - 128000, p2 = p1 * p1 * k.P6;
        p2 += (p1 * k.P5) << 17;
        p2 += (int64_t)k.P4 << 35;
        p1 = ((p1 * p1 * k.P3) >> 8) + ((p1 * k.P2) << 12);
        p1 = (((int64_t)1 << 47) + p1) * k.P1 >> 33;
        if (!p1) return false;
        int64_t p = 1048576 - adcP;
        p = (((p << 31) - p2) * 3125) / p1;
        int64_t q1 = ((int64_t)k.P9 * (p >> 13) * (p >> 13)) >> 25, q2 = ((int64_t)k.P8 * p) >> 19;
        p = ((p + q1 + q2) >> 8) + ((int64_t)k.P7 << 4);
        float hpa = (float)p / 25600.0f;
        if (hpa < 300 || hpa > 1100 || t < -40 || t > 85) return false;
        if (hum) {
            int32_t adcH = (int32_t)(b[6] << 8 | b[7]);
            int32_t x = tf - 76800;
            x = (((((adcH << 14) - ((int32_t)k.H4 << 20) - ((int32_t)k.H5 * x)) + 16384) >> 15) *
                 (((((((x * k.H6) >> 10) * (((x * k.H3) >> 11) + 32768)) >> 10) + 2097152) * k.H2 + 8192) >> 14));
            x = x - (((((x >> 15) * (x >> 15)) >> 7) * k.H1) >> 4);
            x = x < 0 ? 0 : x > 419430400 ? 419430400 : x;
            n = snprintf(j, cap, "%s,\"t\":%.2f,\"p\":%.2f,\"h\":%.1f}", pre, t, hpa, (x >> 12) / 1024.0f);
        } else {
            n = snprintf(j, cap, "%s,\"t\":%.2f,\"p\":%.2f}", pre, t, hpa);
        }
        break;
    }
    case CH_QMP6988: {
        uint8_t m;
        if (!rdreg(a, 0xF4, &m, 1)) return false;
        if ((m & 3) != 3) {                     /* out of normal mode: reset; set up again */
            d.ready = false;
            return false;
        }
        if (!rdreg(a, 0xF7, b, 6)) return false;
        const Qmp &q = d.cal.qmp;
        float dp = (float)((int32_t)(b[0] << 16 | b[1] << 8 | b[2]) - 8388608);
        float dt = (float)((int32_t)(b[3] << 16 | b[4] << 8 | b[5]) - 8388608);
        float tr = q.a0 + q.a1 * dt + q.a2 * dt * dt;          /* 1/256 degree C */
        float pr = q.b00 + q.bt1 * tr + q.bp1 * dp + q.b11 * tr * dp + q.bt2 * tr * tr + q.bp2 * dp * dp +
                   q.b12 * dp * tr * tr + q.b21 * dp * dp * tr + q.bp3 * dp * dp * dp;   /* Pa */
        float t = tr / 256.0f, hpa = pr / 100.0f;
        if (hpa < 300 || hpa > 1100 || t < -40 || t > 85) return false;
        n = snprintf(j, cap, "%s,\"t\":%.2f,\"p\":%.2f}", pre, t, hpa);
        break;
    }
    case CH_DHT12: {
        if (!rdreg(a, 0x00, b, 5) || (uint8_t)(b[0] + b[1] + b[2] + b[3]) != b[4]) return false;
        float h = b[0] + b[1] * 0.1f, t = b[2] + (b[3] & 0x7F) * 0.1f;
        if (b[3] & 0x80) t = -t;
        n = snprintf(j, cap, "%s,\"t\":%.1f,\"h\":%.1f}", pre, t, h);
        break;
    }
    case CH_SGP30: {
        /* a measurement takes 12 ms at most (delay(13): 12 to 13 ms); one still going says nothing, so
         * it is read again a moment later before it counts as a failure */
        if (!wr2(a, 0x2008)) return false;
        delay(13);
        if (!rd(a, b, 6)) {
            delay(3);
            if (!rd(a, b, 6)) return false;
        }
        if (!words_ok(b, 2)) return false;
        unsigned co2 = be16(b), voc = be16(b + 3);
        /* 400 / 0 is what it says for 15 s after its IAQ init; for a minute on end, it was reset (a dip
         * in its supply) and wants that init again */
        if (co2 == 400 && voc == 0) {
            if (!d.flatAt) d.flatAt = now ? now : 1;
            else if (now - d.flatAt > 60000) d.ready = false;
        } else {
            d.flatAt = 0;
        }
        /* those 15 s (at its start, and again after that init) are no reading: the line says how long
         * until one instead, {"s":"sgp30","a":88,"warmup":12} (seconds), with a second's grace for its
         * clock against ours while it still says 400 / 0. now is this pass's, taken before an init
         * in the same pass. */
        int32_t since = (int32_t)(now - d.okAt);
        if (since < 0) since = 0;
        if (co2 == 400 && voc == 0 && since < WARM_MS + 1000) {
            int left = since < WARM_MS ? (int)((WARM_MS - since + 999) / 1000) : 1;
            n = snprintf(j, cap, "%s,\"warmup\":%d}", pre, left);
        } else {
            n = snprintf(j, cap, "%s,\"eco2\":%u,\"tvoc\":%u}", pre, co2, voc);
        }
        break;
    }
    case CH_SCD4X: {
        if (d.stage) {                          /* stopped by its set up: started half a second on */
            if (now - d.stageAt < 500) return true;
            d.stage = 0;
            if (!wr2(a, 0x21B1)) return false;  /* periodic, every 5 s */
            d.okAt = now;
            return true;
        }
        if (!wr2(a, 0xE4B8)) return false;      /* data ready? */
        delay(1);
        if (!rd(a, b, 3) || !words_ok(b, 1)) return false;
        if (!(be16(b) & 0x07FF)) {
            if (now - d.okAt < 12000) return true;   /* not yet: no line, no failure */
            d.ready = false;                    /* due every 5 s and none for 12: it stopped measuring (reset); set up again */
            return false;
        }
        if (!wr2(a, 0xEC05)) return false;
        delay(1);
        if (!rd(a, b, 9) || !words_ok(b, 3)) return false;
        d.okAt = now;
        float t = -45 + 175.0f * be16(b + 3) / 65535.0f, h = 100.0f * be16(b + 6) / 65535.0f;
        n = snprintf(j, cap, "%s,\"co2\":%u,\"t\":%.1f,\"h\":%.1f}", pre, be16(b), t, h);
        break;
    }
    case CH_PAJ7620: {
        if (!rdreg(a, 0x43, b, 2)) return false;
        const char *name = gesture_name(b[0] | (uint16_t)b[1] << 8);
        if (!name) return true;
        // Sequence distinguishes repeated swipes even within the normal deduplication window.
        n = snprintf(j, cap, "%s,\"gest\":\"%s\",\"gcnt\":%u}", pre, name, (unsigned)++d.seq);
        break;
    }
    case CH_BH1750: {
        if (!rd(a, b, 2)) return false;
        n = snprintf(j, cap, "%s,\"lux\":%.1f}", pre, be16(b) / 1.2f);
        break;
    }
    case CH_MLX90614: {
        uint16_t o, t;
        if (!mlx_word(a, 0x07, &o) || !mlx_word(a, 0x06, &t) || (o & 0x8000) || (t & 0x8000)) return false;
        float obj = o * 0.02f - 273.15f, amb = t * 0.02f - 273.15f;
        if (obj < -70 || obj > 380 || amb < -40 || amb > 125) return false;
        n = snprintf(j, cap, "%s,\"obj\":%.2f,\"amb\":%.2f}", pre, obj, amb);
        break;
    }
    case CH_NCIR2: {                            /* the object's temperature, hundredths of a degree */
        if (!rdreg(a, 0x00, b, 2)) return false;
        int raw = le16s(b);
        if (raw == INT16_MIN) return true;      /* nothing measured yet */
        float obj = raw / 100.0f;
        if (obj < -70 || obj > 380) return false;
        n = snprintf(j, cap, "%s,\"obj\":%.2f}", pre, obj);
        break;
    }
    case CH_VL53L0X: {                          /* measuring back to back: the newest, waited for 50 ms at most */
        uint16_t mm = s_tof0.readRangeContinuousMillimeters();
        if (s_tof0.timeoutOccurred() || s_tof0.last_status) return false;
        n = snprintf(j, cap, "%s,\"mm\":%d}", pre, mm >= 8190 ? -1 : (int)mm);   /* 8190 and up: nothing in range */
        break;
    }
    case CH_VL53L1X: {
        if (!s_tof1.dataReady()) {
            if (s_tof1.last_status) return false;
            return now - d.okAt < 1000;         /* one every 50 ms: none for a second is a failure */
        }
        s_tof1.read(false);
        if (s_tof1.last_status) return false;
        d.okAt = now;
        uint8_t st = s_tof1.ranging_data.range_status;
        if (st == VL53L1X::HardwareFail) return false;
        bool in = st == VL53L1X::RangeValid || st == VL53L1X::RangeValidMinRangeClipped || st == VL53L1X::RangeValidNoWrapCheckFail;
        n = snprintf(j, cap, "%s,\"mm\":%d}", pre, in ? (int)s_tof1.ranging_data.range_mm : -1);
        break;
    }
    case CH_SONIC: {
        if (!d.stage) {                         /* asked to measure: the answer 120 ms on */
            if (!wr1(a, 0x01)) return false;
            d.stage = 1;
            d.stageAt = now;
            return true;
        }
        if (now - d.stageAt < 120) return true;
        d.stage = 0;
        if (!rd(a, b, 3)) return false;
        uint32_t um = (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2];   /* micrometres; past 4.5 m: nothing in range */
        n = snprintf(j, cap, "%s,\"mm\":%ld}", pre, um > 4500000UL ? -1L : (long)(um / 1000));
        break;
    }
    case CH_JOYSTICK: {
        if (!rd(a, b, 3) || b[2] > 1) return false;
        n = snprintf(j, cap, "%s,\"jx\":%u,\"jy\":%u,\"btn\":%u}", pre, b[0], b[1], b[2]);
        break;
    }
    case CH_BM8563: {
        if (!rdreg(a, 0x02, b, 7)) return false;
        /* seconds (bit 7: it lost power since it was set), minutes, hours, day, weekday, month (bit 7: the
         * 1900s, as M5Unit-RTC writes it), year */
        int ss = bcd(b[0] & 0x7F, 59), mi = bcd(b[1] & 0x7F, 59), hh = bcd(b[2] & 0x3F, 23);
        int dd = bcd(b[3] & 0x3F, 31), mo = bcd(b[5] & 0x1F, 12), yy = bcd(b[6], 99);
        if (!(b[0] & 0x80) && ss >= 0 && mi >= 0 && hh >= 0 && dd >= 1 && mo >= 1 && yy >= 0)
            n = snprintf(j, cap, "%s,\"time\":\"%02d:%02d:%02d\",\"date\":\"%04d-%02d-%02d\"}", pre, hh, mi, ss,
                         (b[5] & 0x80 ? 1900 : 2000) + yy, mo, dd);
        else
            n = snprintf(j, cap, "%s,\"time\":\"NOT SET\"}", pre);
        break;
    }
    case CH_ADS1100: {                          /* the newest result, then the config */
        if (!rd(a, b, 3)) return false;
        if ((b[2] & 0x1F) != 0x0C) {            /* not as set up */
            d.ready = false;
            return false;
        }
        /* counts of its full scale, which is its supply: the volts are the unit's own sum (M5-ADS11XX) */
        n = snprintf(j, cap, "%s,\"adc\":%d}", pre, (int)(int16_t)be16(b));
        break;
    }
    case CH_ADS1115: {
        if (!d.stage) {                         /* one conversion: AIN0-AIN1, +-2.048 V, 128 a second */
            static const uint8_t k_go[3] = { 0x01, 0x85, 0x83 };
            if (!wr(a, k_go, 3)) return false;
            d.stage = 1;
            d.stageAt = now;
            return true;
        }
        if (now - d.stageAt < 10) return true;
        d.stage = 0;
        if (!rdreg(a, 0x00, b, 2)) return false;
        float mv = (int16_t)be16(b) * (2048.0f / 32767.0f);   /* at its inputs (M5Unit-METER's coefficient) */
        const Ads &m = d.cal.ads;
        if (m.meter == METER_V)                 /* M5Unit-METER: mV in = mV at the inputs / 0.01591895, calibrated */
            n = snprintf(j, cap, "%s,\"v\":%.3f}", pre, mv / 0.01591895f * m.k / 1000.0f);
        else if (m.meter == METER_A)            /* ... mA = mV at the inputs / 0.05, calibrated */
            n = snprintf(j, cap, "%s,\"i\":%.3f}", pre, mv / 0.05f * m.k / 1000.0f);
        else
            n = snprintf(j, cap, "%s,\"v\":%.4f}", pre, mv / 1000.0f);
        break;
    }
    case CH_TCS34725: {
        if (!rdreg(a, 0x80 | 0x20 | 0x14, b, 8)) return false;   /* clear, red, green, blue, auto-increment */
        unsigned c = b[0] | b[1] << 8, r = b[2] | b[3] << 8, g = b[4] | b[5] << 8, bl = b[6] | b[7] << 8;
        unsigned m = c ? c : 1;
        n = snprintf(j, cap, "%s,\"c\":%u,\"r\":%u,\"g\":%u,\"b\":%u,\"rgb\":\"%02X%02X%02X\"}", pre, c, r, g, bl,
                     (unsigned)(r * 255 / m > 255 ? 255 : r * 255 / m), (unsigned)(g * 255 / m > 255 ? 255 : g * 255 / m),
                     (unsigned)(bl * 255 / m > 255 ? 255 : bl * 255 / m));
        break;
    }
    case CH_MPU6886: {
        if (!rdreg(a, 0x3B, b, 14)) return false;
        float k = 8.0f / 32768.0f;
        float ax = (int16_t)be16(b) * k, ay = (int16_t)be16(b + 2) * k, az = (int16_t)be16(b + 4) * k;
        float t = (int16_t)be16(b + 6) / 326.8f + 25.0f;
        n = snprintf(j, cap, "%s,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"t\":%.1f}", pre, ax, ay, az, t);
        break;
    }
    case CH_QMC5883L: {
        if (!rdreg(a, 0x00, b, 6)) return false;
        float x = le16s(b), y = le16s(b + 2);
        float hdg = atan2f(y, x) * 57.29578f;
        if (hdg < 0) hdg += 360;
        n = snprintf(j, cap, "%s,\"hdg\":%.0f}", pre, hdg);
        break;
    }
    case CH_STHS34PF80: {                       /* TMOS PIR: someone there, something moving, its own temperature */
        uint8_t st, fs, t[2];
        if (!rdreg(a, 0x23, &st, 1)) return false;
        if (!(st & 0x04)) return true;          /* STATUS: no new sample yet */
        if (!rdreg(a, 0x25, &fs, 1) || !rdreg(a, 0x28, t, 2)) return false;   /* FUNC_STATUS; TAMBIENT, 100 a degree */
        float amb = le16s(t) / 100.0f;
        if (amb < -40 || amb > 85) return false;
        n = snprintf(j, cap, "%s,\"pres\":%d,\"mot\":%d,\"amb\":%.1f}", pre, fs >> 2 & 1, fs >> 1 & 1, amb);
        break;
    }
    case CH_SCALES: {                           /* grams, float32 little-endian, after the unit's own filter */
        if (!rdreg(a, 0x10, b, 4)) return false;
        float g;
        memcpy(&g, b, 4);
        if (!(g > -1e6f && g < 1e6f)) return false;
        n = snprintf(j, cap, "%s,\"wt\":%.1f}", pre, g);   /* "wt": "g" is the Color unit's green */
        break;
    }
    case CH_KMETER: {                           /* the probe and the unit itself, int32 little-endian hundredths */
        uint8_t err, c[4];
        if (!rdreg(a, 0x20, &err, 1) || !rdreg(a, 0x10, c, 4)) return false;
        float ti = le32s(c) / 100.0f;
        if (ti < -55 || ti > 150) return false;
        if (err) {                              /* the probe open, or shorted: the unit's own temperature still */
            n = snprintf(j, cap, "%s,\"amb\":%.2f,\"probe\":\"FAULT\"}", pre, ti);
            break;
        }
        if (!rdreg(a, 0x00, b, 4)) return false;
        float tp = le32s(b) / 100.0f;
        if (tp < -270 || tp > 1800) return false;
        n = snprintf(j, cap, "%s,\"tp\":%.2f,\"amb\":%.2f}", pre, tp, ti);
        break;
    }
    case CH_MLX90640:                           /* streams (mlx_step, the cameras' task); here only: still answering? */
        return s_mlx && lately(now, s_mlx->okAt, 3000);
    case CH_THERMAL2:                           /* streams too (t2_step) */
        return s_t2 && lately(now, s_t2->okAt, 3000);
    case CH_MR60: {                             /* the radar kit: on with each new reading, and every 2 s */
        uint8_t blk[GROVE_RADAR_LEN];
        grove_radar_t r;
        if (!rd(a, blk, GROVE_RADAR_LEN) || !grove_radar_unpack(blk, &r)) return false;
        if (d.sentAt && r.seq == d.seq && now - d.sentAt < 2000) return true;   /* nothing new: no line, no failure */
        d.seq = r.seq;
        d.sentAt = now ? now : 1;
        n = radar_line(&r, pre, j, cap);
        if (!fmt_ok(n, cap)) return false;
        send_line(j, n);
        return true;
    }
    case CH_4RELAY:                             /* relays 1-4, bits 0-3 */
        if (!rdreg(a, 0x11, b, 1)) return false;
        n = snprintf(j, cap, "%s,\"rl\":%d}", pre, b[0] & 0x0F);
        break;
    case CH_MCP4725:                            /* its output as set: 12 bits of 3.3 V */
        if (!rd(a, b, 5)) return false;
        n = snprintf(j, cap, "%s,\"vo\":%.3f}", pre, ((b[1] << 4) | (b[2] >> 4)) * 3.3f / 4095.0f);
        break;
    case CH_GP8413: {                           /* no read: what it was set to, once it was */
        if (!present(a)) return false;
        const Out &o = d.cal.out;
        if (o.set) n = snprintf(j, cap, "%s,\"vo\":%.3f,\"vo2\":%.3f,\"rng\":10}", pre, o.mv[0] / 1000.0f, o.mv[1] / 1000.0f);
        else n = snprintf(j, cap, "%s,\"rng\":10}", pre);
        break;
    }
    case CH_8SERVOS: {                          /* each pin set as a servo (mode 3): its angle */
        n = snprintf(j, cap, "%s", pre);
        for (int i = 0; i < 8 && fmt_ok(n, cap); i++) {
            uint8_t m, ang;
            if (!rdreg(a, (uint8_t)i, &m, 1)) return false;
            if (m != 3) continue;
            if (!rdreg(a, (uint8_t)(0x50 + i), &ang, 1)) return false;
            n += snprintf(j + n, cap - (size_t)n, ",\"s%d\":%u", i + 1, ang);
        }
        if (fmt_ok(n, cap)) n += snprintf(j + n, cap - (size_t)n, "}");
        break;
    }
    case CH_ROLLER: {                           /* int32 little-endian: rpm, degrees, mA in hundredths; volts in 10 mV */
        uint8_t on, mode, v[4];
        if (!rdreg(a, 0x00, &on, 1) || !rdreg(a, 0x01, &mode, 1)) return false;
        float f[4];
        static const uint8_t k_reg[4] = { 0x60, 0x90, 0xC0, 0x34 };
        for (int i = 0; i < 4; i++) {
            if (!rdreg(a, k_reg[i], v, 4)) return false;
            f[i] = (float)le32s(v);
        }
        if (!rdreg(a, 0x38, v, 4)) return false;
        static const char *const k_mode[5] = { "off", "spd", "pos", "cur", "enc" };
        n = snprintf(j, cap, "%s,\"on\":%d,\"mode\":\"%s\",\"rpm\":%.0f,\"pos\":%.1f,\"i\":%.3f,\"vin\":%.2f,\"t\":%ld}", pre,
                     on ? 1 : 0, mode <= 4 ? k_mode[mode] : "?", f[0] / 100, f[1] / 100, f[2] / 100000, f[3] / 100, (long)le32s(v));
        break;
    }
    case CH_SH1107: case CH_SSD1315: case CH_GLASS: case CH_SSD1309: case CH_UNITLCD: {   /* its text, a page or a few rectangles a pass */
        bool ok = true;
        if (screen_step(d, &ok)) return ok;     /* more to send: the line once it is all there */
        if (!ok) return false;
        char t[SHOW_MAX];
        if (d.chip==CH_UNITLCD && lcdAt && millis()-lcdAt<4500)
            { n=snprintf(j,cap,"%s,\"txt\":\"APP|LCD\",\"span\":1,\"maps\":%u,\"rows\":%u,\"lost\":%u,\"khz\":%u}",pre,panel.frames,lcdDone,lcdLost,unsigned(s_hz/1000)); break; }
        if (glass_live(d)) snprintf(t, sizeof t, "APP|%s", s_frameTitle);
        else strlcpy(t, glass_eye(d) ? "BOOT|EYE" : s_show, sizeof t);
        plain(t);
        n = snprintf(j, cap, "%s,\"txt\":\"%s\"}", pre, t);
        break;
    }
    case CH_DIGICLOCK: {                        /* its text (0x20: up to 9 characters), written when it changes */
        Out &o = d.cal.out;
        uint16_t h = show_hash(s_clockText);
        if (h != o.drawn) {
            uint8_t c[1 + 10];
            size_t k = strnlen(s_clockText, 9);
            c[0] = 0x20;
            memcpy(c + 1, s_clockText, k);
            c[1 + k] = 0;
            if (!wr(a, c, (int)k + 2)) return false;
            o.drawn = h;
        } else if (!present(a)) {
            return false;
        }
        char t[16];
        strlcpy(t, s_clockText, sizeof t);
        plain(t);
        n = snprintf(j, cap, "%s,\"txt\":\"%s\"}", pre, t);
        break;
    }
    case CH_ATECC608: {
        char sn[20];
        if (!atecc_sn(a, sn)) return false;
        n = snprintf(j, cap, "%s,\"sn\":\"%s\"}", pre, sn);
        break;
    }
    case CH_PCA9554:                            /* its pins as they are, and which are inputs */
        if (!rdreg(a, 0x00, b, 1) || !rdreg(a, 0x03, b + 1, 1)) return false;
        n = snprintf(j, cap, "%s,\"io\":%u,\"dir\":%u}", pre, b[0], b[1]);
        break;
    case CH_PAHUB:                              /* still there; reset by a dip in its supply: its channels written again */
        if (!rd(a, b, 1)) return false;
        if (s_hubMask >= 0 && b[0] != (uint8_t)s_hubMask) s_hubMask = -1;
        return true;
    default:                                    /* named only: answering is all we ask of it */
        return present(d.addr);
    }
    if (!fmt_ok(n, cap)) return false;
    uint16_t h = hash16(j, n);
    if (d.sentAt && h == d.hash && now - d.sentAt < SAME_MS) return true;   /* as before: again only every 2 s */
    d.hash = h;
    d.sentAt = now ? now : 1;
    send_line(j, n);
    return true;
}

/* ---------------------------------------------------------- the unit */
static bool has(Chip c, uint8_t ch)
{
    for (int i = 0; i < s_ndev; i++)
        if (s_dev[i].chip == c && s_dev[i].ch == ch) return true;
    return false;
}

static bool has_meter(uint8_t m, uint8_t ch)
{
    for (int i = 0; i < s_ndev; i++)
        if (s_dev[i].chip == CH_ADS1115 && s_dev[i].ch == ch && s_dev[i].cal.ads.meter == m) return true;
    return false;
}

/* M5Stack's name for the unit on the port (ch DIRECT) or on a hub's channel, from the chips that
 * answered there; NULL when none of them names one. */
static const char *unit_name(uint8_t ch)
{
    if (has(CH_MR60, ch)) return GROVE_RADAR_UNIT;
    if (has(CH_MLX90640, ch)) return "THERMAL";
    if (has(CH_THERMAL2, ch)) return "THERMAL2";
    if (has(CH_MLX90641, ch)) return "THERMAL 16X12";
    if (has(CH_SHT3X, ch) && has(CH_QMP6988, ch)) return "ENV III";
    if (has(CH_SHT4X, ch) && has(CH_BMP280, ch)) return "ENV IV";
    if (has(CH_SHT3X, ch) && has(CH_BMP280, ch)) return "ENV II";
    if (has(CH_DHT12, ch) && has(CH_BMP280, ch)) return "ENV";
    if (has(CH_BME68X, ch)) return "ENV PRO";
    if (has(CH_SCD4X, ch)) return "CO2";
    if (has(CH_SGP30, ch)) return "TVOC";
    if (has_meter(METER_V, ch)) return "VMETER";
    if (has_meter(METER_A, ch)) return "AMETER";
    if (has(CH_BH1750, ch)) return "DLIGHT";
    if (has(CH_STHS34PF80, ch)) return "TMOS PIR";
    if (has(CH_MLX90614, ch)) return "NCIR";
    if (has(CH_NCIR2, ch)) return "NCIR2";
    if (has(CH_SCALES, ch)) return "WEIGHT";
    if (has(CH_KMETER, ch)) return "KMETER";
    if (has(CH_4RELAY, ch)) return "4RELAY";
    if (has(CH_MCP4725, ch)) return "DAC";
    if (has(CH_GP8413, ch)) return "DAC2";
    if (has(CH_8SERVOS, ch)) return "8SERVOS";
    if (has(CH_ROLLER, ch)) return "ROLLER";
    if (has(CH_SH1107, ch)) return "OLED";
    if (has(CH_SSD1315, ch)) return "MINI / GLASS2";
    if (has(CH_GLASS, ch)) return "GLASS";
    if (has(CH_SSD1309, ch)) return "GLASS2";
    if (has(CH_UNITLCD, ch)) return "LCD";
    if (has(CH_DIGICLOCK, ch)) return "DIGI-CLOCK";
    if (has(CH_ATECC608, ch)) return "ID";
    if (has(CH_PCA9554, ch)) return "EXT.IO";
    if (has(CH_VL53L1X, ch)) return "TOF4M";
    if (has(CH_VL53L0X, ch)) return "TOF";
    if (has(CH_SONIC, ch)) return "SONIC";
    if (has(CH_JOYSTICK, ch)) return "JOYSTICK";
    if (has(CH_TCS34725, ch)) return "COLOR";
    if (has(CH_MAX3010X, ch)) return "HEART";
    if (has(CH_MPU6886, ch)) return "IMU";
    if (has(CH_QMC5883L, ch)) return "COMPASS";
    if (has(CH_ADS1115, ch) || has(CH_ADS1100, ch)) return "ADC";
    if (has(CH_BM8563, ch)) return "RTC";
    if (has(CH_PAJ7620, ch)) return "GESTURE";
    if (has(CH_SHT3X, ch) || has(CH_SHT4X, ch)) return "TEMP / HUMIDITY";
    if (has(CH_BMP280, ch) || has(CH_BME280, ch) || has(CH_QMP6988, ch)) return "PRESSURE";
    return nullptr;
}

/* What is plugged in: the port's unit and, with a hub on it, each channel's. */
static void name_unit(void)
{
    const char *u = nullptr;
    if (s_uart) u = s_ucam ? (s_ucamV ? "UNITV" : "UNITV2") : s_upms ? "PM2.5" : s_uasr ? "ASR" : s_umidi ? "MIDI" : s_umesh ? "MESHTASTIC" : "SERIAL";
    else if (s_synth) u = "SYNTH";
    else if (s_hub) u = "PAHUB";
    else u = unit_name(DIRECT);
    if (u) strlcpy(s_unit, u, sizeof(s_unit));
    else if (s_ndev) snprintf(s_unit, sizeof(s_unit), "I2C 0x%02X", s_dev[0].addr);
    else s_unit[0] = 0;
    for (int c = 0; c < HUB_CHS; c++) {
        s_chUnit[c][0] = 0;
        if (!s_hub || s_uart || s_synth) continue;
        const char *cu = unit_name((uint8_t)c);
        if (cu) {
            strlcpy(s_chUnit[c], cu, sizeof(s_chUnit[c]));
            continue;
        }
        for (int i = 0; i < s_ndev; i++)        /* chips no name fits: the first one's address */
            if (s_dev[i].ch == c) {
                snprintf(s_chUnit[c], sizeof(s_chUnit[c]), "I2C 0x%02X", s_dev[i].addr);
                break;
            }
    }
}

/* "sht30@44,qmp6988@70": the chips on channel ch (DIRECT: the port's own). Never cut: an entry
 * that would not fit is left out whole. */
static void chip_list(uint8_t ch, char *list, size_t cap)
{
    size_t o = 0;
    list[0] = 0;
    for (int i = 0; i < s_ndev; i++) {
        if (s_dev[i].ch != ch) continue;
        int k = snprintf(list + o, cap - o, "%s%s@%02X", o ? "," : "", k_chip[s_dev[i].chip], s_dev[i].addr);
        if (k < 0 || (size_t)k >= cap - o) {
            list[o] = 0;
            break;
        }
        o += (size_t)k;
    }
}

static void report(uint32_t now)
{
    s_reportAt = now ? now : 1;
    char j[LINK_PAYLOAD_MAX + 1];
    int n;
    if (s_synth || s_pmode == PM_SYNTH) {
        n = snprintf(j, sizeof(j), "{\"port\":\"synth\",\"pin\":%d,\"unit\":\"SYNTH\",\"list\":\"synth\"%s}", PIN_Y,
                     s_pmode == PM_SYNTH ? ",\"mode\":\"synth\"" : "");
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
        return;
    }
    if (s_pmode == PM_MIDI) {                   /* told of: here 0 while it is not plugged in */
        n = snprintf(j, sizeof(j), "{\"port\":\"uart\",\"rx\":%d,\"tx\":%d,\"baud\":%u,\"unit\":\"MIDI\",\"mode\":\"midi\",\"here\":%d}",
                     PIN_W, PIN_Y, (unsigned)MIDI_BAUD, s_uart && !s_mOut ? 1 : 0);
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
        return;
    }
    if (s_pmode == PM_KEY) {
        n = snprintf(j, sizeof j, R"({"port":"gpio","pin":%d,"unit":"KEY","mode":"key","list":"key"})", PIN_W);
        if (fmt_ok(n, sizeof j)) send_line(j,n);
        return;
    }
    if (s_pmode != PM_AUTO) {                   /* a laser unit, as the Recon was told */
        bool rx = s_pmode == PM_LASER_RX;
        n = snprintf(j, sizeof(j), "{\"port\":\"laser\",\"pin\":%d,\"unit\":\"%s\",\"list\":\"%s\"}", rx ? PIN_W : PIN_Y,
                     rx ? "LASER RX" : "LASER TX", rx ? "laserrx" : "lasertx");
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
        return;
    }
    if (s_uart) {
        n = snprintf(j, sizeof(j), "{\"port\":\"uart\",\"rx\":%d,\"tx\":%d,\"baud\":%lu,\"unit\":\"%s\"}", s_urx, s_utx,
                     (unsigned long)grove_uart_baud(), s_unit);
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
        return;
    }
    if (!s_ndev) {
        n = snprintf(j, sizeof(j), "{\"port\":\"none\"}");
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
        return;
    }
    char list[LIST_MAX];
    chip_list(DIRECT, list, sizeof list);
    char hub[24] = "";                          /* with a hub: its channels that have a unit, ,"hub":[0,3] */
    if (s_hub) {
        int o = snprintf(hub, sizeof hub, ",\"hub\":[");
        for (int c = 0, any = 0; c < HUB_CHS; c++)
            if (s_chUnit[c][0]) o += snprintf(hub + o, sizeof hub - (size_t)o, "%s%d", any++ ? "," : "", c);
        snprintf(hub + o, sizeof hub - (size_t)o, "]");
    }
    n = snprintf(j, sizeof(j), "{\"port\":\"i2c\",\"sda\":%d,\"scl\":%d,\"unit\":\"%s\",\"list\":\"%s\"%s}", s_sda, s_scl, s_unit,
                 list, hub);
    if (fmt_ok(n, sizeof(j))) send_line(j, n);
    for (int c = 0; s_hub && c < HUB_CHS; c++) {   /* each unit on the hub, a line of its own */
        if (!s_chUnit[c][0]) continue;
        chip_list((uint8_t)c, list, sizeof list);
        n = snprintf(j, sizeof(j), "{\"port\":\"hub\",\"ch\":%d,\"unit\":\"%s\",\"list\":\"%s\"}", c, s_chUnit[c], list);
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
    }
}

/* ------------------------------------------------------------- MIDI: the Unit Synth, the Unit MIDI */
static void look(uint32_t now);

/* The synthesizer on the port now: 1 the Synth, 2 the MIDI unit, 0 none. */
static int midi_unit(void)
{
    if (s_synth) return 1;
    return s_uart && s_umidi && !s_mOut ? 2 : 0;
}

/* The channels that are set: the Synth is played on 1 and 10 (the drums) alone; on the MIDI unit all 16, so
 * a keyboard sounds the same whatever channel it sends on. */
static bool midi_on_ch(int ch) { return !s_synth || ch == 0 || ch == MIDI_DRUMS; }

static bool midi_put(const uint8_t *b, int n)
{
    if (!grove_uart_stream(b, n)) return false;
    s_mo.at = millis();
    return true;
}

/* The volume as the chip takes it. The Synth's amplifier runs off the red wire, the C5's own 3.3 V: its
 * 100 % is held under the chip's 127. */
static int put_vol(uint8_t *b) { return midi_volume(b, s_synth ? s_mo.vol : (s_mo.vol * 127 + 50) / 100); }

static int put_prog(uint8_t *b)
{
    int k = 0;
    for (int ch = 0; ch < 16; ch++)
        if (ch != MIDI_DRUMS && midi_on_ch(ch)) k += midi_prog(b + k, ch, s_mo.prog - 1);
    return k;
}

static int put_rev(uint8_t *b)
{
    int k = s_mo.rev ? midi_cc(b, 0, MIDI_CC_REVERB_PROG, s_mo.rev - 1) : 0;
    for (int ch = 0; ch < 16; ch++)
        if (midi_on_ch(ch)) k += midi_cc(b + k, ch, MIDI_CC_REVERB_SEND, s_mo.rev ? MIDI_WET : 0);
    return k;
}

/* Every sound stopped, every key let go: the unit's, and those held from here. */
static void midi_stop(void)
{
    uint8_t b[16 * 6];
    int k = 0;
    for (int ch = 0; ch < 16; ch++)
        if (midi_on_ch(ch)) {
            k += midi_cc(b + k, ch, MIDI_CC_SOUND_OFF, 0);
            k += midi_cc(b + k, ch, MIDI_CC_NOTES_OFF, 0);
        }
    if (!midi_put(b, k)) s_mo.set = false;      /* no room: all of it again at the next pass, its notes off first */
    for (auto &h : s_mo.held) h.on = false;
}

/* The unit can take a note: it has what is set, or gets all of it now. False: it only just got power. */
static bool midi_ready(uint32_t now)
{
    if (!s_mo.set && (int32_t)(now - s_mo.from) >= 0) {
        uint8_t b[16 * 3 + 8 + 15 * 2 + 17 * 3];
        int k = 0;
        for (int ch = 0; ch < 16; ch++)
            if (midi_on_ch(ch)) k += midi_cc(b + k, ch, MIDI_CC_NOTES_OFF, 0);
        k += put_vol(b + k);
        k += put_prog(b + k);
        k += put_rev(b + k);
        s_mo.set = midi_put(b, k);
    }
    return s_mo.set;
}

static void midi_let_go(MidiOut::Held &h)
{
    uint8_t b[3];
    if (!midi_put(b, midi_note(b, h.ch, h.note, 0))) s_mo.set = false;   /* (no room: see midi_stop) */
    h.on = false;
}

/* A note struck, let go after ms. One held already is let go first; with all held, the one nearest its end. */
static bool midi_strike(int ch, int note, int vel, uint32_t ms, uint32_t now)
{
    MidiOut::Held *at = nullptr;
    for (auto &h : s_mo.held)
        if (h.on && h.ch == ch && h.note == note) at = &h;
    for (auto &h : s_mo.held)
        if (!at && !h.on) at = &h;
    if (!at) {
        at = &s_mo.held[0];
        for (auto &h : s_mo.held)
            if ((int32_t)(h.until - at->until) < 0) at = &h;
    }
    if (at->on) midi_let_go(*at);
    uint8_t b[3];
    if (!midi_put(b, midi_note(b, ch, note, vel))) return false;
    *at = { true, (uint8_t)ch, (uint8_t)note, now + ms };
    return true;
}

/* A unit that just came, or came back: it has nothing of what is set yet, and nothing was heard from it. */
static void midi_begin(uint32_t now)
{
    s_mo.set = false;
    s_mo.from = now + MIDI_READY_MS;
    s_mo.at = now;
    for (auto &h : s_mo.held) h.on = false;
    s_mo.sentAt = 0;
    s_mi = MidiIn();
}

/* A byte of what is played in: passed on as whole messages (THRU), and kept for the S3's line. */
static void midi_heard(uint8_t c, uint32_t now)
{
    if (s_mOut) return;                         /* not plugged in: a loose lead's noise */
    uint8_t m[MIDI_MSG_MAX];
    const uint32_t chan = s_mi.rx.chan;
    int n = midi_byte(&s_mi.rx, c, m);
    s_mi.at = now;
    if (!n) return;
    if (m[0] == 0xFE) s_mi.sense = true;
    if (m[0] == 0xF8) midi_clock(&s_mi.tempo, now);
    const bool ch_msg = s_mi.rx.chan != chan;
    if (ch_msg && !s_umidi) {                   /* its first: a MIDI unit it is */
        s_umidi = true;
        Serial.println("[GROVE] the serial unit sends MIDI");
        name_unit();
        report(now);
    }
    if (s_umidi && s_mo.thru && midi_thru(m, n) && midi_ready(now)) {
        midi_put(m, n);
        if ((m[0] & 0xF0) == 0xC0 && m[1] + 1 != s_mo.prog && !(m[0] & 0x0F)) s_mo.prog = (uint8_t)(m[1] + 1);   /* an instrument picked on the keyboard: said */
    }
    if (!ch_msg) return;
    s_mi.ch = (uint8_t)((m[0] & 0x0F) + 1);
    char w[sizeof s_mi.msg];
    if (midi_words(m, n, w, sizeof w)) memcpy(s_mi.msg, w, sizeof w);
    int key = midi_key(m, n);
    if (key >= 0) {
        const uint32_t bit = 1u << (m[1] & 31);
        if (key) {
            s_mi.down[m[1] >> 5] |= bit;
            s_mi.hit[m[1] >> 5] |= bit;
        } else {
            s_mi.down[m[1] >> 5] &= ~bit;
        }
    } else if ((m[0] & 0xF0) == 0xB0 && (m[1] == MIDI_CC_SOUND_OFF || m[1] == MIDI_CC_NOTES_OFF)) {
        memset(s_mi.down, 0, sizeof s_mi.down);
    }
}

/* What is set, as a reading: at once on a change, else every SAME_MS. */
static void synth_line(uint32_t now)
{
    char j[96], t[12] = "";
    if (!s_synth) snprintf(t, sizeof t, ",\"thru\":%d", s_mo.thru ? 1 : 0);
    int n = snprintf(j, sizeof j, "{\"s\":\"synth\",\"a\":0,\"prog\":%u,\"vol\":%u,\"rev\":%u%s}", s_mo.prog, s_mo.vol, s_mo.rev, t);
    if (!fmt_ok(n, sizeof j)) return;
    uint16_t h = hash16(j, n);
    if (s_mo.sentAt && h == s_mo.hash && now - s_mo.sentAt < SAME_MS) return;
    s_mo.hash = h;
    s_mo.sentAt = now ? now : 1;
    send_line(j, n);
}

/* What is played in: the last message in words, the keys held (and those struck and let go since the last
 * line, so no note is missed), the tempo of a clock. MIDI_LINE_MS apart at least, only on a change but for
 * every SAME_MS. */
static void midi_line(uint32_t now)
{
    if (!s_mi.rx.chan || (s_mi.sentAt && now - s_mi.sentAt < MIDI_LINE_MS)) return;
    char j[LINK_PAYLOAD_MAX + 1];
    int n = snprintf(j, sizeof j, "{\"s\":\"midi\",\"a\":0,\"n\":%lu,\"mch\":%u,\"msg\":\"%s\",\"keys\":[", (unsigned long)s_mi.rx.chan,
                     s_mi.ch, s_mi.msg);
    for (int k = 0, any = 0; k < 128 && any < MIDI_KEYS; k++)
        if ((s_mi.down[k >> 5] | s_mi.hit[k >> 5]) >> (k & 31) & 1u)
            n += snprintf(j + n, sizeof j - (size_t)n, "%s%d", any++ ? "," : "", k);
    const int bpm = midi_bpm(&s_mi.tempo, now);
    n += bpm ? snprintf(j + n, sizeof j - (size_t)n, "],\"bpm\":%d}", bpm) : snprintf(j + n, sizeof j - (size_t)n, "]}");
    if (!fmt_ok(n, sizeof j)) return;
    uint16_t h = hash16(j, n);
    if (s_mi.sentAt && h == s_mi.hash && now - s_mi.sentAt < SAME_MS) return;
    s_mi.hash = h;
    s_mi.sentAt = now ? now : 1;
    memset(s_mi.hit, 0, sizeof s_mi.hit);
    send_line(j, n);
}

/* Every pass with a synthesizer on the port. */
static void midi_tick(uint32_t now)
{
    const int u = midi_unit();
    if (!u) return;
    if (!s_mo.set) midi_ready(now);
    for (auto &h : s_mo.held)
        if (h.on && (int32_t)(now - h.until) >= 0) midi_let_go(h);
    if (s_mi.sense && now - s_mi.at >= MIDI_SENSE_MS) {   /* its cable pulled out: what it held would ring for good */
        s_mi.sense = false;
        memset(s_mi.down, 0, sizeof s_mi.down);
        if (s_mo.thru) midi_stop();
    }
    synth_line(now);
    if (u == 2) midi_line(now);
}

/* The port taken from the unit (an update, another mode): silent first. */
static void midi_end(void)
{
    if (!midi_unit() || !s_mo.set) return;
    midi_stop();
    grove_uart_drain(60);
}

static void synth_stop(void)
{
    s_synAgain = 0;
    if (!s_synth) return;
    grove_uart_close();
    s_synth = false;
}

/* The Synth there? Its wiring has to show twice, SYN_AGAIN_MS apart. True: it was taken, or seen once and the
 * port is left alone until it is asked again (tick_port: no I2C on what may be its MIDI input). */
static bool synth_look(uint32_t now)
{
    gu_synth_t g;
    if (!grove_uart_synth(PIN_Y, PIN_W, &g)) {
        s_synAgain = 0;
        if (g.floats && !s_synSaid)
            Serial.printf("[GROVE] not a Synth: yellow is pulled up and white is loose, but yellow took %u ns to rise and white %u\n",
                          (unsigned)g.yNs, (unsigned)g.wNs);
        s_synSaid = g.floats;
        return false;
    }
    if (!s_synAgain) {
        s_synAgain = now ? now : 1;
        return true;
    }
    s_synAgain = 0;
    s_synSaid = false;
    s_ndev = 0;
    s_hub = 0;
    s_sda = s_scl = -1;
    th_drop(true, true);                        /* a camera that was on the port: gone with the I2C units */
    s_synth = grove_uart_open_tx(PIN_Y, MIDI_BAUD, true);   /* open drain: the unit pulls its input up itself */
    s_synLow = 0;
    s_synWhite = now;
    midi_begin(now);
    Serial.printf("[GROVE] a Synth: its MIDI input on GPIO%d (pulled up, high again in %u ns; white loose, %u ns)%s\n", PIN_Y,
                  (unsigned)g.yNs, (unsigned)g.wNs, s_synth ? "" : ", but no RMT channel for it");
    name_unit();
    report(now);
    return true;
}

/* A Synth that was found is still there: it pulls its input up (between bytes), and nothing is on white. */
static bool synth_here(uint32_t now)
{
    if (!grove_uart_quiet() || grove_uart_tx_high()) s_synLow = 0;
    else if (!s_synLow) s_synLow = now ? now : 1;
    else if (now - s_synLow >= SYN_LOW_MS) return false;
    if (now - s_synWhite < SYN_WHITE_MS) return true;
    s_synWhite = now;
    return grove_uart_floats(PIN_W) || grove_uart_floats(PIN_W);   /* (twice before it counts: a spike on the lead) */
}

static void synth_tick(uint32_t now)
{
    grove_uart_send_tick(now);
    if (s_pmode == PM_AUTO && !synth_here(now)) {
        Serial.println("[GROVE] the Synth is gone");
        synth_stop();
        s_reportAt = 0;                         /* the look says what is there now, nothing included */
        look(now);
        return;
    }
    midi_tick(now);
    if (now - s_reportAt >= REPORT_MS) report(now);
}

/* "synth ..." from the S3 (link_proto.h): NULL done, else why not. */
static const char *synth_ctl(const char *a)
{
    const int u = midi_unit();
    if (!u || s_paused) return "no synth unit";
    const uint32_t now = millis();
    if (s_pmode == PM_SYNTH && now - s_mo.at >= MIDI_AGAIN_MS) {   /* told of: no telling whether it was out */
        bool held = false;
        for (auto &h : s_mo.held) held |= h.on;
        if (!held) s_mo.set = false;
    }
    char w[8];
    size_t wn = 0;
    while (*a && *a != ' ' && wn < sizeof w - 1) w[wn++] = *a++;
    w[wn] = 0;
    while (*a == ' ') a++;
    if (!strcmp(w, "thru")) {
        if (u != 2) return "thru: the midi unit only";
        if (strcmp(a, "on") && strcmp(a, "off")) return "thru on, off";
        const bool on = a[1] == 'n';
        if (s_mo.thru && !on) midi_stop();      /* the letting go of what it passed on will not come */
        s_mo.thru = on;
        return nullptr;
    }
    long v[3];
    int nv = 0;
    while (*a) {
        char *e;
        if (nv == 3) return "bad number";
        v[nv] = strtol(a, &e, 10);
        if (e == a || (*e && *e != ' ')) return "bad number";
        nv++;
        a = e;
        while (*a == ' ') a++;
    }
    const bool on = !strcmp(w, "on"), drum = !strcmp(w, "drum");
    if (on || drum || !strcmp(w, "note")) {
        if (nv < 1 || nv > (on || drum ? 2 : 3) || v[0] < 0 || v[0] > 127) return "notes 0-127";
        if (nv > 1 && (v[1] < 1 || v[1] > 127)) return "velocity 1-127";
        if (nv > 2 && (v[2] < 20 || v[2] > (long)MIDI_HOLD_MS)) return "20-10000 ms";
        if (!midi_ready(now)) return "the unit is starting";
        const uint32_t ms = on ? MIDI_HOLD_MS : nv > 2 ? (uint32_t)v[2] : drum ? 200 : 400;
        return midi_strike(drum ? MIDI_DRUMS : 0, (int)v[0], nv > 1 ? (int)v[1] : 100, ms, now) ? nullptr : "busy";
    }
    if (!strcmp(w, "off")) {
        if (nv != 1) return "notes 0-127";
        for (auto &h : s_mo.held)
            if (h.on && h.ch == 0 && h.note == v[0]) midi_let_go(h);
        return nullptr;
    }
    if (!strcmp(w, "stop")) {
        midi_stop();
        return nullptr;
    }
    uint8_t b[17 * 3];
    int k;
    if (!strcmp(w, "prog")) {
        if (nv != 1 || v[0] < 1 || v[0] > MIDI_PROGS) return "instruments 1-128";
        s_mo.prog = (uint8_t)v[0];
        k = put_prog(b);
    } else if (!strcmp(w, "vol")) {
        if (nv != 1 || v[0] < 0 || v[0] > 100) return "volume 0-100";
        s_mo.vol = (uint8_t)v[0];
        k = put_vol(b);
    } else if (!strcmp(w, "reverb")) {
        if (nv != 1 || v[0] < 0 || v[0] > MIDI_REVERBS) return "reverb 0-8";
        s_mo.rev = (uint8_t)v[0];
        k = put_rev(b);
    } else {
        return "synth on, off, note, drum, prog, vol, reverb, stop, thru";
    }
    if (!s_mo.set) midi_ready(now);             /* all of it goes, this with it, now or once it can */
    else if (!midi_put(b, k)) s_mo.set = false; /* no room: all of it at the next pass */
    return nullptr;
}

/* ------------------------------------------------------------- a serial unit */
static void on_byte(uint8_t c);

static void uart_stop(void)
{
    if (!s_uart) return;
    s_ubaud = grove_uart_baud();
    if (s_ubaud == MIDI_BAUD) s_ubaud = GU_BAUD_DEFAULT;   /* (the next one could be a Meshtastic node: it is a MIDI unit again
                                                            * once it sends a note) */
    grove_uart_close();
    s_uart = false;
    s_umidi = s_mOut = false;
    s_ucam = s_ucamV = false;
    s_camDue = false;
    s_upms = s_uasr = false;
    s_asrHeard = 0;
    s_urx = s_utx = -1;
}

/* A line's high share under the C5's pull-down, in percent. */
static unsigned held_pct(const gu_seen_t &s) { return s.reads ? (unsigned)(100ull * s.highs / s.reads) : 0; }

/* What the look saw, on the console when it is worth saying (a line that looked driven but fell under
 * the C5's pull-down: nothing there; a look whose drive did not come on; a pin whose output would not
 * come back), once until something else is to be said. */
static uint8_t s_noteWhy[2];             /* what was said last of each line: 0 nothing, 1 its output, 2 its drive, 3 fell */
static void look_note(const gu_seen_t seen[2])
{
    char b[200];
    int n = 0;
    uint8_t why[2] = { 0, 0 };
    b[0] = 0;
    for (int i = 0; i < 2; i++) {
        const gu_seen_t &s = seen[i];
        int pin = i ? PIN_W : PIN_Y, k = 0;
        if (!s.tried) continue;
        if (!s.owned) {
            why[i] = 1;
            k = snprintf(b + n, sizeof b - (size_t)n, " GPIO%d: its output would not come back to the GPIO;", pin);
        } else if (s.dead) {
            why[i] = 2;
            k = snprintf(b + n, sizeof b - (size_t)n, " GPIO%d: %d of %d looks could not drive it;", pin, s.dead, s.looks);
        } else if (s.slices && s.held < GU_HOLD_SLICES) {
            why[i] = 3;
            k = snprintf(b + n, sizeof b - (size_t)n, " GPIO%d: driven at %d of %d looks, but high %u%% of %d ms under the C5's pull-down: nothing there;",
                         pin, s.high, s.looks, held_pct(s), s.slices);
        }
        if (k > 0 && k < (int)sizeof b - n) n += k;
    }
    if (!n || !memcmp(why, s_noteWhy, sizeof why)) return;
    memcpy(s_noteWhy, why, sizeof s_noteWhy);
    Serial.printf("[GROVE] not a serial unit:%s\n", b);
}

/* A serial unit on the port now? If so it is taken (any I2C units are gone). The pins are let go
 * of first: the look needs them as plain GPIOs. */
static bool uart_look(uint32_t now)
{
    th_cut();
    if (s_bus) {
        Wire.end();
        s_bus = false;
    }
    gu_seen_t seen[2];
    int rx = grove_uart_probe(PIN_Y, PIN_W, seen);
    look_note(seen);
    if (rx < 0) return false;
    int tx = rx == PIN_Y ? PIN_W : PIN_Y;
    const gu_seen_t &s = seen[rx == PIN_Y ? 0 : 1];
    s_ndev = 0;
    s_hub = 0;
    s_sda = s_scl = -1;
    s_synAgain = 0;
    th_drop(true, true);                        /* a camera that was on the port: gone with the I2C units */
    s_uart = grove_uart_open(rx, tx, s_ubaud);
    pms_init(&s_pmsRx);
    asr_init(&s_asrRx);
    grove_uart_bytes(on_byte);
    if (s_uart) {
        s_urx = (int8_t)rx;
        s_utx = (int8_t)tx;
        s_umesh = false;
        s_ucam = s_ucamV = false;
        midi_begin(now);
        Serial.printf("[GROVE] a serial unit: its TX on GPIO%d (driven at %d of %d looks, high %u%% of %d ms under the C5's pull-down), "
                      "its RX on GPIO%d, %lu baud\n",
                      rx, s.high, s.looks, held_pct(s), s.slices, tx, (unsigned long)s_ubaud);
    } else {
        Serial.printf("[GROVE] a serial unit on GPIO%d, but no RMT channel for it\n", rx);
    }
    name_unit();
    report(now);
    return true;
}

/* The camera's newest findings to the S3, CAM_MS apart at most; the same again only every SAME_MS. */
static void cam_send(uint32_t now)
{
    char j[LINK_PAYLOAD_MAX + 1];
    int n = uv2_line(&s_cam, j, sizeof j);
    s_camDue = false;
    if (n <= 0) return;
    uint16_t h = hash16(j, n);
    if (h == s_camHash && now - s_camAt < SAME_MS) return;
    s_camHash = h;
    s_camAt = now ? now : 1;
    send_line(j, n);
}

/* A UnitV2's line all the same: one longer than the C5 keeps (GU_RX_MAX) comes cut, and does not
 * parse, but its "running" key gives it away. */
static bool cam_like(const char *s, int n)
{
    static const char k[] = "\"running\":";
    const int kn = (int)sizeof k - 1;
    if (n < kn || s[0] != '{') return false;
    for (int i = 1; i + kn <= n; i++)
        if (!memcmp(s + i, k, (size_t)kn)) return true;
    return false;
}

/* A line the serial unit sent: a UnitV2's (its findings, or its answer to a switch), or text for the
 * S3 as it came. A camera's other lines are no one's messages: they go nowhere. */
static void on_text(const char *line, int n)
{
    if (n <= 0 || grove_uart_baud() == MIDI_BAUD) return;   /* (MIDI's bytes are no one's text) */
    static uv2_t u;                             /* static: the C5's loop stack is small */
    int r = uv2_parse(line, n, &u);
    bool v1 = false;
    if (!r && uv_parse(line, n, &u)) {          /* a UnitV's (V-Function) line: as a UnitV2's frame */
        r = 1;
        v1 = true;
    }
    if (r && v1 != s_ucamV) {                   /* the other camera: named again */
        s_ucamV = v1;
        s_ucam = false;
    }
    if (!r && !s_ucam && cam_like(line, n)) {   /* a camera, though this line of it was cut */
        s_ucam = true;
        name_unit();
        report(millis());
        return;
    }
    if (r) {
        uint32_t now = millis();
        if (!s_ucam) {                          /* a UnitV2 it is */
            s_ucam = true;
            name_unit();
            report(now);
        }
        if (r == 2) {                           /* an answer: at once */
            char j[LINK_PAYLOAD_MAX + 1];
            int k = uv2_line(&u, j, sizeof j);
            if (k > 0) send_line(j, k);
            return;
        }
        s_cam = u;
        s_camDue = true;
        if (now - s_camAt >= CAM_MS) cam_send(now);   /* else uart_tick sends it when it is due */
        return;
    }
    if (s_ucam || s_upms || s_uasr) return;     /* a unit that sends frames: its bytes are no one's text */
    send_text(line, n);
}

/* A byte the serial unit sent (grove_uart_bytes): MIDI; M5Stack's PM2.5 unit's frames, the ASR unit's. */
static void on_byte(uint8_t c)
{
    if (grove_uart_baud() == MIDI_BAUD) {       /* nothing else talks at this rate */
        midi_heard(c, millis());
        return;
    }
    pms_t p;
    uint8_t id;
    char j[LINK_PAYLOAD_MAX + 1];
    int n = 0;
    uint32_t now = millis();
    if (!s_ucam && pms_byte(&s_pmsRx, c, &p)) {
        if (!s_upms) {
            s_upms = true;
            name_unit();
            report(now);
        }
        n = snprintf(j, sizeof j,
                     "{\"s\":\"pmsa003\",\"a\":0,\"pm1\":%u,\"pm25\":%u,\"pm10\":%u,\"n03\":%u,\"n05\":%u,\"n10\":%u,"
                     "\"n25\":%u,\"n50\":%u,\"n100\":%u}",
                     p.pm[0], p.pm[1], p.pm[2], p.n[0], p.n[1], p.n[2], p.n[3], p.n[4], p.n[5]);
        if (!fmt_ok(n, sizeof j)) return;
        uint16_t h = hash16(j, n);              /* about one a second: the same again only every SAME_MS */
        if (h == s_pmsHash && now - s_pmsAt < SAME_MS) return;
        s_pmsHash = h;
        s_pmsAt = now ? now : 1;
        send_line(j, n);
        return;
    }
    if (!s_ucam && !s_upms && asr_byte(&s_asrRx, c, &id)) {
        if (!s_uasr) {
            s_uasr = true;
            name_unit();
            report(now);
        }
        const char *w = asr_word(id);
        s_asrHeard++;                           /* each heard once: hn tells a repeat from a new one */
        n = w ? snprintf(j, sizeof j, "{\"s\":\"asr\",\"a\":0,\"cmd\":\"%s\",\"cid\":%u,\"hn\":%lu}", w, id, (unsigned long)s_asrHeard)
              : snprintf(j, sizeof j, "{\"s\":\"asr\",\"a\":0,\"cid\":%u,\"hn\":%lu}", id, (unsigned long)s_asrHeard);
        if (fmt_ok(n, sizeof j)) send_line(j, n);
    }
}

static void uart_tick(uint32_t now)
{
    if (!grove_uart_tick(now, on_text)) {      /* pulled out, or no longer driven */
        Serial.println("[GROVE] the serial unit is gone");
        uart_stop();
        s_reportAt = 0;                         /* the look says what is there now, nothing included */
        look(now);                              /* at once: an I2C unit may be in its place already */
        return;
    }
    if (s_camDue && now - s_camAt >= CAM_MS) cam_send(now);
    uint8_t id = 0;
    int sent = grove_uart_sent(&id);
    if (sent) {
        char j[64];
        int n = sent > 0 ? snprintf(j, sizeof(j), "{\"s\":\"uart\",\"sent\":%d,\"id\":%u}", sent, id)
                         : snprintf(j, sizeof(j), "{\"s\":\"uart\",\"err\":\"not sent\",\"id\":%u}", id);
        if (fmt_ok(n, sizeof(j))) send_line(j, n);
    }
    if (s_pmode == PM_MIDI && grove_uart_out() != s_mOut) {   /* told of: it was pulled out, or is in */
        s_mOut = !s_mOut;
        Serial.printf("[GROVE] the MIDI unit is %s\n", s_mOut ? "out" : "in");
        if (!s_mOut) midi_begin(now);
        report(now);
    }
    uint32_t baud = grove_uart_baud();
    bool mesh = grove_uart_mesh();
    const bool other = s_umidi && baud != MIDI_BAUD;   /* another unit than the MIDI one that was there */
    if (other) s_umidi = false;
    midi_tick(now);
    if (mesh != s_umesh || baud != s_ubaud || other) {   /* its rate found, or a Meshtastic line heard */
        s_umesh = mesh;
        s_ubaud = baud;
        name_unit();
        report(now);
    } else if (now - s_reportAt >= REPORT_MS) {
        report(now);
    }
}

/* ------------------------------------------------------------- looking */
/* Every address that answers on the bus as it is now, but the nskip in skip. *held (when given):
 * the look stopped short, at a bus held or stuck. */
static int probe_all(uint8_t *found, int max, const uint8_t *skip, int nskip, bool *held = nullptr)
{
    int n = 0;
    if (held) *held = false;
    for (uint8_t a = 0x08; a < 0x78 && n < max; a++) {
        bool skipped = false;
        for (int k = 0; k < nskip; k++) skipped |= skip[k] == a;
        if (skipped) continue;
        uint32_t t = millis();
        Wire.beginTransmission(a);
        uint8_t e = Wire.endTransmission(true);
        if (e == 0) found[n++] = a;
        else if (e == 2 && a == 0x35 && atecc_wake(a)) found[n++] = a;   /* the ID unit asleep: it answers only woken */
        /* anything but a yes or a no (a NACK) means the bus is held or stuck, and every address
         * after it would wait out its 25 ms (112 of them, both wirings, every 3 s); so does a no
         * that took over 10 ms. The look ends here: the loop's other work, the GPS port's above
         * all, waits on it */
        else if (e != 2 || millis() - t > 10) {
            if (held) *held = true;
            break;
        }
    }
    return n;
}

/* One wiring's bus, asked whole. Stopped short at a held bus (a unit going in as it was asked):
 * asked again once, the bus freed first (bus()). */
static int scan(int sda, int scl, uint8_t *found, int max)
{
    int n = 0;
    for (int k = 0; k < 2; k++) {
        bus(sda, scl);
        if (s_hub && sda == s_sda) hub_select(DIRECT);   /* the hub's channels closed: the port's own answer alone */
        bool held;
        n = probe_all(found, max, nullptr, 0, &held);
        if (!held) break;
    }
    return n;
}

/* What answers at addr on channel ch: as it was (known and well), or told apart and set up anew.
 * *changed is set when it is new, or no longer what it was. */
static Dev look_one(uint8_t addr, uint8_t ch, bool same, bool *changed)
{
    int was = -1;
    if (same)
        for (int k = 0; k < s_ndev; k++)
            if (s_dev[k].addr == addr && s_dev[k].ch == ch) was = k;
    /* known and well: as it was. Told apart and set up again: one that failed its last three reads
     * (reset by a dip in its supply, or another unit at its address), and one not told apart yet, on
     * every look: LOOK_MS apart its first ID_TRIES times (asked as it was starting, or over a noisy
     * wire), RELOOK_MS apart for good after that (a unit slow to start, the radar kit whose block
     * failed its check, is named once it answers as itself) */
    bool again = was >= 0 && s_dev[was].chip == CH_UNKNOWN;
    if (was >= 0 && s_dev[was].fails < 3 && !again) return s_dev[was];
    Dev d;
    memset(&d, 0, sizeof(d));
    d.addr = addr;
    d.ch = ch;
    d.tries = again && s_dev[was].tries < 255 ? (uint8_t)(s_dev[was].tries + 1) : 1;
    d.chip = identify(addr);
    if (d.chip == CH_ADS1115) ads_meter(d);
    d.ready = setup_dev(d);
    if (was < 0 || s_dev[was].chip != d.chip) *changed = true;
    return d;
}

/* 400 kHz for a thermal camera, while every other part on the bus takes it too (SCD4x, DHT12, the
 * SMBus MLX90614, the sonic unit and M5Stack's microcontroller units are 100 kHz parts; an unknown
 * one may be). */
static bool fast_ok(void)
{
    bool cam = false;
    for (int i = 0; i < s_ndev; i++) cam |= s_dev[i].chip == CH_MLX90640 || s_dev[i].chip == CH_THERMAL2;
    if (s_ndev == 1 && (s_dev[0].chip == CH_SH1107 || s_dev[0].chip == CH_SSD1309 ||
                        s_dev[0].chip == CH_SSD1315 || s_dev[0].chip == CH_UNITLCD)) return true;
    if (!cam) return false;
    for (int i = 0; i < s_ndev; i++) switch (s_dev[i].chip) {
        case CH_SCD4X: case CH_DHT12: case CH_MLX90614: case CH_SONIC: case CH_SCALES: case CH_KMETER: case CH_NCIR2:
        case CH_GLASS: case CH_JOYSTICK: case CH_MR60: case CH_UNKNOWN:
        case CH_4RELAY: case CH_8SERVOS: case CH_ROLLER: case CH_DIGICLOCK: case CH_PCA9554:
        case CH_ATECC608:                       /* its wake: a general call's 80 us low wants 100 kHz */
            return false;
        default: break;
        }
    return true;
}

static void look(uint32_t now)
{
    s_lookAt = now ? now : 1;
    s_relook = false;
    s_suspect = false;
    if (uart_look(now) || synth_look(now)) return;   /* before any I2C on the port */
    s_hz = 100000;                              /* looked for at 100 kHz, whatever is read at 400 */
    static const int8_t k_wiring[2][2] = { { PIN_Y, PIN_W }, { PIN_W, PIN_Y } };   /* SDA, SCL: M5Stack, then Seeed */
    int first = s_sda == PIN_W ? 1 : 0;          /* the wiring that answered last, first */
    uint8_t found[MAX_DEV];
    int n = 0, sda = -1, scl = -1;
    for (int k = 0; k < 2 && !n; k++) {
        const int8_t *w = k_wiring[(first + k) & 1];
        n = scan(w[0], w[1], found, MAX_DEV);
        if (n) sda = w[0], scl = w[1];
    }
    /* what stays keeps its state; what went goes; what is new is told apart and set up */
    bool same = sda == s_sda, changed = !same;
    int was_n = s_ndev;
    Dev keep[MAX_DEV];
    int nk = 0;
    for (int i = 0; i < n; i++) keep[nk++] = look_one(found[i], DIRECT, same, &changed);
    uint8_t hub = 0;
    for (int i = 0; i < nk && !hub; i++)
        if (keep[i].chip == CH_PAHUB) hub = keep[i].addr;
    if (hub != s_hub) changed = true;
    s_hub = hub;
    s_hubMask = -1;
    if (hub) {
        /* its channels closed and the port asked again: a channel left open (the C5 restarted, the
         * hub kept its power) let the units behind it answer as if on the port */
        hub_select(DIRECT);
        n = probe_all(found, MAX_DEV, nullptr, 0);
        int w = 0;
        for (int i = 0; i < nk; i++) {
            bool on = false;
            for (int k = 0; k < n; k++) on |= found[k] == keep[i].addr;
            if (on) keep[w++] = keep[i];
        }
        nk = w;
        for (int c = 0; c < HUB_CHS && nk < MAX_DEV; c++) {     /* then behind it, one channel at a time */
            if (!hub_select((uint8_t)c)) break;
            uint8_t behind[MAX_DEV];
            int m = probe_all(behind, MAX_DEV - nk, found, n);  /* the port's own answer on every channel */
            for (int i = 0; i < m && nk < MAX_DEV; i++) keep[nk++] = look_one(behind[i], (uint8_t)c, same, &changed);
        }
        hub_select(DIRECT);
    }
    if (nk != was_n) changed = true;
    for (int i = 0; i < nk; i++)                 /* a meter's EEPROM: part of the meter, not a unit of its own */
        if (keep[i].chip == CH_ADS1115 && keep[i].cal.ads.meter)
            for (int k = 0; k < nk; k++)
                if (keep[k].addr == keep[i].cal.ads.ee && keep[k].ch == keep[i].ch && keep[k].chip != CH_EEPROM) {
                    keep[k].chip = CH_EEPROM;
                    keep[k].ready = true;
                    changed = true;
                }
    s_retry = false;
    for (int i = 0; i < nk; i++)
        if (keep[i].chip == CH_UNKNOWN && keep[i].tries < ID_TRIES) s_retry = true;
    memcpy(s_dev, keep, sizeof(Dev) * nk);
    s_ndev = nk;
    if(changed) lcd_reset();
    s_sda = nk ? sda : -1;
    s_scl = nk ? scl : -1;
    if (s_mlx) {                                /* the thermal camera gone: its stream, and its 13 KB, too */
        bool on = false;
        for (int i = 0; i < s_ndev; i++) on |= s_dev[i].chip == CH_MLX90640 && s_dev[i].addr == s_mlx->addr && s_dev[i].ch == s_mlx->ch;
        th_drop(!on, false);
    }
    if (s_t2) {
        bool on = false;
        for (int i = 0; i < s_ndev; i++) on |= s_dev[i].chip == CH_THERMAL2 && s_dev[i].addr == s_t2->addr && s_dev[i].ch == s_t2->ch;
        th_drop(false, !on);
    }
    if (!nk && s_bus) {                         /* nothing there: the pins let go between looks */
        Wire.end();
        s_bus = false;
    }
    if (nk) bus_clock(fast_ok() ? 400000 : 100000);
    if (changed || !s_reportAt) {               /* the first look says what it found, nothing included */
        name_unit();
        report(now);
    }
}

/* ------------------------------------------------------- the thermal cameras */
/* A frame's pieces, as many as the link takes now without a wait; true once the last has gone. */
static bool send_pieces(const link_thermal_t *hdr, const uint8_t *px, uint8_t *piece)
{
    uint8_t b[LINK_PAYLOAD_MAX];
    while (Serial0.availableForWrite() > LINK_PKT_MAX + 64) {
        int n = thermal_piece(hdr, px, *piece, b);
        if (!n) return true;
        send_piece(b, n);
        (*piece)++;
    }
    return false;
}

/* A frame from the temperatures t (the cameras' task): made in a frame not going out, then left
 * for loop() (th_out). One older still waiting is let go: the S3 wants the newest. */
static void th_put(const float *t, uint8_t chip, uint8_t addr, int16_t amb)
{
    ThOut *o = nullptr;
    TH_ENTER();
    for (int i = 0; i < 2 && !o; i++)
        if (s_out[i].st == OUT_FREE) o = &s_out[i];
    for (int i = 0; i < 2 && !o; i++)
        if (s_out[i].st == OUT_READY) {
            o = &s_out[i];
            s_tn.dropped++;
        }
    if (o) o->st = OUT_FILL;
    TH_EXIT();
    if (!o) return;                             /* (not while only one goes at a time) */
    memset(&o->hdr, 0, sizeof o->hdr);
    thermal_quantize(t, MLX_W, MLX_H, &o->hdr, o->px);
    o->hdr.addr = addr;
    o->hdr.chip = chip;
    o->hdr.seq = ++s_thSeq;
    o->hdr.amb = amb;
    o->piece = 0;
    o->putUs = micros();
    TH_ENTER();
    for (int i = 0; i < 2; i++)
        if (&s_out[i] != o && s_out[i].st == OUT_READY) {
            s_out[i].st = OUT_FREE;
            s_tn.dropped++;
        }
    o->st = OUT_READY;
    s_tn.made++;
    s_tn.lo = o->hdr.lo;
    s_tn.hi = o->hdr.hi;
    s_tn.amb = amb;
    TH_EXIT();
}

/* loop()'s side: the frame going out, as many pieces a pass as the link takes, else the newest
 * waiting. No bus in it, so never kept waiting by the cameras' task. */
static void th_out(void)
{
    if (!s_out) return;
    ThOut *o = nullptr;
    TH_ENTER();
    for (int i = 0; i < 2 && !o; i++)
        if (s_out[i].st == OUT_SEND) o = &s_out[i];
    for (int i = 0; i < 2 && !o; i++)
        if (s_out[i].st == OUT_READY) {
            o = &s_out[i];
            o->st = OUT_SEND;
        }
    TH_EXIT();
    if (!o || !send_pieces(&o->hdr, o->px, &o->piece)) return;   /* never a wait: the rest next pass */
    uint32_t q = micros() - o->putUs;
    TH_ENTER();
    o->st = OUT_FREE;
    s_tn.sent++;
    s_tn.queueUs += q;
    if (q > s_tn.queueMax) s_tn.queueMax = q;
    TH_EXIT();
}

/* The refresh the bus keeps up with (MLX_FAST at 400 kHz, MLX_SLOW at 100), no more than its cap. */
static uint8_t mlx_code(const Mlx *m)
{
    uint8_t c = s_hz >= 400000 ? MLX_FAST : MLX_SLOW;
    return c < m->cap ? c : m->cap;
}

static uint32_t mlx_period(uint8_t code) { return 2000u >> code; }   /* ms from one subpage to the next */

/* One step of the MLX90640 (the cameras' task, the bus's lock held); the ms until the next. Its
 * refresh set (control register 0x800D bits 9:7; its RAM copy, its EEPROM keeps its own); a
 * subpage's flag (status 0x8000 bit 3) asked for every ms from just before it is due; the subpage
 * read whole, MLX_WORDS a transfer, back to back; checked: one that landed meanwhile overwrites
 * this one's pattern from its top row (the camera measures on as it is read), so both are let go,
 * and reads that keep doing it set a slower refresh; worked out a third at a time, loop() between;
 * a frame made of it. The first four after its refresh is set are let go: the camera settles. */
static uint32_t mlx_step(uint32_t now)
{
    Mlx *m = s_mlx;
    switch (m->step) {
    case MLX_RATE: {
        uint8_t code = mlx_code(m);
        uint16_t ctl;
        if (!hub_select(m->ch) || !mlx_rd(m->addr, 0x800D, &ctl, 1)) return 20;
        uint16_t want = (uint16_t)((ctl & 0xFC7F) | (uint16_t)(code << 7));
        if (ctl != want && (!mlx_wr(m->addr, 0x800D, want) || !mlx_rd(m->addr, 0x800D, &ctl, 1) || ctl != want)) return 20;
        m->okAt = now ? now : 1;
        m->code = code;
        m->subs = 0;
        m->tries = m->mixed = 0;
        m->dueFrom = m->goodAt = 0;
        m->step = MLX_WAIT;
        return 0;
    }
    case MLX_WAIT: {
        if (m->dueFrom) {                       /* asleep until just before it is due */
            uint32_t due = m->dueFrom + mlx_period(m->code) - TH_EARLY;
            if ((int32_t)(due - now) > 0) return due - now;
        }
        uint16_t st;
        if (!hub_select(m->ch) || !mlx_rd(m->addr, 0x8000, &st, 1)) return 5;
        m->okAt = now ? now : 1;
        if (!(st & 0x0008)) {                   /* not yet: asked again in a ms */
            m->empty = 1;
            return 1;
        }
        m->sub = (uint8_t)(st & 1);
        mlx_wr(m->addr, 0x8000, 0x0030);        /* its flag cleared, overwrite on: the camera goes on measuring */
        m->sure = m->empty;                     /* its flag caught as it came (asked a ms before, not there): the next one's
                                                 * time is known from it; else (found up already) not */
        m->empty = 0;
        m->seenAt = now ? now : 1;
        m->readUs = micros();
        m->off = 0;
        m->step = MLX_READ;
        return 0;
    }
    case MLX_READ: {
        int k = MLX_RAM_WORDS - m->off;
        if (k > MLX_WORDS) k = MLX_WORDS;
        if (!hub_select(m->ch) || !mlx_rd(m->addr, (uint16_t)(0x0400 + m->off), m->frame + m->off, k)) {
            m->step = MLX_WAIT;
            m->dueFrom = 0;
            return 5;
        }
        m->off = (uint16_t)(m->off + k);
        if (m->off < MLX_RAM_WORDS) return 0;   /* the next transfer at once */
        uint16_t ctl, st;
        if (!mlx_rd(m->addr, 0x800D, &ctl, 1) || !mlx_rd(m->addr, 0x8000, &st, 1)) {
            m->step = MLX_WAIT;
            m->dueFrom = 0;
            return 5;
        }
        uint32_t us = micros() - m->readUs;
        s_tn.readUs += us;
        if (us > s_tn.readMax) s_tn.readMax = us;
        s_tn.reads++;
        if ((ctl & 0x0380) != (uint16_t)(m->code << 7) || mlx_code(m) != m->code) {
            m->step = MLX_RATE;                 /* its refresh not ours (reset by a dip in its supply), or the bus's clock changed */
            return 0;
        }
        bool mixed = (st & 0x0008) != 0;        /* the next subpage landed while this one was read */
        m->tries++;
        m->mixed = (uint8_t)(m->mixed + (mixed ? 1 : 0));
        if (m->tries >= 16) {                   /* half of the last 16 read across the next: a slower refresh */
            bool slow = m->mixed >= 8 && m->code > 1;
            m->tries = m->mixed = 0;
            if (slow) {
                m->cap = (uint8_t)(m->code - 1);
                m->step = MLX_RATE;
                return 0;
            }
        }
        if (mixed) {
            s_tn.mixed++;
            mlx_wr(m->addr, 0x8000, 0x0030);    /* that one let go too: the one after it is caught as it comes */
            m->step = MLX_WAIT;
            m->dueFrom = 0;
            return 1;
        }
        m->frame[MLX_FRAME_CTRL] = ctl;
        m->frame[MLX_FRAME_SUB] = m->sub;
        if (mlx_frame_begin(m->frame, &m->p, MLX_EMS, MLX_TR, &m->f) != 0) {
            m->step = MLX_WAIT;
            m->dueFrom = 0;
            return 1;
        }
        if (m->goodAt) {                        /* subpages that came between this one and the last read whole */
            uint32_t per = mlx_period(m->code), n = (m->seenAt - m->goodAt + per / 2) / per;
            if (n > 1) s_tn.lost += n - 1;
        }
        m->goodAt = m->seenAt;
        m->dueFrom = m->sure ? m->seenAt : 0;
        for (int i = 0; i < MLX_PIX / 2; i++) {   /* this half's last readings: how far it moves (thermal_chess_fill) */
            int y = i >> 4, x = ((i & 15) << 1) + (((y & 1) != m->f.sub) ? 1 : 0);
            m->was[i] = m->t[y * MLX_W + x];
        }
        m->off = 0;
        m->mathUs = 0;
        m->step = MLX_CALC;
        return 0;
    }
    case MLX_CALC: {
        uint32_t t0 = micros();
        mlx_frame_pixels(m->frame, &m->p, &m->f, m->t, m->off, m->off + TH_SLICE);
        m->off = (uint16_t)(m->off + TH_SLICE);
        if (m->off < MLX_PIX) {
            m->mathUs += micros() - t0;
            return 1;                           /* loop()'s turn between slices */
        }
        m->subs++;
        m->step = MLX_WAIT;
        if (m->subs >= 5) {                     /* the first four let go: the camera settles after power-up and a new refresh */
            mlx_fill_bad(&m->p, m->t);
            memcpy(m->out, m->t, sizeof m->out);
            if (m->f.chess) {                   /* the older half filled in where the scene moved */
                for (int i = 0; i < MLX_PIX / 2; i++) {
                    int y = i >> 4, x = ((i & 15) << 1) + (((y & 1) != m->f.sub) ? 1 : 0);
                    m->was[i] = fabsf(m->t[y * MLX_W + x] - m->was[i]);
                }
                thermal_chess_fill(m->out, m->was, MLX_W, MLX_H, m->f.sub);
            }
            th_put(m->out, LINK_THERMAL_MLX90640, m->addr, thermal_cc(m->f.ta + MLX_TR));
        }
        m->mathUs += micros() - t0;
        s_tn.subs++;
        s_tn.mathUs += m->mathUs;
        if (m->mathUs > s_tn.mathMax) s_tn.mathMax = m->mathUs;
        s_tn.maths++;
        return 0;
    }
    }
    return 20;
}

/* The refresh Thermal2 is set to: the one asked for, no faster than the bus's clock carries (M5: 32 a
 * second wants 400 kHz for the pixels). */
static uint8_t t2_rate(void)
{
    const uint8_t cap = s_hz >= 400000 ? T2_FAST : T2_SLOW, want = s_t2Rate;
    return want < cap ? want : cap;
}

/* One step of Thermal2 (the cameras' task, the bus's lock held); the ms until the next. Set first
 * (T2_CONF): its refresh for the bus's clock, its noise filter, its auto refresh, each written only
 * where the unit has another (it keeps them in its flash; the same value written again changes
 * nothing there either). Then, as M5Stack's library reads it: a loaded frame (0x6E bit 0) and its
 * subpage asked for every T2_POLL_MS; its statistics, then its pixels from 0x70, 128 bytes a
 * transfer, back to back (the unit keeps its pointer from one read to the next; read to the end, it
 * loads the next frame itself, auto refresh on; none for T2_ASK_MS, 0x6E = 0 asks for one, and for
 * each one after it); its half of the chess board merged in, the older half filled in where the scene
 * moved, and once both halves have come, a frame after each. A read cut short is read again: the
 * frame stays loaded until it is read to its end. */
static uint32_t t2_step(uint32_t now)
{
    T2 *m = s_t2;
    if (!hub_select(m->ch)) return 20;
    if (m->step != T2_CONF && (m->hz != s_hz || m->gen != s_t2Gen)) m->step = T2_CONF;   /* the bus's clock changed (its
                                                                                           * refresh with it), or the
                                                                                           * display asked for others */
    switch (m->step) {
    case T2_CONF: {
        uint8_t c[8];                           /* from 0x0A: function control, refresh, noise filter, three not
                                                 * used, the area its statistics and alarms cover, its alarms on */
        const uint8_t gen = s_t2Gen;           /* before the values: a newer generation set again next step */
        if (!rdreg(m->addr, 0x0A, c, sizeof c)) return 20;
        const uint8_t rate = t2_rate(), noise = s_t2Noise <= 15 ? s_t2Noise : T2_NOISE;
        const uint8_t fn = (uint8_t)((c[0] & ~0x03) | 0x04);   /* auto refresh on; its own buzzer and LED off, as M5's
                                                                 * demo has them (the Recon's beeps go through its mute) */
        if (c[0] != fn && !wreg(m->addr, 0x0A, fn)) return 20;
        if ((c[1] & 7) != rate && !wreg(m->addr, 0x0B, rate)) return 20;
        if ((c[2] & 15) != noise && !wreg(m->addr, 0x0C, noise)) return 20;
        if (((c[6] & 15) < 15 || (c[6] >> 4) < 11) && !wreg(m->addr, 0x10, 0xBF)) return 20;   /* the whole frame (M5's 15 x 11) */
        if (c[7] && !wreg(m->addr, 0x11, 0x00)) return 20;    /* its own alarms off, as M5's demo */
        m->rate = rate;
        m->noise = noise;
        m->gen = gen;
        m->hz = s_hz;
        m->okAt = now ? now : 1;
        m->gotAt = now;
        m->ask = false;
        m->step = T2_WAIT;
        return 0;
    }
    case T2_WAIT: {
        uint8_t rc[2];
        if (!rdreg(m->addr, 0x6E, rc, 2)) return 5;
        m->okAt = now ? now : 1;
        if (!(rc[0] & 1)) {                     /* no frame loaded yet */
            if (now - m->gotAt >= T2_ASK_MS && wreg(m->addr, 0x6E, 0x00)) {
                m->gotAt = now;
                m->ask = true;
            }
            return T2_POLL_MS;
        }
        m->gotAt = now;
        m->sub = rc[1] & 1;
        m->readUs = micros();
        if (!rdreg(m->addr, 0x70, m->buf, 16)) return 5;
        m->off = 16;
        m->step = T2_READ;
        return 0;
    }
    case T2_READ: {
        int n = (int)sizeof m->buf - m->off;
        if (n > 128) n = 128;
        if (!rd(m->addr, m->buf + m->off, n)) {
            m->step = T2_WAIT;
            return 5;
        }
        m->off = (uint16_t)(m->off + n);
        if (m->off < sizeof m->buf) return 0;   /* the next transfer at once: read to its end, the unit
                                                 * loads the next frame itself (auto refresh), as M5's library has it */
        if (m->ask) wreg(m->addr, 0x6E, 0x00);
        m->step = T2_WAIT;
        uint32_t us = micros() - m->readUs;
        s_tn.readUs += us;
        if (us > s_tn.readMax) s_tn.readMax = us;
        s_tn.reads++;
        const uint8_t *q = m->buf;
        uint16_t med = q[0] | q[1] << 8, avg = q[2] | q[3] << 8, lo = q[8] | q[9] << 8, hi = q[12] | q[13] << 8;
        if ((!med && !avg) || lo > hi) return T2_POLL_MS;   /* M5's own checks: no frame in it */
        for (int i = 0; i < 384; i++) {         /* the subpage's half of the chess board, and how far each moved */
            int y = i >> 4, x = ((i & 15) << 1) + (((y & 1) != m->sub) ? 1 : 0);
            float v = (q[16 + 2 * i] | q[17 + 2 * i] << 8) / 128.0f - 64.0f;
            m->d[i] = fabsf(v - m->t[y * MLX_W + x]);
            m->t[y * MLX_W + x] = v;
        }
        memcpy(m->out, m->t, sizeof m->out);    /* the older half filled in where it moved (and, the first
                                                 * time, all of it: a whole picture from the first subpage) */
        thermal_chess_fill(m->out, m->d, MLX_W, MLX_H, m->sub);
        s_tn.subs++;
        th_put(m->out, LINK_THERMAL_THERMAL2, m->addr, INT16_MIN);   /* it gives no surroundings' temperature */
        return T2_POLL_MS;
    }
    }
    return T2_POLL_MS;
}

/* A step of each camera on the port (the bus's lock held); the ms until the next is due. None while
 * the port is let go (an update), a serial unit has it, or loop() has stopped coming by (SIGGEN, an
 * update coming in): the bus is loop()'s then. */
static uint32_t th_step(uint32_t now)
{
    if (s_paused || s_uart || !s_bus || !s_tickAt || !lately(now, s_tickAt, TH_IDLE_MS)) return 50;
    uint32_t a = s_mlx ? mlx_step(now) : 50, b = s_t2 ? t2_step(now) : 50;
    return a < b ? a : b;
}

#ifdef ESP_PLATFORM
/* The cameras' task: priority 2 (loop() is 1), so a transfer done goes straight on to the next;
 * blocked in each transfer while the bus clocks its bytes, asleep between subpages and between
 * slices of the arithmetic, and loop() runs meanwhile. */
static void th_task(void *)
{
    for (;;) {
        uint32_t wait = 20;
        if (bus_take(100)) {
            wait = th_step(millis());
            bus_give();
        }
        if (wait) vTaskDelay(pdMS_TO_TICKS(wait));
    }
}
#else
/* The host's stand-in for the task (test/host/grove_bus_test.cpp): its steps as they come due, on the
 * test's clock, which each transfer moves on. */
static uint32_t s_thDue;
static void th_host(void)
{
    for (int k = 0; k < 64; k++) {
        uint32_t now = millis();
        if ((int32_t)(now - s_thDue) < 0) return;
        uint32_t w = th_step(now);
        s_thDue = millis() + w;
        if (w) return;
    }
}
#endif

/* The cameras' task and its two frames: made at the first camera and kept (a camera comes and goes;
 * the task sleeps without one). */
static bool th_start(void)
{
    if (s_out) return true;
    ThOut *o = (ThOut *)calloc(2, sizeof(ThOut));
    if (!o) return false;
    s_out = o;
#ifdef ESP_PLATFORM
    if (xTaskCreate(th_task, "thermal", 4096, nullptr, 2, nullptr) != pdPASS) {
        s_out = nullptr;
        free(o);
        return false;
    }
#endif
    return true;
}

/* A camera streaming alone on the port: its looks for more every RELOOK_MS are left out (each stops
 * the bus for a subpage or two, a stutter on the screen); a failed read still looks at once. */
static bool th_alone(uint32_t now)
{
    if (s_ndev != 1 || s_hub) return false;
    return (s_mlx && lately(now, s_mlx->okAt, 2000)) || (s_t2 && lately(now, s_t2->okAt, 2000));
}

/* The cameras' numbers every TH_NOTE_MS while one is on the port, to the C5's console and to the S3
 * (a line of its own, for its console's "grove thermal"): how fast it is set to go and goes, what is
 * lost, and where a subpage's time goes (its read from its flag, its arithmetic). */
static void th_note(uint32_t now)
{
    if (!s_out || (!s_mlx && !s_t2)) {
        s_noteAt = now;
        return;
    }
    if (now - s_noteAt < TH_NOTE_MS) return;
    float span = (now - s_noteAt) / 1000.0f;
    s_noteAt = now;
    ThNums n;
    TH_ENTER();
    n = s_tn;
    memset(&s_tn, 0, sizeof s_tn);
    TH_EXIT();
    uint8_t code = s_mlx ? s_mlx->code : s_t2 ? s_t2->rate : 0;   /* both: 5 = 16 subpages a second, 6 = 32 */
    char j[LINK_PAYLOAD_MAX + 1];
    int k = snprintf(j, sizeof j,
                     "{\"s\":\"thermal_stat\",\"unit\":\"%s\",\"set\":%u,\"noise\":%d,\"subs\":%.1f,\"lost\":%lu,\"mixed\":%lu,\"read\":%.1f,"
                     "\"readmax\":%.1f,\"math\":%.1f,\"mathmax\":%.1f,\"made\":%.1f,\"sent\":%.1f,\"dropped\":%lu,"
                     "\"queue\":%.1f,\"queuemax\":%.1f}",
                     s_mlx ? "THERMAL" : "THERMAL2", code ? 1u << (code - 1) : 0u, s_t2 ? (int)s_t2->noise : -1, n.subs / span, (unsigned long)n.lost,
                     (unsigned long)n.mixed, n.reads ? n.readUs / 1000.0f / n.reads : 0.0f, n.readMax / 1000.0f,
                     n.maths ? n.mathUs / 1000.0f / n.maths : 0.0f, n.mathMax / 1000.0f, n.made / span, n.sent / span,
                     (unsigned long)n.dropped, n.sent ? n.queueUs / 1000.0f / n.sent : 0.0f, n.queueMax / 1000.0f);
    if (fmt_ok(k, sizeof j)) send_line(j, k);
}

/* ------------------------------------------------------------- the API */
/* ------------------------------------------------------------- M5Stack's Laser RX and TX */
#define LASER_BRK_MS  20      /* the beam's level held this long before it counts: a serial link's bits
                               * (about 1 ms at 9600) are no break */
#define LASER_BAUD    9600    /* M5Stack's own serial-over-the-beam examples */

/* The port given to the mode: every unit and peripheral off it first. */
static void port_release(void)
{
    th_cut();
    th_drop(true, true);
    if (s_bus) {
        Wire.end();
        s_bus = false;
    }
    midi_end();
    synth_stop();
    uart_stop();
    if (s_link) grove_uart_close();
    s_link = false;
    s_ndev = 0;
    s_hub = 0;
    s_hubMask = -1;
    s_sda = s_scl = -1;
    s_laserUp = false;
    pinMode(PIN_Y, INPUT);
    pinMode(PIN_W, INPUT);
}

/* The MIDI unit the Recon was told of: its port opened at once, and kept whether it is in or not. The Synth's
 * is driven both ways here (a unit in its place may not pull the line up). */
static void midi_open(uint32_t now)
{
    s_lookAt = now ? now : 1;
    if (s_pmode == PM_SYNTH) {
        s_synth = grove_uart_open_tx(PIN_Y, MIDI_BAUD, false);
    } else if ((s_uart = grove_uart_open(PIN_W, PIN_Y, MIDI_BAUD))) {
        grove_uart_stay();
        grove_uart_bytes(on_byte);
        s_urx = PIN_W;
        s_utx = PIN_Y;
        s_ubaud = MIDI_BAUD;
        s_umidi = true;
        s_umesh = false;
        s_mOut = grove_uart_out();
    }
    if (!s_synth && !s_uart) Serial.println("[GROVE] no RMT channel for MIDI");
    midi_begin(now);
    name_unit();
    report(now);
}

static void laser_line(uint32_t now, bool force)
{
    char j[LINK_PAYLOAD_MAX + 1];
    int n = s_pmode == PM_KEY
                ? snprintf(j, sizeof j, R"({"s":"key","a":0,"pressed":%d,"presses":%lu,"holdms":%lu})",
                           !s_beam, (unsigned long)s_brk, (unsigned long)s_brkMs)
                : s_pmode == PM_LASER_RX
                ? snprintf(j, sizeof j, "{\"s\":\"laserrx\",\"a\":0,\"beam\":%d,\"brk\":%lu,\"brkms\":%lu}", s_beam ? 1 : 0,
                           (unsigned long)s_brk, (unsigned long)s_brkMs)
                : snprintf(j, sizeof j, "{\"s\":\"lasertx\",\"a\":0,\"laser\":%d,\"blink\":%u,\"link\":%d}", s_txOn || s_link ? 1 : 0,
                           s_blinkMs, s_link ? 1 : 0);
    if (!fmt_ok(n, sizeof j)) return;
    uint16_t h = hash16(j, n);
    if (!force && h == s_laserHash && now - s_laserSentAt < SAME_MS) return;
    s_laserHash = h;
    s_laserSentAt = now ? now : 1;
    send_line(j, n);
}

static void laser_tick(uint32_t now)
{
    if (!s_laserUp) {
        s_laserUp = true;
        if (s_pmode == PM_LASER_RX || s_pmode == PM_KEY) {
            pinMode(PIN_W, INPUT_PULLUP);       /* its output on white, read with a pull-up as M5's driver does */
            s_beam = s_beamRaw = digitalRead(PIN_W) == HIGH;
            s_beamRawAt = now;
        } else if (!s_link) {
            pinMode(PIN_Y, OUTPUT);             /* its input on yellow: high, the laser on */
            digitalWrite(PIN_Y, s_txOn ? HIGH : LOW);
            s_blinkAt = now;
        }
        report(now);
        laser_line(now, true);
    }
    if (s_pmode == PM_LASER_RX || s_pmode == PM_KEY) {
        bool raw = digitalRead(PIN_W) == HIGH;
        if (raw != s_beamRaw) {
            s_beamRaw = raw;
            s_beamRawAt = now;
        } else if (raw != s_beam && now - s_beamRawAt >= LASER_BRK_MS) {
            s_beam = raw;
            if (!raw) {                         /* broken: from when it went low */
                s_brk++;
                s_brkAt = s_beamRawAt ? s_beamRawAt : 1;
            } else if (s_brkAt) {
                s_brkMs = s_beamRawAt - s_brkAt;
            }
            laser_line(now, true);              /* at once */
            return;
        }
    } else if (s_link) {
        grove_uart_send_tick(now);
        uint8_t id = 0;
        int sent = grove_uart_sent(&id);
        if (sent) {
            char j[64];
            int n = sent > 0 ? snprintf(j, sizeof(j), "{\"s\":\"uart\",\"sent\":%d,\"id\":%u}", sent, id)
                             : snprintf(j, sizeof(j), "{\"s\":\"uart\",\"err\":\"not sent\",\"id\":%u}", id);
            if (fmt_ok(n, sizeof(j))) send_line(j, n);
        }
    } else if (s_blinkMs && now - s_blinkAt >= s_blinkMs / 2u) {
        s_blinkAt = now;
        s_txOn = !s_txOn;
        digitalWrite(PIN_Y, s_txOn ? HIGH : LOW);
        return;                                 /* the blink is no news: its line says it blinks */
    }
    if (now - s_reportAt >= REPORT_MS) report(now);
    laser_line(now, false);
}

/* "laser on|off|blink <ms>|link on|off": the Laser TX. NULL done, else why not. */
static const char *laser_ctl(const char *a)
{
    if (s_pmode != PM_LASER_TX) return "not in laser-tx mode";
    uint32_t now = millis();
    if (!strcmp(a, "link on") || !strcmp(a, "link off")) {
        bool on = a[6] == 'n';
        if (on == s_link) return nullptr;
        if (on) {
            s_blinkMs = 0;
            if (!grove_uart_open(PIN_W, PIN_Y, LASER_BAUD)) return "no RMT channel";   /* resting high: the laser on */
            s_link = true;
        } else {
            grove_uart_close();
            s_link = false;
            s_laserUp = false;                  /* its pin an output again, next pass */
        }
    } else if (s_link) {
        return "the link has the laser (link off first)";
    } else if (!strcmp(a, "on") || !strcmp(a, "off")) {
        s_blinkMs = 0;
        s_txOn = a[1] == 'n';
        digitalWrite(PIN_Y, s_txOn ? HIGH : LOW);
    } else if (!strncmp(a, "blink ", 6)) {
        char *e;
        long ms = strtol(a + 6, &e, 10);
        if (e == a + 6 || *e || ms < 50 || ms > 10000) return "blink 50-10000 ms";
        s_blinkMs = (uint16_t)ms;
        s_blinkAt = now;
    } else {
        return "laser on, off, blink <ms>, link on|off";
    }
    laser_line(now, true);
    return nullptr;
}

void grove_begin(void)
{
#ifdef ESP_PLATFORM
    Preferences prefs;
    if (prefs.begin("glass", true)) {
        glassMount = prefs.getUChar("mount", 2) & 3;
        prefs.end();
    }
    if (!s_mx) s_mx = xSemaphoreCreateMutexStatic(&s_mxBuf);
#endif
    s_lookAt = 0;                               /* the first look comes at once */
}

void grove_pause(bool on)
{
    bool held = bus_take(200);                  /* the cameras' task's transfer done first */
    s_paused = on;
    if (on) {
        th_cut();
        if (s_bus) {
            Wire.end();
            s_bus = false;
        }
        midi_end();
        synth_stop();
        uart_stop();                            /* its RMT channels too; found again after */
        if (s_link) grove_uart_close();
        s_link = false;
        s_laserUp = false;
    } else {
        s_lookAt = 0;
    }
    if (held) bus_give();
}

void grove_send(const uint8_t *p, int n, uint8_t id)
{
    const char *err = nullptr;
    if (s_paused || (!s_uart && !s_link)) err = s_pmode == PM_LASER_TX ? "laser link off" : "no serial unit";
    else if (s_uart && s_umidi) err = "a midi unit takes no text";
    else if (n <= 0) err = "empty";
    else if (!grove_uart_send(p, n, id)) err = "busy";
    if (!err) return;                           /* its answer comes once it has gone (uart_tick) */
    char j[80];
    int k = snprintf(j, sizeof(j), "{\"s\":\"uart\",\"err\":\"%s\",\"id\":%u}", err, id);
    if (fmt_ok(k, sizeof(j))) send_line(j, k);
}

/* ------------------------------------------------------------- the units the Recon drives */
/* The device a command is for: the first of chips a or b on channel ch (-1: the port's own first,
 * then any). */
static Dev *ctl_dev(Chip a, Chip b, int ch)
{
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s_ndev; i++) {
            Dev &d = s_dev[i];
            if (d.chip != a && d.chip != b) continue;
            if (ch >= 0 ? d.ch == ch : (pass || d.ch == DIRECT)) return &d;
        }
    return nullptr;
}

/* "@3 " at *t: that PaHub channel (and t moved past it); else -1. */
static int ctl_ch(const char **t)
{
    if (**t != '@') return -1;
    char *e;
    long ch = strtol(*t + 1, &e, 10);
    if (e == *t + 1 || ch < 0 || ch >= HUB_CHS) return -2;
    *t = e;
    while (**t == ' ') (*t)++;
    return (int)ch;
}

static void le32_put(uint8_t *b, int32_t v)
{
    for (int i = 0; i < 4; i++) b[i] = (uint8_t)((uint32_t)v >> (8 * i));
}

/* A command to a unit the Recon drives (relay, dac, servo, roller): NULL done, else why not. */
static const char *drive(const char *c)
{
    const char *t = strchr(c, ' ');
    if (!t) return "bad command";
    while (*t == ' ') t++;
    int ch = ctl_ch(&t);
    if (ch == -2) return "bad channel";
    long v[3];
    int nv = 0;
    const char *word = t;                       /* the roller's off / spd / pos */
    if (!strncmp(c, "roller", 6)) {
        while (*t && *t != ' ') t++;
        while (*t == ' ') t++;
    }
    while (*t && nv < 3) {
        char *e;
        v[nv] = strtol(t, &e, 10);
        if (e == t) return "bad number";
        nv++;
        t = e;
        while (*t == ' ') t++;
    }
    if (*t) return "bad number";
    Dev *d;
    uint8_t b[6];
    bool ok;
    if (!strncmp(c, "relay ", 6)) {
        if (nv != 1 || v[0] < 0 || v[0] > 15) return "relays 0-15";
        if (!(d = ctl_dev(CH_4RELAY, CH_4RELAY, ch))) return "no 4relay unit";
        if (!hub_select(d->ch)) return "bus";
        ok = wreg(d->addr, 0x11, (uint8_t)(v[0] | v[0] << 4));   /* each relay's light with it */
    } else if (!strncmp(c, "dac ", 4)) {
        if (!(d = ctl_dev(CH_MCP4725, CH_GP8413, ch))) return "no dac unit";
        if (!hub_select(d->ch)) return "bus";
        if (d->chip == CH_MCP4725) {
            if (nv != 1 || v[0] < 0 || v[0] > 3300) return "mv 0-3300";
            uint16_t code = (uint16_t)((v[0] * 4095 + 1650) / 3300);
            const uint8_t f[2] = { (uint8_t)(code >> 8 & 0x0F), (uint8_t)code };   /* fast write: not its EEPROM */
            ok = wr(d->addr, f, 2);
        } else {
            if (nv < 1 || nv > 2 || v[0] < 0 || v[0] > 10000 || (nv == 2 && (v[1] < 0 || v[1] > 10000))) return "mv 0-10000";
            Out &o = d->cal.out;
            ok = o.set || wreg(d->addr, 0x01, 0x11);  /* 0-10 V, before the first */
            for (int i = 0; i < nv && ok; i++) {
                uint16_t code = (uint16_t)((v[i] * 32767 + 5000) / 10000) << 1;   /* 15 bits, shifted up one */
                const uint8_t f[3] = { (uint8_t)(i ? 0x04 : 0x02), (uint8_t)code, (uint8_t)(code >> 8) };
                ok = wr(d->addr, f, 3);
                if (ok) o.mv[i] = (uint16_t)v[i];
            }
            if (ok) o.set = true;
        }
    } else if (!strncmp(c, "servo ", 6)) {
        if (nv != 2 || v[0] < 1 || v[0] > 8 || v[1] < 0 || v[1] > 180) return "servo 1-8, 0-180 degrees";
        if (!(d = ctl_dev(CH_8SERVOS, CH_8SERVOS, ch))) return "no 8servos unit";
        if (!hub_select(d->ch)) return "bus";
        uint8_t pin = (uint8_t)(v[0] - 1), m = 0;
        ok = rdreg(d->addr, pin, &m, 1) && (m == 3 || wreg(d->addr, pin, 3)) && wreg(d->addr, (uint8_t)(0x50 + pin), (uint8_t)v[1]);
    } else if (!strncmp(c, "roller ", 7)) {
        if (!(d = ctl_dev(CH_ROLLER, CH_ROLLER, ch))) return "no roller unit";
        if (!hub_select(d->ch)) return "bus";
        if (!strncmp(word, "off", 3) && !nv) {
            ok = wreg(d->addr, 0x00, 0);
        } else if (!strncmp(word, "spd ", 4) && nv == 1) {
            if (v[0] < -2100 || v[0] > 2100) return "rpm -2100 to 2100";
            b[0] = 0x40;
            le32_put(b + 1, (int32_t)(v[0] * 100));
            ok = wreg(d->addr, 0x01, 1) && wr(d->addr, b, 5) && wreg(d->addr, 0x00, 1);
        } else if (!strncmp(word, "pos ", 4) && nv == 1) {
            if (v[0] < -36000 || v[0] > 36000) return "degrees -36000 to 36000";
            b[0] = 0x80;
            le32_put(b + 1, (int32_t)(v[0] * 100));
            ok = wreg(d->addr, 0x01, 2) && wr(d->addr, b, 5) && wreg(d->addr, 0x00, 1);
        } else {
            return "roller off, spd <rpm>, pos <deg>";
        }
    } else {
        return "unknown";
    }
    if (!ok) return "not taken";
    d->readAt = 0;                              /* read again at once, and sent */
    d->sentAt = 0;
    return nullptr;
}

void grove_ctl(const uint8_t *p, int n)
{
    if (n==131 && p[0]==0xF5) { lcd_map_page(p); return; }
    if (n==242 && p[0]==0xF3) { lcd_enqueue(0,p[1],p+2,240); return; }
    if (n>=4 && p[0]==0xF4) { lcd_enqueue(p[2],p[1],p+3,n-3); return; }
    if (n==1 && p[0]==0xF3) { lcd_reset(); return; }
    if (n == 2 && p[0] == 0xF2) { glass_mount_set(p[1]); return; }
    if (n == 154 && p[0] == 0xF2) { glass_rx(p); return; }
    if (n == 1 && p[0] == 0xF2) { glassClockAt = ms_stamp(millis()); s_frameAt = 0; s_nextPage = 8; return; }
    char c[SHOW_MAX + 8];
    if (n <= 0 || n >= (int)sizeof c) return;
    memcpy(c, p, (size_t)n);
    c[n] = 0;
    char j[96];
    int k = 0;
    if (!strcmp(c, "tare")) {                   /* the weight unit: what is on it now reads 0 (M5's setOffset) */
        bool done = false, any = false, held = bus_take(100);
        for (int i = 0; i < s_ndev && !s_paused && s_bus; i++) {
            Dev &d = s_dev[i];
            if (d.chip != CH_SCALES) continue;
            any = true;
            if (held && hub_select(d.ch) && wreg(d.addr, 0x50, 0x01)) done = true;
            d.sentAt = 0;                       /* its next reading goes at once */
        }
        if (held) bus_give();
        k = any ? snprintf(j, sizeof j, "{\"s\":\"scales\",\"tare\":%d}", done ? 1 : 0)
                : snprintf(j, sizeof j, "{\"s\":\"scales\",\"err\":\"no weight unit\"}");
    } else if (!strncmp(c, "baud ", 5)) {       /* the serial unit's rate, known (a UnitV2 talks at 115200) */
        uint32_t b = (uint32_t)strtoul(c + 5, nullptr, 10);
        if (s_uart && s_pmode != PM_MIDI) grove_uart_set_baud(b);
        uint32_t now_b = s_uart ? grove_uart_baud() : 0;
        k = snprintf(j, sizeof j, "{\"s\":\"uart\",\"baud\":%lu}", (unsigned long)now_b);
        if (s_uart && now_b != s_ubaud) {
            s_ubaud = now_b;
            name_unit();
            report(millis());
        }
    } else if (!strncmp(c, "thermal ", 8)) {    /* Thermal2's refresh and noise filter, from its next step */
        char *e = nullptr;
        unsigned long r = strtoul(c + 8, &e, 10), nz = e && *e == ' ' ? strtoul(e + 1, &e, 10) : 99;
        if (e && !*e && r <= 7 && nz <= 15) {
            if (r != s_t2Rate || nz != s_t2Noise) {
                s_t2Rate = (uint8_t)r;
                s_t2Noise = (uint8_t)nz;
                s_t2Gen = (uint8_t)(s_t2Gen + 1);
            }
            return;                             /* not answered: it comes again every few seconds */
        }
        k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"bad thermal\"}");
    } else if (!strncmp(c, "mode ", 5)) {       /* the port's mode: AUTO, or a unit the Recon is told of */
        static const char *const k_pm[] = { "auto", "laser-rx", "laser-tx", "synth", "midi", "key" };   /* PortMode's order */
        const char *m = c + 5;
        int pm = -1;
        for (int i = 0; i < (int)(sizeof k_pm / sizeof k_pm[0]); i++)
            if (!strcmp(m, k_pm[i])) pm = i;
        if (pm < 0) {
            k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"mode auto, laser-rx, laser-tx, synth, midi, key\"}");
        } else {
            if (pm == s_pmode) return;          /* sent again every few seconds: nothing to do */
            bool held = bus_take(200);
            port_release();
            s_pmode = (uint8_t)pm;
            s_brk = s_brkAt = s_brkMs = 0;
            s_txOn = true;
            s_blinkMs = 0;
            s_lookAt = 0;                       /* AUTO: looked at at once */
            s_reportAt = 0;
            if (held) bus_give();
            Serial.printf("[GROVE] port mode %s\n", m);
            return;
        }
    } else if (!strncmp(c, "laser ", 6)) {
        const char *why = laser_ctl(c + 6);
        if (!why) return;
        k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"%s\"}", why);
    } else if (!strncmp(c, "synth ", 6)) {      /* the Unit Synth's and the Unit MIDI's synthesizer */
        const char *why = synth_ctl(c + 6);
        if (!why) return;                       /* done: its reading says what is set */
        k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"%s\"}", why);
    } else if (!strncmp(c, "show ", 5)) {       /* the small screens' text: drawn from their next pass */
        if (strcmp(s_show, c + 5)) strlcpy(s_show, c + 5, sizeof s_show);
        return;
    } else if (!strncmp(c, "clock ", 6)) {      /* the Digi-Clock's */
        if (strcmp(s_clockText, c + 6)) strlcpy(s_clockText, c + 6, sizeof s_clockText);
        return;
    } else if (!strncmp(c, "relay ", 6) || !strncmp(c, "dac ", 4) || !strncmp(c, "servo ", 6) || !strncmp(c, "roller ", 7)) {
        const char *why = "no unit";
        if (!s_paused && s_bus && bus_take(100)) {
            why = drive(c);
            bus_give();
        }
        if (!why) return;                       /* done: its reading comes at once */
        k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"%s\"}", why);
    } else {
        k = snprintf(j, sizeof j, "{\"s\":\"grove\",\"err\":\"unknown\"}");
    }
    if (fmt_ok(k, sizeof j)) send_line(j, k);
}

/* loop()'s own work on the port (the bus's lock held): looks, the units' reads, the reports. */
static void tick_port(uint32_t now)
{
    if (s_pmode == PM_LASER_RX || s_pmode == PM_LASER_TX || s_pmode == PM_KEY) {
        laser_tick(now);
        return;
    }
    if (s_synth) {
        synth_tick(now);
        return;
    }
    if (s_uart) {
        uart_tick(now);
        return;
    }
    if (s_pmode != PM_AUTO) {                   /* the Synth or the MIDI unit told of */
        if (!s_lookAt || now - s_lookAt >= LOOK_MS) midi_open(now);
        return;
    }
    if (s_synAgain) {                           /* what looks like a Synth: left alone until it is asked again */
        if (now - s_synAgain >= SYN_AGAIN_MS) look(now);
        return;
    }
    uint32_t every_ms = s_ndev && !s_retry ? RELOOK_MS : LOOK_MS;
    if (!s_lookAt || s_relook || (now - s_lookAt >= every_ms && !th_alone(now))) {
        look(now);
        return;
    }
    if (!s_ndev) {                              /* nothing there: said again now and then, so the S3 knows the C5 looks */
        if (now - s_reportAt >= REPORT_MS) report(now);
        return;
    }
    if (s_suspect) {                            /* a read failed: a serial unit there now? Asked before any more I2C */
        s_suspect = false;
        if (uart_look(now)) return;
        bus(s_sda, s_scl);                      /* (freed, should a chip hold it) */
        if (!hub_select(s_failCh) || !present(s_failAddr)) {   /* the chip gone: pulled out, or another unit in its place */
            look(now);
            return;
        }
    }
    if (!s_bus) bus(s_sda, s_scl);
    char j[LINK_PAYLOAD_MAX + 1];
    for (int i = 0; i < s_ndev; i++) {
        Dev &d = s_dev[i];
        if (d.readAt && now - d.readAt < every(d)) continue;
        d.readAt = now ? now : 1;
        bool ok = hub_select(d.ch);             /* its channel open (all closed for the port's own) */
        if (ok && !d.ready) {
            Chip was = d.chip;
            d.ready = setup_dev(d);
            if (d.chip != was) {                /* its set up found it is something else (an MLX90641) */
                name_unit();
                report(now);
            }
        }
        ok = ok && d.ready && read_dev(d, now, j, sizeof(j));
        d.fails = ok ? 0 : (uint8_t)(d.fails + 1);
        if (!ok) {
            s_suspect = true;
            s_failAddr = d.addr;
            s_failCh = d.ch;
        }
        if (d.fails >= 3) s_relook = true;      /* pulled out, reset, or wedged: look again, and tell it apart again */
        break;                                  /* one device a pass: loop() stays quick */
    }
    if (now - s_reportAt >= REPORT_MS) report(now);
}

void grove_out(void)
{
    if (!s_paused) th_out();
}

void grove_tick(void)
{
    if (s_paused) return;
    uint32_t now = millis();
    s_tickAt = now ? now : 1;
    th_out();                                   /* a camera's newest frame, as the link takes it */
    th_note(now);
    if (bus_take(0)) {                          /* the cameras' task on the bus: the port's own work next pass */
        tick_port(now);
        lcd_flush();
        bus_give();
    }
#ifndef ESP_PLATFORM
    th_host();
#endif
}
