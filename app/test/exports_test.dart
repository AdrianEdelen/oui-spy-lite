// Exports every way: the ZIP / KMZ writer (read back here and by the system's unzip), KML
// text, a wardrive's CSV log, JSON record, KML and KMZ (devices styled by kind and security,
// the track as lines) from memory and from the database alike, one device's sightings, the
// detections placed where they were made, drones' KMZ and JSON record, and the backup folder.
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/drone_export.dart';
import 'package:ouispy_mesh/data/export.dart';
import 'package:ouispy_mesh/data/kmz.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/public_files.dart';
import 'package:ouispy_mesh/data/tri.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => '${d.path}/tmp';
  @override
  Future<String?> getDownloadsPath() async => '${d.path}/Downloads';
}

const t0 = 1762250000.0;

/// The files of a ZIP, read the way an unzip does: the central directory, each local header,
/// each body inflated (or stored) and its CRC-32 checked.
Map<String, Uint8List> unzip(Uint8List z) {
  final b = ByteData.sublistView(z);
  var e = z.length - 22;
  while (e >= 0 && b.getUint32(e, Endian.little) != 0x06054b50) {
    e--;
  }
  expect(e, greaterThanOrEqualTo(0), reason: 'end of central directory');
  final n = b.getUint16(e + 10, Endian.little), cdOff = b.getUint32(e + 16, Endian.little);
  final out = <String, Uint8List>{};
  var p = cdOff;
  for (var i = 0; i < n; i++) {
    expect(b.getUint32(p, Endian.little), 0x02014b50);
    final method = b.getUint16(p + 10, Endian.little), crc = b.getUint32(p + 16, Endian.little);
    final csize = b.getUint32(p + 20, Endian.little), usize = b.getUint32(p + 24, Endian.little);
    final nl = b.getUint16(p + 28, Endian.little), xl = b.getUint16(p + 30, Endian.little), cl = b.getUint16(p + 32, Endian.little);
    final lh = b.getUint32(p + 42, Endian.little);
    final name = utf8.decode(z.sublist(p + 46, p + 46 + nl));
    expect(b.getUint32(lh, Endian.little), 0x04034b50, reason: 'local header of $name');
    final lnl = b.getUint16(lh + 26, Endian.little), lxl = b.getUint16(lh + 28, Endian.little);
    final body = z.sublist(lh + 30 + lnl + lxl, lh + 30 + lnl + lxl + csize);
    final data = Uint8List.fromList(method == 8 ? ZLibCodec(raw: true).decode(body) : body);
    expect(data.length, usize, reason: 'size of $name');
    expect(crc32(data), crc, reason: 'CRC of $name');
    out[name] = data;
    p += 46 + nl + xl + cl;
  }
  return out;
}

Future<bool> _has(String tool) async {
  try {
    final r = await Process.run('which', [tool]);
    return r.exitCode == 0;
  } catch (_) {
    return false;
  }
}

/// A wardrive heard by the console's board and a relayed node, driven along a street.
Wardrive driven([Wardrive? into]) {
  final w = into ?? Wardrive(persist: false);
  final lines = <String>[];
  for (var i = 0; i < 40; i++) {
    final lat = 40.0 + i * 0.0002; // about 22 m a step
    lines.add('WD {"t":"wifi","mac":"AA:BB:CC:00:00:${(i % 8).toString().padLeft(2, '0')}","ssid":"${i % 8 == 3 ? 'Cafe, \\"Free\\"' : 'Net${i % 8}'}","ch":${i % 8 == 5 ? 36 : 6},"rssi":${-60 - i % 20},"sec":"${['open', 'WPA2', 'WPA3', 'WEP', 'WPA', 'WPA2', '', 'WPA2/WPA3'][i % 8]}","lat":$lat,"lon":-74.0,"acc":5,"new":1}');
    lines.add('WD {"t":"ble","mac":"DE:AD:BE:EF:00:${(i % 4).toString().padLeft(2, '0')}","name":"Tag${i % 4}","rssi":-70,"mfr":76,"lat":$lat,"lon":-74.0,"acc":6,"new":1}');
    // a relayed node far away, standing still (its own track: one point)
    lines.add('WD {"t":"ble","mac":"BB:00:00:00:00:${(i % 3).toString().padLeft(2, '0')}","name":"Far","rssi":-80,"lat":41.5,"lon":-73.5,"new":1,"node":"C89118"}');
  }
  // a jump of a few km: a new piece of the track
  lines.add('WD {"t":"wifi","mac":"AA:BB:CC:00:00:99","ssid":"After","ch":11,"rssi":-50,"sec":"WPA2","lat":40.1,"lon":-74.0,"acc":5,"new":1}');
  for (final (i, l) in lines.indexed) {
    w.ingestLine(l, ts: t0 + i);
  }
  return w;
}

void main() {
  late Directory tmp;
  setUpAll(() {
    sqfliteFfiInit();
    wdBackups = false;
  });
  setUp(() {
    tmp = Directory.systemTemp.createTempSync('exports');
    PathProviderPlatform.instance = _Paths(tmp);
  });

  test('CRC-32 and the ZIP writer: files come back byte for byte, names in UTF-8, stored or deflated', () async {
    expect(crc32(ascii.encode('123456789')), 0xCBF43926);
    expect(crc32(const []), 0);
    final big = utf8.encode(List.filled(5000, 'squirrel ').join());
    final rnd = Uint8List.fromList(List.generate(3000, (i) => (i * 7919 + 13) % 251));
    final files = [('doc.kml', utf8.encode('<kml/>')), ('empty.txt', <int>[]), ('big.txt', big), ('noise.bin', rnd), ('café/ñame.txt', utf8.encode('ü'))];
    final z = zipFiles(files, at: DateTime(2026, 11, 13, 14, 5, 22));
    final back = unzip(z);
    expect(back.keys.toList(), [for (final f in files) f.$1]);
    for (final f in files) {
      expect(back[f.$1], f.$2, reason: f.$1);
    }
    expect(z.length, lessThan(big.length ~/ 10 + rnd.length + 1000), reason: 'the repetitive file was deflated');
    // and the system's own unzip agrees, when there is one
    if (await _has('unzip')) {
      final p = '${tmp.path}/t.zip';
      File(p).writeAsBytesSync(z);
      // macOS unzip can print a legacy filename encoding in its diagnostics.
      // Preserve every byte there. The archive and payload checks still use UTF-8.
      final t = await Process.run('unzip', ['-t', p], stdoutEncoding: latin1, stderrEncoding: latin1);
      expect(t.exitCode, 0, reason: '${t.stdout}${t.stderr}');
      final one = await Process.run('unzip', ['-p', p, 'big.txt'], stdoutEncoding: utf8);
      expect(one.stdout, utf8.decode(big));
    }
    // a KMZ is doc.kml first
    final k = kmz('<kml>x</kml>');
    expect(unzip(k).keys.first, 'doc.kml');
    expect(utf8.decode(unzip(k)['doc.kml']!), '<kml>x</kml>');
  });

  test('KML text: escaped, control characters XML has no room for dropped; colors aabbggrr', () {
    expect(kmlEsc('a & <b> "c" \'d\''), 'a &amp; &lt;b&gt; &quot;c&quot; &apos;d&apos;');
    expect(kmlEsc('x\u0001y\tz\n'), 'xy\tz\n');
    expect(kmlColor(0xFF3DFF9A), 'ff9aff3d');
    expect(kmlColor(0x8012ABCD), '80cdab12');
    expect(kmlTable([('A', 'x<y'), ('Empty', ''), ('B', ']]>')]), '<![CDATA[<table><tr><td><b>A</b></td><td>x&lt;y</td></tr><tr><td><b>B</b></td><td>]]&gt;</td></tr></table>]]>');
  });

  test('a wardrive every way, from memory: the track in pieces, the log, the JSON record, KML and KMZ', () async {
    final w = driven();
    final run = w.currentId!;
    // the track: the console's board along the street (a piece, then a new one after the
    // jump), the far node standing still (one point: no line)
    final tr = await w.trackOf(run);
    final mine = tr[run]![w.selfNode]!;
    expect(mine.length, 2);
    expect(mine.first.length, 40, reason: 'a point a step, none closer than 10 m');
    expect(mine.last.length, 1);
    expect(tr[run]!['C89118']!.single.length, 1);

    final log = File(await w.exportWardrive(WdOut.log, session: run)).readAsLinesSync();
    expect(log.first, wdLogCols.join(','));
    expect(log.length, 1 + 121);
    expect(log.where((l) => l.contains('"Cafe, ""Free"""')).length, 5);

    final j = jsonDecode(File(await w.exportWardrive(WdOut.json, session: run)).readAsStringSync()) as Map;
    expect(j['format'], 'oui-spy-wardrive');
    expect((j['wardrives'] as List).single['id'], run);
    expect((j['devices'] as List).length, 9 + 4 + 3);
    expect((j['sightings'] as List).length, 121);
    expect(((j['tracks'] as Map)[run] as Map)[w.selfNode], hasLength(2));

    final kml = File(await w.exportWardrive(WdOut.kml, session: run)).readAsStringSync();
    expect('<Placemark>'.allMatches(kml).length, 16 + 1, reason: 'each device, and one track line for the board');
    expect('<LineString>'.allMatches(kml).length, 1, reason: 'the piece of one point is no line');
    for (final f in ['Wi-Fi: open', 'Wi-Fi: WPA2', 'Wi-Fi: WPA3', 'Wi-Fi: WEP', 'Wi-Fi: WPA', 'Wi-Fi: security not known', 'Bluetooth LE']) {
      expect(kml, contains('<name>$f</name>'), reason: f);
    }
    expect(kml, contains('<styleUrl>#wpa2</styleUrl>'));
    expect(kml, contains('<name>Cafe, &quot;Free&quot;</name>'));
    expect(kml, contains('<td><b>Company ID</b></td><td>76</td>'));
    if (await _has('xmllint')) {
      final p = '${tmp.path}/w.kml';
      File(p).writeAsStringSync(kml);
      final r = await Process.run('xmllint', ['--noout', p]);
      expect(r.exitCode, 0, reason: '${r.stderr}');
    }
    final z = File(await w.exportWardrive(WdOut.kmz, session: run)).readAsBytesSync();
    expect(utf8.decode(unzip(z)['doc.kml']!), kml);

    // WiGLE is the WiGLE CSV; one device: its every sighting
    expect(File(await w.exportWardrive(WdOut.wigle, session: run)).readAsStringSync(), w.wigleCsv(session: run));
    final d = w.devices['ble|DE:AD:BE:EF:00:01']!;
    final dl = File(await w.exportDevice(d, WdOut.log)).readAsLinesSync();
    expect(dl.length, 1 + 10);
    final dk = File(await w.exportDevice(d, WdOut.kml)).readAsStringSync();
    expect('<Placemark>'.allMatches(dk).length, 1 + 10, reason: 'its loudest place and each sighting');
    expect(unzip(File(await w.exportDevice(d, WdOut.kmz)).readAsBytesSync())['doc.kml'], utf8.encode(dk));
    final dj = jsonDecode(File(await w.exportDevice(d, WdOut.json)).readAsStringSync()) as Map;
    expect((dj['sightings'] as List).length, 10);
    // its WiGLE CSV: the rows WiGLE's own app would keep of those sightings (WigleThin), oldest
    // first; the log and the JSON record above have every one
    final thin = WigleThin();
    var kept = 0;
    for (final o in [...await w.sightingsOf(d)]..sort((a, c) => a.ts.compareTo(c.ts))) {
      if (Wardrive.wigleRow(d, o.ts, o.rssi, o.lat, o.lon, o.acc) != null && thin.keep(d.key, o.ts, o.lat, o.lon, o.rssi!, d.mfr)) kept++;
    }
    expect(File(await w.exportDevice(d, WdOut.wigle)).readAsLinesSync().length, 2 + kept);
    expect(kept, inInclusiveRange(1, 9), reason: "heard again where it was: fewer rows than sightings");
  });

  test('from the database the exports are the same as from memory', () async {
    final mem = driven();
    final db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
    addTearDown(() => db.db.close());
    final w = Wardrive(persist: false, db: db);
    await w.load();
    driven(w);
    final run = w.currentId!;
    expect(mem.currentId, run);
    for (final f in [WdOut.log, WdOut.kml]) {
      expect(File(await w.exportWardrive(f, session: run)).readAsStringSync(), File(await mem.exportWardrive(f, session: run)).readAsStringSync(), reason: '$f');
    }
    final a = jsonDecode(File(await w.exportWardrive(WdOut.json, session: run)).readAsStringSync()) as Map;
    final b = jsonDecode(File(await mem.exportWardrive(WdOut.json, session: run)).readAsStringSync()) as Map;
    expect(a['sightings'], b['sightings']);
    expect(a['tracks'], b['tracks']);
    expect((a['devices'] as List).length, (b['devices'] as List).length);
    // everything at once: the same wardrive (the only one)
    expect('<Placemark>'.allMatches(File(await w.exportWardrive(WdOut.kml)).readAsStringSync()).length, 17);
    final d = w.devices['ble|DE:AD:BE:EF:00:01']!;
    expect(File(await w.exportDevice(d, WdOut.log)).readAsLinesSync().length, 1 + 10);
  });

  test('detections are placed where they were made: their own place, a triangulated fix near in time, the node, else not', () {
    final m = Model();
    m.nodes['ABCDEF'] = FleetNode({'id': 'ABCDEF', 'alias': 'Roof', 'lat': 35.6, 'lon': -82.5});
    final mac = 'AA:BB:CC:DD:EE:01';
    TriTrails.I.clear(mac);
    TriTrails.I.add(mac, t0 + 100, 35.61, -82.51, 12);
    final own = detWhere({'mac': mac, 'ts': t0, 'node': 'ABCDEF', 'lat': 1.5, 'lon': 2.5}, m)!;
    expect((own.lat, own.lon, own.how), (1.5, 2.5, 'reported with it'));
    final tri = detWhere({'mac': mac, 'ts': t0 + 30, 'node': 'ABCDEF'}, m)!;
    expect((tri.lat, tri.lon), (35.61, -82.51));
    expect(tri.how, startsWith('triangulated'));
    final node = detWhere({'mac': mac, 'ts': t0 - 1000, 'node': 'ABCDEF'}, m)!;
    expect((node.lat, node.lon, node.how), (35.6, -82.5, 'at node Roof'));
    expect(detWhere({'mac': mac, 'ts': t0 - 1000, 'node': 'UNKNOWN'}, m), isNull);

    final rows = [
      {'ts': t0 + 30, 'mac': mac, 'node': 'ABCDEF', 'type': 'BEACON', 'descr': 'Flock <cam> & co', 'dom': 'wifi', 'rssi': -61, 'is_new': 1},
      {'ts': t0 - 1000, 'mac': mac, 'node': 'ABCDEF', 'type': 'BEACON', 'dom': 'wifi', 'rssi': -70},
      {'ts': t0, 'mac': 'AA:BB:CC:DD:EE:02', 'node': 'NOWHERE', 'type': 'MAC', 'dom': 'ble'},
    ];
    final k = detectionsKml(rows, m, 'test');
    expect('<Placemark>'.allMatches(k).length, 2, reason: 'the two placed detections; the unplaced device left out');
    expect(k, contains('<TimeStamp><when>${kmlTime(t0 + 30)}</when></TimeStamp>'));
    expect(k, contains('Flock &lt;cam&gt; &amp;amp; co'.replaceAll('&amp;amp;', '&amp;')));
    expect(k, contains('<td><b>Placed</b></td><td>at node Roof</td>'));
    expect(k, isNot(contains('AA:BB:CC:DD:EE:02')));
    TriTrails.I.clear(mac);
  });

  test('drones: KMZ is the KML zipped, the JSON record has each drone, its flights, every report', () {
    final rows = <Map<String, dynamic>>[
      for (var i = 0; i < 5; i++) {'ts': 1000.0 + i, 'mac': '60:60:1F:14:97:AE', 'id': '1581F5BKD229H00D376F', 'maker': 'DJI Mini 4 Pro', 'lat': 40.0 + i * 1e-4, 'lon': -74.0, 'alt': 120 + i},
      for (var i = 0; i < 3; i++) {'ts': 2300.0 + i, 'mac': '60:60:1F:14:97:AE', 'lat': 40.1, 'lon': -74.1 + i * 1e-4},
    ];
    final z = Uint8List.fromList(buildExport(rows, ExportFormat.kmz, 'test'));
    expect(utf8.decode(unzip(z)['doc.kml']!), buildKml(rows, 'test'));
    final j = jsonDecode(utf8.decode(buildExport(rows, ExportFormat.json, 'test'))) as Map;
    final d = (j['drones'] as List).single as Map;
    expect(d['serial'], '1581F5BKD229H00D376F');
    expect(d['reports'], 8);
    expect((d['flights'] as List).map((f) => ((f as Map)['reports'] as List).length), [5, 3]);
    expect(((d['flights'] as List).first as Map)['reports'][0]['time_utc'], '1970-01-01T00:16:40Z');
  });

  test('backups land in Downloads/OUI-SPY Recon/<folder> on a desktop', () async {
    final src = File('${tmp.path}/x.csv')..writeAsStringSync('a,b\n');
    final p = await PublicFiles.save(src.path, name: 'W.wigle.csv', sub: 'Wardrives', mime: 'text/csv');
    expect(p, '${tmp.path}/Downloads/OUI-SPY Recon/Wardrives/W.wigle.csv');
    expect(File(p!).readAsStringSync(), 'a,b\n');
  });
}
