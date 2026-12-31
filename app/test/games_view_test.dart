// GAMES: the Recon's screen put back together from its packets and shown, its touch and buttons and the phone's
// controller and keyboard sent on as the Recon's console has them (remote_play.dart, games_view.dart). The picture is a
// real frame the Recon sent (its main menu, test/fixtures/recon_screen.jpg). GAMES_PNG_DIR=<dir> writes pictures.
import 'dart:io';
import 'dart:ui' show ImageByteFormat;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart' show linkPacket;
import 'package:ouispy_mesh/data/remote_play.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/car_view.dart' show CarMenu;
import 'package:ouispy_mesh/views/games_view.dart';

import 'car_harness.dart';

/// The Recon's packets for one JPEG frame, as remote_play.cpp makes them.
List<Uint8List> framePackets(Uint8List jpg, int no, {int w = 320, int h = 172}) {
  const max = 255, head = 8;
  final n = jpg.length <= max - head ? 1 : 1 + (jpg.length - (max - head) + max - 1) ~/ max;
  final out = <Uint8List>[];
  var at = 0;
  for (var i = 0; i < n; i++) {
    final body = <int>[];
    if (i == 0) body.addAll([w & 0xFF, w >> 8, h & 0xFF, h >> 8, n, jpg.length & 0xFF, (jpg.length >> 8) & 0xFF, jpg.length >> 16]);
    final take = (jpg.length - at).clamp(0, max - body.length);
    body.addAll(jpg.sublist(at, at + take));
    at += take;
    out.add(linkPacket(screenPacket, no, i, body));
  }
  return out;
}

final _png = Platform.environment['GAMES_PNG_DIR'];

Map<String, dynamic> _list(String on) => {
  'list': [
    {'id': 'doom', 'name': 'DOOM'},
    {'id': 'wolf', 'name': 'WOLFENSTEIN 3D'},
    {'id': 'quake', 'name': 'QUAKE 2'},
  ],
  'on': on,
};

Future<void> _snap(WidgetTester t, GlobalKey shot, String name) async {
  final b = shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
  await t.runAsync(() async {
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ImageByteFormat.png);
    Directory(_png!).createSync(recursive: true);
    File('$_png/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}
final _jpg = File('test/fixtures/recon_screen.jpg').readAsBytesSync();

Future<void> _feed(WidgetTester t, {int no = 1, bool lose = false}) async {
  await t.runAsync(() async {
    final ps = framePackets(_jpg, no);
    for (final (i, p) in ps.indexed) {
      if (lose && i == 2) continue;
      RemotePlay.I.packet(p);
    }
    await Future<void>.delayed(const Duration(milliseconds: 300));
  });
  await t.pump();
}

void main() {
  final said = <String>[], leased = <String>{};
  setUp(() {
    said.clear();
    leased.clear();
    RemotePlay.send = (l) async {
      // the lease said again every 2 s: once is enough to see
      if (!l.startsWith('mirror on ') || !leased.contains(l)) said.add(l);
      if (l.startsWith('mirror on ')) leased.add(l);
      return true;
    };
  });

  testWidgets('the phone: the Recon\'s screen whole from its packets, a frame with one lost never shown, touch and the two buttons and the controller and keys to the Recon', (t) async {
    GamesBody.boardHere = true;
    t.view
      ..devicePixelRatio = 1
      ..physicalSize = const Size(412, 915);
    addTearDown(t.view.reset);
    final shot = GlobalKey();
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: Scaffold(body: RepaintBoundary(key: shot, child: const GamesBody())),
      ),
    );
    await t.pump();
    expect(said, containsAll(['games', 'mirror on 12 45']), reason: 'opened: the games and the screen asked for');
    expect(RemotePlay.I.frame.value, isNull);
    // the Recon's games to pick from, no picture: a menu never comes here
    RemotePlay.I.gamesLine(_list(''));
    await t.pump();
    expect(find.byKey(const ValueKey('games-picture')), findsNothing);
    await t.tap(find.byKey(const ValueKey('games-pick-doom')));
    expect(said.last, 'game doom');
    if (_png != null) await _snap(t, shot, 'games-phone-list');
    RemotePlay.I.gamesLine(_list('doom'));
    await t.pump();
    expect(find.byKey(const ValueKey('games-picture')), findsOneWidget);

    await _feed(t, no: 7, lose: true);
    expect(RemotePlay.I.frame.value, isNull, reason: 'a packet lost: that frame is never shown');
    await _feed(t, no: 8);
    expect(RemotePlay.I.frame.value, isNotNull);
    expect(RemotePlay.I.frame.value!.width, 320);
    expect(RemotePlay.I.frame.value!.height, 172);

    // a tap on the picture's middle is a tap on the middle of the Recon's screen
    said.clear();
    await t.tapAt(t.getCenter(find.byKey(const ValueKey('games-picture'))));
    await t.pump(const Duration(milliseconds: 400));
    expect(said, contains('uitap 160 86'));
    // a drag left to right across it is a swipe
    said.clear();
    final r = t.getRect(find.byKey(const ValueKey('games-picture')));
    await t.timedDragFrom(r.centerLeft + const Offset(20, 0), Offset(r.width - 40, 0), const Duration(milliseconds: 300));
    await t.pump(const Duration(milliseconds: 400));
    expect(said.where((l) => l.startsWith('uidrag ')).length, 1);
    final d = said.firstWhere((l) => l.startsWith('uidrag ')).split(' ').map(int.tryParse).toList();
    expect(d[3]! - d[1]!, greaterThan(200), reason: 'most of the way across');

    // USR1 pressed, USR2 twice, USR1 held
    said.clear();
    await t.tap(find.byKey(const ValueKey('games-usr1')));
    await t.pump(const Duration(milliseconds: 400));
    expect(said, ['uibtn top press']);
    said.clear();
    await t.tap(find.byKey(const ValueKey('games-usr2')));
    await t.pump(const Duration(milliseconds: 50));
    await t.tap(find.byKey(const ValueKey('games-usr2')));
    await t.pump(const Duration(milliseconds: 400));
    expect(said, ['uibtn bottom double']);
    said.clear();
    await t.longPress(find.byKey(const ValueKey('games-usr1')));
    await t.pump(const Duration(milliseconds: 400));
    expect(said, ['uibtn top hold']);

    // the controller: on a change, the state; the same again, nothing
    said.clear();
    RemotePlay.I.padIn(const [0x81, 0, -256, 0, 0, 0, 256]); // SOUTH and R2, the left stick ahead, the right trigger in
    RemotePlay.I.padIn(const [0x81, 0, -256, 0, 0, 0, 256]);
    expect(said, ['gp 81 0 -256 0 0 0 256']);
    RemotePlay.I.padIn(const [0, 0, 0, 0, 0, 0, 0]);
    expect(said.last, 'gp 0 0 0 0 0 0 0');

    // a keyboard: W held, then SPACE too, then both let go (HID 0x1A, 0x2C)
    said.clear();
    await t.sendKeyDownEvent(LogicalKeyboardKey.keyW, physicalKey: PhysicalKeyboardKey.keyW);
    await t.sendKeyDownEvent(LogicalKeyboardKey.space, physicalKey: PhysicalKeyboardKey.space);
    await t.sendKeyUpEvent(LogicalKeyboardKey.keyW, physicalKey: PhysicalKeyboardKey.keyW);
    await t.sendKeyUpEvent(LogicalKeyboardKey.space, physicalKey: PhysicalKeyboardKey.space);
    expect(said, ['gk 26', 'gk 26 44', 'gk 44', 'gk ']);

    // smooth: half the size each way, more a second
    said.clear();
    await t.tap(find.text('SMOOTH').evaluate().isEmpty ? find.text('Smooth') : find.text('SMOOTH'));
    await t.pump();
    expect(said, contains('mirror on 20 50 half'));

    if (_png != null) await _snap(t, shot, 'games-phone');

    // left: back to the list, the picture gone with it
    said.clear();
    await t.ensureVisible(find.byKey(const ValueKey('games-leave')));
    await t.tap(find.byKey(const ValueKey('games-leave')));
    expect(said, ['game off']);
    RemotePlay.I.gamesLine(_list(''));
    await t.pump();
    expect(RemotePlay.I.frame.value, isNull);
    expect(find.byKey(const ValueKey('games-pick-wolf')), findsOneWidget);

    // closed: the screen stops, the controller let go
    said.clear();
    await t.pumpWidget(const SizedBox());
    expect(said, containsAll(['mirror off', 'gp off']));
    GamesBody.boardHere = null;
  });

  // games are the Recon's own: no GAMES in a car's menu (the user, 2026-12-15: "Games only on recon")
  carTest('no GAMES on a car\'s screen: the games stay on the Recon', (r) async {
    await r.menu();
    expect(find.descendant(of: find.byType(CarMenu), matching: find.text('GAMES')), findsNothing);
    expect(find.descendant(of: find.byType(CarMenu), matching: find.text('PCAP')), findsOneWidget);
  });

  carTest('GAMES on a car\'s screen: the Recon\'s screen beside its keys at every radio size, the keys sent on', (r) async {
    GamesBody.boardHere = true;
    try {
      await r.open('GAMES');
      RemotePlay.I.gamesLine(_list(''));
      await r.look('games-list');
      said.clear();
      await r.tap(find.text('QUAKE 2').last);
      expect(said, contains('game quake'));
      RemotePlay.I.gamesLine(_list('quake'));
      await r.settle();
      await _feed(r.t, no: 3);
      expect(RemotePlay.I.frame.value, isNotNull);
      await r.look('games');
      said.clear();
      await r.tap(find.text('USR1').last);
      expect(said, contains('uibtn top press'));
      said.clear();
      await r.tap(find.text('BACK').last);
      expect(said, contains('uibtn bottom double'));
      said.clear();
      await r.tap(find.text('NEXT GUN').last);
      expect(said.single, startsWith('uidrag 100 86 220 86'));
      said.clear();
      await r.tap(find.text('LEAVE GAME').last);
      expect(said, contains('game off'));
      RemotePlay.I.gamesLine(_list(''));
    } finally {
      GamesBody.boardHere = null;
    }
  }, skip: true); // (GAMES is out of the car's menu: games only on the Recon)
}
