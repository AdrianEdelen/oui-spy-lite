// A made-up place for the car screen's tests and pictures (car_view_test.dart): a desert town that is not there, in empty
// country by a highway in Arizona, drawn as the tiles its map reads from their cache; a drive through it; what the Recon caught on the
// way. Every name, address and position is made up.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

class TestPaths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  TestPaths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// The radio's link to the Recon, up.
class UpLink implements LineLink {
  final _l = StreamController<String>.broadcast(), _s = StreamController<bool>.broadcast();
  final sent = <String>[];

  /// A line of the Recon's, as it comes over the cable.
  void say(String line) => _l.add(line);
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async => sent.add(line);
}

/// The app's own type, so a test's text is as wide as the app's.
Future<void> loadAppFonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

const townLat = 33.12, townLon = -112.64; // its middle, where the car is
const _blockW = 132.0, _blockH = 88.0, _street = 13.0; // metres
const _mLat = 110574.0;
final _mLon = 111320.0 * math.cos(townLat * math.pi / 180);

/// [e] metres east and [n] north of the middle.
(double, double) townAt(double e, double n) => (townLat + n / _mLat, townLon + e / _mLon);

/// One tile of the town: its streets, houses, trees, two parks and a river.
void _town(Canvas c, double west, double south, double metres) {
  final k = 256 / metres;
  double x(double e) => (e - west) * k;
  double y(double n) => 256 - (n - south) * k;
  Rect box(double e, double n, double w, double h) => Rect.fromLTRB(x(e), y(n + h), x(e + w), y(n));
  final p = Paint()..isAntiAlias = true;
  c.drawRect(const Rect.fromLTWH(0, 0, 256, 256), p..color = const Color(0xFF57504A));
  final i0 = ((west - 40) / _blockW).floor() - 1, i1 = ((west + metres + 40) / _blockW).ceil() + 1;
  final j0 = ((south - 40) / _blockH).floor() - 1, j1 = ((south + metres + 40) / _blockH).ceil() + 1;
  for (var i = i0; i <= i1; i++) {
    for (var j = j0; j <= j1; j++) {
      final e = i * _blockW + _street / 2, n = j * _blockH + _street / 2;
      const w = _blockW - _street, h = _blockH - _street;
      final park = (i == 1 || i == 2) && (j == -3 || j == -2) || (i == -4 && j == 3) || (i == -2 && j == 4);
      c.drawRRect(RRect.fromRectAndRadius(box(e, n, w, h), Radius.circular(3 * k)), p..color = park ? const Color(0xFF6F6446) : const Color(0xFF8A6F54));
      final rnd = math.Random(i * 7919 + j * 104729 + 17);
      if (park) {
        for (var t = 0; t < 26; t++) {
          final te = e + 6 + rnd.nextDouble() * (w - 12), tn = n + 6 + rnd.nextDouble() * (h - 12), tr = 2.5 + rnd.nextDouble() * 3;
          c.drawCircle(Offset(x(te), y(tn)), tr * k, p..color = Color.lerp(const Color(0xFF5E6B45), const Color(0xFF3F4A30), rnd.nextDouble())!);
        }
        continue;
      }
      for (var row = 0; row < 2; row++) {
        var at = e + 5 + rnd.nextDouble() * 4;
        while (at < e + w - 14) {
          final hw = 11 + rnd.nextDouble() * 9, hd = 13 + rnd.nextDouble() * 8;
          if (at + hw > e + w - 4) break;
          final hn = row == 0 ? n + 6 + rnd.nextDouble() * 3 : n + h - 6 - hd - rnd.nextDouble() * 3;
          final b = box(at, hn, hw, hd);
          c.drawRect(b, p..color = Color.lerp(const Color(0xFFC9BBA6), const Color(0xFF8F5F45), rnd.nextDouble())!);
          c.drawRect(Rect.fromLTRB(b.left, b.top, b.right, b.center.dy), p..color = const Color(0x0DFFFFFF));
          if (rnd.nextDouble() < 0.55) {
            c.drawCircle(Offset(x(at + hw / 2 + 3), y(n + h / 2 + (row == 0 ? -5 : 5))), (2 + rnd.nextDouble() * 2) * k, p..color = const Color(0xFF4B5836));
          }
          at += hw + 5 + rnd.nextDouble() * 6;
        }
      }
    }
  }
  final river = Path();
  for (var n = south - 60; n <= south + metres + 60; n += 8) {
    final e = -395 + 34 * math.sin(n / 95) + 14 * math.sin(n / 37);
    n == south - 60 ? river.moveTo(x(e), y(n)) : river.lineTo(x(e), y(n));
  }
  p
    ..style = PaintingStyle.stroke
    ..strokeJoin = StrokeJoin.round;
  c.drawPath(river, p..color = const Color(0xFF9C8264)..strokeWidth = 62 * k);
  c.drawPath(river, p..color = const Color(0xFFB79C78)..strokeWidth = 48 * k);
  p.style = PaintingStyle.fill;
  for (var j = -12; j <= 12; j += 3) {
    c.drawRect(box(-450, j * _blockH - _street / 2, 120, _street), p..color = const Color(0xFF57504A));
  }
  for (var i = i0; i <= i1; i++) {
    if (i % 3 != 0) continue;
    for (var n = (south / 8).floor() * 8.0; n < south + metres; n += 8) {
      c.drawRect(box(i * _blockW - 0.3, n, 0.6, 4), p..color = const Color(0xFFD8C9A8));
    }
  }
  for (var j = j0; j <= j1; j++) {
    if (j % 3 != 0) continue;
    for (var e = (west / 8).floor() * 8.0; e < west + metres; e += 8) {
      c.drawRect(box(e, j * _blockH - 0.3, 4, 0.6), p..color = const Color(0xFFD8C9A8));
    }
  }
}

/// The town's tiles where the maps' cache has them.
Future<void> townTiles(Directory support, {String layer = 'esri-sat', int from = 15, int to = 18}) async {
  for (var z = from; z <= to; z++) {
    final n = math.pow(2, z).toInt();
    double tx(double lon) => (lon + 180) / 360 * n;
    double ty(double lat) {
      final r = lat * math.pi / 180;
      return (1 - math.log(math.tan(r) + 1 / math.cos(r)) / math.pi) / 2 * n;
    }

    double lonOf(num x) => x / n * 360 - 180;
    double latOf(num y) {
      final a = math.pi * (1 - 2 * y / n);
      return math.atan((math.exp(a) - math.exp(-a)) / 2) * 180 / math.pi;
    }

    final far = z >= 18 ? 640.0 : 1150.0;
    final (north, east) = townAt(far, far);
    final (south, west) = townAt(-far, -far);
    for (var x = tx(west).floor(); x <= tx(east).floor(); x++) {
      for (var y = ty(north).floor(); y <= ty(south).floor(); y++) {
        final e = (lonOf(x) - townLon) * _mLon, s = (latOf(y + 1) - townLat) * _mLat, m = (lonOf(x + 1) - lonOf(x)) * _mLon;
        final rec = ui.PictureRecorder();
        _town(Canvas(rec), e, s, m);
        final img = await rec.endRecording().toImage(256, 256);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        img.dispose();
        final f = File('${support.path}/tiles/$layer/$z/$x/$y.img');
        f.parent.createSync(recursive: true);
        f.writeAsBytesSync(png!.buffer.asUint8List());
      }
    }
  }
}

const townRecon = 'A2C401';
const townDrone = '02:60:1F:AA:BB:CC';
const _axon = '02:7A:62:0C:44:19', _watchGuard = '02:25:DF:11:22:33', _glasses = '02:7A:62:0C:44:20', _tag = '02:4C:00:12:19:10', _utility = '02:91:3B:20:44:07';

/// The Recon linked over [by] (its USB in a radio) and what it caught in the last minutes, the newest
/// a moment ago.
void townCatches(Model m, {String by = 'usb'}) {
  m.conn(by)
    ..device = 'recon'
    ..link = Link.up;
  m.boardSince = m.now - 1800;
  final (la, lo) = townAt(0, 0);
  m.ingestFleet({
    'nodes': [
      {'id': townRecon, 'alias': 'Recon', 'lat': la, 'lon': lo, 'online': true, 'age': 1, 'color': 190},
    ],
  }, src: by);
  final now = m.now;
  void target(String mac, String descr, String type, String dom, int rssi, double ago, {String match = ''}) => m.targets[mac] = Target(mac)
    ..descr = descr
    ..type = type
    ..dom = dom
    ..match = match
    ..first = now - ago
    ..last = now - ago
    ..hits = 3
    ..seen = [Seen(townRecon, rssi, 1)];
  target(_axon, 'Axon body cam', 'BLE', 'ble', -58, 3);
  target(_watchGuard, 'WatchGuard Video cam', 'WIFI', 'wifi', -69, 64);
  target(_tag, 'AirTag, separated', 'MFR', 'ble', -74, 190, match: '004C:121910');
  target(_utility, 'Utility / BodyWorn', 'WIFI', 'wifi', -81, 290);
  target(_glasses, 'Meta glasses', 'BLE', 'ble', -77, 420);
}

/// The drone in the air, heard just now.
void townAir(Model m) {
  final now = m.now;
  List<double> p(double e, double n) => [townAt(e, n).$1, townAt(e, n).$2];
  final [la, lo] = p(112, 70);
  m.drones[townDrone] = Drone({
    'mac': townDrone,
    'alias': 'DJI Mavic 3',
    'lat': la,
    'lon': lo,
    'plat': p(170, 20).first,
    'plon': p(170, 20).last,
    'pilot_dist_m': 76,
    'hdg': 290.0,
    'alt': 60.0,
    'first': now - 200,
    'last': now,
    'rssi': -71,
    'track': [
      for (final (i, (e, n)) in const [(168.0, 24.0), (176.0, 44.0), (170.0, 66.0), (150.0, 78.0), (130.0, 78.0), (112.0, 70.0)].indexed) [now - 100 + i * 20, ...p(e, n)],
    ],
  });
}

/// The drive that is running: a quarter of an hour through the streets to where the car is, going
/// north, and what it heard on the way.
Future<void> townDrive(Wardrive w, {double took = 1453, bool running = true}) async {
  final wall = DateTime.now().millisecondsSinceEpoch / 1000;
  w
    ..fix = null // (a fix older than the one held would not count)
    ..fixTs = 0;
  if (running) await w.startSession(at: wall - took);
  const way = [(660.0, 528.0), (264.0, 528.0), (264.0, 264.0), (-264.0, 264.0), (-264.0, -88.0), (132.0, -88.0), (132.0, -264.0), (0.0, -264.0), (0.0, 0.0)];
  final path = <(double, double)>[];
  for (var i = 0; i + 1 < way.length; i++) {
    final (ae, an) = way[i];
    final (be, bn) = way[i + 1];
    final steps = ((be - ae).abs() + (bn - an).abs()) ~/ 8;
    for (var s = 0; s < steps; s++) {
      path.add((ae + (be - ae) * s / steps, an + (bn - an) * s / steps));
    }
  }
  path.add(way.last);
  final rnd = math.Random(7);
  var n = 0;
  for (final (i, (e, no)) in path.indexed) {
    final ts = wall - took + i * took / path.length;
    final (la, lo) = townAt(e, no);
    w.gotFixAt(WdFix(la, lo, 3), ts);
    for (var k = 0; k < 2; k++) {
      final wifi = n % 4 != 0;
      final (dla, dlo) = townAt(e + (rnd.nextDouble() - 0.5) * 70, no + (rnd.nextDouble() - 0.5) * 70);
      w.ingest({
        't': wifi ? 'wifi' : 'ble',
        'mac': '02:10:00:00:${(n >> 8).toRadixString(16).padLeft(2, '0').toUpperCase()}:${(n & 255).toRadixString(16).padLeft(2, '0').toUpperCase()}',
        'rssi': -60 - n % 25,
        if (wifi) ...{'ssid': 'net $n', 'ch': const [1, 6, 11, 36][n % 4], 'sec': n % 7 == 1 ? 'open' : 'WPA2'},
        'lat': dla,
        'lon': dlo,
      }, ts: ts);
      n++;
    }
  }
  void heard(String mac, (double, double) at, double ago, {bool wifi = false}) {
    final (la, lo) = townAt(at.$1, at.$2);
    w.ingest({'t': wifi ? 'wifi' : 'ble', 'mac': mac, 'rssi': -58, if (wifi) 'ch': 6, 'lat': la, 'lon': lo}, ts: wall - ago);
  }

  heard(_axon, (26, 40), 3);
  heard(_watchGuard, (-34, -58), 64, wifi: true);
  heard(_tag, (44, -128), 190);
  // standing at a light, the way it came (north) ahead: all these fixes come at once here, and
  // without a speed of their own the map would take them for a car at a thousand miles an hour
  final (la, lo) = townAt(0, 0);
  w.gotFixAt(WdFix(la, lo, 3, 0, 0), wall);
  w.fixTs = wall;
  await w.settle();
  await w.miles.settled();
}
