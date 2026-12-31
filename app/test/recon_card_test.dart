// The microSD card in the Recon's own slot (data/recon_card.dart, views/recon_card_tile.dart): what the
// Recon says of it (its `sdfmt` command: firmware lib/recon_shell/src/sd_fmt.cpp), and the row that has
// the Recon format it. The Recon here is a stand-in that answers as the firmware does; no card is near.
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/recon_card.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/recon_card_tile.dart';

/// A Recon's console: [slot] is what its `sdfmt` says is in, [busy] why not now.
class FakeRecon implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  String? slot;
  String busy = '';
  bool knows = true; // its firmware has the command
  @override
  String get label => 'fake';

  void feed(String l) => console.add(l);

  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    console.add(line, src: 'phone');
    if (!knows) return true;
    if (line == 'sdfmt') {
      final b = busy.isEmpty ? '' : ',"busy":"$busy"';
      if (slot == null) {
        feed('SDFMT {"state":"none"$b}');
        feed('ERR sdfmt: no card in the slot');
      } else {
        feed('SDFMT {"state":"card",$slot$b}');
        feed(busy.isEmpty ? 'OK sdfmt: 64 GB card in' : 'ERR sdfmt: not now: a capture is being recorded (cap off, then again)');
      }
    } else if (line == 'sdfmt yes') {
      feed(busy.isEmpty ? 'SDFMT {"state":"formatting","pct":0,"left_s":0}' : 'ERR sdfmt: not now: a capture is being recorded (cap off, then again)');
    }
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

const exfat = '"card":"64 GB","bytes":63864569856,"on":"EXFAT","mounted":false';
const good = '"card":"64 GB","bytes":63864569856,"on":"FAT32","mounted":true,"used":1200000000';

void main() {
  test('what the Recon says of its card, in words', () {
    final c = ReconCard();
    String says(String slot) {
      final ctl = ReconCtl();
      expect(ctl.parse('SDFMT {"state":"card",$slot}', 5), '');
      return ctl.sdCard.says;
    }

    expect(says(good), '64 GB  ·  FAT32  ·  1.2 GB on it');
    expect(says('"card":"64 GB","bytes":1,"on":"FAT32","mounted":true,"used":0'), '64 GB  ·  FAT32  ·  empty');
    expect(says('"card":"64 GB","bytes":1,"on":"FAT32","mounted":true,"used":65536'), '64 GB  ·  FAT32  ·  under 1 MB on it');
    expect(says('"card":"2 GB","bytes":1,"on":"FAT16","mounted":true'), '2 GB  ·  FAT16');
    expect(says(exfat), '64 GB  ·  exFAT, which a Recon cannot read');
    expect(says('"card":"1 TB","bytes":1,"on":"FAT32","mounted":false'), '1 TB  ·  FAT32, but not laid out so that a Recon can read it');
    expect(says('"card":"1 TB","bytes":1,"on":"NOTHING","mounted":false'), '1 TB  ·  never formatted');
    expect(says('"card":"1 TB","bytes":1,"on":"MAC FILES","mounted":false'), '1 TB  ·  a Mac\'s format, which a Recon cannot read');
    expect(says('"card":"1 TB","bytes":1,"on":"UNKNOWN","mounted":false'), '1 TB  ·  nothing a Recon can read');

    c.line({'state': 'none'}, 1);
    expect((c.isIn, c.good, c.says), (false, false, 'No card in its slot'));
    c.line({'state': 'formatting', 'pct': 42, 'left_s': 9}, 2);
    expect((c.formatting, c.says), (true, 'Formatting it: 42%, 9 s left'));
    c.line({'state': 'formatting', 'pct': 2, 'left_s': 290}, 2);
    expect(c.says, 'Formatting it: 2%, 5 min left');
    c.line({'state': 'formatting', 'pct': 0, 'left_s': 0}, 2);
    expect(c.says, 'Formatting it: 0%', reason: 'too early to say how long');
    c.line({'state': 'done', 'card': '64 GB', 's': 12.4}, 3);
    expect((c.ended, c.good, c.size), ('done', true, '64 GB'));
    c.line({'state': 'card', 'card': '64 GB', 'on': 'FAT32', 'mounted': true, 'used': 65536, 'last': 'DONE', 'last_s': 13}, 4);
    expect(c.ended, '', reason: 'asked again: how it is now');
  });

  test('every way a format ends is said in plain words', () {
    final c = ReconCard();
    for (final why in const ['NO CARD IN', 'CARD PULLED OUT', 'ANOTHER CARD IS IN', 'CARD TOO SMALL', 'CARD TOO BIG', 'CARD IS READ ONLY', 'CARD IS WORN OUT', 'CARD WENT QUIET', 'NO MEMORY FREE', 'CARD DOES NOT MOUNT']) {
      c.line({'state': 'failed', 'why': why}, 1);
      expect(c.ended, 'failed');
      expect(c.whyText, isNot(contains(RegExp(r'[A-Z]{3}'))), reason: why);
      expect(c.whyText.length, greaterThan(15), reason: why);
      c.answer('ERR sdfmt: something (ESP_FAIL, sector 1)', 1);
      expect(c.why, why, reason: 'its own line said it');
    }
    // refused before it began: only an ERR line says so
    c
      ..clear()
      ..wanted = true
      ..answer('ERR sdfmt: no memory free', 2);
    expect((c.ended, c.whyText), ('failed', 'the Recon has no memory free just now: try again in a minute'));
    c
      ..clear()
      ..wanted = true
      ..answer('ERR sdfmt: not now: a capture is being saved, sent or deleted', 2);
    expect((c.ended, c.busyText), ('', 'a capture is being saved, sent or deleted'));
    // asked what is in, with none there: nothing was to be formatted, and nothing failed
    c
      ..clear()
      ..line({'state': 'none'}, 3)
      ..answer('ERR sdfmt: no card in the slot', 3);
    expect((c.ended, c.busy, c.state), ('', '', 'none'));
  });

  group('its row', () {
    late Board b;
    late FakeRecon recon;
    var now = 1000.0;
    final row = find.byKey(const ValueKey('recon-card'));

    Future<void> settle(WidgetTester t) async {
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      await t.pump(const Duration(milliseconds: 300));
    }

    Future<void> open(WidgetTester t, {bool linked = true}) async {
      now = 1000;
      b = Board(clock: () => now);
      recon = FakeRecon();
      addTearDown(b.dispose);
      if (linked) {
        b.attach(recon);
        recon.feed('FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true}');
      }
      await t.pump(const Duration(milliseconds: 300));
    }

    Future<void> show(WidgetTester t, {double w = 360, double scale = 1}) async {
      t.view.physicalSize = Size(w * 2, 1600);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: MediaQuery(
            data: MediaQueryData(size: Size(w, 800), textScaler: TextScaler.linear(scale)),
            child: Scaffold(body: ListView(children: [ReconCardTile(board: b)])),
          ),
        ),
      );
      await settle(t);
    }

    bool off(WidgetTester t) => t.widget<Tile>(find.descendant(of: row, matching: find.byType(Tile)).evaluate().isEmpty ? row : find.descendant(of: row, matching: find.byType(Tile))).off;
    Iterable<String> cardVerbs() => recon.sent.where((l) => l.startsWith('sdfmt'));
    Future<void> gone(WidgetTester t) async {
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 10));
    }

    testWidgets('no Recon: greyed out; a Recon links up: it is asked once what is in its slot', (t) async {
      await open(t, linked: false);
      await show(t);
      expect(find.text('No Recon connected'), findsOneWidget);
      expect(off(t), isTrue);
      recon.slot = good;
      b.attach(recon);
      recon.feed('FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true}');
      await settle(t);
      await settle(t);
      expect(find.text('64 GB  ·  FAT32  ·  1.2 GB on it'), findsOneWidget);
      expect(off(t), isFalse);
      for (var i = 0; i < 5; i++) {
        recon.feed('GPSST {"src":"auto"}');
        await settle(t);
      }
      expect(cardVerbs(), ['sdfmt'], reason: 'once, not with every line');
      await gone(t);
    });

    testWidgets('a tap asks what is in now, then once whether to erase it; its progress, its end', (t) async {
      await open(t);
      await show(t);
      expect(find.text('No card in its slot'), findsOneWidget);
      await t.tap(row);
      await settle(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'nothing to format');
      // one was put in meanwhile
      recon.slot = exfat;
      await t.tap(row);
      await settle(t);
      expect(find.text('Format the card in the Recon?'), findsOneWidget);
      expect(find.textContaining('Everything on this 64 GB card goes, for good'), findsOneWidget);
      expect(find.text('Asking the Recon'), findsNothing, reason: 'it has answered');
      await t.tap(find.text('Cancel'));
      await settle(t);
      expect(recon.sent, isNot(contains('sdfmt yes')));
      expect(find.text('64 GB  ·  exFAT, which a Recon cannot read'), findsOneWidget);
      await t.tap(row);
      await settle(t);
      await t.tap(find.text('Format'));
      await settle(t);
      expect(cardVerbs().last, 'sdfmt yes');
      expect(find.text('Formatting it: 0%'), findsOneWidget);
      recon.feed('SDFMT {"state":"formatting","pct":42,"left_s":9}');
      await settle(t);
      expect(find.text('Formatting it: 42%, 9 s left'), findsOneWidget);
      expect(t.widget<LinearProgressIndicator>(find.byType(LinearProgressIndicator)).value, closeTo(0.42, 0.001));
      final asked = recon.sent.length;
      await t.tap(row);
      await settle(t);
      expect((recon.sent.length, find.byType(AlertDialog).evaluate().length), (asked, 0), reason: 'one at a time');
      recon.feed('SDFMT {"state":"done","card":"64 GB","s":12.4}');
      recon.feed('OK sdfmt: the 64 GB card is FAT32 now, called RECON, and in use (12.4 s, 32768 byte clusters, brought up again 0 times, 900 bytes of the task\'s stack left)');
      await settle(t);
      expect(find.text('Formatted: 64 GB, empty and ready'), findsOneWidget);
      expect(find.byType(LinearProgressIndicator), findsNothing);
      await gone(t);
    });

    testWidgets('what went wrong; a capture running; a card changed while the question stood open', (t) async {
      await open(t);
      recon.slot = good;
      await show(t);
      await t.tap(row);
      await settle(t);
      await t.tap(find.text('Format'));
      await settle(t);
      recon.feed('SDFMT {"state":"failed","why":"CARD PULLED OUT"}');
      recon.feed('ERR sdfmt: the card was pulled out (ESP_ERR_TIMEOUT, sector 8192, 900 bytes of the task\'s stack left)');
      await settle(t);
      expect(find.text('Not formatted: the card was pulled out'), findsOneWidget);
      // a capture runs: said, and nothing is asked
      recon.busy = 'CAPTURE RUNNING';
      await t.tap(row);
      await settle(t);
      expect(find.byType(AlertDialog), findsNothing);
      expect(find.textContaining('Not now, a capture is running. Stop it first'), findsOneWidget);
      // it begins while the question is open: the Recon refuses
      recon.busy = '';
      await t.tap(row);
      await settle(t);
      recon.busy = 'CAPTURE RUNNING';
      await t.tap(find.text('Format'));
      await settle(t);
      expect(find.textContaining('Not now, a capture is running. Stop it first'), findsOneWidget);
      // the question left open, and another card put in: it is not that one's to lose
      recon.busy = '';
      await t.tap(row);
      await settle(t);
      final yes = recon.sent.where((l) => l == 'sdfmt yes').length;
      now += 90;
      recon.slot = good.replaceFirst('64 GB', '256 GB');
      await t.tap(find.text('Format'));
      await settle(t);
      expect(recon.sent.where((l) => l == 'sdfmt yes').length, yes);
      expect(find.text('Not formatted: another card is in its slot now, 256 GB'), findsOneWidget);
      // a Recon that says nothing any more
      recon.knows = false;
      await t.tap(row);
      await settle(t);
      expect(find.text('Asking the Recon'), findsOneWidget);
      await t.pump(const Duration(seconds: 7));
      await settle(t);
      expect(find.text('The Recon did not answer: tap to ask again'), findsOneWidget);
      expect(off(t), isFalse);
      await gone(t);
    });

    testWidgets('firmware from before it says nothing: greyed, with what to do; a late word is taken', (t) async {
      await open(t);
      recon.knows = false;
      await show(t);
      expect(find.text('Asking the Recon'), findsOneWidget);
      now += 9;
      await t.pump(const Duration(seconds: 10));
      expect(find.text('This Recon\'s firmware does not format cards yet: update it first'), findsOneWidget);
      expect(off(t), isTrue);
      // a late word after all
      recon.feed('SDFMT {"state":"none"}');
      recon.feed('ERR sdfmt: no card in the slot');
      await settle(t);
      expect(find.text('No card in its slot'), findsOneWidget);
      expect(off(t), isFalse);
      await gone(t);
    });

    testWidgets('nothing is cut short on a small phone, with large text', (t) async {
      await open(t);
      recon.slot = '"card":"1.5 TB","bytes":1,"on":"FAT32","mounted":false';
      await show(t, w: 320, scale: 1.3);
      for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
        expect(p.didExceedMaxLines, isFalse, reason: p.text.toPlainText());
      }
      expect(t.takeException(), isNull);
      await gone(t);
    });
  });
}
