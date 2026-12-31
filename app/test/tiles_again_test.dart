// A car's map: the pictures that could not be had when it opened (the radio not on the internet yet) are asked for again
// while they are on it (data/tiles_again.dart).
import 'dart:async';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/tiles_again.dart';

bool there = false; // the internet
late ui.Image picture;

class Pic extends ImageProvider<Pic> {
  Pic(this.n, this.asked);
  final int n;
  final List<int> asked;
  @override
  Future<Pic> obtainKey(ImageConfiguration configuration) async => this;
  @override
  ImageStreamCompleter loadImage(Pic key, ImageDecoderCallback decode) {
    asked.add(n);
    return OneFrameImageStreamCompleter(() async {
      if (!there) {
        scheduleMicrotask(() => PaintingBinding.instance.imageCache.evict(this));
        throw StateError('no tile');
      }
      return ImageInfo(image: picture.clone());
    }());
  }
}

void main() {
  testWidgets('one alone finds out, the rest come with it, and none is asked for that is off the map', (t) async {
    final rec = ui.PictureRecorder();
    Canvas(rec).drawColor(Colors.red, BlendMode.src);
    picture = (await t.runAsync(() => rec.endRecording().toImage(4, 4)))!;
    there = false;
    var silent = true;
    final again = TilesAgain(silent: () => silent), asked = <int>[];
    final tiles = [
      for (var i = 0; i < 5; i++)
        TileImage(
          vsync: t,
          coordinates: TileCoordinates(i, 0, 5),
          imageProvider: Pic(i, asked),
          onLoadComplete: (_) {},
          onLoadError: (x, _, _) => again.failed(x),
          tileDisplay: const TileDisplay.instantaneous(),
          errorImage: null,
          cancelLoading: Completer(),
        )..load(),
    ];
    await t.pump();
    await t.pump();
    expect(asked, [0, 1, 2, 3, 4]);
    expect(tiles.every((x) => x.loadError), isTrue);
    asked.clear();

    // nothing from the internet: one at a time, each in its turn
    for (var i = 0; i < 12; i++) {
      await t.pump(const Duration(seconds: 2));
    }
    expect(asked.length, inInclusiveRange(2, 5));
    expect(asked.toSet().length, asked.length, reason: 'not the same one again and again');
    asked.clear();

    tiles[1].dispose(); // off the map
    there = true;
    silent = false;
    again.heard(); // something came
    await t.pump();
    await t.pump();
    expect(asked..sort(), [0, 2, 3, 4]);
    expect([for (final i in const [0, 2, 3, 4]) tiles[i].loadError], everyElement(isFalse));
    expect(tiles[0].imageInfo, isNotNull);
    asked.clear();
    await t.pump(const Duration(minutes: 2));
    expect(asked, isEmpty, reason: 'nothing left to ask for');
    for (final i in const [0, 2, 3, 4]) {
      tiles[i].dispose();
    }
  });

  testWidgets('a server in trouble: less and less often; trouble anew is asked about soon again; the map gone, nothing is waited for', (t) async {
    final rec = ui.PictureRecorder();
    Canvas(rec).drawColor(Colors.red, BlendMode.src);
    picture = (await t.runAsync(() => rec.endRecording().toImage(4, 4)))!;
    there = false;
    final again = TilesAgain(silent: () => false), asked = <int>[];
    TileImage tile(int i) => TileImage(
      vsync: t,
      coordinates: TileCoordinates(i, 0, 5),
      imageProvider: Pic(i, asked),
      onLoadComplete: (_) {},
      onLoadError: (x, _, _) => again.failed(x),
      tileDisplay: const TileDisplay.instantaneous(),
      errorImage: null,
      cancelLoading: Completer(),
    )..load();

    final a = tile(1);
    for (var i = 0; i < 10 * 60; i++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(asked.length, inInclusiveRange(12, 20), reason: 'ten minutes: from every 3 s to once a minute');
    asked.clear();
    there = true;
    await t.pump(const Duration(seconds: 61));
    await t.pump();
    expect(asked, [1]);
    expect(a.loadError, isFalse);
    asked.clear();

    there = false;
    final b = tile(2);
    await t.pump();
    await t.pump();
    asked.clear();
    there = true;
    await t.pump(const Duration(seconds: 4));
    await t.pump();
    expect(asked, [2], reason: 'another one, much later: soon, not after a minute');
    expect(b.loadError, isFalse);

    there = false;
    final c = tile(3);
    await t.pump();
    await t.pump();
    expect(c.loadError, isTrue);
    for (final x in [a, b, c]) {
      x.dispose();
    }
    await t.pump(); // (a timer left would fail this test)
  });

  testWidgets('two servers, one of them silent: the answers of the other do not ask for everything each time', (t) async {
    there = false;
    final again = TilesAgain(silent: () => false), asked = <int>[];
    final tile = TileImage(
      vsync: t,
      coordinates: const TileCoordinates(1, 0, 5),
      imageProvider: Pic(1, asked),
      onLoadComplete: (_) {},
      onLoadError: (x, _, _) => again.failed(x),
      tileDisplay: const TileDisplay.instantaneous(),
      errorImage: null,
      cancelLoading: Completer(),
    )..load();
    await t.pump();
    await t.pump();
    asked.clear();
    for (var i = 0; i < 50; i++) {
      again.heard();
      await t.pump(const Duration(milliseconds: 20));
    }
    expect(asked, hasLength(1));
    tile.dispose();
    await t.pump();
  });

  testWidgets('on a car\'s map one that had failed is there once it comes, and one put right does not go away first', (t) async {
    final rec = ui.PictureRecorder();
    Canvas(rec).drawColor(Colors.red, BlendMode.src);
    picture = (await t.runAsync(() => rec.endRecording().toImage(4, 4)))!;
    there = false;
    final asked = <int>[];
    final tile = TileImage(
      vsync: t,
      coordinates: const TileCoordinates(1, 0, 5),
      imageProvider: Pic(1, asked),
      onLoadComplete: (_) {},
      onLoadError: (_, _, _) {},
      tileDisplay: const TileDisplay.fadeIn(reloadStartOpacity: 0.99), // as map_view.dart has it
      errorImage: null,
      cancelLoading: Completer(),
    )..load();
    await t.pump();
    await t.pump();
    expect(tile.loadError, isTrue);
    there = true;
    tile.load();
    await t.pump();
    await t.pump();
    expect(tile.opacity, greaterThan(0.98));
    await t.pump(const Duration(milliseconds: 200));
    expect((tile.opacity, tile.readyToDisplay), (1.0, true));
    tile.dispose();
    await t.pump();
  });
}
