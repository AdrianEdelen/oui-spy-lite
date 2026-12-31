import 'dart:async';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/tiles.dart';

void main() {
  test('only a 404/204 or the placeholder marks a tile missing; failures are retried', () {
    final small = Uint8List.fromList(List.filled(100, 7)); // an ocean PNG is about this size
    expect(TileCache.tileResponse(200, small, 0).$1, isNotNull);
    expect(TileCache.tileResponse(404, Uint8List(0), 0), (null, true));
    expect(TileCache.tileResponse(204, Uint8List(0), 0), (null, true));
    expect(TileCache.tileResponse(503, Uint8List(0), 0), (null, false));
    expect(TileCache.tileResponse(429, Uint8List(0), 0), (null, false));
    // a 2521-byte tile that isn't the placeholder is kept
    expect(isEsriPlaceholder(Uint8List(2521)), false);
    for (final l in mapLayers) {
      expect(l.placeholderUnder, 0, reason: l.id);
    }
  });

  test('the Esri placeholder is recognised by content', () {
    final f = File('test/esri_placeholder.jpg');
    if (!f.existsSync()) return;
    final b = f.readAsBytesSync();
    expect(isEsriPlaceholder(b), true);
    expect(TileCache.tileResponse(200, b, 0), (null, true));
  }, skip: !File('test/esri_placeholder.jpg').existsSync());

  test('saving an area: the cap holds across zooms, and a view past the layer max saves its deepest tiles', () {
    const b = LatLngBoundsLike(40.8, 40.6, -73.8, -74.1);
    final jobs = TileCache.prefetchJobs('esri-sat', b, 12, 19, cap: 500);
    expect(jobs.length, 500);
    // esri-dark tops out at 16: asking 18..21 still saves z16
    final deep = TileCache.prefetchJobs('esri-dark', const LatLngBoundsLike(40.701, 40.700, -74.000, -74.001), 18, 21);
    expect(deep, isNotEmpty);
    expect(deep.every((j) => j.$1 == 16), true);
  });

  test('so many tiles at a time from a server, the others in their turn', () async {
    final turns = Turns(6);
    var going = 0, most = 0;
    final done = <int>[];
    await Future.wait([
      for (var i = 0; i < 80; i++)
        turns.take(const Duration(seconds: 15), () async {
          going++;
          most = math.max(most, going);
          await Future<void>.delayed(const Duration(milliseconds: 2));
          going--;
          done.add(i);
          if (i % 9 == 4) throw const SocketException('no link');
        }).then((_) {}, onError: (Object e) => expect(e, isA<SocketException>())),
    ]);
    expect(most, 6);
    expect(done, [for (var i = 0; i < 80; i++) i], reason: 'each in its turn, one that fails too');
  });

  test('a tile that waited too long is not asked for, and its place is not lost', () async {
    final turns = Turns(2);
    final asked = <int>[];
    // two that never answer, as with a dead link, and four behind them
    final late = await Future.wait([
      for (var i = 0; i < 6; i++)
        turns
            .take(Duration(milliseconds: i < 2 ? 60 : 30), () {
              asked.add(i);
              return Completer<void>().future;
            })
            .then((_) => false, onError: (Object e) => e is TimeoutException),
    ]);
    expect(late, everyElement(isTrue));
    expect(asked, [0, 1], reason: 'the four in line gave up there');
    // the link is back: both places work again, and no more than both
    var going = 0, most = 0;
    await Future.wait([
      for (var i = 0; i < 8; i++)
        turns.take(const Duration(seconds: 5), () async {
          most = math.max(most, ++going);
          await Future<void>.delayed(const Duration(milliseconds: 2));
          going--;
        }),
    ]);
    expect(most, 2);
  });

  test('a turn that comes in the moment its time is up goes to the one behind it', () async {
    for (var round = 0; round < 40; round++) {
      final turns = Turns(1);
      final got = <int>[];
      const ms = Duration(milliseconds: 4);
      await Future.wait([
        turns.take(const Duration(seconds: 5), () => Future<void>.delayed(ms)),
        // its time ends as the first one does
        turns.take(ms, () async => got.add(1)).then((_) {}, onError: (Object _) {}),
        turns.take(const Duration(seconds: 5), () async => got.add(2)),
      ]);
      expect(got, contains(2));
      await turns.take(const Duration(seconds: 5), () async => got.add(3)).timeout(const Duration(seconds: 1));
      expect(got.last, 3);
    }
  });
}
