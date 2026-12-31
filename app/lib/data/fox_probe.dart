// A probe hunt: Foxhunter hunting the device that asks for a Wi-Fi network by name in its probe
// requests, not a MAC. A phone sends them from a random address that changes, but keeps asking
// for the networks it knows: the hunt follows the name it asks for. The Recon's C5 hears them;
// an OUI SPY may refuse it (`ERR fox target: probe hunts need a Recon (its C5 hears the probes)`),
// and a board on firmware from before probe hunts takes the name for a MAC and says it is not one.
//
//   `fox target probe <ssid>`   the rest of the line is the name: 1 to 32 bytes, spaces kept,
//     exact, case kept. A name a console line cannot carry (a byte outside printable ASCII, a
//     space at either end) goes as `fox target probehex <its UTF-8 bytes in hex>`. `fox target -`
//     clears it, as it clears a MAC. Answered `OK fox target probe <ssid>`, or an ERR line.
//   FOX {"target":"", ..., "probe":"<ssid>", "pmac":"<MAC of the last probe for it>", "pago":<ms; -1 never>}
//   FOXPROBE {"ssid", "mac", "rssi", "ch"}   each probe for it the board hears
//   FOXPT {..., "src":"probe", ...}   the hunt's walk, as any hunt's (fox_track.dart)
//
// [FoxProbes] keeps what a hunt heard: the MACs heard asking for the name (the newest few, each
// whole, its last signal and when) and the readings for the meter (fox_hunt.dart), which come in
// bursts: a phone probes every so often, more often with its screen on.
import 'dart:convert';
import 'dart:math' as math;

/// A probe hunt's name at most this long (bytes): a Wi-Fi network name's limit.
const foxProbeMaxBytes = 32;

/// A probe hunt's last reading is held this long (s), its age shown, before the meter says
/// nothing is heard: its readings come in bursts, a minute or more apart from a phone with its
/// screen off.
const foxProbeHoldS = 600.0;

/// The MACs a probe hunt lists: the newest this many (how many in all is counted).
const foxProbeMacs = 8;

/// A probe hunt's readings kept this long (s), for the meter.
const foxProbeKeepS = 900.0;

/// [ssid] goes on a console line as it is: printable ASCII, no space at either end.
bool probePlain(String ssid) {
  final b = utf8.encode(ssid);
  if (b.isEmpty || b.first == 0x20 || b.last == 0x20) return false;
  for (final c in b) {
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

/// [ssid]'s UTF-8 bytes in hex, two digits a byte (upper case).
String probeHex(String ssid) => [for (final b in utf8.encode(ssid)) b.toRadixString(16).padLeft(2, '0')].join().toUpperCase();

/// How many bytes [ssid] is (UTF-8): a network name holds [foxProbeMaxBytes].
int probeBytes(String ssid) => utf8.encode(ssid).length;

/// [ssid] can be hunted: 1 to [foxProbeMaxBytes] bytes.
bool probeNameOk(String ssid) {
  final n = probeBytes(ssid);
  return n > 0 && n <= foxProbeMaxBytes;
}

/// [a] and [b] are the same network: equal, or equal but for the bytes the board could not print
/// (it prints a '?' or a '.' for a byte outside printable ASCII), byte for byte.
bool probeSame(String a, String b) {
  if (a == b) return true;
  if (a.isEmpty || b.isEmpty) return false;
  final x = utf8.encode(a), y = utf8.encode(b);
  if (x.length != y.length) return false;
  for (var i = 0; i < x.length; i++) {
    if (x[i] != y[i] && !_standsFor(y[i], x[i]) && !_standsFor(x[i], y[i])) return false;
  }
  return true;
}

// [p] as the board printed it can stand for [c]: a '?' or '.' for a byte it could not print, or
// for the other stand-in (one byte printed both ways)
bool _standsFor(int p, int c) => (p == 0x3f || p == 0x2e) && (c < 0x20 || c > 0x7e || c == 0x3f || c == 0x2e);

/// A name with a '?' or '.' in it: as the board heard it, either may stand for a byte it could
/// not print (a letter outside plain ASCII), which the hunt does not take for that letter.
bool probeMayHideBytes(String ssid) => ssid.contains('?') || ssid.contains('.');

/// One MAC heard asking for the network a probe hunt hunts.
class ProbeMac {
  ProbeMac(this.mac);
  final String mac;

  /// Its last probe's signal (dBm; null: only the board's state line named it, with no reading).
  int? rssi;

  /// Its last probe's channel (0 not said).
  int ch = 0;

  /// When its last probe was heard (s, the phone's clock).
  double ts = 0;

  /// How many of its probes were heard during the hunt.
  int n = 0;
}

/// What a probe hunt heard of the network it hunts ([ssid]): the MACs heard asking for it, the
/// newest [foxProbeMacs] first, and how many in all; its readings for the meter. Kept while the
/// link comes and goes (the same hunt carries on); a hunt of another name, or of the same name
/// once that one was seen to end, starts it afresh.
class FoxProbes {
  /// The network hunted, as the board printed it ('' none yet).
  String ssid = '';

  /// The hunt of [ssid] was seen to end (its target let go): the next starts afresh.
  bool ended = false;

  /// The MACs heard asking for it, the newest first, [foxProbeMacs] at most.
  final macs = <ProbeMac>[];
  final _all = <String>{};

  /// How many MACs were heard asking for it during the hunt, the list's and the rest.
  int get total => _all.length;

  /// Its readings (s, dBm), oldest first: the last [foxProbeKeepS].
  final reads = <(double, int)>[];

  /// When the last probe for it was heard (s; 0 none).
  double last = 0;

  /// Goes up with every change.
  int version = 0;

  /// The newest reading: (s, dBm), null with none.
  (double, int)? get newest => reads.isEmpty ? null : reads.last;

  /// A hunt of [s] begins: what was heard of another goes.
  void start(String s) {
    ssid = s;
    ended = false;
    macs.clear();
    _all.clear();
    reads.clear();
    last = 0;
    version++;
  }

  /// Everything goes (tests; Clear).
  void clear() => start('');

  /// The board's state line: [probe] the network it hunts ('' none: a MAC target, or no target),
  /// [pmac] the MAC of its last probe for it and [pagoMs] how long before [t] (ms; -1 never). A MAC
  /// it names that is not on the list yet goes on it (its FOXPROBE line missed), with no signal.
  void fox(String probe, String pmac, int pagoMs, double t) {
    if (probe.isEmpty) {
      if (ssid.isNotEmpty && !ended) {
        ended = true;
        version++;
      }
      return;
    }
    if (ended || !probeSame(probe, ssid)) start(probe);
    if (pmac.length != 17 || pagoMs < 0) return;
    final at = t - pagoMs / 1000;
    final had = _of(pmac);
    if (had != null && had.ts >= at - 1.5) return; // its FOXPROBE line came: that one says more
    _put(pmac, at, null, 0, count: false);
  }

  /// A FOXPROBE line: [mac] asked for [s] at [t], heard at [rssi] dBm (null: not said) on
  /// channel [ch]. False when it is no MAC.
  bool heard(String s, String mac, int? rssi, int ch, double t) {
    if (mac.length != 17) return false;
    if (s.isNotEmpty && (ssid.isEmpty || ended || !probeSame(s, ssid))) start(s);
    _put(mac, t, rssi, ch);
    if (rssi != null) {
      reads.add((t, rssi));
      // (the newest last: one heard out of turn goes in its place)
      for (var i = reads.length - 1; i > 0 && reads[i].$1 < reads[i - 1].$1; i--) {
        final r = reads[i];
        reads[i] = reads[i - 1];
        reads[i - 1] = r;
      }
      final from = reads.last.$1 - foxProbeKeepS;
      var cut = 0;
      while (cut < reads.length && reads[cut].$1 < from) {
        cut++;
      }
      if (cut > 0) reads.removeRange(0, cut);
    }
    return true;
  }

  ProbeMac? _of(String mac) {
    for (final m in macs) {
      if (m.mac == mac) return m;
    }
    return null;
  }

  /// [mac] heard at [t]: to its place by time (the newest first), [rssi] its signal when said.
  void _put(String mac, double t, int? rssi, int ch, {bool count = true}) {
    var m = _of(mac);
    if (m == null) {
      m = ProbeMac(mac);
      _all.add(mac);
    } else {
      macs.remove(m);
    }
    if (t >= m.ts) {
      m.ts = t;
      m.rssi = rssi; // (null from the state line: its last probe's signal is not known)
      if (ch > 0) m.ch = ch;
    }
    if (count) m.n++;
    var i = 0;
    while (i < macs.length && macs[i].ts > m.ts) {
      i++;
    }
    macs.insert(i, m);
    if (macs.length > foxProbeMacs) macs.removeRange(foxProbeMacs, macs.length);
    last = math.max(last, t);
    version++;
  }
}
