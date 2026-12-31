// The public README's map pictures, made anew from a made-up place: the MAP tab, its options, a drone followed, the
// wardrive map, and the same with FREEDRIVER on, in the app's own frame on a 360 x 799 phone; and a map being picked, for
// the phone and the SD card. The streets, houses, park and river are drawn here (a town that is nowhere, and the county round it), as
// tiles the maps read from their cache; every name, address and position is made up.
//   README_SHOT_DIR=<dir> writes <name>-raw.png and <name>.json (where its numbered marks go), which
//   tool/readme_callouts.py draws. Without it, it only checks that each screen is whole and shows what its text says.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/saved_maps.dart';
import 'package:ouispy_mesh/data/sd_card.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/map_maker_view.dart';
import 'package:ouispy_mesh/data/rid_lookup.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'recon_ctl_test.dart' show FakeBackend;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// The phone's link to the Recon, up.
class _Link implements LineLink {
  final _l = StreamController<String>.broadcast(), _s = StreamController<bool>.broadcast();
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
  Future<void> send(String line) async {}
}

final _shot = GlobalKey();
final _out = Platform.environment['README_SHOT_DIR'];

Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

// ---------------------------------------------------------------- the town
const _lat0 = 40.0, _lon0 = -100.0; // its middle, where the Recon is
const _blockW = 132.0, _blockH = 88.0, _street = 11.0; // metres
final _mLat = 110574.0, _mLon = 111320.0 * math.cos(_lat0 * math.pi / 180);

/// [e] metres east and [n] north of the middle.
(double, double) _at(double e, double n) => (_lat0 + n / _mLat, _lon0 + e / _mLon);

/// One tile of it.
void _town(Canvas c, double west, double south, double metres) {
  final k = 256 / metres;
  double x(double e) => (e - west) * k;
  double y(double n) => 256 - (n - south) * k;
  Rect box(double e, double n, double w, double h) => Rect.fromLTRB(x(e), y(n + h), x(e + w), y(n));
  final p = Paint()..isAntiAlias = true;
  c.drawRect(const Rect.fromLTWH(0, 0, 256, 256), p..color = const Color(0xFF39434D)); // the streets
  // the streets' corners are half a street off the middle, so the Recon stands on one
  final i0 = ((west - 40) / _blockW).floor() - 1, i1 = ((west + metres + 40) / _blockW).ceil() + 1;
  final j0 = ((south - 40) / _blockH).floor() - 1, j1 = ((south + metres + 40) / _blockH).ceil() + 1;
  for (var i = i0; i <= i1; i++) {
    for (var j = j0; j <= j1; j++) {
      final e = i * _blockW + _street / 2, n = j * _blockH + _street / 2;
      const w = _blockW - _street, h = _blockH - _street;
      final park = (i == 1 || i == 2) && (j == -3 || j == -2) || (i == -4 && j == 3);
      final r = RRect.fromRectAndRadius(box(e, n, w, h), Radius.circular(3 * k));
      c.drawRRect(r, p..color = park ? const Color(0xFF20402B) : const Color(0xFF232A31));
      final rnd = math.Random(i * 7919 + j * 104729 + 17);
      if (park) {
        for (var t = 0; t < 26; t++) {
          final te = e + 6 + rnd.nextDouble() * (w - 12), tn = n + 6 + rnd.nextDouble() * (h - 12), tr = 2.5 + rnd.nextDouble() * 3;
          c.drawCircle(Offset(x(te), y(tn)), tr * k, p..color = Color.lerp(const Color(0xFF2B5539), const Color(0xFF18321F), rnd.nextDouble())!);
        }
        continue;
      }
      // two rows of houses back to back, a drive beside some, a tree behind others
      for (var row = 0; row < 2; row++) {
        var at = e + 5 + rnd.nextDouble() * 4;
        while (at < e + w - 14) {
          final hw = 11 + rnd.nextDouble() * 9, hd = 13 + rnd.nextDouble() * 8;
          if (at + hw > e + w - 4) break;
          final hn = row == 0 ? n + 6 + rnd.nextDouble() * 3 : n + h - 6 - hd - rnd.nextDouble() * 3;
          final roof = Color.lerp(const Color(0xFF47505A), const Color(0xFF59483F), rnd.nextDouble())!;
          final b = box(at, hn, hw, hd);
          c.drawRect(b, p..color = roof);
          c.drawRect(Rect.fromLTRB(b.left, b.top, b.right, b.center.dy), p..color = Colors.white.withValues(alpha: 0.05));
          if (rnd.nextDouble() < 0.55) {
            c.drawCircle(Offset(x(at + hw / 2 + 3), y(n + h / 2 + (row == 0 ? -5 : 5))), (2 + rnd.nextDouble() * 2) * k, p..color = const Color(0xFF28452F));
          }
          at += hw + 5 + rnd.nextDouble() * 6;
        }
      }
    }
  }
  // the river, and the two streets that cross it
  final river = Path();
  for (var n = south - 60; n <= south + metres + 60; n += 8) {
    final e = -395 + 34 * math.sin(n / 95) + 14 * math.sin(n / 37);
    n == south - 60 ? river.moveTo(x(e), y(n)) : river.lineTo(x(e), y(n));
  }
  p
    ..style = PaintingStyle.stroke
    ..strokeJoin = StrokeJoin.round;
  c.drawPath(river, p..color = const Color(0xFF2A333B)..strokeWidth = 62 * k);
  c.drawPath(river, p..color = const Color(0xFF17405C)..strokeWidth = 48 * k);
  p.style = PaintingStyle.fill;
  for (final j in const [-3, 0, 3]) {
    c.drawRect(box(-450, j * _blockH - _street / 2, 120, _street), p..color = const Color(0xFF39434D));
  }
  // the middle line of every third street
  for (var i = i0; i <= i1; i++) {
    if (i % 3 != 0) continue;
    for (var n = (south / 8).floor() * 8.0; n < south + metres; n += 8) {
      c.drawRect(box(i * _blockW - 0.3, n, 0.6, 4), p..color = const Color(0xFF7D8791));
    }
  }
  for (var j = j0; j <= j1; j++) {
    if (j % 3 != 0) continue;
    for (var e = (west / 8).floor() * 8.0; e < west + metres; e += 8) {
      c.drawRect(box(e, j * _blockH - 0.3, 4, 0.6), p..color = const Color(0xFF7D8791));
    }
  }
}

/// The county round it, from high up: fields in their mile squares, some watered in circles, woods, a river with a lake
/// on it, the roads and three towns.
void _county(Canvas c, double west, double south, double metres) {
  const mile = 1609.344;
  final k = 256 / metres;
  double x(double e) => (e - west) * k;
  double y(double n) => 256 - (n - south) * k;
  final p = Paint()..isAntiAlias = true;
  c.drawRect(const Rect.fromLTWH(0, 0, 256, 256), p..color = const Color(0xFF4A5738));
  const crops = [Color(0xFF55663B), Color(0xFF3F5A34), Color(0xFF6B6B45), Color(0xFF7C7450), Color(0xFF4B6A3C), Color(0xFF5E5A3F), Color(0xFF39502F)];
  final i0 = (west / mile).floor() - 1, i1 = ((west + metres) / mile).ceil() + 1;
  final j0 = (south / mile).floor() - 1, j1 = ((south + metres) / mile).ceil() + 1;
  for (var i = i0; i <= i1; i++) {
    for (var j = j0; j <= j1; j++) {
      final rnd = math.Random(i * 7919 + j * 104729 + 29);
      final across = rnd.nextInt(3) == 0 ? 1 : 2, down = rnd.nextInt(3) == 0 ? 1 : 2;
      for (var a = 0; a < across; a++) {
        for (var b = 0; b < down; b++) {
          final w = mile / across, h = mile / down, e = i * mile + a * w, n = j * mile + b * h;
          c.drawRect(Rect.fromLTRB(x(e), y(n + h), x(e + w), y(n)), p..color = crops[rnd.nextInt(crops.length)]);
          if (across == 2 && down == 2 && rnd.nextInt(4) == 0) {
            c.drawCircle(Offset(x(e + w / 2), y(n + h / 2)), w * 0.47 * k, p..color = const Color(0xFF2F5B36));
          }
        }
      }
    }
  }
  // the woods: in the hills to the north west, and along the river
  double river(double e) => -4200 + 2600 * math.sin(e / 7300) + 900 * math.sin(e / 2100 + 1);
  final trees = math.Random(5);
  void wood(double e, double n, double r) => c.drawCircle(Offset(x(e), y(n)), r * k, p..color = Color.lerp(const Color(0xFF24392A), const Color(0xFF2C4730), trees.nextDouble())!);
  for (var t = 0; t < 900; t++) {
    final e = -23000 + trees.nextDouble() * 19000, n = 5200 + trees.nextDouble() * 19000;
    if (n - 5200 < (e + 23000) * 0.45) continue;
    wood(e, n, 350 + trees.nextDouble() * 700);
  }
  for (var e = -40000.0; e < 40000; e += 260) {
    wood(e, river(e) + (trees.nextDouble() - 0.5) * 900, 180 + trees.nextDouble() * 380);
  }
  // the river, and the lake its dam holds
  final water = Path();
  for (var e = -40000.0; e <= 40000; e += 200) {
    e == -40000 ? water.moveTo(x(e), y(river(e))) : water.lineTo(x(e), y(river(e)));
  }
  p
    ..style = PaintingStyle.stroke
    ..strokeJoin = StrokeJoin.round
    ..strokeCap = StrokeCap.round;
  c.drawPath(water, p..color = const Color(0xFF1E4152)..strokeWidth = 190 * k);
  for (final (e, n, w) in const [(6200.0, 0.0, 1500.0), (7600.0, 350.0, 2300.0), (9300.0, 200.0, 2700.0), (10900.0, -250.0, 1900.0), (8600.0, 1500.0, 1200.0)]) {
    c.drawLine(Offset(x(e), y(river(e) + n)), Offset(x(e + 500), y(river(e + 500) + n)), p..strokeWidth = w * k);
  }
  // the roads: one to a mile, hardly seen from up here, and two highways
  p.strokeCap = StrokeCap.butt;
  for (var i = i0; i <= i1; i++) {
    c.drawLine(Offset(x(i * mile), 0), Offset(x(i * mile), 256), p..color = const Color(0x40C9C2A8)..strokeWidth = math.max(0.5, 9 * k));
  }
  for (var j = j0; j <= j1; j++) {
    c.drawLine(Offset(0, y(j * mile)), Offset(256, y(j * mile)), p);
  }
  p
    ..color = const Color(0xFFB9B4A4)
    ..strokeWidth = math.max(1.3, 42 * k);
  c.drawLine(Offset(x(-40000), y(1500)), Offset(x(40000), y(5600)), p);
  c.drawLine(Offset(x(-3000), y(-40000)), Offset(x(1800), y(40000)), p);
  p.style = PaintingStyle.fill;
  // the towns: streets and roofs, thick in the middle and thin at the edge
  for (final (_, e, n, r) in _towns) {
    final roofs = math.Random(r.round());
    for (var i = 0; i < r * r / 2600; i++) {
      final far = math.sqrt(roofs.nextDouble()) * r, way = roofs.nextDouble() * 2 * math.pi, s = 55 + roofs.nextDouble() * 120;
      final at = Offset(x(e + far * math.cos(way)), y(n + far * math.sin(way) * 0.8));
      c.drawRect(Rect.fromCenter(center: at, width: s * k, height: s * 0.8 * k), p..color = Color.lerp(const Color(0xFF7F8383), const Color(0xFFB7B2A8), roofs.nextDouble())!.withValues(alpha: 0.8));
    }
  }
}

/// Its towns, and the lake's name: how far east and north of the middle, and how wide.
const _towns = [('Lantern Falls', 300.0, 3300.0, 2500.0), ('Quillwood', -11200.0, -9800.0, 1300.0), ('Pepper Hollow', 7600.0, 11300.0, 1200.0)];
const _lake = ('Lake Thimble', 8800.0, -3600.0);

/// The names over it, as a map has them.
void _names(Canvas c, double west, double south, double metres) {
  final k = 256 / metres;
  for (final (name, e, n, size, water) in [for (final (s, e, n, r) in _towns) (s, e, n - r * 0.8 - 700, r > 2000 ? 13.0 : 11.0, false), (_lake.$1, _lake.$2, _lake.$3, 11.0, true)]) {
    for (final edge in const [true, false]) {
      final t = TextPainter(
        text: TextSpan(
          text: name,
          style: TextStyle(
            fontFamily: 'Inter',
            fontSize: size,
            fontWeight: FontWeight.w600,
            fontStyle: water ? FontStyle.italic : FontStyle.normal,
            color: edge ? null : (water ? const Color(0xFFBFE3F2) : Colors.white),
            foreground: edge ? (Paint()..style = PaintingStyle.stroke..strokeWidth = 2.6..color = const Color(0xD0101512)) : null,
          ),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      t.paint(c, Offset((e - west) * k - t.width / 2, 256 - (n - south) * k - t.height / 2));
      t.dispose();
    }
  }
}

/// The town's tiles, zoom 15 to 18, where the maps' cache has them; or another drawing's.
Future<void> _tiles(Directory support, String layer, {void Function(Canvas, double, double, double) draw = _town, int from = 15, int to = 18, double? reach}) async {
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

    final far = reach ?? (z >= 18 ? 620.0 : 900.0);
    final (north, east) = _at(far, far);
    final (south, west) = _at(-far, -far);
    for (var x = tx(west).floor(); x <= tx(east).floor(); x++) {
      for (var y = ty(north).floor(); y <= ty(south).floor(); y++) {
        final e = (lonOf(x) - _lon0) * _mLon, s = (latOf(y + 1) - _lat0) * _mLat, m = (lonOf(x + 1) - lonOf(x)) * _mLon;
        final rec = ui.PictureRecorder();
        draw(Canvas(rec), e, s, m);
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

// ---------------------------------------------------------------- who and what is there
const _recon = '49709C', _spy1 = 'A1B2C3', _spy2 = '5D1E00', _spy3 = '7C9E10';
const _drone = '02:60:1F:AA:BB:CC', _watch = '02:25:DF:11:22:33', _glasses = '02:7A:62:0C:44:20';
const _axon = '02:7A:62:0C:44:19', _verkada = '02:4E:7A:9B:10:02';
const _droneAt = (52.0, -16.0), _pilotAt = (62.0, -80.0), _droneHeardAt = (-24.0, -88.0);
const _watchAt = (-56.0, -42.0), _glassesAt = (-112.0, 8.0);

void _people(Model m) {
  m.conn('ble')
    ..device = 'recon'
    ..link = Link.up;
  m.boardSince = m.now - 3600;
  Map<String, dynamic> node(String id, String alias, double e, double n, int color, List<List<Object>> nbr) {
    final (la, lo) = _at(e, n);
    return {'id': id, 'alias': alias, 'lat': la, 'lon': lo, 'online': true, 'age': 1, 'color': color, 'cfg': {'nbr': nbr}};
  }

  m.ingestFleet({
    'nodes': [
      node(_recon, 'Recon', 0, 0, 190, [[_spy1, -71, 1], [_spy2, -74, 2], [_spy3, -69, 1]]),
      node(_spy1, 'OUI SPY 1', -66, 88, 35, [[_recon, -72, 1]]),
      node(_spy2, 'OUI SPY 2', 78, 88, 330, [[_recon, -75, 1]]),
      node(_spy3, 'OUI SPY 3', -80, 0, 170, [[_recon, -70, 1]]),
    ],
  }, src: 'ble');
  final now = m.now;
  void target(String mac, String descr, String type, String dom, List<Seen> seen) => m.targets[mac] = Target(mac)
    ..descr = descr
    ..type = type
    ..dom = dom
    ..first = now - 600
    ..last = now - 2
    ..hits = 12
    ..seen = seen;
  target(_axon, 'Axon body camera', 'BLE', 'ble', [Seen(_recon, -62, 1), Seen(_spy1, -70, 2), Seen(_spy2, -71, 2)]);
  target(_verkada, 'Verkada camera', 'WIFI', 'wifi', [Seen(_spy1, -60, 1), Seen(_spy2, -66, 2)]);
  target(_glasses, 'Smart glasses', 'BLE', 'ble', [Seen(_recon, -70, 2)]);
  m.targets[_glasses]!.last = now - 3000; // heard on the way, not now: on the wardrive's map only
  target(_drone, 'DRONE DJI Mavic 3', 'RID', 'ble', [Seen(_recon, -58, 1)]);
  _air(m);
}

/// The drone in the air, heard just now.
void _air(Model m) {
  final now = m.now;
  List<double> p(double e, double n) => [_at(e, n).$1, _at(e, n).$2];
  m.drones[_drone] = Drone({
    'mac': _drone,
    'alias': 'DJI Mavic 3',
    'lat': _at(_droneAt.$1, _droneAt.$2).$1,
    'lon': _at(_droneAt.$1, _droneAt.$2).$2,
    'plat': _at(_pilotAt.$1, _pilotAt.$2).$1,
    'plon': _at(_pilotAt.$1, _pilotAt.$2).$2,
    'pilot_dist_m': 65,
    'hdg': 290.0,
    'alt': 60.0,
    'first': now - 200,
    'last': now,
    'track': [
      for (final (i, (e, n)) in const [(62.0, -78.0), (70.0, -60.0), (84.0, -38.0), (88.0, -20.0), (81.0, -6.0), (67.0, -6.0), (52.0, -16.0)].indexed)
        [now - 120 + i * 20, ...p(e, n)],
    ],
  });
}

/// The wardrive that is running: down the west street and round the block to where the Recon is, what it heard on the
/// way, and the three of those that are detections.
Future<void> _drive(Wardrive w) async {
  final wall = DateTime.now().millisecondsSinceEpoch / 1000;
  await w.startSession(at: wall - 371);
  // the streets driven, corner to corner
  const way = [(60.0, 176.0), (-132.0, 176.0), (-132.0, -88.0), (0.0, -88.0), (0.0, 0.0)];
  final path = <(double, double)>[];
  for (var i = 0; i + 1 < way.length; i++) {
    final (ae, an) = way[i];
    final (be, bn) = way[i + 1];
    final steps = ((be - ae).abs() + (bn - an).abs()) ~/ 6;
    for (var s = 0; s < steps; s++) {
      path.add((ae + (be - ae) * s / steps, an + (bn - an) * s / steps));
    }
  }
  path.add(way.last);
  final rnd = math.Random(7);
  var n = 0;
  for (final (i, (e, no)) in path.indexed) {
    final ts = wall - 371 + i * 371 / path.length;
    final (la, lo) = _at(e, no);
    w.gotFixAt(WdFix(la, lo, 3), ts);
    if (i.isEven) continue;
    final wifi = n % 4 != 0;
    final (dla, dlo) = _at(e + (rnd.nextDouble() - 0.5) * 34, no + (rnd.nextDouble() - 0.5) * 34);
    w.ingest({
      't': wifi ? 'wifi' : 'ble',
      'mac': '02:10:00:00:00:${n.toRadixString(16).padLeft(2, '0').toUpperCase()}',
      'rssi': -60 - n % 25,
      if (wifi) ...{'ssid': 'net $n', 'ch': const [1, 6, 11, 36][n % 4], 'sec': n % 7 == 1 ? 'open' : 'WPA2'},
      'lat': dla,
      'lon': dlo,
    }, ts: ts);
    n++;
  }
  void heard(String mac, String name, (double, double) at, int ago) {
    final (la, lo) = _at(at.$1, at.$2);
    w.ingest({'t': 'ble', 'mac': mac, 'rssi': -52, 'name': name, 'lat': la, 'lon': lo}, ts: wall - ago);
  }

  heard(_watch, 'WatchGuard in-car camera', _watchAt, 80);
  heard(_glasses, 'Smart glasses', _glassesAt, 150);
  heard(_drone, '', _droneHeardAt, 70);
  w.fixTs = wall; // where it is now
  await w.settle();
  await w.miles.settled();
}

String _check(bool on) => 'NETST ${jsonEncode({'on': on ? 1 : 0, 'st': on ? 'idle' : 'off', 'ssid': '', 'n': on ? 4 : 0, 'inet': on ? 2 : 0, 'portal': on ? 1 : 0, 'fail': on ? 1 : 0, 'open': 3, 'rssi': -80, 'retry': 30})}';

const _cafeAt = (-132.0, 60.0), _motelAt = (-132.0, 124.0), _routerAt = (-100.0, -88.0), _libraryAt = (-84.0, 176.0);

String _net(int i, String ssid, String res, (double, double) at, int rssi) {
  final (la, lo) = _at(at.$1, at.$2);
  return 'NET ${jsonEncode({'mac': '02:bb:cc:00:00:0$i', 'ssid': ssid, 'ch': 6, 'rssi': rssi, 'res': res, 'ms': 2100, 'tries': 1, 'lat': la, 'lon': lo, 'age': 20 + i * 15})}';
}

// ---------------------------------------------------------------- the pictures
Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 80));
  }
}

/// The README's picture [name] as it is drawn, with where its marks go.
Future<void> _picture(WidgetTester t, String name, List<Rect> marks) async {
  expect(t.takeException(), isNull, reason: name);
  expect(marks.every((r) => const Rect.fromLTWH(0, 0, 360, 799).inflate(1).contains(r.topLeft)), isTrue, reason: '$name: its marks on the screen');
  final dir = _out;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in [
      'header', 'title', 'moon', 'mtns', 'mtns-land', 'topo', 'fpv', 'fpv-halo', 'marker-crow', 'car',
      for (final k in ['hawk', 'skull', 'quad', 'spider', 'marmot', 'raccoon', 'squirrel', 'jar', 'bear', 'mavic', 'car']) ...['marker-$k', 'marker-$k-halo'],
    ]) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await _settle(t, 10);
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name-raw.png').writeAsBytesSync(png!.buffer.asUint8List());
    File('$dir/$name.json').writeAsStringSync(jsonEncode({'marks': [for (final r in marks) [r.left * 2, r.top * 2, r.right * 2, r.bottom * 2]]}));
  });
}

/// A card in the phone's USB-C reader, picked.
class _Cards extends CardReader {
  @override
  bool get finds => false;
  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async => const [CardInfo('card', 'RECON', free: 63800000000, size: 63840000000, whole: 'usb', all: 63840000000)];
  @override
  Future<CardInfo?> pick() async => null;
  @override
  CardDisk open(CardInfo c) => throw const CardError(CardFail.gone);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();

  testWidgets('the README\'s picture of a map being saved, of a county that is nowhere', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final tmp = Directory.systemTemp.createTempSync('readmecard');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    final m = Model(), s = Settings(), was = CardReader.I;
    App.I = App.forTest(m, s, Dashboard(m, s));
    CardReader.I = _Cards();
    SavedMaps.I = SavedMaps();
    addTearDown(() => CardReader.I = was);
    await t.runAsync(() async {
      await _fonts();
      if (_out == null) return;
      await _tiles(tmp, 'usgs-sat', draw: _county, from: 9, to: 11, reach: 34000);
      await _tiles(tmp, 'esri-labels', draw: _names, from: 9, to: 11, reach: 34000);
    });
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // (no tiles but its own)
      onError?.call(d);
    };
    t.view.physicalSize = const Size(720, 1598);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    final nav = GlobalKey<NavigatorState>();
    await t.pumpWidget(RepaintBoundary(key: _shot, child: MaterialApp(navigatorKey: nav, debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg))));
    unawaited(openMapMaker(nav.currentContext!, at: const LatLng(_lat0, _lon0), zoom: 10));
    await _settle(t, 20);
    await t.tap(find.text('Rename'));
    await _settle(t, 4);
    await t.enterText(find.byType(TextField), _towns.first.$1);
    await t.tap(find.text('Save'));
    await _settle(t, 8);
    expect(find.byType(AlertDialog), findsNothing);
    expect(find.text(_towns.first.$1), findsOneWidget);
    // the whole panel is there, with nothing to scroll
    expect(t.state<ScrollableState>(find.byType(Scrollable).last).position.maxScrollExtent, 0);
    Rect box(String k) => t.getRect(find.byKey(ValueKey(k)));
    final frame = t.getRect(find.byKey(const ValueKey('map-frame')));
    final corners = [for (final c in ['lt', 'rb']) box('map-corner-$c').center];
    await _picture(t, '38-sd-map', [
      Rect.fromPoints(corners.first, corners.last).inflate(5).intersect(frame),
      t.getRect(find.byTooltip('Closer')).expandToInclude(t.getRect(find.byTooltip('Where I am'))),
      t.getRect(find.ancestor(of: find.text('Rename'), matching: find.byType(InkWell)).first),
      t.getRect(find.text('HOW CLOSE IN')).expandToInclude(box('map-close')),
      t.getRect(find.byType(ReadoutStrip)),
      box('map-to-app'),
      t.getRect(find.ancestor(of: find.text('RECON'), matching: find.byType(InkWell)).first),
      t.getRect(find.text('Format')).inflate(5),
      box('map-start'),
    ]);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
    await _settle(t, 4);
    FlutterError.onError = onError;
  });

  testWidgets('the README\'s map pictures, of a town that is nowhere', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final tmp = Directory.systemTemp.createTempSync('readmemap');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    final m = Model(), s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
    final w = Wardrive.I, f = NetFinder.I;
    _people(m); // (who is a detection, before the wardrive hears them)
    final rule = Rule('MAC', _watch.replaceAll(':', ''), 'WatchGuard in-car camera');
    await t.runAsync(() async {
      await Watch.I.add([rule]);
      await _fonts();
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      if (_out != null) await _tiles(tmp, 'esri-sat');
      await w.load();
      await _drive(w);
    });
    final fake = FakeBackend();
    Board.I
      ..attach(fake)
      ..family = BoardFamily.recon
      ..nodeId = _recon
      ..ctl.wdOn = true
      ..ctl.wd = {'on': true, 'wifi': 41, 'ble': 13, 'zb': 0, 'fix': false, 'c5': 'scan', 'ch': '1,6,11'};
    addTearDown(f.nets.clear);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // (no tiles but its own)
      onError?.call(d);
    };
    t.view.physicalSize = const Size(720, 1598);
    t.view.devicePixelRatio = 2;
    await t.pumpWidget(RepaintBoundary(key: _shot, child: const OuiSpyApp(home: Shell())));
    await _settle(t);

    Finder row(String k) => find.byKey(ValueKey('mapRow:$k'));
    final buttons = find.byKey(const ValueKey('map-buttons'));
    Finder onMap(Type w) => find.descendant(of: find.byType(FlutterMap), matching: find.byType(w));
    // a name's box on the map
    Rect pill(String text) => t.getRect(find.ancestor(of: find.descendant(of: find.byType(FlutterMap), matching: find.textContaining(text)).first, matching: find.byType(Container)).first);
    // a spot of the town on the screen, [r] round it
    Rect spot((double, double) at, double r) {
      final map = find.byType(FlutterMap).hitTestable();
      final (la, lo) = _at(at.$1, at.$2);
      return Rect.fromCircle(center: t.getTopLeft(map) + t.widget<FlutterMap>(map).mapController!.camera.latLngToScreenOffset(LatLng(la, lo)), radius: r);
    }

    // a name and the mark it belongs to
    Rect named(String text, (double, double) at, [double r = 17]) => pill(text).expandToInclude(spot(at, r));

    Future<void> live() async {
      _air(m);
      m.changed();
      await _settle(t, 4);
    }

    // ---- the MAP tab
    await t.tap(find.text('MAP'));
    await _settle(t, 12);
    await live();
    expect(find.byTooltip('Locked on Recon'), findsOneWidget);
    for (final n in ['Recon', 'OUI SPY 2', 'Axon body camera', 'Verkada camera', 'PILOT', 'detection location', 'WatchGuard']) {
      expect(find.textContaining(n), findsWidgets, reason: 'on the map: $n');
    }
    await _picture(t, '01-map-tab', [
      named('Recon', (0, 0), 20),
      named('OUI SPY 2', (78, 88), 10),
      pill('Axon body camera'),
      pill('Verkada camera'),
      named('PILOT', _droneAt, 20).expandToInclude(spot((88, -20), 2)),
      named('detection location', _droneHeardAt),
      named('WatchGuard', _watchAt),
      t.getRect(buttons),
    ]);

    // ---- its options: MORE opened
    await t.tap(find.text('MORE'));
    await _settle(t);
    await live();
    final top = find.descendant(of: row('toggles'), matching: find.byType(InkWell));
    expect(top, findsNWidgets(6));
    await _picture(t, '02-map-options', [for (var i = 0; i < 6; i++) t.getRect(top.at(i)), t.getRect(row('more')), t.getRect(row('lock'))]);
    await t.tap(find.text('MORE'));
    await _settle(t);

    // ---- a drone followed
    followDrone.value = _drone;
    await _settle(t, 12);
    await live();
    expect(find.descendant(of: row('lock'), matching: find.text('DJI Mavic 3')), findsOneWidget);
    await _picture(t, '13-follow-drone', [
      t.getRect(row('lock')),
      named('DJI Mavic 3', _droneAt, 20),
      named('PILOT', _pilotAt),
      named('detection location', _droneHeardAt),
      t.getRect(find.text('MAP')).expandToInclude(t.getRect(find.text('MAP')).translate(0, -24)), // (its icon over its word)
    ]);
    followDrone.value = null;
    await _settle(t);

    // ---- the wardrive map, FREEDRIVER off, then on
    await t.runAsync(() async {
      f.attach(fake.console);
      await f.load();
      fake.feed(_check(false));
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    devicesTab.value = 2;
    await t.tap(find.text('DEVICES'));
    await _settle(t, 14);
    final car = find.byKey(const ValueKey('wd-car'));
    expect(car, findsOneWidget);
    final view = t.widget<FlutterMap>(find.byType(FlutterMap).hitTestable()).mapController!;
    view.move(LatLng(_at(0, 0).$1, _at(0, 0).$2), 16.8); // pinched in, as the wheel or two fingers do
    await _settle(t, 12);
    await live();
    Rect tip(String s) => t.getRect(find.byTooltip(s));
    final stop = tip('Stop');
    await _picture(t, '03-wardrive-map', [
      spot((-76, 176), 12).expandToInclude(spot((20, 176), 12)),
      named('WatchGuard', _watchAt),
      named('Smart glasses', _glassesAt),
      named('detection location', _droneHeardAt),
      t.getRect(find.ancestor(of: find.byIcon(Ph.carProfile), matching: find.byType(InkWell)).first),
      tip('Labels').expandToInclude(tip('Lock on me')),
      t.getRect(find.ancestor(of: find.byTooltip('Stop'), matching: find.byType(Row)).first).expandToInclude(stop.translate(0, -stop.height)),
    ]);
    await t.runAsync(() async {
      fake.feed(_check(true));
      fake.feed(_net(1, 'Corner Cafe', 'inet', _cafeAt, -58));
      fake.feed(_net(2, 'Motel Guest', 'portal', _motelAt, -66));
      fake.feed(_net(3, 'Old Router', 'nouplink', _routerAt, -71));
      fake.feed(_net(4, 'Library Free', 'inet', _libraryAt, -63));
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await _settle(t, 12);
    await live();
    expect(onMap(NetMark), findsWidgets);
    await _picture(t, '37-freedriver-wardrive', [
      t.getRect(car),
      named('Corner Cafe', _cafeAt),
      spot(_motelAt, 14),
      spot(_routerAt, 14),
    ]);

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 31));
    await _settle(t);
    FlutterError.onError = onError;
    t.view.reset();
    devicesTab.value = 0;
    Board.I.detach();
    Board.I.reset();
    // (what the screens began ends on their clock, the rest on the real one: both let go on till it is done)
    var over = false;
    await t.runAsync(() async {
      await Watch.I.remove([rule]);
      w.stopSession();
      unawaited(w.settle().then((_) => MacDb.reset()).then((_) => over = true));
    });
    for (var i = 0; i < 200 && !over; i++) {
      await _settle(t, 1);
    }
    expect(over, isTrue, reason: 'the wardrive kept');
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
