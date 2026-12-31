// Every key of every page on a car's screen pressed, as a finger finds them: each page gone down from its
// top to its end, whatever a key opens walked the same way, a menu opened again until each of its lines
// was picked. Nothing may throw, run over or be cut short on the way. What ends, clears or deletes comes
// last, when all else has been pressed.
// Some 4,000 presses, half an hour of them: left out unless asked for by one of these.
//   CAR_CRAWL=1 all of it; CAR_PAGES=MAP,HUNT only those; CAR_SIZES=<one size>; CAR_CRAWL_OUT=<file>: a
//   line for each press; CAR_CRAWL_LOUD=1 says each as it goes.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/car_view.dart';

import 'car_board.dart';
import 'car_harness.dart';

/// A key on view: where in the app it was made, its words, where a finger goes and how much room it has there.
class _Key {
  const _Key(this.at, this.says, this.spot, this.room, {this.held = false});
  final String at, says;
  final Offset spot;
  final Size room;
  final bool held;
  String get id => '$at|${says.replaceAll(RegExp(r'[0-9A-F]{2}(:[0-9A-F]{2})+|\d+'), '#')}|$held';
}

class _Crawl {
  _Crawl(this.r);
  final CarRun r;
  final _done = <String>{};
  final _times = <String, int>{};
  final _told = <String>{};
  final _out = Platform.environment['CAR_CRAWL_OUT'];
  int presses = 0;
  final _loud = Platform.environment['CAR_CRAWL_LOUD'] != null;

  /// What ends, clears or deletes: pressed when [_last].
  static final _ends = RegExp(r'\b(stop|end|clear|delete|wipe|remove|forget|reset|erase|format|unpair|discard|disconnect|log out|sign out|off the map|dismiss all)\b', caseSensitive: false);
  bool _last = false;

  /// The car's own keys beside a page, and the switch that would take the car's layout away.
  static const _ways = {'DRIVE', 'SEARCH', 'ALERTS', 'SETTINGS', 'MENU', 'BACK'};
  static final _not = RegExp(r'^Car mode\b');

  /// No fault: the emoji panel's package leaves its tabs' clock going when it closes (said in a debug build
  /// only), and a line of the board's console breaks where the screen ends.
  static final _fine = RegExp(r'_DefaultEmojiPickerViewState|cut: \d\d:\d\d:\d\d  ');

  static final _delegate = InspectorSerializationDelegate(service: WidgetInspectorService.instance);
  static const _shared = {'theme.dart', 'common.dart', 'car_side.dart', 'main.dart', 'car_view.dart'};

  /// Where [e] was made in the app: its own place, and past the app's shared parts the page's.
  String? _made(Element e) {
    final at = <String>[];
    bool see(Element x) {
      final m = _delegate.additionalNodeProperties(DiagnosticsProperty<Object>('', x.widget))['creationLocation'];
      if (m is! Map) return true;
      final f = '${m['file']}', i = f.indexOf('/app/lib/');
      if (i < 0) return true;
      final place = '${f.substring(i + 9).replaceFirst('views/', '')}:${m['line']}';
      if (at.isEmpty || at.last != place) at.add(place);
      return at.length < 6 && _shared.contains(place.split(':').first);
    }

    if (see(e)) e.visitAncestorElements(see);
    if (at.isEmpty) return null;
    return at.length == 1 ? at.first : '${at.first} < ${at.last}';
  }

  static String _says(Element e) {
    final out = <String>[];
    void see(Element x) {
      if (out.length >= 6) return;
      if (x.renderObject case final RenderParagraph p when x.widget is RichText) out.add(p.text.toPlainText().replaceAll('\n', ' ').trim());
      x.visitChildren(see);
    }

    see(e);
    final s = out.where((w) => w.isNotEmpty).join(' / ');
    return s.length > 70 ? s.substring(0, 70) : s;
  }

  bool _reached(RenderBox b, Offset p) {
    final hit = HitTestResult();
    WidgetsBinding.instance.hitTestInView(hit, p, r.t.view.viewId);
    return hit.path.any((h) => identical(h.target, b));
  }

  /// The keys a finger can reach on the page on view.
  List<_Key> _keys() {
    final view = Offset.zero & r.t.view.physicalSize;
    final out = <_Key>[];
    for (final e in r.on(find.byWidgetPredicate((w) => w is RawGestureDetector || w is Slider, skipOffstage: false)).evaluate()) {
      final w = e.widget;
      final tap = w is Slider ? w.onChanged != null : (w as RawGestureDetector).gestures.containsKey(TapGestureRecognizer);
      final hold = w is RawGestureDetector && w.gestures.containsKey(LongPressGestureRecognizer);
      if (!tap && !hold) continue;
      if (e.findAncestorWidgetOfExactType<TextField>() != null) continue; // (typed into by another test)
      final b = e.findRenderObject();
      if (b is! RenderBox || !b.hasSize || b.size.isEmpty) continue;
      final box = MatrixUtils.transformRect(b.getTransformTo(null), Offset.zero & b.size);
      final seen = box.intersect(view);
      if (seen.width < 4 || seen.height < 4) continue;
      final spot = w is Slider ? Offset(box.left + box.width * 0.3, box.center.dy) : box.center;
      if (!view.contains(spot) || !_reached(b, spot)) continue;
      final at = _made(e);
      if (at == null) continue;
      final says = _says(e);
      if (tap) out.add(_Key(at, says, spot, seen.size));
      if (hold) out.add(_Key(at, says, spot, seen.size, held: true));
    }
    return out;
  }

  /// The next one not pressed yet. In what a page opens ([page] '*') a key is pressed once, whichever page
  /// it was opened from.
  _Key? _next(String page) {
    for (final k in _keys()) {
      if (_not.hasMatch(k.says)) continue;
      final words = k.says.split(' / ').map((w) => w.trim()).toSet();
      if (words.intersection(_ways).isNotEmpty && k.at.contains('car_view.dart')) continue;
      if (_done.contains('$page|${k.id}')) continue;
      if ((_times['$page|${k.at}|${k.held}'] ?? 0) >= (_last ? 14 : 10)) continue;
      if (!_last && _ends.hasMatch(k.says)) continue;
      return k;
    }
    return null;
  }

  /// What is on view, the figures aside: a key that changes none of it may do nothing.
  String _print() {
    final out = StringBuffer('${r.depth} ${r.wire.sent.length} ${_at()} ');
    for (final e in r.on(find.byWidgetPredicate((w) => w is RichText || w is Switch || w is Checkbox || w is Slider)).evaluate()) {
      switch (e.widget) {
        case final Switch w:
          out.write(w.value);
        case final Checkbox w:
          out.write(w.value);
        case final Slider w:
          out.write(w.value);
        case final RichText w:
          out.write(w.text.toPlainText().replaceAll(RegExp(r'\d+'), '#'));
          out.write(w.text.style?.color?.toARGB32());
      }
    }
    return '$out';
  }

  /// The page on view: the drive page, MENU, or the lit key beside a page.
  String _at() {
    if (find.byType(CarMenu).hitTestable().evaluate().isNotEmpty) return 'MENU';
    final p = find.byType(CarPage).evaluate().where((e) => TickerMode.valuesOf(e).enabled && (ModalRoute.of(e)?.isFirst ?? false));
    return p.isEmpty ? 'DRIVE' : (p.first.widget as CarPage).here?.word ?? 'BACK';
  }

  Future<void> _press(String way, _Key k) async {
    presses++;
    if (_loud) debugPrint('press $presses: ${k.says} at ${k.at} on $way');
    final was = _print();
    if (k.held) {
      await r.t.longPressAt(k.spot);
    } else {
      await r.t.tapAt(k.spot);
    }
    await r.settle(4);
    final still = _print() == was;
    for (final w in r.wrong()) {
      if (_fine.hasMatch(w)) continue;
      final line = '$w  <<  ${k.held ? 'held' : 'pressed'} "${k.says}" at ${k.at}, on $way';
      if (_told.add(w.split(' (').first)) {
        r.bad.add(line);
        _write({'bad': line, 'picture': 'crawl-${_told.length}'});
        await r.picture('crawl-${_told.length}');
      }
    }
    _write({'way': way, 'at': k.at, 'says': k.says, 'held': k.held, 'still': still, 'w': k.room.width.round(), 'h': k.room.height.round()});
  }

  void _write(Map<String, Object?> l) {
    if (_out case final f?) File(f).writeAsStringSync('${jsonEncode(l)}\n', mode: FileMode.append);
  }

  /// What was thrown after a press, in its own time.
  void late(Object e, StackTrace at) {
    final line = 'in its own time: ${'$e'.split('\n').first} < ${'$at'.split('\n').where((l) => l.contains('package:ouispy_mesh')).take(3).map((l) => l.replaceFirst(RegExp(r'^#\d+\s+'), '')).join(' < ')}';
    if (_told.add(line)) {
      r.bad.add(line);
      _write({'bad': line});
    }
  }

  /// The lists of the page on view a screen on; false at their end.
  Future<bool> _down(Axis axis) async {
    var any = false;
    for (final s in r.on(find.byType(Scrollable, skipOffstage: false)).evaluate().toList()) {
      if (!s.mounted || s.findAncestorWidgetOfExactType<TextField>() != null) continue;
      final p = ((s as StatefulElement).state as ScrollableState).position;
      if (p.axis != axis || !p.hasContentDimensions || p.pixels >= p.maxScrollExtent - 1) continue;
      p.jumpTo(math.min(p.pixels + p.viewportDimension * 0.8, p.maxScrollExtent));
      any = true;
    }
    if (any) await r.settle(2);
    return any;
  }

  /// What is open closed until [depth] are left, each on its way out until it is gone.
  Future<void> _close(int depth) async {
    for (var i = 0; i < 8 && r.depth > depth && r.nav.canPop(); i++) {
      r.nav.pop();
      await r.gone();
    }
  }

  /// The lists of the page on view back at their tops.
  Future<void> _top() async {
    for (final s in r.on(find.byType(Scrollable, skipOffstage: false)).evaluate().toList()) {
      if (!s.mounted || s.findAncestorWidgetOfExactType<TextField>() != null) continue;
      final p = ((s as StatefulElement).state as ScrollableState).position;
      if (p.hasContentDimensions && p.pixels > p.minScrollExtent) p.jumpTo(p.minScrollExtent);
    }
    await r.settle(1);
  }

  /// The page on view, [depth] deep, pressed key by key. True: a key closed it while there were more.
  Future<bool> _walk(String page, String way, int depth, Future<void> Function()? again) async {
    // a tab, a filter, a switch shows other keys, and some of those before it are gone: so once all on view
    // were pressed, one that stays on the page is pressed again, the one pressed least, until nothing new
    // turns up
    for (var round = 0, dry = 0, most = 4; round < 80 && dry < most; round++) {
      final was = presses;
      if (await _screens(page, way, depth, again)) return true;
      dry = presses == was ? dry + 1 : 0;
      if (round.isEven) await _top(); // (and every other time from where its end is)
      final ways = _keys().where((k) => _turns.containsKey('$page|${k.id}')).toList()..sort((a, b) => _turns['$page|${a.id}']!.compareTo(_turns['$page|${b.id}']!));
      if (ways.isEmpty) break;
      most = (ways.length + 2).clamp(4, page != '*' ? 24 : 8);
      _turns.update('$page|${ways.first.id}', (n) => n + 1);
      await _press(way, ways.first);
      if (r.depth < depth) return false;
      await _close(depth);
      if (again != null && _at() != page) await again();
    }
    return false;
  }

  /// Keys that stay on the page, and how often each was pressed since.
  final _turns = <String, int>{};

  Future<bool> _screens(String page, String way, int depth, Future<void> Function()? again) async {
    await _top();
    for (var screen = 0; screen < 14; screen++) {
      for (var n = 0; n < 120; n++) {
        var k = _next(page);
        if (k == null && await _down(Axis.horizontal)) k = _next(page);
        if (k == null) break;
        for (var more = true, tries = 0; more && k != null && tries < 16; tries++) {
          more = false;
          await _press(way, k);
          if (r.depth == depth && !k.held && (again == null || _at() == page)) _turns.putIfAbsent('$page|${k.id}', () => 0);
          if (r.depth > depth) {
            final here = '$way > ${k.says.isEmpty ? k.at : k.says}';
            if (here.split(' > ').length < 7) more = await _walk('*', here, r.depth, null);
            await _close(depth);
          }
          if (again != null && (r.depth != depth || _at() != page)) {
            await again();
            for (var i = 0; i < screen; i++) {
              await _down(Axis.vertical);
            }
          }
          if (r.depth < depth) {
            _mark(page, k);
            return true;
          }
          if (more) k = _keys().where((x) => x.id == k!.id).firstOrNull;
        }
        if (k != null) _mark(page, k);
      }
      if (!await _down(Axis.vertical)) break;
    }
    return false;
  }

  void _mark(String page, _Key k) {
    _done.add('$page|${k.id}');
    _times.update('$page|${k.at}|${k.held}', (n) => n + 1, ifAbsent: () => 1);
  }

  /// [name] opened from MENU ([set]: what the board says there) and walked; [last]: what ends things too.
  Future<void> page(String name, {FutureOr<void> Function()? set, bool last = false}) async {
    _last = last;
    Future<void> there() async {
      await r.home();
      if (name == 'DRIVE') {
        if (_at() != 'DRIVE') await r.t.tap(find.descendant(of: find.byType(CarPage), matching: find.text('DRIVE')).hitTestable().first);
        await r.settle(6);
        return;
      }
      if (name == 'MCP') await r.t.runAsync(boardMcp); // (in the menu only while it is on: its own switch was pressed)
      await r.open(name);
      if (set != null) await r.t.runAsync(() async => set());
      await r.settle(2);
    }

    await there();
    await _walk(name, name, r.depth, there); // (SETTINGS and ALERTS lie over the app's own page)
    await r.home();
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every key of every page', (r) async {
    // the radio's own side (a file picker, a share sheet, another app): there, and nothing picked
    final to = r.t.binding.defaultBinaryMessenger;
    to.allMessagesHandler = (channel, handler, message) {
      if (handler != null) return handler(message);
      if (channel.startsWith('flutter/')) return to.delegate.send(channel, message);
      if (channel.startsWith('dev.flutter.pigeon')) return Future.value(const StandardMessageCodec().encodeMessage(<Object?>[channel.contains('url_launcher') ? true : null]));
      return Future.value(const StandardMethodCodec().encodeSuccessEnvelope(null));
    };
    final c = _Crawl(r);
    final over = Completer<void>();
    // (what is thrown after a press, in its own time, is a fault too, and not the end of the test)
    runZonedGuarded(
      () async {
        try {
          final pages = <String, FutureOr<void> Function()?>{
            'DRIVE': null,
            'MAP': null,
            'DRONES': null,
            'HUNT': null,
            'DETECT': null,
            'FEED': null,
            'WARDRIVE': null,
            'FREEDRIVER': boardNetCheck,
            'FPV': boardFpv,
            'SDR': boardSdr,
            'SENSORS': boardGrove,
            'PCAP': boardCapture,
            'PROBES': boardProbes,
            'TALK': null,
            'CHAT': null,
            'FLEET': null,
            'MCP': boardMcp,
            'ALERTS': null,
            'SETTINGS': null,
          };
          for (final last in [false, true]) {
            for (final MapEntry(key: name, value: set) in pages.entries) {
              if (!want(name)) continue;
              try {
                await c.page(name, set: set, last: last);
              } catch (e, at) {
                c._write({'bad': '$name: ${'$e'.split('\n').first}'});
                r.bad.add('$name${last ? ' (the end)' : ''}: ${'$e'.split('\n').first} < ${'$at'.split('\n').where((l) => l.contains('_test.dart')).take(3).join(' < ')}');
                await r.picture('crawl-failed-$name');
              }
            }
          }
        } finally {
          over.complete();
        }
      },
      c.late,
    );
    await over.future;
    to.allMessagesHandler = null;
    debugPrint('crawl: ${c.presses} presses');
  }, skip: !['CAR_CRAWL', 'CAR_PAGES', 'CAR_CRAWL_OUT'].any(Platform.environment.containsKey));
}
