// The app's pages on a car's own screen through Android Auto (lib/auto), against a made-up car that holds to the rules of
// Google's library for it (androidx.car.app 1.7.0): how many keys, rows and lines a page may have and which of them a
// colour, and how many steps deep an app may go before the car ends it. Every page opened by its keys, every key pressed,
// in a car that lets a list change as it likes and in one that does not. Made-up places and devices throughout.
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_desk.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/tiles.dart' show currentLayerId, mapLayers;
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/wd_flag.dart' show WdMapPrefs;

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

typedef _M = Map<Object?, Object?>;

/// The car: what it was told stands there, and how many steps it counts.
class _Car {
  _Car(this.r, {required this.fresh, this.list = 6, this.grid = 6, this.lack = ''}) {
    r.t.binding.defaultBinaryMessenger.setMockMethodCallHandler(ch, (c) async {
      switch (c.method) {
        case 'show':
          final a = c.arguments as _M;
          if (a['backs'] == backs) _shown((a['pages'] as List).cast<_M>());
        case 'toast':
          toasts.add('${c.arguments}');
        case 'note':
          notes.add(c.arguments as _M);
        case 'unnote':
          notes.clear();
        case 'go':
          went.add(c.arguments as _M);
          return goes;
        case 'ask':
          asked++;
      }
      return null;
    });
  }
  static const ch = MethodChannel('ouispy/auto');
  static const pane = 4;
  final CarRun r;
  final bool fresh;
  final int list, grid;
  final String lack;
  final desk = AutoDesk(ch: ch);
  bool goes = true;
  int backs = 0, asked = 0, told = 0;
  List<_M> pages = const [];
  final _steps = <int>[]; // after each page of the stack, how far the app had come
  final toasts = <String>[], notes = <_M>[], went = <_M>[], bad = <String>{};

  Future<void> say(String what, [Object? a]) async {
    await r.t.binding.defaultBinaryMessenger.handlePlatformMessage(ch.name, ch.codec.encodeMethodCall(MethodCall(what, a)), (_) {});
    await r.settle(3);
  }

  Future<void> come({bool shown = true}) => say('here', {'backs': backs, 'api': 7, 'list': list, 'grid': grid, 'pane': pane, 'fresh': fresh, 'dark': true, 'lack': lack, 'shown': shown});

  _M get top => pages.last;
  String get title => '${top['title']}';
  List<_M> _all(_M p, String k) => (p[k] as List?)?.cast<_M>() ?? const [];
  List<_M> get items => _all(top, 'items');
  List<String> get keys => [for (final k in const ['end', 'keys', 'strip', 'map']) for (final x in _all(top, k)) '${x['id']}'];
  List<String> lines(String item) => [for (final l in _all(items.firstWhere((i) => i['id'] == item), 'lines')) '${l['t']}'];
  bool off(String key) => [for (final k in const ['end', 'keys', 'strip']) ..._all(top, k)].firstWhere((x) => x['id'] == key)['off'] == true;

  Future<void> press(String id, {bool? on}) {
    expect([...keys, for (final i in items) i['id']], contains(id), reason: 'on $title');
    return say('tap', {'page': top['id'], 'id': id, 'on': on});
  }

  Future<void> back() {
    backs++;
    _steps.removeLast();
    final id = top['id'];
    pages = pages.sublist(0, pages.length - 1);
    return say('back', {'id': id, 'backs': backs});
  }

  void _shown(List<_M> now) {
    told++;
    final was = pages;
    var same = 0;
    while (same < was.length && same < now.length && was[same]['id'] == now[same]['id']) {
      same++;
    }
    if (_steps.length > same) _steps.length = same; // (popped: what they cost is given back)
    if (same == now.length && same == was.length) {
      if (!_fresh(was.last, now.last)) _steps.last++;
    } else {
      // (those between, that came and were covered in one turn, are never asked for)
      final from = same == 0 ? 0 : _steps[same - 1];
      while (_steps.length < now.length) {
        _steps.add(from + 1);
      }
    }
    pages = now;
    final at = _steps.last, kind = now.last['kind'];
    if (at > 5 || at == 5 && kind != 'pane' && kind != 'message') bad.add('${now.last['id']}: step $at is a $kind');
    now.forEach(_law);
  }

  /// The same page with other words on it, as the car sees it: no step.
  bool _fresh(_M a, _M b) {
    if (a['kind'] != b['kind'] || a['title'] != b['title']) return false;
    if (b['kind'] == 'list' && fresh) return true;
    final x = _all(a, 'items'), y = _all(b, 'items');
    return x.length == y.length && [for (var i = 0; i < x.length; i++) x[i]['title'] == y[i]['title']].every((v) => v);
  }

  /// What the library throws at.
  void _law(_M p) {
    final id = p['id'], kind = p['kind'], end = _all(p, 'end'), keys = _all(p, 'keys'), strip = _all(p, 'strip'), map = _all(p, 'map'), items = _all(p, 'items');
    void no(bool wrong, String why) {
      if (wrong) bad.add('$id: $why');
    }

    String? word(_M x, String k) => x[k] as String?;
    void icon(Object? i) {
      if (i is! Map) return;
      final c = i['c'] as int? ?? 0;
      no(i['a'] == null && (i['g'] is! int || '${i['f']}'.isEmpty), 'an icon of nothing');
      no(c >>> 24 < 0x60, 'an icon nobody sees');
    }

    no('${p['title']}'.trim().isEmpty, 'no title');
    no(end.length > 2 || end.any((k) => k['icon'] == null), 'its header');
    no(strip.length > 4 || strip.where((k) => k['main'] == true).length > 1, 'its strip');
    no(map.length > 4 || map.any((k) => k['title'] != null), 'its map keys');
    no(keys.length > 2 || keys.where((k) => k['main'] == true).length > 1, 'its keys');
    for (final k in [...end, ...strip, ...keys, ...map]) {
      no(k['fill'] != null && k['main'] != true, '${k['id']}: a colour on a key that is not the first');
      no(k['id'] != 'pan' && k['icon'] == null && (word(k, 'title') ?? '').isEmpty, '${k['id']}: an empty key');
      no(k['fill'] != null && 1.05 / (Color(k['fill']! as int).computeLuminance() + 0.05) < 4.5, '${k['id']}: white words on it nobody reads');
      icon(k['icon']);
    }
    no(kind == 'message' && (word(p, 'body') ?? '').isEmpty, 'says nothing');
    no(kind == 'list' && items.isEmpty && (word(p, 'empty') ?? '').isEmpty, 'an empty list without a word');
    no(items.length > switch (kind) { 'grid' => grid, 'pane' => pane, _ => list }, '${items.length} rows');
    no({for (final i in items) i['id']}.length != items.length, 'two rows of one name');
    for (final i in items) {
      final l = _all(i, 'lines'), at = '${i['id']}';
      no((word(i, 'title') ?? '').trim().isEmpty, '$at: no name');
      no(l.length > (kind == 'grid' ? 1 : 2), '$at: ${l.length} lines');
      no(l.any((x) => (word(x, 't') ?? '').isEmpty), '$at: an empty line');
      no(l.any((x) => x['c'] != null && (x['c']! as int) >>> 24 < 0x60), '$at: a line nobody sees');
      no(i['on'] != null && (i['tap'] == true || kind != 'list'), '$at: a switch and a key');
      no(i['more'] == true && i['tap'] != true, '$at: more of nothing');
      no(kind == 'grid' && i['icon'] == null, '$at: no picture');
      no(kind == 'pane' && i['tap'] == true, '$at: a key on a page about one thing');
      icon(i['icon']);
    }
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every page on a car\'s own screen, by its keys', (r) async {
    final m = r.m;
    const cam = '02:7A:62:0C:44:19';
    Future<void> all(_Car c, String how) async {
      Future<void> at(String title) async {
        expect(c.title, title, reason: how);
        expect(c.bad, isEmpty, reason: '$how, $title');
      }

      c.desk.start();
      await r.settle(2);
      expect(c.told, 0, reason: 'nothing is said with no car there');
      await c.come();
      await at('DETECTIONS');

      // the menu: each of its pages, and back
      for (final (key, title) in const [
        ('hunt', 'HUNT WHICH?'),
        ('drones', 'DRONES'),
        ('nets', 'FREEDRIVER'),
        ('alerts', 'ALERTS'),
        ('recon', 'RECON'),
        ('fleet', 'FLEET'),
        ('sensors', 'SENSORS'),
        ('drives', 'WARDRIVES'),
        ('style', 'MAP STYLE'),
      ]) {
        await c.press('menu');
        await at('MENU');
        if (!c.items.any((i) => i['id'] == key)) {
          await c.press('more');
          await at('MORE');
        }
        await c.press(key);
        await at(title);
        // the first of what is in it, and back to it
        final first = c.items.where((i) => i['tap'] == true).firstOrNull;
        if (first != null && key != 'hunt' && key != 'style') {
          await c.press('${first['id']}');
          expect(c.title, isNot(title), reason: '$how: ${first['id']} opens nothing');
          expect(c.top['kind'], 'pane', reason: '$how: $key');
          expect(c.bad, isEmpty, reason: '$how, ${c.title}');
          await c.back();
          await at(title);
        }
        while (c.pages.length > 1) {
          await c.back();
        }
        await at('DETECTIONS');
      }

      // what is on the map: its switches
      await c.press('layers');
      await at('MAP LAYERS');
      final was = WdMapPrefs.I.wifi;
      await c.press('wifi');
      expect(WdMapPrefs.I.wifi, !was);
      expect(c.lines('wifi'), [was ? 'OFF' : 'ON']);
      await c.press('wifi');
      for (var i = 0; i < 6; i++) {
        await c.press('labels');
      }
      await at('MAP LAYERS');
      await c.press('style');
      await at('MAP STYLE');
      final style = currentLayerId(r.s.tileLayer), other = mapLayers.firstWhere((l) => l.id != style);
      await c.press('to:${other.id}');
      expect(r.s.tileLayer, other.id);
      await c.press('to:$style');
      for (var i = 0; i < 4 && c.items.any((i) => i['id'] == 'more'); i++) {
        await c.press('more');
        await at('MAP STYLE');
        expect(c.pages, hasLength(3));
      }
      expect(c.items.last['id'], 'to:${mapLayers.last.id}', reason: 'the last of them can be reached');
      for (final p in c.pages.skip(1).toList().reversed) {
        expect(c.top['id'], p['id']);
        await c.back();
      }
      await at('DETECTIONS');

      // a find: where it is, silenced, the way there; hunted, and the hunt stopped
      await c.say('asked', 'det:$cam');
      await at('Axon body cam');
      await c.press('mute');
      expect(m.muted, contains(cam));
      await c.press('mute');
      expect(m.muted, isNot(contains(cam)));
      expect(c.off('go'), isFalse);
      await c.press('go');
      expect(c.went.single['lat'], closeTo(townLat, 0.01));
      c
        ..went.clear()
        ..toasts.clear()
        ..goes = false;
      await c.press('go');
      expect(c.toasts, ['No navigation app took it']);
      c.goes = true;
      await c.press('hunt');
      await at('HUNT');
      expect('${c.items.first}', contains('STARTING'), reason: how);
      for (var i = 0; i < 8 && !'${c.items.first}'.contains('dBm'); i++) {
        await r.t.runAsync(boardHunt); // (a Recon says it every second; what came before the hunt began is not of it)
        await r.settle(14); // (told once a second at the most)
      }
      await at('HUNT');
      expect(FoxHunt.I.running, isTrue);
      printOnFailure('$how: ${FoxHunt.I.running} ${FoxHunt.I.target} ${FoxHunt.I.meter.dbm} ${c.items}');
      expect('${c.lines('signal')} ${c.items.first['title']}', contains(RegExp(r'-\d\d dBm')), reason: '${c.items}');
      expect('${c.items}', contains('Axon body cam'));
      expect(c.desk.about.hunt, isNotNull);
      for (var i = 0; i < 8; i++) {
        Board.I.feed('FOX {"target":"${cam.toLowerCase()}","rssi":${-60 - i * 3},"ago":90,"tracking":true,"buzzer":true,"led":true}');
        await r.settle(6);
      }
      await at('HUNT');
      await c.press('stop');
      await at('DETECTIONS');
      expect(c.desk.about.hunt, isNull);
      Board.I.feed('OK fox target off');
      Board.I.feed('FOX {"target":"","rssi":null,"ago":-1,"tracking":false,"buzzer":true,"led":true}');
      await r.settle();

      // twenty more caught while it stands there, and while a page stands over it
      for (var i = 0; i < 10; i++) {
        boardAlert(m);
        await r.settle(8);
      }
      await at('DETECTIONS');
      await c.press('menu');
      c.toasts.clear();
      for (var i = 0; i < 10; i++) {
        boardAlert(m);
        await r.settle(8);
      }
      await at('MENU');
      expect(c.toasts, isNotEmpty);
      await c.back();
      c.desk.dispose();
      await r.settle(2);
    }

    townAir(m);
    boardFleet(m);
    boardAlerts(m);
    boardNets();
    boardGrove();
    boardMeshSensor(m);
    await r.settle();
    await all(_Car(r, fresh: true), 'a car that lets lists change');
    townAir(m);
    await all(_Car(r, fresh: false), 'a car that does not');
    townAir(m);
    await all(_Car(r, fresh: true, list: 12, grid: 12), 'a car with room');

    // ---- the car goes and comes back with nothing changed: all of it is said again
    final c = _Car(r, fresh: true);
    c.desk.start();
    await c.come();
    await c.press('menu');
    await c.say('gone');
    final told = c.told;
    boardAlert(m);
    await r.settle();
    expect(c.told, told, reason: 'nothing is said to a car that is gone');
    c
      ..pages = const []
      .._steps.clear()
      ..backs = 0;
    await c.come();
    expect(c.title, 'DETECTIONS');
    expect(c.pages, hasLength(1));

    // ---- another app of the car's on view: nothing is drawn, what is caught comes as an alert, many as one
    await c.say('shown', false);
    c.notes.clear();
    final before = c.told;
    for (var i = 0; i < 5; i++) {
      boardAlert(m);
      await r.settle(2);
    }
    expect(c.told, before);
    expect(c.notes, hasLength(1));
    expect('${c.notes.single['page']}', startsWith('det:'));
    await r.settle(110);
    expect(c.notes, hasLength(2));
    expect(c.notes.last['title'], '4 MORE CAUGHT');
    expect(c.notes.last['page'], 'alerts');
    await c.say('asked', 'alerts');
    await c.say('shown', true);
    expect(c.title, 'ALERTS');
    expect(c.notes, isEmpty);
    expect(m.alertsUnacked, 0, reason: 'seen there is seen');
    await c.press('mute');
    expect(m.muteAll, isTrue);
    await c.say('shown', false);
    await r.settle(110);
    boardAlert(m);
    await r.settle();
    expect(c.notes, isEmpty, reason: 'silenced');
    await c.say('shown', true);
    await c.press('mute');
    expect(m.muteAll, isFalse);

    // ---- a page said before the driver's BACK was known is not taken, and the next one is
    while (c.pages.length > 1) {
      await c.back();
    }
    expect(c.title, 'DETECTIONS');

    // ---- the drive's keys
    expect(Wardrive.I.running, isTrue);
    await c.press('pause');
    expect(Wardrive.I.paused, isTrue);
    await c.press('pause');
    expect(Wardrive.I.paused, isFalse);
    await c.press('stop');
    await r.settle(20);
    expect(Wardrive.I.running, isFalse);
    expect(c.keys, contains('start'));
    await c.press('start');
    await r.settle(20);
    expect(Wardrive.I.running, isTrue);
    expect(c.bad, isEmpty);
    c.desk.dispose();

    // ---- something the phone has not allowed yet
    final n = _Car(r, fresh: true, lack: 'Bluetooth and location');
    n.desk.start();
    await n.come();
    expect(n.top['kind'], 'message');
    expect('${n.top['body']}', contains('Bluetooth and location'));
    await n.press('ask');
    expect(n.asked, 1);
    await n.say('allowed', '');
    expect(n.title, 'DETECTIONS');
    expect(n.bad, isEmpty);
    n.desk.dispose();
    await r.settle(2);
  });
}
