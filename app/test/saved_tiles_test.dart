// A saved map on the app's own map (lib/data/tiles.dart): its pictures where the satellite layer's own do
// not come, with no internet, or none to speak of, or with fetching switched off; the layer's own wherever
// it does. Pictures of one colour each: the server's red, the saved map's green, blue at its closest zoom.
// Made-up places only. And a car's map (TilesAgain): one shown by a wider picture is put right in its place.
import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/map_area.dart';
import 'package:ouispy_mesh/data/saved_maps.dart';
import 'package:ouispy_mesh/data/tiles.dart';
import 'package:ouispy_mesh/data/tiles_again.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
}

Uint8List _flat(int r, int g, int b) => img.encodeJpg(img.fill(img.Image(width: 256, height: 256), color: img.ColorRgb8(r, g, b)), quality: 90);
final _red = _flat(230, 20, 20), _green = _flat(20, 200, 20), _blue = _flat(20, 20, 220);

const field = MapArea(39.9, -100.2, 40.1, -99.9);

/// One tile on the app's map: the colour of each picture it gets, by name; '' for none.
class _Tile {
  _Tile(this._s);
  final ImageStream _s;
  final _got = <String>[], _wait = <Completer<String>>[];
  Future<String> get next async {
    if (_got.isEmpty) await (_wait..add(Completer())).last.future;
    return _got.removeAt(0);
  }

  bool get quiet => _got.isEmpty;

  Future<void> add(ImageInfo? i) async {
    if (i == null) {
      _got.add('');
    } else {
      final b = (await i.image.toByteData())!.buffer.asUint8List(), at = (128 * 256 + 128) * 4;
      _got.add(['red', 'green', 'blue'][[b[at], b[at + 1], b[at + 2]].indexed.reduce((p, q) => q.$2 > p.$2 ? q : p).$1]);
    }
    if (_wait.isNotEmpty) _wait.removeAt(0).complete('');
  }

  void off(ImageStreamListener l) => _s.removeListener(l);
}

(_Tile, ImageStreamListener) _on(int z, int x, int y, {String layer = 'esri-sat', bool online = true, TilesAgain? again}) {
  final im = DashboardTileProvider(base: '', authHeaders: const {}, layer: layer, online: online, again: again).getImage(TileCoordinates(x, y, z), TileLayer());
  final s = im.resolve(ImageConfiguration.empty), t = _Tile(s);
  final l = ImageStreamListener((i, _) => t.add(i), onError: (_, _) => t.add(null));
  s.addListener(l);
  return (t, l);
}

void main() {
  late Directory tmp;
  final plan = TilePlan(field, 13);
  final (_, x13, y13) = plan.tile(plan.length - 1);

  // what is asked of the server, and what it does
  final asked = <String>[];
  late Future<http.Response> Function() server;
  Future<http.Response> red() async => http.Response.bytes(_red, 200);
  Future<http.Response> gone() async => throw const SocketException('no internet');

  /// The colour the app's map has for a tile, by name; '' when it has none.
  Future<String> shown(int z, int x, int y, {String layer = 'esri-sat', bool online = true, TilesAgain? again}) async {
    final (s, l) = _on(z, x, y, layer: layer, online: online, again: again);
    final i = await s.next;
    s.off(l); // off the screen again
    return i;
  }

  Future<void> saved({bool keep = true}) async {
    final m = await SavedMaps.I.make(MapJob(name: 'Field', area: field, zoom: 13, keep: keep));
    await m.open();
    await m.store.add([for (var i = 0; i < plan.length; i++) (i, plan.tile(i).$1 == 13 ? _blue : _green)]);
    await m.close();
  }

  void run(String name, Future<void> Function() body) => testWidgets(name, (t) => t.runAsync(body).then((_) {}));

  setUp(() {
    tmp = Directory.systemTemp.createTempSync('savedtiles');
    PathProviderPlatform.instance = _Paths(tmp);
    SavedMaps.I = SavedMaps();
    asked.clear();
    server = red;
    TileCache.I
      ..client = MockClient((r) {
        asked.add(r.url.path);
        return server();
      })
      ..silent = false
      ..forget();
    imageCache.clear();
    imageCache.clearLiveImages();
  });
  tearDown(() => tmp.deleteSync(recursive: true));

  run('no internet: its pictures, the wider one enlarged where it goes no closer, and the world round it', () async {
    server = gone;
    expect(await shown(13, x13, y13), '', reason: 'nothing saved');
    await saved();
    for (final layer in ['esri-sat', 'esri-hybrid', 'usgs-sat']) {
      expect(await shown(13, x13, y13, layer: layer), 'blue', reason: layer);
      expect(await shown(12, x13 >> 1, y13 >> 1, layer: layer), 'green', reason: layer);
      expect(await shown(16, (x13 << 3) + 3, (y13 << 3) + 5, layer: layer), 'blue', reason: '$layer, three zooms closer than it goes');
      expect(await shown(7, 100, 40, layer: layer), 'green', reason: '$layer, the world at zoom 3');
    }
    expect(await shown(13, x13 + 900, y13), '', reason: 'far off it, and too close for the world');
    expect(await shown(13, x13, y13, layer: 'esri-dark'), '', reason: 'no satellite map');
  });

  run('a tile that did not come is asked for again when it is next on the map', () async {
    server = gone;
    expect(await shown(13, x13, y13), '');
    server = red;
    expect(await shown(13, x13, y13), 'red');
  });

  run('one that is for a card only is not the app\'s', () async {
    await saved(keep: false);
    server = gone;
    expect(await shown(13, x13, y13), '');
    SavedMaps.I.all.single.job.keep = true;
    expect(await shown(13, x13, y13), 'blue');
  });

  run('with the internet the layer\'s own wins; on the layer it is from, nothing is asked for', () async {
    await saved();
    expect(await shown(13, x13, y13), 'red');
    expect(asked, hasLength(1));
    imageCache.clear();
    expect(await shown(13, x13, y13), 'red', reason: 'kept as ever');
    expect(asked, hasLength(1));
    expect(await shown(13, x13, y13, layer: 'usgs-sat'), 'blue');
    expect(asked, hasLength(1), reason: 'the same picture is here');
    expect(await shown(14, x13 * 2, y13 * 2, layer: 'usgs-sat'), 'red', reason: 'closer than it goes');
    // the server has none of this one: the saved map's, not a wider one of the server's
    server = () async => http.Response('', 404);
    expect(await shown(12, x13 >> 1, y13 >> 1), 'green');
  });

  run('fetching switched off: at once, and nothing is asked for', () async {
    await saved();
    final w = Stopwatch()..start();
    expect(await shown(13, x13, y13, online: false), 'blue');
    expect(w.elapsedMilliseconds, lessThan(1500));
    expect(asked, isEmpty);
  });

  run('an internet that does not answer is waited for once, a moment; what comes late is there the next time', () async {
    await saved();
    final late = <Completer<http.Response>>[];
    server = () => (late..add(Completer())).last.future;
    final w = Stopwatch()..start();
    expect(await shown(13, x13, y13), 'blue');
    expect(w.elapsedMilliseconds, inInclusiveRange(2400, 4500));
    expect(TileCache.I.silent, isTrue);
    w.reset();
    expect(await shown(13, x13, y13 - 1), 'blue');
    expect(w.elapsedMilliseconds, lessThan(1500), reason: 'nothing heard since: no waiting');
    // it comes after all
    for (final c in late) {
      c.complete(http.Response.bytes(_red, 200));
    }
    await Future<void>.delayed(const Duration(milliseconds: 200));
    expect(TileCache.I.silent, isFalse);
    expect(await shown(13, x13, y13), 'red');
    expect(late, hasLength(2), reason: 'it was kept, not asked for again');
  });

  run('a car\'s map: one shown by a wider picture is put right in its place once the internet is there', () async {
    final again = TilesAgain();
    expect(await shown(12, x13 >> 1, y13 >> 1), 'red'); // driven here the day before, from further out
    server = gone;
    final (a, la) = _on(13, x13, y13, again: again);
    final (b, lb) = _on(13, x13 ^ 1, y13, again: again);
    final (c, lc) = _on(14, x13 * 2, y13 * 2, again: again);
    final (d, ld) = _on(13, x13 + 900, y13, again: again);
    expect([await a.next, await b.next, await c.next, await d.next], ['red', 'red', 'red', ''], reason: 'the wider one, three times');
    c.off(lc); // off the map again
    asked.clear();
    server = () async => http.Response.bytes(_green, 200);
    again.heard();
    expect([await a.next, await b.next], ['green', 'green']);
    expect(asked, hasLength(2), reason: 'not for the one off the map');
    // and that is all there is to do
    await Future<void>.delayed(const Duration(milliseconds: 3500));
    expect(asked, hasLength(2));
    expect((a.quiet, b.quiet), (true, true));
    a.off(la);
    b.off(lb);
    d.off(ld);
    // sharp in the cache of pictures, and the one that went blurred is not kept so
    expect(await shown(13, x13, y13, again: again), 'green');
    expect(asked, hasLength(2));
    expect(await shown(14, x13 * 2, y13 * 2, again: again), 'green');
    expect(asked, hasLength(3));
  });

  run('a car\'s map: where the server has none the wider one is all there is', () async {
    final again = TilesAgain();
    expect(await shown(12, x13 >> 1, y13 >> 1), 'red');
    server = () async => http.Response('', 404);
    asked.clear();
    final (a, la) = _on(13, x13, y13, again: again);
    expect(await a.next, 'red');
    again.heard();
    await Future<void>.delayed(const Duration(milliseconds: 3500));
    expect(asked, hasLength(1));
    a.off(la);
    // found out only when it was asked for again
    server = gone;
    final (b, lb) = _on(13, x13 ^ 1, y13, again: again);
    expect(await b.next, 'red');
    server = () async => http.Response('', 404);
    await Future<void>.delayed(const Duration(milliseconds: 3500));
    expect(asked, hasLength(3));
    await Future<void>.delayed(const Duration(milliseconds: 5500));
    expect(asked, hasLength(3), reason: 'and no more after that');
    b.off(lb);
  });

  run('a picture cut short as it was written is had anew, and shown as it is till then', () async {
    expect(await shown(13, x13, y13), 'red');
    final f = await TileCache.I.file('esri-sat', 13, x13, y13);
    for (final torn in [_red.sublist(0, _red.length ~/ 2), Uint8List(0), Uint8List(_red.length)]) {
      f.writeAsBytesSync(torn);
      imageCache.clear();
      server = gone;
      final b = await TileCache.I.get('', const {}, 'esri-sat', 13, x13, y13, online: true);
      expect(b?.length, torn.isEmpty ? null : torn.length);
      server = () async => http.Response.bytes(_green, 200);
      imageCache.clear();
      expect(await shown(13, x13, y13), 'green');
      expect(f.readAsBytesSync(), _green, reason: 'kept whole');
    }
    expect([for (final e in f.parent.listSync()) e.path].where((p) => p.endsWith('.tmp')), isEmpty);
  });

  run('a car\'s radio with little room left keeps no pictures, but for an area asked for', () async {
    addTearDown(() {
      MacDb.car = false;
      MacDb.spare
        ..ask = null
        ..tight = false;
    });
    MacDb.car = true;
    var free = 400 << 20, times = 0;
    MacDb.spare.ask = () async {
      times++;
      return free;
    };
    Future<bool> keeps(int x, {bool keep = false}) async {
      expect(await TileCache.I.get('', const {}, 'esri-sat', 13, x, y13, online: true, keep: keep), isNotNull, reason: 'shown all the same');
      return (await TileCache.I.file('esri-sat', 13, x, y13)).exists();
    }

    expect(await keeps(x13), isFalse);
    expect(await keeps(x13, keep: true), isTrue);
    free = 600 << 20;
    for (var i = 1; i < 200; i++) {
      await MacDb.spare.roomy();
    }
    expect((await keeps(x13 + 1), times), (true, 2), reason: 'asked again after a while');
    MacDb.spare.tight = true; // (it was full a moment ago)
    expect(await keeps(x13 + 2), isFalse);
    // one that cannot be written leaves nothing behind
    MacDb.spare.tight = false;
    final f = await TileCache.I.file('esri-sat', 13, x13 + 3, y13);
    Directory(f.path).createSync(recursive: true);
    expect(await TileCache.I.get('', const {}, 'esri-sat', 13, x13 + 3, y13, online: true), isNotNull);
    await Future<void>.delayed(const Duration(milliseconds: 50));
    expect(File('${f.path}.tmp').existsSync(), isFalse);
  });

  test('whole pictures of each kind, and what is none', () {
    final im = img.Image(width: 64, height: 64);
    for (final b in [img.encodeJpg(im), img.encodePng(im)]) {
      expect(TileCache.wholePicture(b), isTrue);
      expect(TileCache.wholePicture(Uint8List.fromList([...b, 0, 0, 10])), isTrue, reason: 'a little behind its end');
      expect(TileCache.wholePicture(b.sublist(0, b.length - 70)), isFalse);
      expect(TileCache.wholePicture(Uint8List.fromList([...b.sublist(0, b.length ~/ 2), ...Uint8List(b.length - b.length ~/ 2)])), isFalse, reason: 'the rest never written');
    }
    // a WebP says its own length behind RIFF
    Uint8List webp(int say, int n) => Uint8List.fromList([0x52, 0x49, 0x46, 0x46, say & 255, say >> 8, 0, 0, ...'WEBP'.codeUnits, ...List.filled(n - 12, 7)]);
    expect(TileCache.wholePicture(webp(492, 500)), isTrue);
    expect(TileCache.wholePicture(webp(492, 499)), isFalse);
    expect(TileCache.wholePicture(Uint8List(4000)), isFalse);
    expect(TileCache.wholePicture(Uint8List(0)), isFalse);
  });

  run('who the pictures are from: the saved ones\' too, once there are some', () async {
    String credit(String id) => creditLine(layerById(id));
    final usgs = layerById('usgs-sat').credit;
    expect(credit('esri-sat'), isNot(contains(usgs)));
    await saved();
    expect(credit('esri-sat'), allOf(startsWith('Esri, '), endsWith(usgs)));
    expect(credit('esri-hybrid'), endsWith(usgs));
    expect(credit('usgs-sat'), usgs);
    expect(credit('esri-dark'), isNot(contains(usgs)));
  });
}
