# Grove units on the Recon

The Recon's Grove port (J2, the left edge) is an HY2.0-4P M5Stack / Seeed port wired to the
C5: yellow = GPIO8, white = GPIO9, red = 3.3 V, black = GND. The C5's scanner image
(`sky-spy-c5/src/grove.cpp`) looks at it by itself. A line held high by a driver is a serial
unit's TX resting: the port is then a serial port (`grove_uart.cpp`, below) and never opened as
I2C. M5Stack's Unit Synth only listens, so it is told by its wiring (MIDI units, below). Otherwise
the C5 opens the port as I2C in both wirings (M5Stack puts SDA on yellow, Seeed on white), asks
every address, tells each chip apart by what it says about itself, and reads the units it knows.
Readings go to the S3 (`LINE SENSOR`), which shows each unit on a screen of its own (SENSORS),
logs them to the card, answers MCP's `grove_sensors` with them and sends them to the app as
`SENSOR {...}` lines (the app's Sensors > Grove view, a view of its own per unit too).

Three limits of the port shape what can work on it:

- **The red pin is 3.3 V**, the C5's own rail. Most M5Stack units regulate their 5 V pin down
  to 3.3 V with a low-dropout regulator, which passes 3.3 V through at about 3.1 to 3.25 V, so
  they run. Anything that needs real 5 V (a gas heater, a fan, a pump, a 5 V relay, a Linux
  camera) does not, and a unit that draws a lot (a Wi-Fi camera: 250 to 400 mA peaks) browns the
  C5 out. No M5Stack page rates any unit for 3.3 V; the table's 3.3 V column is our reading of
  each unit's parts.
- **GPIO8 and GPIO9 have no ADC** on the ESP32-C5 (ADC1 is GPIO1 to GPIO6). A Port B unit's
  analog output (Angle, Light's analog side, Earth, Fader, Tube Pressure) cannot be read. Their
  digital outputs can, once the port has a GPIO mode (Next steps).
- **No free UART.** The scanner image's UART0 is the link to the S3 and UART1 the onboard GPS;
  the C5's LP UART cannot reach GPIO8/9. So the RMT does the serial port: one TX and one RX
  channel, the bytes timed by the hardware, 9600 to 115200 baud and MIDI's 31250, 8N1
  (`lib/recon_shell/src/grove_uart_core.h`). A unit's rate is found from what it sends; a UnitV2
  is told 115200 when the S3 switches its function.

## Plugging in, pulling out, swapping

Units go in and out while the Recon runs, in any order. How soon the C5 notices, and how:

| What happens | Noticed | How |
|---|---|---|
| A unit into an empty port | within 3 s | the empty port is looked at every 3 s |
| An I2C unit pulled out, or swapped for another | at its next read (0.1 to 2 s) | a read fails, the chip no longer answers its address: looked at at once |
| A serial unit pulled out | 1.5 s | its TX line falls to the C5's pull-down; looked at at once |
| A serial unit swapped for an I2C unit | within 2 s | the I2C unit's pull-ups hold the line up as a resting TX does, so while the serial unit is quiet the C5 looks every 2 s whether the line is still driven; once it is not, the port is looked at at once |
| An I2C unit swapped for a serial unit | at the I2C unit's next read | the port is asked for a serial unit before any more I2C; one transfer at most reaches the serial unit |
| A serial unit restarting (its TX let go a moment) | stays | a line low under 1.5 s is no unplug |
| The Unit Synth into an empty port | within 3.5 s | its wiring has to show twice, 0.3 s apart |
| The Unit Synth pulled out | 0.1 s | its pull-up no longer holds its MIDI input up; its other line is looked at every 2 s for a unit put in its place |
| The Unit MIDI pulled out | 30 ms | its line low with no edge on it, at MIDI's rate (1.5 s before its first note) |
| More units on the port, or a hub's channel | within 30 s | looked at again every 30 s with units on it |

- **A serial unit's TX, and nothing else.** A line counts as one only when it passes two looks.
  First the C5 drives it low with its weakest drive for a third of a microsecond, sixteen times
  a quarter of a millisecond apart (its pull-up on between them), and reads it: a TX resting high
  holds it up, while an I2C unit's pull-ups, an empty line and noise cannot. Then the C5 puts its
  pull-down on that line alone for 5 ms: a TX holds it up a sixteenth of the time at the least,
  while an empty line falls and stays down and noise on it lifts it far less than a sixty-fourth.
  Before the looks the pin's output is taken back from the I2C controller or the RMT, because IDF
  leaves it routed from whichever had it last. Without that, the look drove the controller's idle
  high onto the line and read it back. After the first I2C scan an empty port then showed a
  serial unit that went every 1.5 s and came back at once, and an I2C unit (the TVOC unit) was
  taken for a serial one for good. A unit's RX on the other line is low about 2 us a look at
  most and never sees the pull-down. The console shows what the C5 saw:
  `[GROVE] a serial unit: its TX on GPIO9 (driven at 16 of 16 looks, high 100% of 4 ms under
  the C5's pull-down) ...`, and, once, `[GROVE] not a serial unit: ...` for a line that looked
  driven but fell.
- **A held bus.** A chip plugged in or pulled out mid-transfer can be left holding SDA low, and
  Wire neither notices nor clears it. Before the C5 takes the bus it clocks SCL up to nine times
  until SDA is let go, then sends a STOP; a look stopped short at a held bus is asked again once.
- **A chip not told apart at first** (still starting, an answer spoilt on the wire) is named by
  its address meanwhile and asked again at every look: 3 s apart its first four times, then 30 s
  apart for good.
- **TVOC (SGP30)**: named by its feature set, Sensirion's own check (product type 0, version 0x20
  on), asked twice, each answer waited for in full; a measurement is read 13 ms on (12 at most)
  and again a moment later if the chip is still at it.
- **TVOC warming up.** For 15 s after its IAQ init the SGP30 says 400 ppm / 0 ppb whatever the
  air, so for those 15 s the C5 sends no reading but the seconds until one,
  `{"s":"sgp30","a":88,"warmup":12}` (with a second's grace while it still says 400 / 0, for its
  clock against the C5's). That is at its start, and again each time the C5 sets it up again
  (after a minute of 400 / 0 on end: in clean air, or after a dip in its supply reset it). The
  Recon shows WARMING UP and the seconds left (the PaHub's page WARMING UP on its channel), the
  app "Warming up" and "A reading in 12 s", MCP's `grove_sensors` a `warming_up` entry, and the
  console's `grove` says so; none of them shows GOOD from those 400 / 0.

`test/host/grove_bus_test.cpp` runs each of these on simulated units and lines. Several pieces
are the real code, not stand-ins:

- the serial unit's still-there logic is `grove_uart_core.h`'s own `gu_here`;
- whether a line is a TX at all is its own `gu_probe`, run with the pins' outputs where IDF leaves
  them and with noise on the lines (the empty port's field log is reproduced with the look as it
  was);
- the Recon's keeping of a warm-up is `grove_warm_core.h`'s own, fed the C5's lines as they come.

`grove_uart_test.cpp` runs the still-there logic alone, and the look on lines modelled by the
nanosecond: an empty port under drift, spikes, mains hum and crosstalk; units sending on either
line; I2C pull-ups of 1 to 10 kOhm.

## Firmware reference for sensor readings

For the current device list see [Grove compatibility](#grove-compatibility). The driver and screen references also cover accessories requiring external power.

Everything below "named" is read; "named" units are found and named but not read yet. A chip
that answers but cannot be told apart (a unit's own MCU still booting: Thermal2 takes 100 ms,
NCIR2 200 ms, the scales 400 ms) is asked again 3 s apart, four times in all; after that it stays
named by its address. Readings that come out the same as the last go again only every 2 s.
The thermal cameras, the scales, NCIR2, TMOS PIR, KMeterISO, the PaHub's channels and the UnitV2
have run on a host against made-up chips and a made-up serial unit
(`test/host/grove_bus_test.cpp`), **not yet on a Recon with the real unit**.

| Unit | Chips at | Readings (`SENSOR` keys) | Told apart by |
|---|---|---|---|
| ENV / II / III / IV | DHT12 0x5C or SHT30 / SHT40 0x44, BMP280 0x76 or QMP6988 0x70 | `t` `h` `p` | SHT3x status word, SHT4x serial (CRCs); BMP280 0xD0 = 0x58; QMP6988 0xD1 = 0x5C; DHT12 checksum |
| CO2 / CO2L | SCD40 / SCD41 0x62 | `co2` `t` `h` | serial number with its CRCs |
| TVOC/eCO2 | SGP30 0x58 | `eco2` `tvoc`; `warmup` (seconds) instead, its 15 s after each init | feature set word |
| DLight | BH1750 0x23 | `lux` | answers its power-on command |
| NCIR | MLX90614 0x5A | `obj` `amb` | its object temperature with a good SMBus PEC |
| NCIR2 | STM32 0x5A (an MLX90614 behind it) | `obj` | not a bare MLX90614 or a TMOS PIR, then its emissivity at 0x10 (0.1-1.0) and a temperature at 0x00 |
| **Thermal** | MLX90640 0x33 | picture 32 x 24, `tmax` `tmin` `tc` `amb` | control register's reserved bits, then its EEPROM (an MLX90641's sets 0x240A bit 6) |
| **Thermal2** | ESP32 0x32 (an MLX90640 behind it) | picture 32 x 24, `tmax` `tmin` `tc` | device ID 0x04 = 0x90 0x64 |
| ToF, Mini ToF-90 | VL53L0X 0x29 | `mm` | 0xC0 = 0xEE, 0xC1 = 0xAA |
| ToF4M | VL53L1X 0x29 | `mm` | 16-bit 0x010F = 0xEA 0xCC |
| Sonic I2C | RCWL-9620 0x57 | `mm` | no ID: three bytes read that are not all ones (a blank EEPROM), and not a MAX3010x |
| TMOS PIR | STHS34PF80 0x5A | `pres` `mot` `amb` | WHO_AM_I 0x0F = 0xD3 |
| Weight I2C, Mini Scales | STM32 + HX711 0x26 | `wt` (grams); `grove tare` zeroes it | 0xFE version, 0xFF = 0x26 |
| KMeterISO | STM32 + MAX31855 0x66 | `tp` (thermocouple) `amb` (cold junction); `probe` FAULT | 0xFE version, 0xFF = 0x66 |
| Color | TCS34725 0x29 | `c` `r` `g` `b` `rgb` | ID 0x44 / 0x4D |
| IMU (Mini IMU) | MPU6886 0x68 | `ax` `ay` `az` `t` | WHO_AM_I 0x19 |
| Compass | QMC5883L 0x0D | `hdg` | 0x0D = 0xFF |
| Joystick | MEGA8A 0x52 | `jx` `jy` `btn` | three bytes, the last 0 or 1 |
| RTC | BM8563 0x51 | `time` `date` (`NOT SET` after it lost power) | its control bits that always read 0 |
| VMeter, AMeter | ADS1115 0x49 / 0x48 + EEPROM | `v`, `i` (with the unit's own calibration from its EEPROM) | comparator thresholds at reset, the EEPROM beside it |
| ADC | ADS1115 0x48-0x4B, ADS1100 0x48 | `adc` | reset config 0x8583; the ADS1100's config byte read back |
| Radar kit (Seeed MR60BHA2 kit) | XIAO 0x6E | `hr` `br` `dist` `pres` `n` `tg` `lux` ... | its block's "MR60" and checksum (`lib/oui_mesh/src/grove_radar.h`) |
| PaHub | PCA9548A 0x70-0x75 | (each channel's units, named and read one channel at a time) | a byte read is the mask last written |
| Gesture (U127) | PAJ7620 0x73 | `gest` (last gesture), `gcnt` (event count) | part ID 0x7620 |
| named: Heart | MAX30100 0x57 | | part ID 0xFF = 0x11 (MAX30102: 0x15), and 0x06 says something else |
| named: ENV Pro | BME688 0x77 | | 0xD0 = 0x61 |
| named: Thermal 16 x 12 | MLX90641 0x33 (Seeed) | | its EEPROM |
| PM2.5 (PMSA003, its own 5 V) | serial, 9600 | `pm1` `pm25` `pm10` (ug/m3), `n03`..`n100` (particles in 0.1 L) | its 32-byte frame: 0x42 0x4D, length 28, sum good (`lib/recon_shell/src/pms_core.h`) |
| ASR | serial, 115200 | `cmd` (its words), `cid`, `hn` (commands heard) | its 5-byte frame AA 55 id 55 AA (`asr_core.h`) |
| Synth | SAM2695 on yellow, MIDI 31250, listens only | `prog` (1-128) `vol` (%) `rev` (0-8), as set; `grove set synth ...` | its wiring: a strong pull-up on yellow, nothing on white (MIDI units, below) |
| MIDI | serial, MIDI 31250: its MIDI IN on white, its SAM2695 on yellow | the same and `thru`; played in: `msg` `mch` `keys` `n` `bpm` | MIDI's rate, then its first note (`midi_core.h`) |
| 4Relay | STM32 0x26 | `rl` (relays 1-4, bit 0 relay 1); `grove set relay <0-15>` | not the weight unit (no 0xFE / 0xFF), 0x10 one bit, 0x11 read back |
| DAC | MCP4725 0x60 | `vo` (V, read back); `grove set dac <mV>` | no ID: five bytes read as they are |
| DAC2 | GP8413 0x59 | `vo` `vo2` (as set, it has no read) `rng` 10; `grove set dac <mV> <mV2>` | no ID and no read: answering its address. Nothing written until asked |
| 8Servos (V1) | STM32 0x25 | `s1`..`s8` (degrees, pins set as servos); `grove set servo <n> <deg>` | 0xFF = 0x25, every pin's mode 0-5 |
| Roller485 / RollerCAN (I2C) | STM32 0x64 | `on` `mode` `rpm` `pos` `i` (A) `vin` `t`; `grove set roller off/spd/pos` | 0xFF = 0x64, product type 0xF4 = 1 or 2 |
| OLED | SH1107 0x3C | `txt` (what it shows) | its status read's ID, 0x07 in the low six bits |
| Mini OLED / Glass2 | SSD1315 or SSD1309 0x3C | `txt` | shared address after the SH1107 check |
| Glass | STM32 0x3D | `txt` | stable firmware version at 0xFE |
| Glass2 (alternate address) | SSD1309 0x3D | `txt` | no readable firmware register |
| LCD | ESP32 + ST7789 0x3E | `txt` | READ_ID 0x04 = 77 89 |
| Digi-Clock | STM32 + TM1637 0x30 | `txt` | 0xFE version |
| ID | ATECC608B 0x35 | `sn` (serial number, 18 hex) | woken by a general call; its config zone's serial (01 23 .. 01) with good CRCs; asleep again after |
| EXT.IO | PCA9554 0x27 | `io` (pins), `dir` (1 = input) | polarity register 0, a two-byte read the same register twice |

Distances are millimetres, `-1` when nothing is in range (the Recon and the app say FAR).
`pres` and `mot` are 1 or 0 (YES / NO).

How the sources were checked: the MLX90640's arithmetic against the worked example in Melexis's
datasheet (revision 13, every value it prints; its own example is inconsistent in one step, noted
in `test/host/grove_test.cpp`); the VL53L0X and VL53L1X through Pololu's own libraries
(`sky-spy-c5/src/tof`, MIT); Thermal2, NCIR2, Weight I2C, Mini Scales, KMeterISO, RCWL-9620 and
MAX30100 from M5Stack's own libraries and unit firmware. The STHS34PF80's registers past WHO_AM_I
(CTRL1 0x20, STATUS 0x23, FUNC_STATUS 0x25, TAMBIENT 0x28) are ST's register map as written down
here, not yet checked against a source.

**Scales (U108), the older unit with buttons, is not read right.** It answers at 0x26 like Weight
I2C and Mini Scales, with the same version and address registers, but M5Unit-Scales keeps its
weight elsewhere (raw at 0x10, the weight at 0x14 as int32 hundredths, the offset set through
0x24, its LED at 0x50, buttons at 0x20-0x23). Nothing on the bus tells it apart reliably, so it
is named WEIGHT and its `wt` is not grams, and TARE lights its LED instead of zeroing it.

**M5Stack's units the Recon drives or shows on (grove-m5)**, from M5Stack's own libraries (M5GFX,
M5Unit-RELAY, M5Unit-8Servo, M5Unit-Roller, M5Unit-DigiClock, UIFlow2's drivers) and the chips'
datasheets. Not yet tried on hardware. What is known not to be told apart:

- Glass2 at its factory address and Mini OLED have no unique readable ID. Auto lists both
  as **MINI / GLASS2**. Default text fits the Mini window. An app uses all 128 × 64 pixels
  of Glass2, so only part of it will appear on a Mini.
- 8Servos2 (U222) has another register map at the same 0x25; whether the V1 check above rejects it
  is not confirmed. A command is only written when asked.
- A PCF8574 at 0x27 (an LCD backpack, none of M5Stack's) sees the register number written while
  EXT.IO is looked for: its pins change for a moment.
- An SGP40 / SGP41 at 0x59 would be named DAC2; nothing is written to it unasked.
- The ASR unit can be asked for its version, but its speaker says it: it is named by the first
  command it hears instead. The PM2.5 kit's fan wants 5 V of its own (the port's red is 3.3 V).
- The small screens show the first reading of another unit on the port ("CO2|612 PPM"), else the
  Recon's clock in UTC ("RECON|12:34 UTC"; it keeps no time zone), else OUI SPY RECON. The
  Digi-Clock shows that reading's number, or HH:MM.

## Using Glass, Glass2 or Unit OLED as a second screen

Leave the port in Auto. Open Sensors on Recon to choose an output.

- **Mirror** fits the 320 × 172 screen into 128 × 64 monochrome. The status bar is included.
- **1:1** displays a native 128 × 64 crop around the last tap for legibility.
- **Alerts** uses the status bar’s active alert with large scrolling text. It shows Quiet when idle.
- **Clock** returns to the default text (the first reading on a hub, otherwise the UTC clock).
- For Glass and Glass2 choose 0°, Flip X, 180° or Flip Y for the viewing side. The choice and mode survive reboot.

To pin an open app, swipe up from the bottom bar. Open another app on Recon.
Swipe up again to swap the two. Swipe up from the launcher to unpin. Selecting Alerts
or Clock ends the pinned app. Input stays with the foreground app. Keyboard and pairing
overlays suspend frame sharing. Text can be hard to read at full-screen scale.
Each update is eight ordered pages. The shell samples at up to 20 Hz and retries a final change after 120 ms because
the panel may skip frames while busy. All modules still share hardware. Switching the
C5 away from the scanner for another use interrupts Grove and can close the pinned app.
The physical Glass2 has returned MIRROR and SETTINGS. Other panels and combinations
are verified only in simulation.

## Screen reference

On the Recon (SENSORS, 320 x 172) and in the app (Sensors > Grove) each unit gets a view of its
own; anything else gets tiles of its readings. Both draw the same numbers the same way.

| Unit | What the screen shows |
|---|---|
| Thermal, Thermal2 | the picture, smoothed or blocky, the hottest pixel ringed (the theme's accent), the coldest ringed (its title colour), the centre crossed; HOTTEST, CENTER (or a tapped SPOT), COLDEST, AMBIENT in the header; the top button freezes the frame; the palette strip opens OPTIONS, MAX makes the picture as large as the panel goes (below); left on the left; up to 16 pictures a second from Thermal, 32 from Thermal2 (below) |
| ToF, ToF4M, Sonic | the distance large (cm, or m past a metre), FAR when nothing is in range, a bar to the unit's range (2 m, 4 m, 4.5 m), nearest and farthest, a trace |
| Weight | grams (kg past a kilo), STEADY when four readings agree within 1 g, the peak, TARE |
| NCIR, NCIR2, KMeterISO | the object's (or probe's) temperature, ambient, the peak, a trace; KMeterISO's FAULT when the probe is open |
| CO2, TVOC | the level with GOOD / FAIR / POOR (CO2 1000 / 2000 ppm, TVOC 220 / 660 ppb), the temperature and humidity or eCO2 and the peak, a trace (the app a band bar too); TVOC's 15 s after each init, -- and WARMING UP with the seconds left |
| DLight, VMeter, AMeter, ADC | the value large (DLight with DARK to SUNLIGHT), lowest and highest, a trace |
| TMOS PIR | PRESENCE and MOTION, YES or NO, when each was last seen, the ambient temperature |
| IMU | a level bubble, pitch and roll, LEVEL within 2 degrees |
| Compass | a dial and the heading (the app its compass point too) |
| Color | a swatch, its hex, R, G and B bars |
| Joystick | the stick's position on a pad, X, Y, the button |
| RTC | the time and date, NOT SET when it lost power |
| PM2.5 | PM2.5 large with its US EPA band (GOOD to HAZARDOUS), PM1.0 and PM10, a trace |
| ASR | the newest command heard, whole, how long ago and how many; the two before it |
| Synth | KEYS (a piano keyboard, two fingers at once), PADS (eight drums), SOUND: its instrument by family and name, volume, reverb, STOP ALL (the app: up to four octaves, every finger, and the whole screen) |
| MIDI | PLAYED IN first: the last message, the keys held on a keyboard of every note, channel, tempo; then the Synth's pages, with THRU |
| 4Relay | RELAY 1-4 (a tap switches one), ALL OFF, ALL ON |
| DAC, DAC2 | each output's volts on its button: a tap opens the number pad (mV); 0 V |
| 8Servos | SERVO 1-8 with their angles: a tap opens the number pad (0-180) |
| Roller | SPEED and POSITION (a tap: the number pad), CURRENT, OFF, TURN (forward / reverse for the next), the supply |
| Gesture | last gesture, age and event count for up, down, left, right, forward, backward, clockwise, counterclockwise and wave |
| Glass, Glass2, OLED | pinned app or default text |
| Mini OLED, LCD, Digi-Clock | what the Recon puts on it, line by line |
| ID | its serial number |
| EXT.IO | its eight pins, HIGH lit, outputs named |
| UnitV2 | below |
| PaHub | its channels; then each channel's unit on a page of its own |

Temperatures show in Fahrenheit until Celsius is picked: on the Recon in a thermal camera's
OPTIONS, in the app on its thermal view (°F / °C), or on the console with `tempunit f|c`. The
Recon keeps the pick (NVS `recon-ui` `tempF`) and says it whenever it changes (`OK tempunit F`
or `C`); the app asks for it when it links and shows the same. Only what is shown changes: the
`SENSOR` lines, the card log, MCP and Home Assistant stay in Celsius.

## Thermal pictures, how fast

| | Before | Now |
|---|---|---|
| The MLX90640's refresh | its default, 2 subpages a second | 16 a second at 400 kHz (control register 0x800D code 5); 4 at 100 kHz (code 3) |
| Thermal2's refresh | its own setting (16 a second out of the box); about 1.5 frames a second measured on a Recon | 32 a second at 400 kHz (0x0B = 6), as M5Stack's SmoothDraw demo sets it; 8 at 100 kHz (4) |
| Frames from the C5 | one after every second subpage, at most every 900 ms: about 1 a second | one after every subpage: 16 a second (Thermal), 32 (Thermal2), half the pixels new in each (the camera's chess pattern) |
| The half not read this time | a subpage behind: a comb along moving edges | filled in from its new neighbours where they moved a degree or more (M5's rule, below) |
| To the S3 | after the rest of the C5's traffic each pass | first thing each pass of the C5's loop (grove_out), ahead of everything else |
| Left and right | as the sensor reads them: the scene mirrored, seen from behind the camera | turned at the S3 as each frame is put together (thermal_orient): left on the left, on the screen and in the app |
| Read by | loop(), 128 words a pass | a task of its own, a subpage whole as it lands (832 words, about 40 ms of the bus) |
| The S3's screen | the whole screen drawn and pushed for each picture (110 KB, 18 ms of the 50 MHz bus alone) | only the picture for each (168 x 126, 42 KB, 7 ms of the bus; maximized 196 x 147, 58 KB, 9 ms); the readings beside it 4 times a second, the header's AMB once a second, each only when its text changed |
| Readings and the card log | every frame | once a second |
| The app's picture | every frame | at most 4 a second, and only while Bluetooth has room |

The link carries a frame in about 2 ms (850 bytes at 4 Mbaud), so it was never what held it back.
The colours are spread over a span that widens at once and narrows slowly (four fifths of the way
in a second, never under 2 °C), so a hot hand passing through does not make the whole picture
flicker; the numbers beside it are each frame's own. The display has no tear line to wait on:
each picture goes in one write, so a seam can show for at most one refresh. Nothing queues: the
S3 draws the newest whole frame each pass of its loop, and the C5 keeps one frame going out and
one being made, a newer one replacing one still waiting.

Thermal2 is set as M5Stack's SmoothDraw demo sets it unless OPTIONS > CAMERA says otherwise (the
thermal screen, below): 32 subpages a second, noise filter 8 (changes
under about half a degree let go, larger ones passed on at once), auto refresh on (the unit loads
the next frame as soon as the last is read to its end), its statistics over the whole frame, and
its own LED, buzzer and alarms off (an alarm on the Recon goes through its buzzer and its mute).
Each setting is written only where the unit holds another, since it keeps them in its flash. A
subpage is 784 bytes from the unit, about 18 ms of the bus at 400 kHz, inside the 31 ms between
subpages; 64 a second would want 800 kHz, where M5 says errors rise. The MLX90640 read directly
sends its raw 832 words a subpage (about 37 ms at 400 kHz), so it stays at 16. A Thermal2 that
loads no frame for 300 ms is asked for one (0x6E = 0), and for each one after it.

Both cameras measure half their pixels each subpage, a chess board's. Where the half just read
moved a degree or more on average around a pixel of the other half, that pixel takes its new
neighbours' mean, as M5's demo does, so a moving hand shows no comb; elsewhere it keeps its own
reading, a subpage old. The first half read fills the whole picture, so the first frame is whole.
One difference from M5's demo: there the movement is measured against the picture drawn last,
fills and all, and a hot spot one pixel wide, once filled wrongly, is filled wrongly every other
subpage for good, blinking between its own temperature and its neighbours' in a still scene (M5's
loop, run as written). Here the movement is each pixel's reading against its own last reading, and
the fill goes only into the frame sent, never back into the readings.

## The thermal screen

With its controls the picture is 168 x 126 (blocky, 160 x 120: five screen pixels to each of the
camera's), the colour strip beside it, HOTTEST, CENTER (or SPOT) and COLDEST beside that with the
mark each has on the picture, and under them OPTIONS (the palette's colours and F or C) and MAX.
A tap on the picture reads that spot; a tap on SPOT, the centre again. The top button freezes the
picture (FROZEN on it: a tap, live again). MAX (or OPTIONS > MAXIMIZE) drops the header and the
buttons: the picture as tall as the panel is above the bottom bar, 196 x 147 in the middle (blocky,
192 x 144, six to one), its corners rounded clear of the panel's; the three readings down the left;
down the right the colour scale with how many of the picture's pixels have each colour beside it
(M5Stack's histogram) and the span's two ends. A tap anywhere, or back (the bottom button twice,
a hold on the screen): the controls again. The read-outs, the histogram and the header redraw four
times a second at most, and only the picture's own area goes to the panel with each frame.

Each frame is drawn in the pass of the shell loop its last piece comes in, right after the link's
bytes are read (`shell_link_hook`), before the pass's other work: the running mode's loop, the
services, the screen's read-outs. Frames that came in together are drawn once, the newest. The
link read takes what has come, never waiting to fill its buffer, and the picture goes to the panel
in two halves of the strip, one filled while the other is on the wire. The Detector, BLE SNIFF and
PCAP keep their loops' pace (every 100, 20 and 20 ms) without holding the shell's loop for it: the
Detector's `delay(100)` held every screen to about eight passes a second, so the picture was about
a tenth of a second old on the glass.

OPTIONS is three pages of eight tiles (a swipe between them; the top button or back, to the picture),
each kept in NVS (`recon-ui` `thOpt`, `thermal_opts.h`):

| Page | Tiles |
|---|---|
| COLOURS | HEAT, WHITE HOT, RAINBOW (the Recon's), GOLDEN, SPECTRUM, IRON BLACK, CAM (M5Stack's own maps, colour for colour: its rainbow is SPECTRUM, its grayscale WHITE HOT); LIGHTS: CROSS HAIR, HOTTEST or THEME |
| PICTURE | MARKS (ALL; or only HOTTEST, COLDEST or CENTER with its temperature beside it, as M5Stack's demo draws it), PIXELS (SMOOTH or BLOCKY), MIRROR, FLIP, AREA (WHOLE, HALF or QUARTER: the middle of the picture HOTTEST, COLDEST, the alarms and the lights look at, framed on the picture), UNITS (F or C), FREEZE, MAXIMIZE |
| CAMERA | RATE (32 a second down to one every 2 s) and NOISE (OFF, 4, 8, 12, 15): Thermal2's own, grey on the MLX90640; HIGH ALARM and LOW ALARM: a level typed in the unit shown (a trailing F or C says another; empty, off), yellow while armed |

An alarm beeps at once and then every second while the hottest pixel is at or over the high level
(4 kHz, the piezo's resonance, its loudest) or the coldest at or under the low one (3 kHz), the reading red and the picture's frame
red; it is over half a degree back. The beeps go through the buzzer and its switch (SETTINGS),
never the unit's own buzzer, which stays off. Rate and noise go to the C5 as `thermal <rate>
<noise>` (`LINK_CMD_GROVE_CTL`) when changed and again every 5 s while Thermal2's frames come, so a
C5 restarted takes them; it writes the unit only where it holds another, and a refresh past 32 a
second (64, which wants an 800 kHz bus) is held at 32.

While the screen is up (its options too), the NeoPixels show what LIGHTS says. CROSS HAIR, the
default: the colour on the screen where the crosshair points (the centre, or a tapped spot), the
average of the 3 x 3 pixels there, read from each picture as it is drawn before the cross goes over
it. It goes to the C5 with that picture, only when it changed, with a byte after the scene
(`FX_SCENE_NOW`, `fx_now.h`) that has the C5 show it at once instead of fading into it, so the lights change
with the screen; an older C5 image reads the scene and fades. On OPTIONS they keep the last
picture's colour. HOTTEST: the palette's colour for the hottest pixel's temperature on a fixed
scale, 15 °C coldest to 45 °C hottest (a room in the cool colours, a face warm, a hot drink at the
top: the screen's own scale follows the scene, so there the hottest pixel is always about the top
colour), smoothed over a quarter second, a new colour taken at most every 400 ms, which the C5
fades into over 300 ms: a glide, never a step. A LIGHTS kept by an image before this one as on
(then the hottest's colour) is CROSS HAIR now. SETTINGS > LED still sets how bright (OFF dark);
off the screen, or with LIGHTS on THEME, they go back to the theme's look.

What M5Stack's Thermal2 demo offers, and where it is here: its five colour maps (COLOURS); its
highest, lowest and centre markers (MARKS); its layouts with a histogram (MAX); its noise filter
on or off and its refresh rates (CAMERA, 0-15 and 0.5-32 a second); its high and low alarms
(CAMERA, on the Recon's buzzer); its monitor area (AREA). Beyond it: blocky or smoothed, mirror and
flip, freeze, a tapped spot, F or C, the steadied colour span, and the lights.

`grove thermal` says how it is going: over the last 10 s, the frames a second the S3 took in, the
gaps in their numbers, the frames given up for a lost piece, the longest wait between two and the
link's packets with a bad CRC (bytes lost on the way, any kind of packet); the pictures drawn a
second with the time to draw one and to push it, each picture's age once on the glass (from its
last piece in to its push done), and two guards: the pictures over the draw budget (canvas and
push over 24 ms, part 1's as measured on a Recon, 8.9 + 15.2 ms, which every view is to stay under) and those
late (on the glass over 40 ms after their last piece came); LIGHTS and the new colours it sent a
second; the pictures sent to the app and those skipped for Bluetooth; then the C5's own line
(every 10 s while a camera streams): the refresh set, subpages a second, those lost or read across
the next, the read and arithmetic times, frames made, sent and dropped, and how long a frame
waited to go out (queue). A second line, `grove thermal loop`, gives the shell loop's own last
10 s (`loop_prof.h`): its passes a second, their time and the longest, the four steps that took
most of it (as `rb_crash_phase` names them: a mode's loop is `service: mode`, the picture
`loop: link frame`) with their share and longest at a go, and the mode running. The SENSOR lines
on the console are not a count of frames: they go to the app at most 4 a second.

The link's receive FIFO (128 bytes) goes to the driver at 64 bytes, not its 120: at 5 Mbaud a
byte is 2 µs, and the 8 left over gave its interrupt 16 µs before bytes were lost. A frame lost
that way shows as one gap, one lost and a bad CRC together.

The renderer (`thermal_pic.h`) is held to part 1's by a host test (`thermal_pic_test`): every view
pixel for pixel against part 1's and part 2's renderers, and each of the Thermal's four views at
most 0.9 of part 1's normal frame's time, part 2's maximized draw (the slow one) failing it.

## Serial units

A unit whose TX rests high on yellow or white is a serial unit: the other line is its RX. The C5
says so (`{"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"SERIAL"}`) and passes each line it
sends to the S3. What the S3 does with the lines depends on what they are:

- **A Meshtastic node in TEXTMSG mode** (M5Stack's Unit C6L): `Name: text` lines, shown as
  messages. `grove send <text>` sends one to the mesh through it (`MESHTASTIC`).
  Auto shows `C6L?` for a quiet serial device at 38400 baud on RX 9 and TX 8. These settings
  are shared by other devices. A sender-prefixed line identifies the Meshtastic format.
  No identification probe is sent because the radio could broadcast it.
- **M5Stack's UnitV2 camera**: its JSON lines (below). `UNITV2`.
- **M5Stack's Unit MIDI**: MIDI, at 31250 baud (below). `MIDI`.
- Anything else: its lines as text.

The console: `grove` (what is on the port), `grove send <text>`, `grove cam [function]`,
`grove tare`, `grove thermal` (above), `tempunit [f|c]`. The S3 tells the C5 through
`LINK_CMD_GROVE_TX` (bytes for the unit) and `LINK_CMD_GROVE_CTL` (`tare`; `baud <rate>`;
`thermal <rate> <noise>`, above; `mode` and `synth`, below). Over
MCP, `grove`, `grove cam` and `grove thermal` read (SENSORS); `grove cam <function>` and `grove
tare` act (SENSORS and CONTROL); `grove send` also needs MESH; `tempunit` reads with no grant,
`tempunit f|c` needs CONTROL.

## MIDI units: M5Stack's Unit Synth and Unit MIDI

Both have Dream's SAM2695, a synthesizer with General MIDI's 128 instruments and its drums. The
**Unit Synth (U178)** plays it through a speaker. The **Unit MIDI (U187)** has a MIDI IN, a MIDI OUT
and the synthesizer on an audio jack: plug a keyboard into it and the Recon shows what is played.
They are units like any other: found by themselves, each on a screen of its own in SENSORS and in the
app. The Recon makes no other use of them (no alert sounds through them, no music).

**How they are found** (`grove_uart_core.h`, `midi_core.h`):

- **Synth.** It only listens, so nothing it sends can give it away; its wiring does. Yellow, its MIDI
  input, rests on 2.2 kOhm to its own 3.3 V, and white goes nowhere. So, after the look for a serial
  unit and before any I2C: yellow holds up against the C5's pull-down, white goes wherever the C5's
  own pull takes it, and yellow, held low about a microsecond and let go, is high again in under a
  quarter of the time white takes. Seen twice, 0.3 s apart, it is taken; in between the port is left
  alone, so no I2C is sent at what may be a MIDI input. The console says both times it measured:
  `[GROVE] a Synth: its MIDI input on GPIO8 (pulled up, high again in N ns; white loose, N ns)`.
- **MIDI.** Its MIDI IN comes to the C5 on white, which rests high: a serial unit, `SERIAL` at first.
  With the first note played into it the rate comes out as 31250, MIDI's and nothing else's here, and
  the next message names it `MIDI`. Until then **the Recon sends it nothing by itself**: an unnamed
  serial unit could be a Meshtastic node, which puts what it hears on its mesh. With no keyboard on
  it, pick it by hand (Port mode, below), and its synthesizer plays at once.

**What is set** (the instrument, the volume, the reverb) is kept by the C5: the SAM2695 never answers
and cannot be read. All of it goes to the unit half a second after it gets power, and again when it
comes back; it is lost when the C5 restarts (GRAND PIANO, 60 %, no reverb). The Synth's 100 % is held
at 100 of the chip's 127, because its speaker amplifier runs off the port's 3.3 V. Every note
struck from the Recon or the app is let go by itself after 10 s at the most, should its letting go
never come (the app gone, the Recon restarted), 16 notes at once.

**THRU** (Unit MIDI, on unless turned off) passes what is played in on to its synthesizer and its MIDI
OUT, as whole messages, without the keep-alive and reset bytes. (A switch on the unit picks what the
MIDI OUT jack carries: what the Recon sends, or MIDI IN straight through.) A keyboard that stops its
keep-alive for a second was unplugged: everything it held is let go.

The console, MCP (`grove_sensors` reads; `grove set` acts: SENSORS and CONTROL) and the app:

| `grove set synth ...` | |
|---|---|
| `on <note> [velocity]`, `off <note>` | a key down, a key up: notes 0-127 (60 is C4), velocity 1-127 |
| `note <note> [velocity] [ms]` | a note that ends by itself (100, 400 ms; 20-10000) |
| `drum <note> [velocity]` | a drum: General MIDI's notes on channel 10 (36 the kick, 38 the snare) |
| `prog <1-128>` | the instrument |
| `vol <0-100>`, `reverb <0-8>` | the volume in %; the reverb, 0 none |
| `stop` | every sound off, every key let go |
| `thru on\|off` | Unit MIDI: what is played in goes on, or not |

The readings, as `SENSOR` lines (what is played in at most ten times a second, with every key struck
since the last line in it, so none is missed; the card's log gets one of each every 10 s at most):

    {"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}
    {"s":"synth","a":0,"prog":1,"vol":60,"rev":0}
    {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"MIDI"}
    {"s":"synth","a":0,"prog":1,"vol":60,"rev":0,"thru":1}
    {"s":"midi","a":0,"n":12,"mch":1,"msg":"C4 ON 100","keys":[60],"bpm":120}

`grove_bus_test.cpp` runs both on simulated units, plugged in, pulled out and swapped with the rest;
`grove_uart_test.cpp` the Synth's look on lines modelled by the nanosecond (leads of 10 cm to 2 m,
I2C units, weak pull-ups, noise); `midi_core_test.cpp` the messages; `midi_screen_test` the Recon's
pages under simulated fingers. **Not yet tried with the real units.**

## Port mode

Some units cannot be found by themselves, or only once they are used. So the port has a mode, picked
on the Recon (GROVE screen, its second page when nothing is found: PORT MODE; also on the screen of a
serial unit with no name yet and on a MIDI unit's SOUND page; a laser screen's PORT MODE button goes
back to AUTO), in the app (Port mode, on the Grove page and on a MIDI unit's Sound page), or with
`grove mode [auto|laser-rx|laser-tx|synth|midi]`. The Recon keeps it in flash and sends it to the C5
at once and every 5 s (a C5 started again is in AUTO). Outside AUTO the C5 neither looks for nor reads
anything else: the port is that unit's.

- **SYNTH**: the Unit Synth, taken as there with no look at its wiring.
- **MIDI**: the Unit MIDI from the start, at 31250: it plays with no keyboard on it. The Recon and the
  app say NOT PLUGGED IN while it is out (`"here":0`).
- **LASER RX, LASER TX**: below.

### M5Stack's Laser RX and Laser TX

Neither laser unit can be found by itself. The Laser TX (U066) has only an input (DIN on yellow;
white not connected). The Laser RX (U065) drives one output (DOUT on white; yellow not
connected), and with its beam on that output rests high, as a serial unit's TX does.

- **LASER RX**: white an input with the C5's pull-up (as M5's driver reads it). High is the beam
  received (M5's own demo runs 9600-baud serial over the beam, so its output idles high with the
  beam on). A low held 20 ms is a break: counted at once, its length kept once the beam is back.
  A serial link's bits (about 1 ms each) are not breaks. The C5 sends
  `{"s":"laserrx","a":0,"beam":1,"brk":3,"brkms":420}`. The Recon beeps and shows BEAM BROKEN
  wherever it is; its screen has BEAM, BREAKS, LAST LENGTH and how long ago the last two were.
  The app shows the same.
- **LASER TX**: yellow an output, high the laser on (M5's driver's `on()`; no datasheet says it).
  `grove set laser on|off|blink <ms>|link on|off` (blink 50-10000 ms). SERIAL LINK gives yellow
  to the RMT at 9600 baud, resting high (the laser on), and `grove send` and the app's messages
  go over the beam. The C5 sends `{"s":"lasertx","a":0,"laser":1,"blink":0,"link":0}`.

Both units want 5 V (M5's pages). On the port's 3.3 V red pin they may not run, or may run
weakly: give them their own 5 V and keep GND common (the red wire out, as for the cameras).

A Recon-to-Recon link: one Recon's Laser TX in SERIAL LINK, the other's Laser RX with its port on
AUTO, where it is heard as a serial unit at 9600 (the RX's output resting high with the beam).
Not tried: if its output needs a pull-up, the C5's look (a pull-down) may not see it driven.
The photodiode's top rate is not published (its receive band is 140-205 kHz); 9600 is M5's own
example's. Nothing here has been tried on hardware.

## Cameras

Every M5Stack camera unit is a 5 V part, and none runs from the Recon's 3.3 V red pin with its
Wi-Fi on (Unit CAM and CamS3: ESP32 / ESP32-S3, 250-400 mA peaks; UnitV2 and UnitV: 5 V at
500 mA, on USB-C by M5's own instructions). So:

- **The camera on its own power** (its USB-C, a power bank), and **a Grove lead with the red
  wire cut** (data and GND only). With the red wire in, a camera on USB pushes its 5 V into the
  C5's 3.3 V rail.

**UnitV2 detections (done).** Its stock firmware sends a JSON line on its Grove UART at 115200
while a function runs (`{"running":"Object Recognition","num":1,"obj":[{"type":"person","prob":0.94,"x":..}]}`)
and takes `{"function":"...","args":""}` to switch. The C5 hears it through the RMT; the first
line that reads as the UnitV2's names it (a line too long for the C5's 1 KB buffer still does, by
its `"running"` key). Its findings go to the S3 as one compact line (`unitv2_core.h`), at most
five a second, the same again only every 2 s:

    {"s":"unitv2","fn":"Face Detector","n":1,"o":[["face",90,100,80,120,140]]}

`o` holds up to six boxes, `[type, confidence %, x, y, w, h]` in its 640 x 480 frame; `txt` a
code's content (Code Detector, cut at a character with `"more":1`); `sc` the best match's score;
`lx` `ly` `lk` the lane line. Its answers to a switch (`msg`, or `err`) go on at once.

The S3's screen shows the boxes over its frame (people and faces in hot pink), the count, the
function running and a page of the thirteen functions to switch to (`grove cam <function>`
does the same from the console; the S3 first tells the C5 the camera's rate, 115200, since a
camera still quiet has not been heard at it). The app shows the same over a 4:3 frame, the code
it read with a copy button, each box's type and confidence, and a button that opens the camera's
own page (`http://10.254.239.1`, once the phone is on the camera's Wi-Fi, `M5UV2_...`). For
Camera Stream and Audio FFT, which send no findings, both say the picture is on the camera's
Wi-Fi. UnitV2's default Wi-Fi passwords are published: change them. Nothing is picked by hand, on
the Recon or in the app: the camera's screen comes up once the C5 hears it.

**UnitV detections (done).** With one of its V-Function firmwares (burned with M5Burner: face
detect, find code (QR, barcode, DataMatrix, AprilTag), motion, color tracker, target tracker,
tag reader, line tracker) it sends a JSON object after each recognition at 115200, ended by a bare
`\r`, its `"FUNC"` naming the firmware. The C5 reads it into the UnitV2's record
(`unitv2_core.h` `uv_parse`), names the port `UNITV`, and sends the same compact line, its boxes
scaled from the K210's 320 x 240 to 640 x 480 (that its firmware works at 320 x 240 is not
confirmed). The Recon's and the app's camera views show it; FUNCTION says its firmware, and
switching is refused (its firmware is its function). Not tried on hardware.

**Each M5Stack camera over the Grove port** (their stock firmware, December 2026):

| Camera | On its Grove port | Recon |
|---|---|---|
| UnitV2, UnitV2-M12, UnitV2-USB | JSON detections at 115200; switched by a JSON line | detections, switched (the M12 and USB differ only in hardware) |
| UnitV, UnitV-M12 (K210) | JSON detections at 115200 (V-Function) | detections; no picture |
| Unit CAM (U109, ESP32 + OV2640) | JPEG frames (`AA 55`, length, XOR), most likely 1.5 Mbaud (docs say 115200; not confirmed) | not yet: a bench check of its rate first; at 115200 a QVGA still would take about a second |
| Unit CamS3, CamS3-5MP | the S3's USB D+ / D-, not a UART | nothing over Grove; Wi-Fi only (below) |
| AtomS3R-CAM, AtomS3R-M12 | nothing from stock firmware (USB webcam, Wi-Fi) | nothing over Grove |
| Module LLM (YOLO11n) | an M-Bus module, not a Grove unit; JSON over UART, silent until set up | not a Grove unit |

No video comes through the Grove port: 115200 baud carries about 11 KB/s.

**Pictures through the Recon (later).** The Bluetooth console carries 3-5 KB/s, so a picture is
a slideshow: a 3 KB QQVGA JPEG about once a second. Unit CAM (end of life) is the only unit whose
stock firmware sends JPEGs on its Grove port (framed `AA 55`, most likely at 1.5 Mbaud): too fast
for the RMT. Either UART1 is lent to the Grove port while a camera is on it (the Recon then takes
its position from the phone's GPS meanwhile), or a small camera firmware (CamS3: its Grove pins
are its USB in stock firmware) sends one JPEG when asked, at a rate the RMT takes.

**Video: the camera's own Wi-Fi, straight to the phone (later).** CamS3's stock firmware is an
open access point (`UnitCamS3-WiFi`, one client, 192.168.4.1: `/api/v1/stream` MJPEG,
`/api/v1/capture` a JPEG, `/api/v1/status`); UnitV2's is `M5UV2_...` with its web view at
`http://10.254.239.1`. The Recon only says what is plugged in; the app would open the stream.
CamS3's access point has no password (anyone near can watch). The C5 should not join the camera's
network itself (its channel would be pinned and its scan stopped), and the camera's own traffic
shows up in the Recon's scans.

TimerCamera-X is not a Grove peripheral: its Grove port is its own I2C bus.

## Grove compatibility

Check both the power and firmware columns before choosing a unit. 3.3 V: **yes** runs; **yes\*** runs
with the caveat; **?** marginal or unknown; **no** needs 5 V or more current than the rail has.
"Recon": what the C5 does with it today.

### Port A (I2C)

| Unit (SKU) | Chips @ address | Measures | 3.3 V | Recon |
|---|---|---|---|---|
| ENV (U001), ENV II (U001-B), ENV III (U001-C), ENV IV (U001-D) | DHT12 0x5C / SHT30 0x44 / SHT40 0x44; BMP280 0x76 / QMP6988 0x70 | temperature, humidity, pressure | yes | read |
| ENV Pro (U169) | BME688 0x77 | VOC, T, RH, P | yes | named |
| CO2 (U103), CO2L (U104) | SCD40 / SCD41 0x62 | CO2, T, RH | yes\* (175-205 mA peaks while measuring) | read |
| TVOC/eCO2 (U088) | SGP30 0x58 | TVOC, eCO2 | yes | read |
| DLight (U136) | BH1750 0x23 | light | yes | read |
| NCIR (U028) | MLX90614 0x5A | IR temperature | yes | read |
| NCIR2 (U150) | STM32 0x5A | IR temperature, buzzer, LED | yes\* (LED dim) | read |
| Thermal (U016) | MLX90640 0x33 | 32 x 24 thermal | yes (23 mA) | read, picture |
| Thermal2 (U149) | ESP32-PICO 0x32 | 32 x 24 thermal | ? (ESP32 at dropout; M5 rates 5 V, 0.5 A) | read, picture |
| TMOS PIR (U185) | STHS34PF80 0x5A | presence, motion | yes | read |
| ToF (U010), Mini ToF-90 (U196) | VL53L0X 0x29 | distance 3-200 cm | yes | read |
| ToF4M (U172) | VL53L1X 0x29 | distance 4-400 cm | yes | read |
| Sonic I2C (U098-B1) | RCWL-9620 0x57 | distance 2-450 cm | ? (its transducer at 3.3 V: shorter range, untested) | read |
| Heart (U029) | MAX30100 0x57 | pulse, SpO2 | yes\* (LED rail marginal) | named |
| Gesture (U127) | PAJ7620U2 0x73 | 9 gestures | yes | read |
| Color (U009) | TCS34725 0x29 | colour | yes | read |
| Mini IMU (U095) | MPU6886 0x68 | 6-axis | yes | read |
| Mini IMU-Pro (U171), DoF6/9/10 (U228-U230) | BMI270 0x68/0x69 (+ BMP280 0x76, BMM350 0x14) | 6-10 DoF | yes | not yet (BMP280 part read) |
| BMM350 (U231), Compass | BMM350 0x14; QMC5883L 0x0D | magnetic field | yes | QMC5883L read; BMM350 not yet |
| Accel (U056) | ADXL345 0x53 | 3-axis | yes | not yet |
| Weight I2C (U180), Mini Scales (U177) | STM32 + HX711 0x26 | weight | yes\* | read, tare |
| Scales (U108) | STM32 + HX711 0x26 | weight, buttons, LED | yes\* | named WEIGHT, **not read right** (another register map, above) |
| KMeterISO (U133-V11) | STM32 + MAX31855 0x66 | K thermocouple | ? (isolated supply) | read |
| VMeter (U087), AMeter (U086) | ADS1115 0x49/0x48 + EEPROM 0x53/0x51 | voltage, current | ? (isolated supply) | read, with its calibration |
| ADC (U013), ADC v1.1 (U013-V11) | ADS1100 / ADS1110 0x48 | 0-12 V | yes | read (raw counts) |
| INA226 (U200) | INA226 0x41 | 30 V, 10 A / 1 A | ? (isolated) | not yet |
| RTC (U126) | BM8563 0x51 | clock | yes | read |
| Encoder (U135), Scroll (U186), 8Encoder (U153), 8Angle (U154) | STM32 0x40 / 0x40 / 0x41 / 0x43 | knobs | yes\* | not yet |
| Joystick (U024-C) | MEGA8A 0x52 | input | yes | read |
| Joystick2 (U024-V2), CardKB (U035-B) | STM32 0x63, MEGA8A 0x5F | input | yes | not yet |
| RFID2 (U031-B), NFC (U216) | WS1850S 0x28, ST25R3916 0x50 | 13.56 MHz tags | yes / yes\* | not yet |
| PaHub (U040-B) | PCA9548A 0x70 | 6-way I2C mux | yes | each channel's units read, one channel at a time |
| PbHub (U041-B), EXT.IO2 (U011-B) | STM32 0x61 / 0x45 | GPIO, ADC over I2C | yes | not yet (the way to read analog units) |
| 4Relay | STM32 0x26 | 4 relays | yes\* (relay coils on the port's supply, untested) | read, switched |
| DAC | MCP4725 0x60 | 0-3.3 V out | yes | read back, set |
| DAC2 | GP8413 0x59 | 2 x 0-10 V out | ? (its own boost; untested) | set (no read: as set) |
| OLED | SH1107 0x3C | 128 x 64 mono | yes | app view or default text |
| Mini OLED | SSD1315 0x3C | 72 x 40 mono | yes | shows the Recon's text |
| LCD | ESP32-PICO + ST7789 0x3E | 135 x 240 colour | ? (ESP32) | shows the Recon's text |
| Glass, Glass2 | STM32 0x3D, SSD1309 0x3C | 128 x 64 mono | yes | app view or default text, shared ID at 0x3C |
| Digi-Clock | STM32 + TM1637 0x30 | 4 digits | ? | shows a number or the time |
| ID | ATECC608B 0x35 | serial number, crypto | yes | serial number read |
| EXT.IO | PCA9554 0x27 | 8 GPIO | yes | pins read |

### Port B (GPIO: signal on yellow / white)

| Unit (SKU) | Signal | 3.3 V | Recon |
|---|---|---|---|
| PIR (U004) | digital | yes | not yet: needs a port mode (below) |
| Button, Dual Button, Key, Limit, OP90/OP180 (U027, U025, U144, U145, U057/U058) | digital | yes | not yet: port mode |
| Light (U021), Earth (U019), Reflective IR (U175), MIC (U096) | digital + analog | digital only | digital side only, with a port mode |
| Angle (U005), Fader (U123), Tube Pressure (U130) | analog | **no** (no ADC on GPIO8/9) | no; a PbHub or EXT.IO2 can read them over I2C |
| Laser RX (U065) | digital (DOUT on white) | ? (5 V rated) | beam breaks, picked by the port mode |
| Laser TX (U066) | digital (DIN on yellow) | ? (5 V rated) | on, off, blink, serial link; picked by the port mode |
| Weight (U030) | HX711 clock / data | yes | not yet (bit-banged) |
| Ultrasonic IO (U098-B2) | trigger / echo | ? | not yet |
| Mini PDM (U089) | PDM | yes\* | not yet |

A Port B unit whose output rests high looks like a serial unit's TX to the C5: it is taken as
SERIAL and heard as nothing.

### Port C (UART)

| Unit (SKU) | Baud | 3.3 V | Recon |
|---|---|---|---|
| Unit C6L (Meshtastic, TEXTMSG) | 38400 | Grove power under load unverified. Isolate red for USB power. | Serial text. Mesh identification requires an incoming message. |
| GPS v1.1 (U032-V11), GPS SMA (U190) | 115200 | yes | its lines as text (no position from it yet) |
| Fingerprint2 (U203) | 115200 | yes? | not yet (binary frames) |
| ASR (U194) | 115200 | ? (5 V rated) | read (each command heard, in words) |
| Synth (U178) | 31250, listens only | ? (its chip takes 2.7 V and up; its amplifier is quieter at 3.3 V, and the 220 uF beside it, charged as the unit goes in, could restart the C5: untested) | played, its sound set |
| MIDI (U187) | 31250 | ? (its chip takes 2.7 V and up; its MIDI OUT gives about 3 mA at 3.3 V, where MIDI wants 5: untested) | played, its sound set; what is played in read |

Port C pages label yellow and white inconsistently; the C5 listens on both (the line held high
is the unit's TX).

### I2C addresses that collide

0x29 ToF / ToF4M / Color; 0x57 Sonic / Heart; 0x5A NCIR / NCIR2 / TMOS PIR; 0x70 PaHub /
QMP6988 (ENV III); 0x26 Weight / Mini Scales / Scales / 4Relay; 0x44 SHT30 / SHT40; 0x48
ADC / AMeter / Step16; 0x3C OLED / Mini OLED / Glass2; 0x59 DAC2 / SGP40 / SGP41; 0x51 RTC / AMeter's EEPROM; 0x53 Accel / VMeter's EEPROM; 0x68/0x69
MPU6886 / BMI270; 0x40 Encoder / Scroll. The C5 tells each apart as the first table says. Two
rules from M5Stack's own notes it keeps: nothing is written to 0x70 before 0xD1 is read (a
PaHub takes any write as its channels), and 0xFF is never sent to 0x5A before the MLX90614 test
(0xFF puts a bare MLX90614 to sleep). Behind a PaHub two units at the same address on two
channels never collide: each channel is opened alone to look at it and to read it.

## Next steps

- Run each unit on a Recon: Thermal first (`grove thermal` while it streams: 16 frames a second
  at 400 kHz, 32 from Thermal2; the picture in the app, the C5's heap and loop time), then the UnitV2 (on its own power, red wire cut), ToF / ToF4M, the
  scales and TARE, NCIR2, TMOS PIR, the PaHub with two units.
- The Unit Synth and the Unit MIDI with their real hardware: the Synth's two rise times on the console,
  whether the C5 restarts as it goes in, its current at full volume off the C5's 3.3 V; a keyboard's
  stream, THRU's delay and other gear on the MIDI OUT of the Unit MIDI, a Meshtastic node plugged in
  right after it.
- More port modes (DIGITAL) for the other units that cannot be found by themselves: PIR and the
  Port B digital units. The port mode is there for the laser and the MIDI units (above).
- The U108 Scales' own map, once something tells it from Weight I2C (its buttons' registers).
- AMG8833 (Grid-EYE, 8 x 8) and the MLX90641's own reading (16 x 12) beside the MLX90640.
- CamS3's MJPEG in the app; UnitV2 pictures through the Recon (a JPEG on request, or UART1 lent).
- ENV Pro's T/RH/P (Bosch's
  BME68x compensation), the BMI270 IMUs, Joystick2, the encoders.
