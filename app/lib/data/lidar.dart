// A USB LiDAR on the Mac's, Linux's or an Android phone's USB port: LDROBOT's LD06, LD19 and
// STL-27L (one protocol). Its points (an angle, a distance and an intensity each) are kept for
// the radar on its page (views/lidar_view.dart) to draw and fade, and what moves or is new in
// front of it is found: clusters of points off the learned background, tracked sweep to sweep.
//
// The protocol (LDROBOT's LD06/LD19 development manual): the unit streams by itself once powered,
// nothing is written to it. 230400 8N1 (the STL-27L 921600). Each packet is 47 bytes:
//   0x54                 header
//   0x2C                 VerLen: packet type 1, 12 points
//   speed     u16 LE     degrees per second
//   start     u16 LE     the first point's angle, 0.01 degree
//   12 x (distance u16 LE mm, intensity u8)
//   end       u16 LE     the last point's angle, 0.01 degree
//   timestamp u16 LE     ms, wraps at 30000
//   crc8                 over the 46 bytes before it (polynomial 0x4D, MSB first, start 0)
// The points between are spaced evenly from start to end (across 360 when end is the smaller).
// Angles grow clockwise seen from above, 0 the unit's front. A distance of 0 is no return.
import 'dart:async';
import 'dart:io' show File;
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:usb_serial/usb_serial.dart';

import 'mac_serial.dart';
import 'mac_serial_port.dart';
import 'usb_link.dart' show espVid;

/// One return: [angle] in degrees clockwise from the front (0 to 360), [mm] its distance, [q] its
/// intensity (0 to 255), [t] when it came (ms on the LiDAR's own clock here).
class LidarPoint {
  const LidarPoint(this.angle, this.mm, this.q, this.t);
  final double angle;
  final int mm, q, t;

  /// Where it is in metres: x to the right, y forward.
  double get x => mm / 1000 * math.sin(angle * math.pi / 180);
  double get y => mm / 1000 * math.cos(angle * math.pi / 180);
}

final _crcTable = () {
  final t = Uint8List(256);
  for (var i = 0; i < 256; i++) {
    var c = i;
    for (var b = 0; b < 8; b++) {
      c = (c & 0x80) != 0 ? ((c << 1) ^ 0x4D) & 0xFF : (c << 1) & 0xFF;
    }
    t[i] = c;
  }
  return t;
}();

/// LDROBOT's CRC8 over [b] from [from], [n] bytes.
int ld06Crc(List<int> b, [int from = 0, int? n]) {
  var c = 0;
  final end = from + (n ?? b.length - from);
  for (var i = from; i < end; i++) {
    c = _crcTable[(c ^ b[i]) & 0xFF];
  }
  return c;
}

/// Turns the LD06's byte stream into points: fed as bytes come, any split; a packet with a bad
/// CRC is dropped and the stream found again at the next header.
class Ld06Parser {
  static const packetLen = 47, pointsPer = 12;
  final _buf = <int>[];

  /// Packets good and bad (a CRC that did not match) so far.
  int good = 0, bad = 0;

  /// Returns so far, and those with no return (a distance of 0: nothing in reach, or too dark).
  int returns = 0, none = 0;

  /// The latest packet's own timestamp, ms (the unit's clock, 0 to 29999).
  int stamp = 0;

  /// The latest speed, degrees per second (3600 = 10 turns a second).
  int speed = 0;

  // the LiDAR's 30000 ms clock, unwrapped
  int _lastTs = -1, _wraps = 0;

  void reset() {
    _buf.clear();
    _lastTs = -1;
    _wraps = 0;
    speed = 0;
    good = bad = returns = none = stamp = 0;
  }

  List<LidarPoint> feed(List<int> bytes) {
    _buf.addAll(bytes);
    final out = <LidarPoint>[];
    var i = 0;
    while (_buf.length - i >= packetLen) {
      if (_buf[i] != 0x54 || _buf[i + 1] != 0x2C) {
        i++;
        continue;
      }
      if (ld06Crc(_buf, i, packetLen - 1) != _buf[i + packetLen - 1]) {
        bad++;
        i++;
        continue;
      }
      good++;
      _packet(i, out);
      i += packetLen;
    }
    _buf.removeRange(0, i);
    // a stream that never syncs keeps no more than a packet's worth
    if (_buf.length > 4 * packetLen) _buf.removeRange(0, _buf.length - packetLen);
    return out;
  }

  int _u16(int at) => _buf[at] | (_buf[at + 1] << 8);

  void _packet(int p, List<LidarPoint> out) {
    speed = _u16(p + 2);
    final start = _u16(p + 4) / 100.0;
    var end = _u16(p + 42) / 100.0;
    final ts = _u16(p + 44);
    if (_lastTs >= 0 && ts + 15000 < _lastTs) _wraps++; // (a step back of a few ms is not a wrap)
    _lastTs = ts;
    stamp = ts;
    final t = _wraps * 30000 + ts;
    if (end < start) end += 360;
    final step = (end - start) / (pointsPer - 1);
    for (var k = 0; k < pointsPer; k++) {
      final o = p + 6 + 3 * k;
      final mm = _u16(o);
      returns++;
      if (mm == 0) {
        none++;
        continue;
      }
      out.add(LidarPoint((start + step * k) % 360, mm, _buf[o + 2], t));
    }
  }
}

/// What is found in front of the LiDAR: a cluster off the background, tracked.
class LidarDetection {
  LidarDetection(this.id, this.x, this.y, this.first, this.points) : x0 = x, y0 = y;
  final int id;

  /// Where it was first seen.
  final double x0, y0;
  double x, y; // metres, x right, y forward
  double vx = 0, vy = 0; // metres a second
  int first, last = 0; // ms
  int points;

  /// Turns it has been seen in: listed once [confirmed] (one turn's flicker is not something there).
  int hits = 1;
  bool get confirmed => hits >= 4;

  /// How far it is from where it was first seen, metres.
  double get moved => math.sqrt((x - x0) * (x - x0) + (y - y0) * (y - y0));

  double get bearing => (math.atan2(x, y) * 180 / math.pi + 360) % 360;
  double get distance => math.sqrt(x * x + y * y);
  double get speed => math.sqrt(vx * vx + vy * vy);

  /// Moving: going faster than a slow walk's start, or gone well away from where it came.
  bool get moving => speed > 0.15 || moved > 0.4;
}

/// The background, learned per half degree, and the clusters off it found and tracked each sweep.
/// Something that turns up and stays is learned into the background after [learnMs].
class LidarDetector {
  LidarDetector({this.learnMs = 20000});
  static const bins = 720;

  /// How long something new stays new before it is the background, ms.
  int learnMs;
  final _bg = Float64List(bins); // mm, 0 unknown
  final _seen = Int32List(bins); // how many sweeps the background has held
  final _alt = Float64List(bins); // a distance that differs from it, held since _altAt
  final _altAt = List<int>.filled(bins, -1);
  final _sweep = <LidarPoint>[];
  double _lastAngle = -1;
  int _nextId = 1, _sweeps = 0;

  /// Tracked now, newest last.
  final tracks = <LidarDetection>[];

  /// Sweeps before anything is called new: the background first.
  static const warmSweeps = 15;
  bool get learning => _sweeps < warmSweeps;

  void reset() {
    _bg.fillRange(0, bins, 0);
    _seen.fillRange(0, bins, 0);
    _altAt.fillRange(0, bins, -1);
    _sweep.clear();
    tracks.clear();
    _sweeps = 0;
  }

  /// Takes points in the order they came; true when a sweep ended (the tracks changed).
  bool add(Iterable<LidarPoint> pts) {
    var ended = false;
    for (final p in pts) {
      if (_lastAngle >= 0 && p.angle + 180 < _lastAngle) {
        _endSweep(p.t);
        ended = true;
      }
      _lastAngle = p.angle;
      _sweep.add(p);
    }
    return ended;
  }

  static double tolerance(double mm) => math.max(120, mm * 0.04);

  void _endSweep(int now) {
    _sweeps++;
    final fg = <LidarPoint>[];
    for (final p in _sweep) {
      final b = (p.angle * 2).floor() % bins;
      final bg = _bg[b], d = p.mm.toDouble();
      if (bg == 0) {
        _bg[b] = d;
        _seen[b] = 1;
        continue;
      }
      if ((d - bg).abs() <= tolerance(bg)) {
        _bg[b] = bg + (d - bg) * 0.2;
        _seen[b]++;
        _altAt[b] = -1;
        continue;
      }
      // off the background: held there long enough, it is the background now
      if (_altAt[b] < 0 || (d - _alt[b]).abs() > tolerance(d)) {
        _alt[b] = d;
        _altAt[b] = now;
      } else if (now - _altAt[b] > learnMs || learning) {
        _bg[b] = d;
        _altAt[b] = -1;
        continue;
      }
      // off it across the neighbouring angles too: a wall seen edge-on flickers a bin or two
      if (!learning && _seen[b] >= 3 && _offAround(b, d)) fg.add(p);
    }
    _sweep.clear();
    if (learning) return;
    _track(_cluster(fg), now);
  }

  /// [d] off the background in every known bin within a degree of [b]: nearer than the nearest of
  /// them, or further than the furthest.
  bool _offAround(int b, double d) {
    var lo = double.infinity, hi = 0.0;
    for (var k = -2; k <= 2; k++) {
      final v = _bg[(b + k + bins) % bins];
      if (v == 0) continue;
      lo = math.min(lo, v);
      hi = math.max(hi, v);
    }
    if (hi == 0) return false;
    return d < lo - tolerance(lo) || d > hi + tolerance(hi);
  }

  /// Foreground points, in angle order, joined where neighbours are within 0.25 m.
  static List<List<LidarPoint>> _cluster(List<LidarPoint> fg) {
    final out = <List<LidarPoint>>[];
    List<LidarPoint>? cur;
    for (final p in fg) {
      if (cur != null) {
        final q = cur.last;
        final dx = p.x - q.x, dy = p.y - q.y;
        if (dx * dx + dy * dy <= 0.25 * 0.25) {
          cur.add(p);
          continue;
        }
      }
      cur = [p];
      out.add(cur);
    }
    // the first and last can be one, across 0 degrees
    if (out.length > 1) {
      final a = out.first.first, z = out.last.last;
      final dx = a.x - z.x, dy = a.y - z.y;
      if (dx * dx + dy * dy <= 0.25 * 0.25) out.first.insertAll(0, out.removeLast());
    }
    return [for (final c in out) if (c.length >= 4) c];
  }

  void _track(List<List<LidarPoint>> clusters, int now) {
    final free = tracks.toList();
    for (final c in clusters) {
      var x = 0.0, y = 0.0;
      for (final p in c) {
        x += p.x;
        y += p.y;
      }
      x /= c.length;
      y /= c.length;
      LidarDetection? best;
      var bd = 0.6 * 0.6;
      for (final t in free) {
        final dx = t.x - x, dy = t.y - y, d = dx * dx + dy * dy;
        if (d < bd) {
          bd = d;
          best = t;
        }
      }
      if (best == null) {
        tracks.add(LidarDetection(_nextId++, x, y, now, c.length)..last = now);
        continue;
      }
      free.remove(best);
      final dt = (now - best.last) / 1000;
      if (dt > 0) {
        best.vx = best.vx * 0.6 + (x - best.x) / dt * 0.4;
        best.vy = best.vy * 0.6 + (y - best.y) / dt * 0.4;
      }
      best
        ..x = x
        ..y = y
        ..last = now
        ..points = c.length
        ..hits += 1;
    }
    tracks.removeWhere((t) => now - t.last > (t.confirmed ? 1500 : 300));
  }

  /// What is found: tracks seen for long enough to be something there.
  List<LidarDetection> get found => [for (final t in tracks) if (t.confirmed) t];
}

/// How the points are drawn and which are kept: the user's, kept between launches.
class LidarSettings {
  /// The display's reach (the outer ring), metres.
  double rangeM = 6;
  int fadeMs = 1500;
  int pointColour = 0, detColour = 1;

  /// Points coloured by: 0 the point colour, 1 their intensity (dark to bright: sky, green, amber, red).
  int colourBy = 0;

  /// Point size: an index into [sizes]; and what scales it: 0 nothing, 1 intensity, 2 nearness.
  int size = 1, sizeBy = 0;
  static const sizes = [1.5, 2.5, 3.5, 5.0, 7.0];

  /// Point shape: an index into [shapes].
  int shape = 0;
  static const shapes = ['Dot', 'Square', 'Cross', 'Diamond', 'Triangle', 'Ring'];

  /// Where the unit's front points on the display: degrees added clockwise.
  int offset = 0;

  /// Returns nearer than [minMm] are masked (the unit's own mount, a hand on it); further than
  /// [maxM] (0: no limit) and fainter than [minQ] (0 to 255) dropped. Points and detections alike.
  int minMm = 0, minQ = 0;
  double maxM = 0;

  bool keeps(LidarPoint p) => p.mm >= minMm && p.q >= minQ && (maxM <= 0 || p.mm <= maxM * 1000);

  static const _k = 'lidar.';
  Future<void> load() async {
    final p = await SharedPreferences.getInstance();
    rangeM = p.getDouble('${_k}range') ?? rangeM;
    fadeMs = p.getInt('${_k}fade') ?? fadeMs;
    pointColour = p.getInt('${_k}pc') ?? pointColour;
    detColour = p.getInt('${_k}dc') ?? detColour;
    colourBy = p.getInt('${_k}cby') ?? colourBy;
    size = (p.getInt('${_k}size') ?? size).clamp(0, sizes.length - 1);
    sizeBy = p.getInt('${_k}sby') ?? sizeBy;
    shape = (p.getInt('${_k}shape') ?? shape).clamp(0, shapes.length - 1);
    offset = p.getInt('${_k}offset') ?? offset;
    minMm = p.getInt('${_k}min') ?? minMm;
    minQ = p.getInt('${_k}minq') ?? minQ;
    maxM = p.getDouble('${_k}max') ?? maxM;
  }

  Future<void> save() async {
    final p = await SharedPreferences.getInstance();
    await p.setDouble('${_k}range', rangeM);
    await p.setInt('${_k}fade', fadeMs);
    await p.setInt('${_k}pc', pointColour);
    await p.setInt('${_k}dc', detColour);
    await p.setInt('${_k}cby', colourBy);
    await p.setInt('${_k}size', size);
    await p.setInt('${_k}sby', sizeBy);
    await p.setInt('${_k}shape', shape);
    await p.setInt('${_k}offset', offset);
    await p.setInt('${_k}min', minMm);
    await p.setInt('${_k}minq', minQ);
    await p.setDouble('${_k}max', maxM);
  }
}

/// A scan as CSV: one row a point.
String lidarCsv(List<LidarPoint> pts) {
  final b = StringBuffer('angle_deg,distance_mm,intensity,lidar_ms,x_m,y_m\n');
  for (final p in pts) {
    b.writeln('${p.angle.toStringAsFixed(2)},${p.mm},${p.q},${p.t},${p.x.toStringAsFixed(3)},${p.y.toStringAsFixed(3)}');
  }
  return b.toString();
}

enum LidarState { off, looking, opening, live, quiet, failed }

/// A USB-serial port that could be a LiDAR: a CH340 (LDROBOT's own adapter), a CP210x or an
/// FTDI. Never an ESP32's own port (a board), never a phone's.
bool lidarAdapter(int? vid) => vid == 0x1A86 || vid == 0x10C4 || vid == 0x0403;

/// The LiDAR, one for the app: found on USB, read, its points kept for [LidarSettings.fadeMs].
class Lidar extends ChangeNotifier {
  Lidar._();
  static final I = Lidar._();

  final settings = LidarSettings();
  final parser = Ld06Parser();
  final detector = LidarDetector();
  LidarState state = LidarState.off;
  String status = 'Not started';

  /// The port's name and the speed it is read at.
  String port = '';
  int baud = 230400;

  /// Points, oldest first, kept as long as the longest fade.
  final points = <LidarPoint>[];

  /// The LiDAR's clock now (its latest point's), ms.
  int now = 0;

  /// Points a second, turns a second.
  double rate = 0;
  double get hz => parser.speed / 360;

  /// The turn rate's lowest and highest over the last 10 s, Hz: how steady the motor is.
  double hzLow = 0, hzHigh = 0;
  final _hzSeen = <(int, double)>[];

  /// The last whole turn (what SAVE writes), and how many points it had.
  List<LidarPoint> lastTurn = const [];
  final _turn = <LidarPoint>[];
  double _turnAngle = -1;

  /// Mean intensity of the last whole turn.
  double meanQ = 0;

  /// Frozen: the picture held as it is; the unit is still read (its health goes on).
  bool paused = false;

  /// What the unit is, by the speed it speaks at: the LD06 and LD19 at 230400, the STL-27L at 921600.
  String get model => baud >= 921600 ? 'STL-27L' : 'LD06 or LD19';

  SerialOpen? _open;
  UsbPort? _android;
  StreamSubscription<UsbEvent>? _detach;
  StreamSubscription<Uint8List>? _sub;
  Timer? _watch;
  int _users = 0, _countAt = 0, _count = 0, _lastGood = 0, _goodAt = 0;
  bool _loaded = false;

  /// The page is open: read it. Each [start] wants a [stop].
  Future<void> start() async {
    _users++;
    if (!_loaded) {
      _loaded = true;
      await settings.load();
    }
    if (_users == 1) await _connect();
  }

  Future<void> stop() async {
    if (_users > 0) _users--;
    if (_users == 0) await _close('Stopped', LidarState.off);
  }

  Future<void> retry() async {
    await _close('Looking', LidarState.looking);
    await _connect();
  }

  void _set(LidarState s, String m) {
    state = s;
    status = m;
    notifyListeners();
  }

  Future<void> _connect() async {
    _set(LidarState.looking, 'Looking for the LiDAR on USB');
    try {
      if (defaultTargetPlatform == TargetPlatform.android) {
        await _connectAndroid();
      } else if (defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.linux) {
        await _connectDesk();
      } else {
        _set(LidarState.failed, usbNotHere);
      }
    } catch (e) {
      _set(LidarState.failed, 'Could not open it: $e');
    }
  }

  static const usbNotHere = 'iOS lets no app reach a USB LiDAR: it works with the Android app, the Mac app and the Linux app';

  Future<void> _connectDesk() async {
    final b = defaultTargetPlatform == TargetPlatform.linux ? LinuxSerialBackend() : MacSerialBackend();
    final ports = [for (final p in await b.list()) if (p.vid != espVid && lidarAdapter(p.vid)) p];
    if (ports.isEmpty) {
      _set(LidarState.failed, 'No LiDAR on USB: plug in its USB adapter (a CH340, CP210x or FTDI)');
      return;
    }
    // one adapter can be listed twice (the Mac's own driver and its maker's: cu.usbserial-* and
    // cu.SLAB_USBtoUART): the maker's first, then each in turn until one speaks LD06
    ports.sort((a, b) => (b.path.contains('SLAB') || b.path.contains('wch') ? 1 : 0) - (a.path.contains('SLAB') || a.path.contains('wch') ? 1 : 0));
    var why = '';
    for (final p in ports) {
      final name = p.path.split('/').last;
      _set(LidarState.opening, 'Opening $name');
      for (final speed in const [230400, 921600]) {
        final o = await b.open(p.path, baud: speed);
        if (o == null) {
          why = '$name: ${b.lastError}';
          break;
        }
        port = p.product.isNotEmpty ? p.product : name;
        baud = speed;
        _open = o;
        _listen(o.data);
        if (await _heard()) return;
        await _sub?.cancel();
        _sub = null;
        await o.close();
        _open = null;
      }
    }
    _set(LidarState.failed, why.isNotEmpty ? why : 'Nothing from it at 230400 or 921600: is it an LD06, LD19 or STL-27L, and spinning?');
  }

  Future<void> _connectAndroid() async {
    final devs = [for (final d in await UsbSerial.listDevices()) if (d.vid != espVid && lidarAdapter(d.vid)) d];
    if (devs.isEmpty) {
      _set(LidarState.failed, 'No LiDAR on USB: plug its USB adapter into the phone (USB OTG)');
      return;
    }
    final d = devs.first;
    for (final speed in const [230400, 921600]) {
      final p = await d.create(); // the adapter's own driver (CH34x, CP210x, FTDI); asks permission once
      if (p == null || !await p.open()) {
        _set(LidarState.failed, 'No USB permission: unplug it, plug it back in and tap OK');
        return;
      }
      await p.setPortParameters(speed, UsbPort.DATABITS_8, UsbPort.STOPBITS_1, UsbPort.PARITY_NONE);
      port = d.productName ?? d.deviceName;
      baud = speed;
      _android = p;
      await _detach?.cancel();
      _detach = UsbSerial.usbEventStream?.listen((event) {
        if (event.event == UsbEvent.ACTION_USB_DETACHED && event.device?.deviceId == d.deviceId && _android == p) {
          unawaited(_close('LiDAR disconnected', LidarState.failed));
        }
      });
      final input = p.inputStream;
      if (input == null) break;
      _listen(input);
      if (await _heard() || _android != p) return;
      await _detach?.cancel();
      _detach = null;
      await _sub?.cancel();
      _sub = null;
      await p.close();
      _android = null;
    }
    _set(LidarState.failed, 'Nothing from it at 230400 or 921600: is it an LD06, LD19 or STL-27L, and spinning?');
  }

  /// Whether good packets come within 2 s.
  Future<bool> _heard() async {
    final g = parser.good;
    for (var i = 0; i < 20; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 100));
      if (parser.good > g + 3) {
        _set(LidarState.live, 'Live');
        _watch?.cancel();
        _watch = Timer.periodic(const Duration(seconds: 1), (_) => _tick());
        return true;
      }
    }
    return false;
  }

  void _tick() {
    if (parser.good == _lastGood) {
      if (state == LidarState.live) _set(LidarState.quiet, 'Nothing from it: unplugged, or stopped spinning');
    } else if (state == LidarState.quiet) {
      _set(LidarState.live, 'Live');
    }
    _lastGood = parser.good;
  }

  void _listen(Stream<Uint8List> s) {
    _sub = s.listen(
      take,
      onError: (_) => _close('The LiDAR went away: plug it back in and tap RETRY', LidarState.failed),
      onDone: () {
        if (state != LidarState.off) _close('The LiDAR went away: plug it back in and tap RETRY', LidarState.failed);
      },
    );
  }

  /// Bytes as they come (the tests feed recorded ones).
  void take(List<int> bytes) {
    final all = parser.feed(bytes);
    if (all.isEmpty) return;
    _turnStats(all);
    if (paused) return;
    final pts = [for (final p in all) if (settings.keeps(p)) p];
    now = all.last.t;
    points.addAll(pts);
    final keep = math.max(settings.fadeMs, 200);
    var drop = 0;
    while (drop < points.length && now - points[drop].t > keep) {
      drop++;
    }
    if (drop > 0) points.removeRange(0, drop);
    detector.add(pts);
    _count += pts.length;
    if (now - _countAt >= 1000 || now < _countAt) {
      rate = _count * 1000 / math.max(1, now - _countAt);
      _count = 0;
      _countAt = now;
    }
    if (parser.good - _goodAt >= 4) {
      _goodAt = parser.good;
      notifyListeners();
    }
  }

  void _turnStats(List<LidarPoint> pts) {
    for (final p in pts) {
      if (_turnAngle >= 0 && p.angle + 180 < _turnAngle && _turn.isNotEmpty) {
        lastTurn = List.of(_turn);
        var q = 0;
        for (final x in _turn) {
          q += x.q;
        }
        meanQ = q / _turn.length;
        _turn.clear();
        final h = hz, t = p.t;
        _hzSeen
          ..add((t, h))
          ..removeWhere((e) => t - e.$1 > 10000 || e.$1 > t);
        hzLow = _hzSeen.map((e) => e.$2).reduce(math.min);
        hzHigh = _hzSeen.map((e) => e.$2).reduce(math.max);
      }
      _turnAngle = p.angle;
      _turn.add(p);
    }
  }

  void setPaused(bool on) {
    paused = on;
    notifyListeners();
  }

  /// The last whole turn written as CSV to [dir]; its path.
  Future<String> saveTurn(String dir, DateTime at) async {
    String two(int v) => v.toString().padLeft(2, '0');
    final name = 'lidar-scan-${at.year}${two(at.month)}${two(at.day)}-${two(at.hour)}${two(at.minute)}${two(at.second)}.csv';
    final f = File('$dir/$name');
    await f.writeAsString(lidarCsv(lastTurn));
    return f.path;
  }

  Future<void> _close(String why, LidarState s) async {
    _watch?.cancel();
    _watch = null;
    final sub = _sub, detach = _detach;
    _detach = null;
    _sub = null;
    final o = _open, a = _android;
    _open = null;
    _android = null;
    port = '';
    now = _count = _goodAt = _lastGood = 0;
    rate = hzLow = hzHigh = meanQ = 0;
    points.clear();
    detector.reset();
    parser.reset();
    _countAt = 0;
    _turn.clear();
    _turnAngle = -1;
    lastTurn = const [];
    _hzSeen.clear();
    paused = false;
    _set(s, why);
    await detach?.cancel();
    await sub?.cancel();
    await o?.close();
    try { await a?.close(); } catch (_) { /* USB already gone */ }
  }

  Future<void> saveSettings() async {
    await settings.save();
    notifyListeners();
  }

  /// Learns the background again: everything there now is the background.
  void relearn() {
    detector.reset();
    notifyListeners();
  }
}
