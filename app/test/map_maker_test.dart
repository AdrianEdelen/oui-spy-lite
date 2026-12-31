// Making a map (lib/data/map_maker.dart), for the app's own map and for a Recon's SD card, end to end but
// for the internet and the card: a made-up map server, and a folder standing in for the card. What lands
// on the card is read back the way the Recon reads it (recon_pack_reader.dart). Stopped, closed, cut off
// and carried on; a card that is full, gone, locked, or has maps on it; a server that is away, busy, or
// will not give one tile; the maps that stay on this machine (lib/data/saved_maps.dart). Made-up places
// only.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/map_area.dart';
import 'package:ouispy_mesh/data/map_maker.dart';
import 'package:ouispy_mesh/data/recon_tile.dart';
import 'package:ouispy_mesh/data/saved_maps.dart';
import 'package:ouispy_mesh/data/sd_card.dart';
import 'package:ouispy_mesh/data/tile_pack.dart';

import 'recon_pack_reader.dart';

const field = MapArea(39.9, -100.2, 40.1, -99.9);

/// A few made-up pictures, one picked for each tile by where it is.
final _pics = [
  for (var i = 0; i < 5; i++)
    () {
      final im = img.Image(width: 256, height: 256);
      for (final p in im) {
        final v = 120 + 90 * math.sin((p.x * (i + 1) + p.y) / 21);
        p.setRgb(v, 255 - v, (p.y + i * 40) & 0xff);
      }
      return img.encodeJpg(im, quality: 40 + i * 10);
    }(),
];
Uint8List picOf(int z, int x, int y) => _pics[(z * 7 + x * 3 + y) % _pics.length];

/// The made-up server: every tile there ([none]: but these), and everything asked of it kept.
class Server {
  final asked = <(int, int, int)>[];
  final when = <DateTime>[]; // each one's time
  bool Function(int z, int x, int y) none = (_, _, _) => false;
  FutureOr<http.Response?> Function(int z, int x, int y)? first; // its answer in place of the usual
  Duration slow = Duration.zero;
  int open = 0, most = 0;

  http.Client client() => MockClient((r) async {
    expect(r.url.host, 'basemap.nationalmap.gov');
    expect(r.headers['User-Agent'], startsWith('OUI-SPY-Recon/'), reason: 'the app says who it is');
    final s = r.url.pathSegments.reversed.take(3).map(int.parse).toList();
    final (z, x, y) = (s[2], s[0], s[1]);
    asked.add((z, x, y));
    when.add(DateTime.now());
    open++;
    most = math.max(most, open);
    try {
      await Future<void>.delayed(slow);
      final other = await first?.call(z, x, y);
      if (other != null) return other;
      return none(z, x, y) ? http.Response('not found', 404) : http.Response.bytes(picOf(z, x, y), 200);
    } finally {
      open--;
    }
  });
}

/// The folder standing in for a card, in a reader that can be told to go wrong.
class Reader extends CardReader {
  Reader(this.root);
  final String root;
  int? room; // the bytes it still takes; then it is full
  bool out = false; // pulled out
  bool locked = false;
  int? says; // the free space it tells, when not the truth
  void Function()? onCopy;

  CardInfo get card => CardInfo(root, 'CARD', free: says);
  @override
  bool get finds => true;
  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async => out ? [] : [card];
  @override
  Future<CardInfo?> pick() async => null;
  @override
  CardDisk open(CardInfo c) => _Disk(this, c.id);
}

class _Disk extends FolderDisk {
  _Disk(this.r, super.root);
  final Reader r;
  void check() {
    if (r.out) throw const CardError(CardFail.gone);
    if (r.locked) throw const CardError(CardFail.locked);
  }

  @override
  Future<void> ready() async {
    check();
    await super.ready();
  }

  @override
  Future<int?> free() async => r.says ?? r.room ?? 1 << 40;
  @override
  Future<CardFile> create(String name) async {
    check();
    return _File(this, await super.create(name));
  }

  @override
  Future<void> delete(String name) async {
    check();
    await super.delete(name);
  }
}

class _File extends CardFile {
  _File(this.d, this.f);
  final _Disk d;
  final CardFile f;
  void take(int n) {
    d.check();
    final room = d.r.room;
    if (room == null) return;
    if (room < n) throw const CardError(CardFail.full);
    d.r.room = room - n;
  }

  @override
  Future<void> write(Uint8List b) async {
    take(b.length);
    await f.write(b);
  }

  @override
  Future<void> copy(String path, int at, int n) async {
    d.r.onCopy?.call();
    take(n);
    await f.copy(path, at, n);
  }

  @override
  Future<void> flush() => f.flush();
  @override
  Future<void> close() => f.close();
}

void main() {
  late Directory tmp;
  late Server server;
  late Reader reader;
  final keeps = <bool>[];

  MapMaker maker({int packBytes = packMax, int? room, int second = 2}) => MapMaker(
    client: server.client,
    maps: SavedMaps(home: () async => Directory('${tmp.path}/home')), // (a new one: the app opened again)
    room: (_) async => room,
    keep: keeps.add,
    packBytes: packBytes,
    second: Duration(milliseconds: second),
  );

  MapJob job({String name = 'Field', int zoom = 13, MapArea area = field, bool keep = false}) => MapJob(name: name, area: area, zoom: zoom, keep: keep);

  setUp(() {
    tmp = Directory.systemTemp.createTempSync('maker');
    Directory('${tmp.path}/card').createSync();
    server = Server();
    reader = Reader('${tmp.path}/card');
    CardReader.I = reader;
    keeps.clear();
  });
  tearDown(() => tmp.deleteSync(recursive: true));

  List<String> onCard([String card = 'card']) {
    final d = Directory('${tmp.path}/$card/maps');
    return d.existsSync() ? ([for (final e in d.listSync()) e.path.split('/').last]..sort()) : [];
  }

  /// Every tile of [plan] on the card as the Recon finds it: the server's picture, or none where the
  /// server has none.
  void readsBack(TilePlan plan, {String card = 'card', Set<(int, int, int)> missing = const {}}) {
    final c = ReconCard('${tmp.path}/$card');
    try {
      for (var i = 0; i < plan.length; i++) {
        final (z, x, y) = plan.tile(i);
        final b = c.tile(z, x, y);
        if (missing.contains((z, x, y)) || !plan.covered(z, x, y) || server.none(z, x, y)) {
          expect(b, isNull, reason: '$z/$x/$y');
        } else {
          expect(b, isNotNull, reason: '$z/$x/$y');
          expect(listEquals(b, picOf(z, x, y)), isTrue, reason: '$z/$x/$y: the picture the server gave');
          expect(reconDraws(b!), isTrue);
        }
      }
    } finally {
      c.close();
    }
  }

  test('a map, from the server onto the card, as the Recon reads it', () async {
    final m = maker(), j = job();
    var told = 0;
    m.addListener(() => told++);
    await m.start(j, reader.card);
    expect((m.stage, m.problem), (MakerStage.done, ''));
    expect(onCard(), ['field.pak'], reason: 'and nothing half done beside it');
    expect(m.onCard.single.name, 'field.pak');
    readsBack(j.plan);
    // asked for what the count said, once each, four at a time
    expect(server.asked.length, j.plan.tiles);
    expect(server.asked.toSet().length, j.plan.tiles);
    expect(server.most, lessThanOrEqualTo(MapMaker.atOnce));
    expect(m.settled, m.total);
    expect(m.progress, 1);
    expect(told, greaterThan(2));
    expect(keeps, [true, false], reason: 'the computer held awake meanwhile, then let go');
    // the size it says is the file's, but for the index
    expect(File('${tmp.path}/card/maps/field.pak').lengthSync(), 64 + 16 * j.plan.tiles + m.bytes);
  });

  test('the size it says before comes out near the truth, for tiles the size the server\'s are', () async {
    // each tile as many bytes as that zoom's are on average (a comment in the JPEG fills it up)
    final fat = <int, Uint8List>{};
    Uint8List grown(int z) => fat[z] ??= () {
      final p = _pics.first, n = (tileKb(z) * 1000).round() - p.length;
      expect(n, inInclusiveRange(4, 65000));
      return Uint8List.fromList([...p.take(2), 0xFF, 0xFE, (n - 2) >> 8, (n - 2) & 0xff, ...List.filled(n - 4, 0x20), ...p.skip(2)]);
    }();
    server.first = (z, x, y) => http.Response.bytes(grown(z), 200);
    final m = maker(), j = job(zoom: 14);
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    expect(m.onCard.single.size / j.plan.bytes, closeTo(1, 0.01));
  });

  test('stopped, the app closed, carried on: no tile asked for twice, the same file in the end', () async {
    final whole = maker(), j = job(zoom: 14);
    await whole.start(j, reader.card);
    final want = File('${tmp.path}/card/maps/field.pak').readAsBytesSync();
    await whole.clear();
    expect([for (final e in Directory('${tmp.path}/home').listSync()) e.path.split('/').last], ['last.json'], reason: 'let go: none of its tiles left on this machine, only what it was');
    Directory('${tmp.path}/card/maps').deleteSync(recursive: true);

    server.asked.clear();
    server.slow = const Duration(milliseconds: 1);
    var m = maker();
    var run = m.start(job(zoom: 14), reader.card);
    final times = <int>[];
    for (final at in [100, 170]) {
      while (m.settled < at) {
        await Future<void>.delayed(const Duration(milliseconds: 1));
      }
      await m.stop();
      await run;
      expect((m.stage, m.problem), (MakerStage.stopped, ''));
      expect(onCard(), isEmpty);
      final had = m.settled;
      times.add(had);
      // the app opened again
      m = maker();
      expect(m.stage, MakerStage.none);
      await m.load();
      expect(m.stage, MakerStage.stopped);
      expect(m.settled, had);
      expect((m.job!.name, m.job!.zoom, m.job!.area.north), ('Field', 14, field.north));
      expect(m.progress, closeTo(had / m.total, 1e-9));
      run = m.carryOn(reader.card);
    }
    await run;
    expect(m.stage, MakerStage.done);
    expect(times[1], greaterThan(times[0]));
    expect(File('${tmp.path}/card/maps/field.pak').readAsBytesSync(), want);
    // at most the few that were on their way at each stop were asked for again
    expect(server.asked.length, lessThanOrEqualTo(j.plan.tiles + 2 * 64));
  });

  test('stopped on its way to a folder, the app closed: it is still the place it goes to; then a card instead', () async {
    final folder = CardInfo('${tmp.path}/card', 'card', format: CardFormat.other, formatName: 'APFS', folder: true);
    server.slow = const Duration(milliseconds: 1);
    var m = maker();
    Future<void> partWay(CardInfo to, Future<void> run, int at) async {
      while (m.settled < at) {
        await Future<void>.delayed(const Duration(milliseconds: 1));
      }
      await m.stop();
      await run;
      expect((m.stage, m.card!.id, m.card!.folder), (MakerStage.stopped, to.id, to.folder));
      m = maker(); // the app opened again
      expect(m.card, isNull);
      await m.load();
      expect(m.stage, MakerStage.stopped);
    }

    await partWay(folder, m.start(job(zoom: 14), folder), 60);
    expect((m.card!.id, m.card!.name, m.card!.folder), (folder.id, 'card', true));
    await partWay(reader.card, m.carryOn(reader.card), 120);
    expect(m.card, isNull, reason: 'a card shows by itself');
    await m.carryOn(folder);
    expect(m.stage, MakerStage.done);
    expect(onCard(), ['field.pak']);
  });

  test('a map that is done, on its way to another card: the app closed, it is not let go', () async {
    var m = maker();
    await m.start(job(), reader.card);
    expect(m.stage, MakerStage.done);
    Directory('${tmp.path}/card/maps').deleteSync(recursive: true); // another card in
    reader.out = true; // and pulled as it is written
    await m.writeTo(reader.card);
    expect(m.stage, MakerStage.stopped);
    server.asked.clear();
    reader.out = false;
    m = maker();
    await m.load();
    expect((m.stage, m.allHere), (MakerStage.stopped, true));
    await m.carryOn(reader.card);
    expect(m.stage, MakerStage.done);
    expect(onCard(), ['field.pak']);
    expect(server.asked, isEmpty, reason: 'its tiles were still here');
  });

  test('a power cut: what was not whole on the disk is got again, the rest kept', () async {
    final m = maker(), j = job();
    await m.start(j, reader.card);
    final want = File('${tmp.path}/card/maps/field.pak').readAsBytesSync();
    final dat = File('${tmp.path}/home/field/tiles.dat'), idx = File('${tmp.path}/home/field/tiles.idx');
    final all = idx.lengthSync() ~/ 16, data = dat.readAsBytesSync(), recs = idx.readAsBytesSync();
    final kept = File('${tmp.path}/home/field/map.json');
    void notDone() => kept.writeAsStringSync(jsonEncode({...jsonDecode(kept.readAsStringSync()) as Map<String, dynamic>, 'done': false}));
    Future<MapMaker> again(void Function() harm) async {
      Directory('${tmp.path}/card/maps').deleteSync(recursive: true);
      dat.writeAsBytesSync(data);
      idx.writeAsBytesSync(recs);
      notDone();
      harm();
      final m = maker();
      await m.load();
      expect(m.settled, lessThan(all));
      expect(m.settled, greaterThan(all - 70));
      server.asked.clear();
      final left = all - m.settled;
      await m.carryOn(reader.card);
      expect(m.stage, MakerStage.done);
      expect(server.asked.length, left);
      expect(File('${tmp.path}/card/maps/field.pak').readAsBytesSync(), want);
      return m;
    }

    // the pictures cut short; a record cut in half; the last pictures not written though their room was
    await again(() => dat.writeAsBytesSync(Uint8List.sublistView(data, 0, data.length - 20000)));
    await again(() => idx.writeAsBytesSync(Uint8List.sublistView(recs, 0, recs.length - 24)));
    await again(() => dat.writeAsBytesSync(Uint8List.fromList(data)..fillRange(data.length - 30000, data.length, 0)));
    // and both files empty: from the start
    dat.writeAsBytesSync(const []);
    idx.writeAsBytesSync(const []);
    notDone();
    final fresh = maker();
    await fresh.load();
    expect((fresh.stage, fresh.settled), (MakerStage.stopped, 0));
  });

  test('a card that fills up: nothing half done left on it, and the map goes on another with no tile asked for again', () async {
    reader.room = 600000;
    reader.says = 1 << 40; // (it said it had room)
    final m = maker(), j = job(zoom: 14);
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.stopped);
    expect(m.problem, startsWith('The card is full.'));
    expect(m.problem, contains('ready to write'));
    expect(onCard(), isEmpty);
    expect(m.allHere, isTrue);
    final n = server.asked.length;
    Directory('${tmp.path}/other').createSync();
    reader.room = reader.says = null;
    await m.carryOn(CardInfo('${tmp.path}/other', 'OTHER'));
    expect((m.stage, m.problem), (MakerStage.done, ''));
    expect(server.asked.length, n);
    expect(onCard('other'), ['field.pak']);
    readsBack(j.plan, card: 'other');
  });

  test('a card with too little room is told before anything is written to it', () async {
    final m = maker(), j = job(zoom: 14);
    reader.says = 400000;
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.stopped);
    expect(m.problem, matches(RegExp(r'^The map is \d+ MB and the card has 400 kB free\.')));
    expect((m.fault?.$1.id, m.fault?.$2), (reader.card.id, CardFail.full));
    expect(m.needs, greaterThan(400000));
    expect(onCard(), isEmpty);
    // and before it starts at all, going by the guess
    expect(MapMaker.whyNot(j.plan, reader.card), startsWith('The map needs about ${sizeText(j.plan.bytes)} and the card has 400 kB free'));
    expect(MapMaker.whyNot(j.plan, CardInfo(reader.root, 'CARD', free: j.plan.bytes)), isNull);
  });

  test('the card pulled while it is written, and put back', () async {
    final m = maker(), j = job(zoom: 14);
    var pieces = 0;
    reader.onCopy = () {
      if (++pieces == 3) reader.out = true;
    };
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.stopped);
    expect(m.problem, startsWith('The card is not there. Put it back in. The map is on '));
    expect(m.fault, (reader.card, CardFail.gone));
    expect(onCard(), ['ouispy.tmp'], reason: 'pulled half way: no .pak a Recon would read');
    final n = server.asked.length;
    reader.out = false;
    await m.carryOn(reader.card);
    expect((m.stage, m.problem, m.fault), (MakerStage.done, '', null));
    expect(onCard(), ['field.pak']);
    expect(server.asked.length, n);
    readsBack(j.plan);
  });

  test('a card that cannot be written says so at once, not after the tiles', () async {
    reader.locked = true;
    final m = maker();
    await m.start(job(), reader.card);
    expect(m.stage, MakerStage.none, reason: 'back to picking');
    expect(m.problem, startsWith('The card is locked.'));
    expect(server.asked, isEmpty);
    reader.locked = false;
    reader.out = true;
    await m.start(job(), reader.card);
    expect(m.problem, startsWith('The card is not there.'));
    expect(server.asked, isEmpty);
  });

  test('a Recon reads 32 map files: a card that has them is told so', () async {
    Directory('${tmp.path}/card/maps').createSync();
    for (var i = 0; i < 32; i++) {
      File('${tmp.path}/card/maps/m$i.pak').writeAsBytesSync([i]);
    }
    File('${tmp.path}/card/maps/._m1.pak').writeAsBytesSync([0]); // (a Mac's own: no map)
    final m = maker();
    await m.start(job(), reader.card);
    expect(m.problem, startsWith('This card has 32 map files'));
    expect(server.asked, isEmpty);
  });

  test('a big map is more than one file, each whole; stopped between them, the first is not written again', () async {
    final m = maker(packBytes: 700000), j = job(zoom: 14);
    var copies = 0;
    reader.onCopy = () {
      if (++copies == 2) unawaited(m.stop()); // as the second one begins
    };
    await m.start(j, reader.card);
    expect((m.stage, m.problem), (MakerStage.stopped, ''));
    expect(onCard(), ['field-part1.pak']);
    final at = File('${tmp.path}/card/maps/field-part1.pak').lastModifiedSync();
    reader.onCopy = null;
    final again = maker(packBytes: 700000);
    await again.load();
    expect(again.allHere, isTrue);
    await again.carryOn(reader.card);
    expect(again.stage, MakerStage.done);
    expect(onCard().length, greaterThan(2));
    expect(onCard(), [for (final e in again.onCard) e.name]);
    for (final e in again.onCard) {
      expect(e.size, lessThanOrEqualTo(700000));
    }
    expect(File('${tmp.path}/card/maps/field-part1.pak').lastModifiedSync(), at);
    readsBack(j.plan);
  });

  test('another map of that name on the card stays as it is', () async {
    final m = maker(), j = job();
    await m.start(j, reader.card);
    final first = File('${tmp.path}/card/maps/field.pak').readAsBytesSync();
    const other = MapArea(40.5, -100.2, 40.6, -100.0);
    await m.start(job(area: other), reader.card);
    expect(m.stage, MakerStage.done);
    expect(onCard(), ['field-2.pak', 'field.pak']);
    expect(File('${tmp.path}/card/maps/field.pak').readAsBytesSync(), first);
    readsBack(j.plan);
    readsBack(TilePlan(other, 13));
    // the same map once more: there already, nothing written
    var writes = 0;
    reader.onCopy = () => writes++;
    await m.writeTo(reader.card);
    expect(m.stage, MakerStage.done);
    expect(writes, 0);
    expect(onCard(), ['field-2.pak', 'field.pak']);
  });

  test('this map on the card, but spoilt: written again in its place', () async {
    final m = maker(), j = job();
    await m.start(j, reader.card);
    final f = File('${tmp.path}/card/maps/field.pak'), good = f.readAsBytesSync(), n = good.length;
    var writes = 0;
    reader.onCopy = () => writes++;
    for (final (what, from, to) in [('its list', 64 + 16 * 5, 64 + 16 * 6), ('the end of the pictures', n - n ~/ 3, n), ('their first bytes', 64 + 16 * j.plan.tiles, 64 + 16 * j.plan.tiles + 2)]) {
      f.writeAsBytesSync([...good]..fillRange(from, to, 0));
      writes = 0;
      await m.writeTo(reader.card);
      expect((m.stage, m.problem), (MakerStage.done, ''), reason: what);
      expect(writes, greaterThan(0), reason: what);
      expect(onCard(), ['field.pak'], reason: what);
      expect(listEquals(f.readAsBytesSync(), good), isTrue, reason: what);
    }
    readsBack(j.plan);
  });

  test('the sea: nothing asked for under two empty zooms, what is there still found', () async {
    // the east half has nothing from zoom 9 in; a hole in one zoom only, with pictures under it
    const mid = -100.05;
    bool sea(int z, int x) => z >= 9 && x * 360 / (1 << z) - 180 >= mid;
    final (hx, hy) = tileAt(40.0, -100.15, 11);
    server.none = (z, x, y) => sea(z, x) || (z == 11 && x == hx && y == hy);
    final m = maker(), j = job(zoom: 14);
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    readsBack(j.plan);
    expect(j.plan.placeOf(12, hx * 2, hy * 2), greaterThan(0));
    expect(server.asked.length, lessThan(j.plan.tiles * 0.75));
    expect(m.settled, m.total, reason: 'what was not asked for counts as settled');
    expect(m.job!.missed, 0);
  });

  test('the server away a while: it waits, says so, and goes on by itself', () async {
    var away = false, n = 0;
    server.first = (z, x, y) {
      if (++n == 60) away = true;
      if (away) throw const SocketException('no internet');
      return null;
    };
    final m = maker(), j = job();
    final run = m.start(j, reader.card);
    while (!m.waiting) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    expect(m.stage, MakerStage.getting);
    final had = m.settled;
    await Future<void>.delayed(const Duration(milliseconds: 80));
    expect(m.settled, had);
    away = false;
    await run;
    expect((m.stage, m.problem, m.waiting), (MakerStage.done, '', false));
    expect(m.job!.missed, 0, reason: 'a server that is away loses no tile');
    readsBack(j.plan);
  });

  test('stopped while it waits for the server: at once', () async {
    server.first = (z, x, y) => throw const SocketException('no internet');
    final m = maker();
    final run = m.start(job(), reader.card);
    while (!m.waiting) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    final t = Stopwatch()..start();
    await m.stop();
    await run;
    expect(t.elapsedMilliseconds, lessThan(1000));
    expect((m.stage, m.settled), (MakerStage.stopped, 0));
  });

  test('a server that asks to be left alone is, and no tile is lost by it', () async {
    final busy = <DateTime>[];
    server.first = (z, x, y) {
      if (server.asked.length % 25 != 0) return null;
      busy.add(DateTime.now());
      return http.Response('slow down', 429, headers: {'retry-after': '5'});
    };
    final m = maker(second: 10), j = job();
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    expect(busy.length, greaterThan(3));
    for (final b in busy) {
      // (what was on its way already aside: the first few thousandths)
      final early = server.when.where((w) => w.difference(b).inMilliseconds > 5 && w.difference(b).inMilliseconds < 49);
      expect(early, isEmpty, reason: 'nothing asked for in the five seconds it wanted (ten thousandths each here)');
    }
    expect(m.job!.missed, 0);
    readsBack(j.plan);
  });

  test('one tile it will not give is let go, and counted; an error page is no tile', () async {
    final bad = {tileAt(40.0, -100.0, 12), tileAt(40.05, -100.1, 12)};
    server.first = (z, x, y) => z == 12 && bad.contains((x, y)) ? (x.isEven ? http.Response('oops', 500) : http.Response(jsonEncode({'error': {'code': 500}}), 200)) : null;
    final m = maker(), j = job();
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    expect(m.job!.missed, bad.length);
    readsBack(j.plan, missing: {for (final (x, y) in bad) (12, x, y)});
    for (final (x, y) in bad) {
      expect(server.asked.where((a) => a == (12, x, y)).length, MapMaker.tries + 1);
    }
    // the very last tile, with nothing else to say the server is there: it is asked for one it has
    server.asked.clear();
    final last = j.plan.tile(j.plan.length - 1);
    server.first = (z, x, y) => (z, x, y) == last ? http.Response('oops', 500) : null;
    final m2 = maker();
    await m2.start(job(), reader.card);
    expect((m2.stage, m2.job!.missed), (MakerStage.done, 1));
  });

  test('a server that turns the app away stops it, with the reason', () async {
    server.first = (z, x, y) => http.Response('forbidden', 403);
    final m = maker();
    await m.start(job(), reader.card);
    expect(m.stage, MakerStage.stopped);
    expect(m.problem, startsWith('The map server turned the app away.'));
    expect(onCard(), isEmpty);
  });

  test('PNG tiles, see-through ones and flat ones off the server: what lands on the card the Recon draws', () async {
    final png = {
      for (final clear in [256, 100, 0])
        clear: img.encodePng(() {
          final im = img.Image(width: 256, height: 256, numChannels: 4);
          for (final p in im) {
            p.setRgba(200, (p.y * 3) & 0xff, 40, p.x < clear ? 255 : 0);
          }
          return im;
        }()),
    };
    final white = img.encodeJpg(img.fill(img.Image(width: 256, height: 256), color: img.ColorRgb8(255, 255, 255)), quality: 85);
    final (x0, y0) = tileAt(field.north, field.west, 13);
    server.first = (z, x, y) => z != 13
        ? null
        : switch ((x - x0, y - y0)) {
            (0, 0) => http.Response.bytes(png[256]!, 200),
            (0, 1) => http.Response.bytes(png[100]!, 200),
            (0, 2) => http.Response.bytes(png[0]!, 200),
            (1, _) => http.Response.bytes(white, 200),
            _ => null,
          };
    final m = maker(), j = job();
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    final c = ReconCard('${tmp.path}/card');
    expect(reconDraws(c.tile(13, x0, y0)!), isTrue);
    final coast = c.tile(13, x0, y0 + 1)!;
    expect(reconDraws(coast), isTrue);
    // past its edge: the tile over it
    final over = img.decodeJpg(picOf(12, x0 >> 1, (y0 + 1) >> 1))!, got = img.decodeJpg(coast)!;
    final a = got.getPixel(200, 60), b = over.getPixel((x0 & 1) * 128 + 100, ((y0 + 1) & 1) * 128 + 30);
    expect([for (final (p, q) in [(a.r, b.r), (a.g, b.g), (a.b, b.b)]) (p - q).abs()].reduce(math.max), lessThan(14));
    expect(c.tile(13, x0, y0 + 2), isNull);
    expect(c.tile(13, x0 + 1, y0), isNull);
    c.close();
  });

  test('a finished map is let go when its page is closed, or the app; what it was is the next one\'s start', () async {
    final m = maker(), j = job(name: 'Lake');
    await m.start(j, reader.card);
    expect(m.stage, MakerStage.done);
    final again = maker(); // the app closed with it done
    await again.load();
    expect((again.stage, again.job, again.last!.name, again.last!.zoom), (MakerStage.none, null, 'Lake', 13));
    expect(File('${tmp.path}/home/field/tiles.dat').existsSync(), isFalse);
    expect(onCard(), ['lake.pak']);
    await again.start(job(), reader.card);
    again.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 50));
    expect(again.stage, MakerStage.none);
    expect(File('${tmp.path}/home/field/tiles.dat').existsSync(), isFalse);
    // one that is not done stays
    server.first = (z, x, y) => http.Response('forbidden', 403);
    await again.start(job(), reader.card);
    again.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 50));
    expect(again.stage, MakerStage.stopped);
  });

  test('a new map that cannot start leaves the one before as it was', () async {
    final m = maker(), j = job(zoom: 14);
    server.slow = const Duration(milliseconds: 1);
    final run = m.start(j, reader.card);
    while (m.settled < 100) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    await m.stop();
    await run;
    final had = m.settled;
    reader.locked = true;
    await m.start(job(name: 'Other'), reader.card);
    expect((m.stage, m.job!.name, m.settled), (MakerStage.stopped, 'Field', had));
    expect(m.problem, startsWith('The card is locked.'));
    reader.locked = false;
    await m.carryOn(reader.card);
    expect((m.stage, m.problem), (MakerStage.done, ''));
    readsBack(j.plan);
  });

  test('a machine with too little room to put it together says so first', () async {
    final m = maker(room: 1000000);
    await m.start(job(), reader.card);
    expect(m.stage, MakerStage.none);
    expect(m.problem, startsWith('The map is put together on this phone first'));
    expect(server.asked, isEmpty);
  });

  // ------------------------------------------------------- the maps that stay on this machine

  /// Every tile of [plan] as the app's own map finds it in the maps saved here.
  Future<void> shows(SavedMaps maps, TilePlan plan, {int upTo = 1 << 30}) async {
    for (var i = 0; i < plan.length; i++) {
      final (z, x, y) = plan.tile(i);
      final f = await maps.find(z, x, y);
      if (i >= upTo) {
        expect(f, isNull, reason: '$z/$x/$y is not here yet');
        continue;
      }
      expect(f?.$1, 0, reason: '$z/$x/$y');
      expect(listEquals(await f!.$2(), picOf(z, x, y)), isTrue, reason: '$z/$x/$y: the picture the server gave');
    }
  }

  test('for the app alone: it needs no card, stays, and the app finds its pictures in it', () async {
    reader.out = true; // no card anywhere
    final m = maker(), j = job(keep: true);
    await m.start(j, null);
    expect((m.stage, m.problem, m.onCard.length, m.job!.card), (MakerStage.done, '', 0, false));
    await shows(m.maps, j.plan);
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect((m.stage, m.maps.all.single.job.name), (MakerStage.none, 'Field'));
    // closer in than it goes: the nearest picture over the place, and how far out that is; off it, the world's
    final (z, x, y) = j.plan.tile(j.plan.length - 1);
    final deep = (await m.maps.find(z + 3, (x << 3) + 5, (y << 3) + 2, up: 6))!;
    expect((deep.$1, listEquals(await deep.$2(), picOf(z, x, y))), (3, true));
    expect(await m.maps.find(z + 3, (x << 3) + 5, (y << 3) + 2, up: 2), isNull);
    expect((await m.maps.find(6, 60, 25, up: 6))!.$1, 3);
    expect(await m.maps.find(z, x + 5000, y), isNull);
    // the app opened again: there before anything asks for the page
    final again = maker();
    await shows(again.maps, j.plan);
    await again.load();
    expect((again.stage, again.last!.keep, again.last!.card), (MakerStage.none, true, false));
    final it = again.maps.all.single;
    expect((it.whole, it.done, it.bytes, again.maps.bytes), (true, true, m.maps.all.single.bytes, it.bytes));
  });

  test('for both: the app has it as far as it got, the card gets it at the end; the card out, it waits for it', () async {
    server.slow = const Duration(milliseconds: 1);
    var m = maker();
    final j = job(zoom: 14, keep: true), run = m.start(j, reader.card);
    while (m.settled < 150) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    await m.stop();
    await run;
    await shows(m.maps, j.plan, upTo: m.settled);
    m = maker(); // the app opened again
    expect((m.maps.all.length, m.stage), (0, MakerStage.none));
    await m.load();
    expect((m.stage, m.job!.keep, m.job!.card, m.maps.all.single.whole), (MakerStage.stopped, true, true, false));
    await shows(m.maps, m.job!.plan, upTo: m.settled);
    reader.out = true;
    await m.carryOn(null);
    expect((m.stage, m.allHere), (MakerStage.stopped, true));
    expect(m.problem, 'The map is on this phone, ready to write. Put the card in.');
    await shows(m.maps, j.plan);
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect(m.stage, MakerStage.stopped, reason: 'it is still to go on the card');
    reader.out = false;
    server.asked.clear();
    await m.carryOn(reader.card);
    expect((m.stage, onCard().join(' '), server.asked.length), (MakerStage.done, 'field.pak', 0));
    readsBack(j.plan);
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect((m.stage, m.maps.all.length), (MakerStage.none, 1), reason: 'on the card, and it stays here');
    await shows(m.maps, j.plan);
  });

  test('a saved map goes on a card another day: nothing is asked of the server, and it stays saved', () async {
    var m = maker();
    final j = job(keep: true);
    await m.start(j, null);
    m = maker();
    await m.load();
    server.asked.clear();
    final it = m.maps.all.single;
    await m.open(it);
    expect((m.stage, m.allHere, m.job!.card, m.bytes), (MakerStage.stopped, true, true, it.bytes));
    // only looked at: as it was
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect((m.stage, m.maps.all.single.done), (MakerStage.none, true));
    await m.open(it);
    await m.carryOn(reader.card);
    expect((m.stage, onCard().join(' '), server.asked.length), (MakerStage.done, 'field.pak', 0));
    readsBack(j.plan);
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    m = maker();
    await m.load();
    expect((m.stage, m.maps.all.single.done, m.maps.all.single.job.file), (MakerStage.none, true, 'field'));
    await shows(m.maps, j.plan);
  });

  test('another map begun while one is stopped: the first stays, to be gone on with', () async {
    server.slow = const Duration(milliseconds: 1);
    final m = maker(), one = job(zoom: 14), run = m.start(one, reader.card);
    while (m.settled < 100) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    await m.stop();
    await run;
    final had = m.settled;
    server.slow = Duration.zero;
    await m.start(job(name: 'Field'), reader.card); // (of the same name: a folder of its own)
    expect((m.stage, onCard().join(' ')), (MakerStage.done, 'field.pak'));
    expect([for (final x in m.maps.all) (x.id, x.whole)], [('field-2', true), ('field', false)]);
    m.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect([for (final x in m.maps.all) x.id], ['field'], reason: 'the one that is on its card is let go');
    final again = maker();
    await again.load();
    expect(again.stage, MakerStage.none);
    expect(await again.maps.find(13, one.plan.tile(one.plan.length - 1).$2 >> 1, one.plan.tile(one.plan.length - 1).$3 >> 1), isNull, reason: 'it is for the card only');
    server.asked.clear();
    await again.open(again.maps.all.single);
    expect((again.stage, again.settled), (MakerStage.stopped, had));
    await again.carryOn(reader.card);
    expect((again.stage, onCard().join(' '), server.asked.length), (MakerStage.done, 'field-2.pak field.pak', one.plan.tiles - had));
    // not while one is at work
    server.slow = const Duration(milliseconds: 1);
    final third = again.start(job(name: 'Third', keep: true), null);
    while (again.job?.name != 'Third' || again.settled < 10) {
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    await again.open(again.maps.all.last);
    expect(again.job!.name, 'Third');
    await third;
    expect(again.stage, MakerStage.done);
  });

  test('where a stopped map goes can be changed: for the app after all, or for the card alone', () async {
    final m = maker();
    reader.says = 1000; // no room on the card
    await m.start(job(), reader.card);
    expect((m.stage, m.allHere, m.fault?.$2), (MakerStage.stopped, true, CardFail.full));
    expect(await m.maps.find(13, 0, 0, up: 13), isNull, reason: 'for the card only, so far');
    await m.want(keep: true);
    expect(m.stage, MakerStage.stopped, reason: 'the card is still to come');
    await shows(m.maps, m.job!.plan);
    await m.want(card: false);
    expect((m.stage, m.problem, m.fault), (MakerStage.done, '', null), reason: 'it is here, and that is all it is for');
    var again = maker();
    await again.load();
    expect((again.stage, again.maps.all.single.job.card), (MakerStage.none, false));
    // opened to put it on a card, and not to stay: it goes once it is there, not before
    await again.open(again.maps.all.single);
    await again.want(keep: false);
    again.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect((again.stage, again.maps.all.length), (MakerStage.stopped, 1));
    reader.says = null;
    await again.carryOn(reader.card);
    again.pageClosed();
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect((again.stage, again.maps.all.length, onCard().join(' ')), (MakerStage.none, 0, 'field.pak'));
    again = maker();
    await again.maps.load();
    expect(again.maps.all, isEmpty);
  });

  test('a map removed is gone from this machine, also one that was cut off as it went', () async {
    final m = maker();
    await m.start(job(name: 'One', keep: true), null);
    await m.start(job(name: 'Two', keep: true), reader.card);
    expect([for (final x in m.maps.all) x.job.name], ['Two', 'One']);
    var told = 0;
    m.maps.addListener(() => told++);
    final two = m.maps.all.first, read = (await m.maps.find(0, 0, 0))!.$2;
    await m.remove(two); // the one on the page
    expect((m.stage, m.job, told > 0), (MakerStage.none, null, true));
    expect([for (final x in m.maps.all) x.job.name], ['One']);
    expect(onCard(), ['two.pak'], reason: 'what is on a card stays there');
    expect(await read().then((b) => b?.length, onError: (_) => null), anyOf(isNull, picOf(0, 0, 0).length));
    final home = Directory('${tmp.path}/home');
    Set<String> there() => {for (final e in home.listSync()) e.path.split('/').last};
    expect(there(), {'one', 'last.json'});
    // cut off: what it was is gone first, so what is left of it is no map, and goes at the next start
    Directory('${home.path}/half').createSync();
    File('${home.path}/half/tiles.dat').writeAsBytesSync(List.filled(5000, 7));
    // and one a newer app made, which this one cannot read, is left alone
    Directory('${home.path}/newer').createSync();
    File('${home.path}/newer/map.json').writeAsStringSync('{"v":2}');
    final again = maker();
    await again.maps.load();
    expect([for (final x in again.maps.all) x.job.name], ['One']);
    expect(there(), {'one', 'last.json', 'newer'});
  });

  test('why it cannot start, in plain words', () {
    final plan = TilePlan(field, 13);
    const ok = CardInfo('/c', 'CARD', free: 1 << 40);
    expect(MapMaker.whyNot(plan, ok), isNull);
    expect(MapMaker.whyNot(plan, null), startsWith('Put the card in'));
    expect(MapMaker.whyNot(plan, null, keep: true), isNull, reason: 'the app\'s own map needs no card');
    expect(MapMaker.whyNot(TilePlan(const MapArea(50, 0, 51, 1), 13), null, keep: true), startsWith('No pictures to keep of this area.'));
    expect(MapMaker.whyNot(TilePlan(const MapArea(50, 0, 51, 1), 13), ok), startsWith('No pictures to keep of this area. They cover the lower 48 states'));
    expect(MapMaker.whyNot(TilePlan(const MapArea(30, -110, 45, -90), 13), ok), startsWith('Too much for one map'));
    expect(MapMaker.whyNot(plan, const CardInfo('/c', 'CARD', format: CardFormat.exfat, formatName: 'exFAT')), allOf(startsWith('This card is exFAT, and a Recon reads FAT32 only.'), contains('wipes the card')));
    expect(MapMaker.whyNot(plan, const CardInfo('/c', 'CARD', gpt: true)), allOf(startsWith('This card is FAT32, but erased with a GUID map'), contains('wipes the card')));
    expect(MapMaker.whyNot(plan, const CardInfo('/c', 'CARD', readOnly: true, locked: true)), startsWith('This card is locked.'));
    expect(MapMaker.whyNot(plan, const CardInfo('/c', 'CARD', closed: true)), contains('has not opened it'));
    expect(MapMaker.whyNot(plan, const CardInfo('/c', 'things', format: CardFormat.other, folder: true)), isNull, reason: 'a folder on this machine is fine whatever it is on');
  });
}
