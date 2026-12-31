// PCAP > Probes, Explore (views/probes_view.dart): a few hundred devices and some 150 networks
// on a phone-sized screen. Networks with their makers, wardrive matches and the devices asking
// (a few, or all); devices with every network they asked for, their maker and what is known of
// them; each sorted every way; filtered; scrolled inside the page (the page takes over at the
// panel's ends); large text; and empty. With PROBES_PNG_DIR set, each state is saved there as
// a PNG in the app's own fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/probe_intel.dart';
import 'package:ouispy_mesh/data/probe_ranks.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/probes_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';

final _shot = GlobalKey();

/// The app's fonts (Inter, JetBrains Mono, Phosphor), so text is drawn as on the phone.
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

const _common = [
  'xfinitywifi', 'attwifi', 'Starbucks WiFi', 'Google Starbucks', 'Spectrum WiFi', 'CableWiFi', 'Boingo Hotspot',
  'McDonalds Free WiFi', 'linksys', 'NETGEAR', 'Panera', 'Target Guest Wi-Fi', 'Walmart WiFi', 'eduroam', 'Marriott_GUEST',
  'Hilton Honors', 'HolidayInn_Guest', 'Delta WiFi', 'United_Wi-Fi', 'SFO FREE WIFI', '_Free_Airport_WiFi', 'AmtrakConnect',
  'BART WiFi', 'dlink', 'default', 'HOME', 'Home WiFi', 'iPhone', 'AndroidAP', 'DIRECT-roku-284', 'Chromecast0847.b',
  'HP-Print-B4-LaserJet 1102', 'DIRECT-7E-HP OfficeJet 3830', 'ESP_3A9F21', 'Ring Setup 3f', 'Tesla Service', 'Kids WiFi',
  'Guest', 'Office', 'Pretty Fly for a Wi-Fi (5 GHz)', 'FBI Surveillance Van 4', 'The LAN Before Time', 'Abraham Linksys',
  'Starlink', 'eero', 'Orbi53', 'Costco Wi-Fi', 'Whole Foods Market', 'Peets Coffee', 'Dunkin Guest', 'Public Library Free',
  'Hotel_Guest_5G', 'CityOfSantaCruz_Free', 'Visitor Wi-Fi', 'GoGoInflight', 'JetBlue Fly-Fi',
];

/// A few hundred devices asking for some 150 networks: a handful asked for by many, a long
/// tail by one or two; most devices name a few, some a long saved list; most addresses
/// randomised. Times are around now.
Probes _db({int devices = 320, int seed = 7}) {
  final rnd = math.Random(seed);
  String hex(int n) => List.generate(n, (_) => rnd.nextInt(16).toRadixString(16)).join().toUpperCase();
  final names = <String>{..._common};
  while (names.length < 150) {
    names.add(switch (rnd.nextInt(8)) {
      0 => 'NETGEAR${10 + rnd.nextInt(89)}',
      1 => 'TP-Link_${hex(4)}',
      2 => 'Verizon_${hex(6)}',
      3 => 'ATT${hex(4)}',
      4 => 'Linksys${10000 + rnd.nextInt(89999)}',
      5 => 'MySpectrumWiFi${hex(2)}-2G',
      6 => 'HOME-${hex(4)}',
      _ => 'SpectrumSetup-${hex(2)}',
    });
  }
  final list = names.toList();
  // popularity falls off with rank
  final w = [for (var i = 0; i < list.length; i++) 1 / math.pow(i + 1, 0.75)];
  final sum = w.fold<double>(0, (a, b) => a + b);
  String pick() {
    var x = rnd.nextDouble() * sum;
    for (var i = 0; i < list.length; i++) {
      x -= w[i];
      if (x <= 0) return list[i];
    }
    return list.last;
  }

  const ouis = ['F0:18:98', 'A4:83:E7', '8C:F5:A3', '3C:28:6D', '7C:B2:7D', 'B8:27:EB', '00:1A:11', 'DC:A6:32'];
  final p = Probes(persist: false);
  final now = DateTime.now().millisecondsSinceEpoch / 1000;
  for (var i = 0; i < devices; i++) {
    final mac = rnd.nextDouble() < 0.62
        ? '${((rnd.nextInt(64) << 2) | 2).toRadixString(16).padLeft(2, '0').toUpperCase()}:${List.generate(5, (_) => hex(2)).join(':')}'
        : '${ouis[rnd.nextInt(ouis.length)]}:${List.generate(3, (_) => hex(2)).join(':')}';
    final roll = rnd.nextDouble();
    final k = roll < 0.3 ? 0 : (roll < 0.7 ? 1 + rnd.nextInt(2) : (roll < 0.9 ? 3 + rnd.nextInt(3) : (roll < 0.98 ? 6 + rnd.nextInt(7) : 15 + rnd.nextInt(16))));
    final heard = now - (rnd.nextDouble() < 0.1 ? rnd.nextDouble() * 50 : rnd.nextDouble() * 3 * 3600);
    final asks = <String>{};
    while (asks.length < k) {
      asks.add(pick());
    }
    final heardAt = <(String, double)>[];
    for (final s in asks) {
      final times = 1 + (rnd.nextDouble() < 0.3 ? rnd.nextInt(24) : rnd.nextInt(3));
      for (var t = 0; t < times; t++) {
        // its latest ask for each name close to when it was last heard
        heardAt.add((s, heard - rnd.nextDouble() * (t == 0 ? 40 : 900)));
      }
    }
    for (var t = 0; t < 1 + rnd.nextInt(5); t++) {
      heardAt.add(('', heard - rnd.nextDouble() * 900));
    }
    heardAt.add(('', heard)); // its last probe
    // in the order they were heard, as from the Recon
    for (final (s, ts) in heardAt..sort((x, y) => x.$2.compareTo(y.$2))) {
      p.add(mac, s, -38 - rnd.nextInt(55), ts);
    }
  }
  return p;
}

/// The Probes page as PCAP shows it: the Packets | Probes switch, then the section, in a page
/// that scrolls, following the shared search the way CaptureView does. [text]: the phone's
/// text size.
Widget _page(Probes p, {ScrollController? sc, double text = 1, ProbeKnown Function(String mac)? know, ProbeMapped? mapped}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: RepaintBoundary(
    key: _shot,
    child: Scaffold(
      backgroundColor: C.bg,
      body: ValueListenableBuilder<String>(
        valueListenable: searchQuery,
        builder: (_, q, _) => ListView(
          controller: sc,
          padding: const EdgeInsets.only(bottom: 16),
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 6),
              child: Seg<int>(items: const [(0, 'Packets'), (1, 'Probes')], value: 1, onChanged: (_) {}),
            ),
            ProbesView(q: q.trim().toLowerCase(), probes: p, know: know, mapped: mapped),
            // the page goes on under the panel (room to hand a drag on to)
            const SizedBox(height: 600),
          ],
        ),
      ),
    ),
  ),
);

Future<void> _phone(WidgetTester t) async {
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
  searchQuery.value = '';
  addTearDown(() => searchQuery.value = '');
  ProbeBoard.reset();
  addTearDown(ProbeBoard.reset);
  if (_pngDir != null) debugDisableShadows = false; // the bars' glow, as on the phone
}

final _pngDir = Platform.environment['PROBES_PNG_DIR'];

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.pump(const Duration(milliseconds: 400));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// Gone, with every timer run out (the probe database's, the scrollbar's, the ages').
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 2));
  debugDisableShadows = true;
}

/// [f] inside the board (the readouts and the list below say some of the same things).
Finder _board(Finder f) => find.descendant(of: find.byType(ProbeBoard), matching: f);

Finder get _panel => find.descendant(of: find.byType(ProbeBoard), matching: find.byType(ListView));
ScrollPosition _inner(WidgetTester t) => t
    .state<ScrollableState>(find.descendant(of: find.byType(ProbeBoard), matching: find.byWidgetPredicate((w) => w is Scrollable && w.axisDirection == AxisDirection.down)))
    .position;

/// [s] as the cards print a fact: one piece, its spaces not breakable.
String _nb(String s) => s.replaceAll(' ', '\u00A0');

/// A network chip's text: its name, and how many times when more than once.
String _chip(String name, int times) => times > 1 ? '$name  ${times}x' : name;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(() async {
    await _fonts();
    await Lookup.I.load();
  });

  testWidgets('networks: each with its devices asking, their makers and the wardrives; a card shows them all; sorted every way', (t) async {
    await _phone(t);
    final p = _db();
    final ranked = rankNetworks(p.devices.values);
    final top = ranked.list.first;
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    final mapped = ProbeMapped((names) async => {if (names.contains(top.ssid)) top.ssid: (14, now - 2 * 86400)});
    await t.pumpWidget(_page(p, mapped: mapped));
    await t.pump(const Duration(milliseconds: 400));
    await t.pumpAndSettle();
    expect(ranked.total, inInclusiveRange(120, 150));
    expect(find.text('${ranked.total} NETWORKS'), findsOneWidget);
    expect(_board(find.text(top.ssid)), findsOneWidget);
    expect(find.text('Asked ${top.times} times'), findsOneWidget);
    // its first three askers, each with its maker or RANDOM, without opening anything
    final askers = askersOf(top);
    for (final d in askers.take(3)) {
      expect(_board(find.textContaining(d.mac)), findsWidgets);
    }
    expect(find.text('SHOW ALL ${askers.length}'), findsOneWidget);
    final sum = NetSummary(top);
    expect(find.textContaining('MAKERS  ${sum.makers.first.$1}\u00A0${sum.makers.first.$2}'), findsOneWidget);
    expect(find.textContaining(_nb('${sum.random} RANDOM ADDRESSES')), findsOneWidget);
    expect(find.text('ON YOUR WARDRIVES  14 access points, ${_nb('last heard 2d ago')}'), findsOneWidget);
    // built as they come into the panel: the tail is not
    expect(find.text(ranked.list.last.ssid), findsNothing);
    await _snap(t, 'networks');

    // the card shows every device asking, and fewer again
    await t.tap(find.text('SHOW ALL ${askers.length}'));
    await t.pumpAndSettle();
    expect(_board(find.textContaining(askers[3].mac)), findsWidgets);
    expect(find.text('SHOW FEWER'), findsOneWidget);
    await _snap(t, 'network-all');
    // scrolled down the panel to the end of its devices, and closed there: the card's top
    // comes back into the panel, not left above it
    final inner = _inner(t);
    inner.jumpTo(t.getTopLeft(find.text('SHOW FEWER')).dy - t.getTopLeft(_panel).dy + inner.pixels - 100);
    await t.pump();
    expect(inner.pixels, greaterThan(500));
    await t.tap(find.text('SHOW FEWER'));
    await t.pumpAndSettle();
    expect(find.text('SHOW ALL ${askers.length}'), findsOneWidget);
    expect(inner.pixels, 0);
    expect(_board(find.text(top.ssid)), findsOneWidget);

    // sorted: A to Z, asked the most, asked for last
    for (final (label, by) in [('A-Z', NetSort.name), ('ASKED', NetSort.asked), ('RECENT', NetSort.recent)]) {
      await t.tap(_board(find.text(label)));
      await t.pumpAndSettle();
      final first = rankNetworks(p.devices.values, '', by).list.first;
      expect(_board(find.text(first.ssid)), findsOneWidget, reason: label);
      expect(t.getTopLeft(_board(find.text(first.ssid))).dy, lessThan(t.getTopLeft(find.text('MOST DEVICES')).dy + 120), reason: '$label: first');
    }
    await _snap(t, 'networks-recent');
    await _done(t);
  });

  testWidgets('devices: every network each asked for at a glance, its maker; a network filters; sorted every way', (t) async {
    await _phone(t);
    final p = _db();
    await t.pumpWidget(_page(p));
    await t.pump(const Duration(milliseconds: 400));
    await t.tap(_board(find.text('DEVICES')));
    await t.pumpAndSettle();
    final ranked = rankDevices(p.devices.values, '', DevSort.networks, true);
    expect(ranked.total, p.devices.length);
    expect(find.text('${ranked.total} DEVICES'), findsOneWidget);
    final top = ranked.list.first;
    expect(_board(find.text(top.mac)), findsOneWidget);
    expect(_board(find.text('${top.ssids.length} networks')), findsWidgets);
    // every network it asked for, without opening it
    for (final (s, n) in namesOf(top)) {
      expect(_board(find.text(_chip(s, n))), findsWidgets, reason: s);
    }
    expect(find.text(makerOf(top.mac)), findsWidgets);
    await _snap(t, 'devices');

    // a network filters the page by it
    final (s0, n0) = namesOf(top).first;
    await t.tap(_board(find.text(_chip(s0, n0))).first);
    await t.pumpAndSettle();
    expect(searchQuery.value, s0);
    searchQuery.value = '';
    await t.pumpAndSettle();

    // sorted: by maker (a registered maker first), heard last, strongest, most probes
    for (final (label, by) in [('MAKER', DevSort.maker), ('RECENT', DevSort.recent), ('SIGNAL', DevSort.signal), ('PROBES', DevSort.probes)]) {
      await t.tap(_board(find.text(label)));
      await t.pumpAndSettle();
      final first = rankDevices(p.devices.values, '', by, true).list.first;
      expect(_board(find.text(first.mac)), findsOneWidget, reason: label);
      if (by == DevSort.maker) {
        expect(first.random, isFalse);
        expect(find.text(makerOf(first.mac)), findsWidgets);
        await _snap(t, 'devices-maker');
      }
    }
    await _done(t);
  });

  testWidgets('what is known of a device: its maker, your name for it, a detector match, the same networks as other MACs', (t) async {
    await _phone(t);
    const apple = 'F0:18:98:3C:11:A2', r1 = '42:46:5F:AE:83:2A', r2 = '4E:3F:DB:FF:89:4D', pi = 'B8:27:EB:10:20:30';
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    final p = Probes(persist: false);
    for (final (i, mac) in [apple, r1, r2].indexed) {
      p.add(mac, 'HomeNet', -50 - 5 * i, now - 300 + i, band: ProbeDev.band24);
      p.add(mac, 'Office 5G', -48 - 5 * i, now - 200 + i, band: ProbeDev.band5);
    }
    p.add(pi, '', -70, now - 3600, band: ProbeDev.band24);
    final mapped = ProbeMapped((names) async => {'HomeNet': (1, now - 5 * 86400)});
    ProbeKnown know(String mac) => switch (mac) {
      apple => (alias: 'Office laptop', detected: ''),
      pi => (alias: '', detected: 'Raspberry Pi camera'),
      _ => (alias: '', detected: ''),
    };
    await t.pumpWidget(_page(p, know: know, mapped: mapped));
    await t.pump(const Duration(milliseconds: 400));
    await t.tap(_board(find.text('DEVICES')));
    await t.pumpAndSettle();
    expect(makerOf(apple).toLowerCase(), contains('apple'));
    expect(find.text(makerOf(apple)), findsOneWidget);
    expect(find.text('Random address, maker hidden'), findsNWidgets(2));
    expect(find.text('Office laptop'), findsOneWidget);
    expect(find.text('Raspberry Pi camera'), findsOneWidget);
    expect(find.text('SAME 2 NETWORKS AS 2 OTHER MACS'), findsNWidgets(3));
    expect(find.textContaining(_nb('2.4 + 5 GHz')), findsNWidgets(3));
    expect(find.text('Asks for any network, never one by name'), findsOneWidget);
    await _snap(t, 'device-intel');

    await t.tap(_board(find.text('NETWORKS')));
    await t.pumpAndSettle();
    expect(find.text('MAKERS  ${shortMaker(makerOf(apple))}\u00A01'), findsNWidgets(2));
    expect(find.textContaining(_nb('2 RANDOM ADDRESSES')), findsNWidgets(2));
    expect(find.text('ON YOUR WARDRIVES  1 access point, ${_nb('last heard 5d ago')}'), findsOneWidget);
    expect(find.textContaining('${shortMaker(makerOf(apple))}  '), findsNothing);
    await _snap(t, 'network-intel');
    await _done(t);
  });

  testWidgets('the panel scrolls on its own; at its ends the page goes on', (t) async {
    await _phone(t);
    final p = _db();
    final page = ScrollController();
    addTearDown(page.dispose);
    await t.pumpWidget(_page(p, sc: page));
    await t.pump(const Duration(milliseconds: 400));
    final inner = _inner(t);
    expect(inner.maxScrollExtent, greaterThan(1000));

    // a drag in the panel moves the panel, not the page
    await t.dragFrom(t.getCenter(_panel), const Offset(0, -240));
    await t.pumpAndSettle();
    expect(inner.pixels, greaterThan(150));
    expect(page.offset, 0);
    await _snap(t, 'networks-scrolled');

    // near the panel's end, the rest of the drag goes to the page
    inner.jumpTo(inner.maxScrollExtent - 40);
    await t.pump();
    await t.dragFrom(t.getCenter(_panel), const Offset(0, -300));
    await t.pumpAndSettle();
    expect(inner.pixels, inner.maxScrollExtent);
    expect(page.offset, greaterThan(150));
    final paged = page.offset;

    // back the other way the panel scrolls first; the page stays
    await t.dragFrom(t.getCenter(_panel), const Offset(0, 200));
    await t.pumpAndSettle();
    expect(inner.pixels, lessThan(inner.maxScrollExtent - 100));
    expect(page.offset, paged);

    // a fling that runs into the panel's end on its way carries on down the page (the drag
    // itself stops short of the end)
    inner.jumpTo(inner.maxScrollExtent - 300);
    page.jumpTo(0);
    await t.pump();
    await t.flingFrom(t.getCenter(_panel), const Offset(0, -100), 4000);
    await t.pumpAndSettle();
    expect(inner.pixels, inner.maxScrollExtent);
    expect(page.offset, greaterThan(50));

    // let go at the end while flicking on: the page takes the fling, past what the drag moved
    page.jumpTo(0);
    await t.pump();
    await t.flingFrom(t.getCenter(_panel), const Offset(0, -100), 3000);
    await t.pumpAndSettle();
    expect(page.offset, greaterThan(150));

    // at the panel's top, pulling down brings the page back up
    inner.jumpTo(0);
    page.jumpTo(200);
    await t.pump();
    await t.dragFrom(t.getCenter(_panel), const Offset(0, 150));
    await t.pumpAndSettle();
    expect(inner.pixels, 0);
    expect(page.offset, lessThan(100));

    // both at the top: nothing moves (the panel stretches), nothing breaks
    page.jumpTo(0);
    await t.pump();
    await t.dragFrom(t.getCenter(_panel), const Offset(0, 200));
    await t.pumpAndSettle();
    expect(inner.pixels, 0);
    expect(page.offset, 0);
    await _done(t);
  });

  testWidgets('large text: the cards grow with it and nothing runs over', (t) async {
    await _phone(t);
    final p = _db();
    await t.pumpWidget(_page(p, text: 1.5));
    await t.pump(const Duration(milliseconds: 400));
    await t.pumpAndSettle();
    expect(find.text('SHOW ALL ${askersOf(rankNetworks(p.devices.values).list.first).length}'), findsOneWidget);
    await _snap(t, 'large-text');
    await t.tap(_board(find.text('DEVICES')));
    await t.pumpAndSettle();
    await _snap(t, 'large-text-devices');
    await _done(t);
  });

  testWidgets('empty: nothing heard yet, then nothing matching the search', (t) async {
    await _phone(t);
    await t.pumpWidget(_page(Probes(persist: false)));
    await t.pump();
    expect(find.text('No network asked for yet'), findsOneWidget);
    expect(find.text('0 NETWORKS'), findsOneWidget);
    await _snap(t, 'empty');
    await t.tap(_board(find.text('DEVICES')));
    await t.pumpAndSettle();
    expect(find.text('No device heard asking yet'), findsOneWidget);

    await t.pumpWidget(_page(_db(devices: 40)));
    await t.pump(const Duration(milliseconds: 400));
    searchQuery.value = 'no such network';
    await t.pumpAndSettle();
    expect(find.text('Nothing matches'), findsOneWidget);
    await _snap(t, 'no-match');
    await _done(t);
  });
}
