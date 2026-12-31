// SIGGEN: the Recon's C5 as a test signal generator (firmware oui-spy-recon-blue
// lib/recon_shell/src/app_siggen.cpp; what it may send and every number behind it is
// siggen_core.h's). The phone speaks the Recon's `siggen` verbs over its
// console (Bluetooth or USB) and shows what the Recon says back: the Recon is the truth. The C5
// sends only while SIGGEN is the module on the Recon's own screen (every verb but stop opens it
// there, at the least power), and START takes the C5 from the phone's FPV or SDR.
//
// What it sends:
//   CARRIER        an unmodulated carrier at any whole MHz the Recon's SDR receives (2095 to 2715
//                  and 4730 to 6000), STEADY or in a waveform: PULSE keyed on and off (DUTY the part
//                  of each PERIOD it is on); SQUARE jumping between the two edges of the WIDTH round
//                  the frequency; SINE, SAWTOOTH or TRIANGLE, the frequency following that shape
//                  across the WIDTH (in whole MHz, a retune about every 10 ms at most), a whole
//                  cycle each PERIOD; HOP a random whole MHz inside the WIDTH every PERIOD. The
//                  width stays inside the frequency's range
//   WI-FI PACKETS  802.11b/g/a/n test frames of 1000 bytes at a RATE with a GAP between them, at
//                  any whole MHz of the same ranges (802.11b below 3001 MHz only, and nothing else
//                  on channel 14)
//   BT PACKETS     Bluetooth LE test packets on a BLE channel, at a RATE, with a PATTERN
//   BT CARRIER     an unmodulated carrier at a BLE channel's centre
// Power is dB under the most the kind has (MAX), down to the kind's least.
//
// Lines read here (recon_ctl.dart passes them on):
//   SIGGEN {ev, why, open, want, state, kind, ch, mhz, att, attmax, rate, gap, wave, width, period,
//           duty, pattern, lo, hi, seq, c5{tx, seq, kind, ch, mhz, att, wave, lo, hi, rt, off, pw,
//           err, sg}}   on events (ev start, stop, fail, set, onair, offair) and after every siggen
//           verb (ev state). state: off | starting | on (the C5 on the air) | stopping. ch: the
//           Wi-Fi channel (0 off the grid), BLE's own number for the Bluetooth kinds. lo, hi: the
//           band the carrier's waveform covers (the frequency twice for steady and pulse); duty:
//           the carrier's pulse, percent on; c5 rt: the longest retune the C5 measured, us. A
//           firmware from before the waveforms sends duty (bursts | full) for Wi-Fi's gap, and no
//           attmax.
//   OK siggen <verb> ...   ERR siggen <verb>: why   ERR usage: siggen ...
// A board that answers `siggen` with no SIGGEN line has no SIGGEN (a Recon from before it).

/// The Recon SDR's two ranges (MHz): SIGGEN sends inside them, the C5 tuning any whole MHz of
/// them (sdr.dart: what it receives).
const siggenLo24 = 2095, siggenHi24 = 2715, siggenLo5 = 4730, siggenHi5 = 6000;

/// From here up the C5's PHY is on its 5 GHz path: no 802.11b rates.
const siggenPhy5g = 3001;

bool siggenMhzOk(int mhz) => (mhz >= siggenLo24 && mhz <= siggenHi24) || (mhz >= siggenLo5 && mhz <= siggenHi5);

/// The nearest MHz inside the two ranges.
int siggenClamp(int mhz) {
  if (mhz <= siggenLo24) return siggenLo24;
  if (mhz >= siggenHi5) return siggenHi5;
  if (mhz > siggenHi24 && mhz < siggenLo5) return mhz - siggenHi24 <= siggenLo5 - mhz ? siggenHi24 : siggenLo5;
  return mhz;
}

/// [mhz] moved [delta] MHz along the two ranges as one, as the Recon tunes (and as the SDR
/// scrolls): up past 2715 goes on at 4730, down past 4730 at 2715, held at 2095 and 6000.
int siggenStep(int mhz, int delta) {
  const gap = siggenLo5 - siggenHi24 - 1;
  final m = siggenClamp(mhz);
  final a = ((m <= siggenHi24 ? m : m - gap) + delta).clamp(siggenLo24, siggenHi5 - gap);
  return a <= siggenHi24 ? a : a + gap;
}

// ------------------------------------------------------------------ the kinds

/// The kinds as the console and the SIGGEN line name them, with the page's labels.
const siggenKinds = <(String, String)>[('carrier', 'Carrier'), ('wifi', 'Wi-Fi'), ('ble', 'BT packets'), ('btcarrier', 'BT carrier')];

/// The Bluetooth kinds: on BLE's channel grid only.
bool siggenBt(String kind) => kind == 'ble' || kind == 'btcarrier';

/// What the Recon calls the kind (its SEND button, its ON AIR bar).
String siggenKindName(String kind) => switch (kind) {
  'carrier' => 'CARRIER',
  'wifi' => 'WI-FI PACKETS',
  'ble' => 'BT PACKETS',
  'btcarrier' => 'BT CARRIER',
  _ => kind.toUpperCase(),
};

/// The least power each kind goes down to, dB under its most (siggen_core.h sg_att_max).
int siggenAttMax(String kind) => switch (kind) {
  'carrier' => 15,
  'wifi' => 16,
  'ble' => 45,
  'btcarrier' => 20,
  _ => 0,
};

/// The power steps the page offers: BT packets go by 3 dB (its 16 levels), the rest by 1 dB.
int siggenAttStep(String kind) => kind == 'ble' ? 3 : 1;

/// "MAX", or "-15 DB" under it.
String siggenAttText(int att) => att <= 0 ? 'MAX' : '-$att DB';

/// BT packets' nominal power at [att], dBm: about (level - 8) x 3, the level 15 - att / 3.
int siggenBleDbm(int att) => (15 - att ~/ 3 - 8) * 3;

// ------------------------------------------------------------------ where

/// The Wi-Fi channels the Recon takes by number: 1-13, 14 (802.11b only) and the 20 MHz
/// channels 36-177.
const siggenWifiCh = [
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, // 2.4 GHz
  36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165, 169, 173, 177, // 5 GHz
];

int siggenWifiMhz(int ch) => ch == 14 ? 2484 : (ch <= 13 ? 2407 + 5 * ch : 5000 + 5 * ch);

/// The Wi-Fi channel centred on [mhz], null for none.
int? siggenWifiChAt(int mhz) {
  for (final c in siggenWifiCh) {
    if (siggenWifiMhz(c) == mhz) return c;
  }
  return null;
}

/// Bluetooth LE's 40 channels by its own numbers, in frequency order: 37 (2402), the data
/// channels 0-10, 38 (2426), 11-36, 39 (2480).
final siggenBleCh = <int>[37, for (var n = 0; n <= 10; n++) n, 38, for (var n = 11; n <= 36; n++) n, 39];

/// A BLE channel's centre (by BLE's own number).
int siggenBleMhz(int n) => switch (n) {
  37 => 2402,
  38 => 2426,
  39 => 2480,
  _ => n <= 10 ? 2404 + 2 * n : 2406 + 2 * n,
};

/// The BLE channel centred on [mhz], null for none.
int? siggenBleChAt(int mhz) {
  for (final n in siggenBleCh) {
    if (siggenBleMhz(n) == mhz) return n;
  }
  return null;
}

/// Places to send at, as the Recon's own presets have them (siggen_core.h k_sg_presets): the
/// advertising and common channels, the cellular bands the C5 hears, 4.9 public safety, C-V2X,
/// 5.8 GHz FPV, and the ranges' four ends.
const siggenPresets = <(String, int)>[
  ('BLE 37', 2402),
  ('BLE 38', 2426),
  ('BLE 39', 2480),
  ('WI-FI 1', 2412),
  ('WI-FI 6', 2437),
  ('WI-FI 11', 2462),
  ('UNII-1', 5180),
  ('UNII-2A', 5260),
  ('UNII-2C', 5500),
  ('UNII-3', 5745),
  ('UNII-4', 5865),
  ('WI-FI 6E', 5955),
  ('B1 / B66', 2155),
  ('B40', 2350),
  ('N41 LOW', 2545),
  ('N41 HIGH', 2640),
  ('N79', 4865),
  ('4.9 SAFETY', 4965),
  ('C-V2X', 5915),
  ('FPV 5.8', 5800),
  ('2.4 LOW', 2095),
  ('2.4 TOP', 2715),
  ('5 LOW', 4730),
  ('5 TOP', 6000),
];

/// The presets [kind] can take: every one for the carrier and Wi-Fi packets, those on a BLE
/// channel's centre for the Bluetooth kinds.
List<(String, int)> siggenPresetsFor(String kind) => siggenBt(kind)
    ? [
        for (final p in siggenPresets)
          if (siggenBleChAt(p.$2) != null) p,
      ]
    : siggenPresets;

// ------------------------------------------------------------------ how

/// Wi-Fi packets' rates: the name and whether it is 802.11b.
const siggenWifiRates = <(String, bool)>[
  ('1M', true),
  ('2M', true),
  ('5.5M', true),
  ('11M', true),
  ('6M', false),
  ('9M', false),
  ('12M', false),
  ('18M', false),
  ('24M', false),
  ('36M', false),
  ('48M', false),
  ('54M', false),
  ('MCS0', false),
  ('MCS1', false),
  ('MCS2', false),
  ('MCS3', false),
  ('MCS4', false),
  ('MCS5', false),
  ('MCS6', false),
  ('MCS7', false),
];

/// The rates Wi-Fi packets go at on [mhz] (Wi-Fi channel [ch], 0 off the grid): 802.11b on the
/// 2.4 GHz path only (below 3001 MHz), and nothing else on channel 14.
List<String> siggenWifiRatesAt(int mhz, int ch) => [
  for (final (n, b) in siggenWifiRates)
    if (ch == 14 || mhz == 2484 ? b : (mhz < siggenPhy5g || !b)) n,
];

/// BT packets' rates: the console's word and the label.
const siggenBleRates = <(String, String)>[('1m', '1M'), ('2m', '2M'), ('s8', 'S8 125K'), ('s2', 'S2 500K')];

/// Wi-Fi packets' gap between frames: the console's word and the label.
const siggenGaps = <(String, String)>[('1ms', '1 ms'), ('none', 'None'), ('10ms', '10 ms'), ('100ms', '100 ms')];

/// The carrier's waveforms: the console's word and the label.
const siggenWaves = <(String, String)>[
  ('steady', 'Steady'),
  ('pulse', 'Pulse'),
  ('square', 'Square'),
  ('sine', 'Sine'),
  ('sawtooth', 'Sawtooth'),
  ('triangle', 'Triangle'),
  ('hop', 'Hop'),
];

/// The waveforms that move the frequency across a WIDTH (steady and pulse stay on it).
bool siggenWaveMoves(String wave) => const {'square', 'sine', 'sawtooth', 'triangle', 'hop'}.contains(wave);

/// A moving waveform's width round the frequency (MHz); its PERIOD, a whole cycle or a hop's time
/// on each frequency (ms); a pulse's DUTY, percent of each period on.
const siggenWidths = [2, 4, 10, 20, 40, 80, 160], siggenPeriods = [20, 50, 100, 200, 500, 1000, 2000, 5000], siggenDuties = [10, 25, 50, 75, 90];

/// A period as the page says it: 200 ms, 1 s.
String siggenPeriodText(int ms) => ms >= 1000 && ms % 1000 == 0 ? '${ms ~/ 1000} s' : '$ms ms';

/// What the carrier's [wave] does with these numbers, in a line (the page says it under WAVE).
/// [lo] and [hi]: the band it covers, as the Recon says.
String siggenWaveText(String wave, {required int mhz, required int lo, required int hi, required int width, required int period, required int duty}) {
  final band = lo > 0 && hi > lo ? 'between $lo and $hi MHz' : '$width MHz wide round $mhz MHz';
  final cycle = period == 1000 ? 'once a second' : 'once every ${siggenPeriodText(period)}';
  final on = period * duty ~/ 100;
  return switch (wave) {
    'pulse' => 'The carrier at $mhz MHz keyed on and off: on ${siggenPeriodText(on)}, off ${siggenPeriodText(period - on)}, $duty% of the time.',
    'square' => lo > 0 && hi > lo ? 'The frequency jumps between $lo and $hi MHz and back, $cycle.' : 'The frequency jumps across $band and back, $cycle.',
    'sine' => 'The frequency follows a sine $band, $cycle.',
    'sawtooth' =>
      lo > 0 && hi > lo ? 'The frequency ramps up from $lo to $hi MHz and drops back, $cycle.' : 'The frequency ramps up $band and drops back, $cycle.',
    'triangle' => 'The frequency ramps up and down $band, $cycle.',
    'hop' => 'A random whole MHz $band, a new one every ${period == 1000 ? 'second' : siggenPeriodText(period)}.',
    _ => 'One unmodulated carrier at $mhz MHz.',
  };
}

/// BT packets' payloads: the library's own names (esp_phy_ble_type_t).
const siggenPatterns = <(String, String)>[('prbs9', 'PRBS9'), ('1010', '1010'), ('00001111', '00001111'), ('00111100', '00111100')];

// ------------------------------------------------------------------ the state

/// What the Recon says of its SIGGEN: its newest SIGGEN line and its newest reply to a siggen
/// verb ([ReconCtl.siggen]).
class SiggenState {
  Map<String, dynamic> j = {};
  double ts = 0; // when the newest SIGGEN line came; 0 never

  /// SIGGEN lines heard: the page asks (`siggen`) and looks for one more than it had.
  int count = 0;

  /// The newest `OK siggen ...` or `ERR siggen ...` line and when it came.
  String reply = '';
  double replyTs = 0;
  int replies = 0;

  /// Why it went off on its own (ev fail: refused, FPV or the SDR took the C5, the C5 did not
  /// start), kept until the next start.
  String failWhy = '';

  void line(Map<String, dynamic> m, double t) {
    j = m;
    ts = t;
    count++;
    final ev = '${m['ev'] ?? ''}';
    if (ev == 'fail') failWhy = '${m['why'] ?? ''}';
    if (ev == 'start') failWhy = '';
  }

  void answer(String l, double t) {
    reply = l;
    replyTs = t;
    replies++;
  }

  bool get replyErr => reply.startsWith('ERR');

  void clear() {
    j = {};
    ts = replyTs = 0;
    reply = failWhy = '';
  }

  bool get heard => ts > 0;
  String get ev => _s('ev');
  String get why => _s('why');
  String get state => j['state'] == null ? 'off' : _s('state');

  /// The C5 on the air, as it says.
  bool get onAir => state == 'on';
  bool get starting => state == 'starting';
  bool get stopping => state == 'stopping';

  /// The Recon wants it sending (START given, no STOP since).
  bool get want => _b(j['want']);

  /// SIGGEN is the module on the Recon's screen.
  bool get open => _b(j['open']);
  String get kind => j['kind'] == null ? 'carrier' : _s('kind');
  int get ch => _i(j['ch']);
  int get mhz => _i(j['mhz']);

  /// dB under the most; the least the kind has until the Recon says (never MAX by default).
  int get att => j['att'] == null ? attMax : _i(j['att']);
  int get attMax => j['attmax'] is num ? _i(j['attmax']) : siggenAttMax(kind);
  String get rate => _s('rate');

  /// The rate as the console takes it: Wi-Fi's name, BT packets' word.
  String get rateId => kind == 'ble' ? rate.split(' ').first.toLowerCase() : rate.toUpperCase();

  /// Wi-Fi's gap (a firmware before it: its duty, bursts 1 ms, full none).
  String get gap {
    final g = _s('gap');
    if (g.isNotEmpty) return g;
    return switch (_s('duty')) {
      'bursts' => '1ms',
      'full' => 'none',
      _ => '',
    };
  }

  String get wave => _s('wave');

  /// The carrier's moving waveforms' width round the frequency, MHz.
  int get width => _i(j['width']);

  /// A whole cycle of the carrier's waveform (a hop: the time on each frequency), ms.
  int get period => _i(j['period']);

  /// The carrier's pulse: percent of each period on (Wi-Fi's old duty word reads 0).
  int get duty => _i(j['duty']);
  String get pattern => _s('pattern');

  /// The band the carrier's waveform covers, MHz (the frequency twice for steady and pulse).
  int get lo => _i(j['lo']);
  int get hi => _i(j['hi']);

  Map<String, dynamic> get c5 => j['c5'] is Map ? (j['c5'] as Map).cast<String, dynamic>() : const {};
  bool get c5Tx => _b(c5['tx']);
  String get c5Kind => '${c5['kind'] ?? ''}';
  int get c5Mhz => _i(c5['mhz']);
  int get c5Att => _i(c5['att']);
  String get c5Wave => '${c5['wave'] ?? ''}';
  int get c5Lo => _i(c5['lo']);
  int get c5Hi => _i(c5['hi']);

  /// The longest retune the C5 measured, microseconds (0: not said).
  int get c5Rt => _i(c5['rt']);
  String get c5Err => '${c5['err'] ?? ''}';

  /// 1: the C5's scanner has SIGGEN, 0: an older one, -1: not heard.
  int get c5Sg => c5['sg'] is num ? (c5['sg'] as num).toInt() : -1;

  /// What the C5 says it sends, as the ON AIR bar names it: CARRIER 2437 MHZ, PULSE 2437 MHZ,
  /// SINE 2427-2447 MHZ.
  String get onAirText {
    final k = c5Kind.isEmpty ? kind : c5Kind;
    final w = c5Wave.isEmpty ? (k == kind ? wave : '') : c5Wave;
    final f = c5Mhz > 0 ? c5Mhz : mhz;
    if (k == 'carrier' && siggenWaveMoves(w)) {
      final a = c5Lo > 0 ? c5Lo : lo, b = c5Hi > 0 ? c5Hi : hi;
      if (a > 0 && b > a) return '${w.toUpperCase()} $a-$b MHZ';
    }
    if (k == 'carrier' && w == 'pulse') return 'PULSE $f MHZ';
    return '${siggenKindName(k)} $f MHZ';
  }

  String _s(String k) => '${j[k] ?? ''}';
  static int _i(Object? v) => v is num ? v.toInt() : (int.tryParse('${v ?? ''}') ?? 0);
  static bool _b(Object? v) => v == true || (v is num && v != 0);
}

/// The Recon's `siggen` verbs.
class SiggenCmd {
  static const status = 'siggen', open = 'siggen open', start = 'siggen start', stop = 'siggen stop';
  static String kind(String k) => 'siggen kind $k';
  static String mhz(int mhz) => 'siggen mhz $mhz';

  /// A channel: Wi-Fi's number for the carrier and Wi-Fi packets, BLE's own for the Bluetooth kinds.
  static String ch(int n) => 'siggen ch $n';

  /// A preset by its name, its spaces dropped (the Recon ignores spaces, dashes, slashes, dots).
  static String preset(String name) => 'siggen preset ${name.toLowerCase().replaceAll(' ', '')}';
  static String power(int att) => att <= 0 ? 'siggen power max' : 'siggen power $att';
  static String rate(String r) => 'siggen rate $r';
  static String gap(String g) => 'siggen gap $g';
  static String wave(String w) => 'siggen wave $w';
  static String width(int mhz) => 'siggen width $mhz';
  static String period(int ms) => 'siggen period $ms';

  /// The carrier's pulse, percent on (for Wi-Fi packets the Recon still takes `duty bursts|full`
  /// as its gap: the page sends gap).
  static String duty(int pct) => 'siggen duty $pct';
  static String pattern(String p) => 'siggen pattern $p';
}
