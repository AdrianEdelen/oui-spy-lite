// An FPV detection opens its transmitter's page (views/fpv_detail.dart), wherever it is listed,
// not the device page (an FPV find has no MAC: the device page had nothing for it but dashes;
// the user, 2026-11-25: "if we drill into the detection it dont have much"). The page says what
// it is (its name, channel, frequency, band), its signal and when it was last heard, its finds
// and the node that heard them; Delete takes every find on the channel; a long press on its row
// in Detect does too; Watch live goes to the FPV tab tuned to it.
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart' show C5Gate;
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/fpv_detail.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

late Model m;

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

Future<void> _app(WidgetTester t) async {
  t.view.physicalSize = const Size(412 * 3, 2400 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load();
  App.I = App.forTest(m, st, Dashboard(m, st));
  m.ingestFleet({
    'nodes': [
      {'id': '49709C', 'alias': 'Recon', 'online': true, 'age': 1},
    ],
  }, notify: false);
  final f = Fpv.I;
  f.dets.clear();
  f.contacts.clear();
  f.snaps.clear();
}

double get _now => DateTime.now().millisecondsSinceEpoch / 1000;

/// Finds as the receiver makes them, newest first: two on B8, one on R1.
void _finds() {
  final b8 = fpvChannelIndex('B8'), r1 = fpvChannelIndex('R1');
  Fpv.I.dets.addAll([
    FpvDet(ts: _now - 3, mhz: fpvMhz[b8], channel: b8, level: 0.66, node: '49709C'),
    FpvDet(ts: _now - 300, mhz: fpvMhz[r1], channel: r1, level: 0.4, node: '49709C'),
    FpvDet(ts: _now - 600, mhz: fpvMhz[b8], channel: b8, level: 0.9, node: '49709C'),
  ]);
}

/// Pages and sheets in place (a live transmitter's dot pulses for ever: never settles).
Future<void> _settle(WidgetTester t) async {
  await t.pump();
  await t.pump(const Duration(milliseconds: 600));
}

/// A page with one button that opens [mac] the way every list does.
Widget _opener(String mac) => MaterialApp(
  theme: buildTheme(),
  home: Scaffold(
    body: Builder(builder: (c) => Center(child: TextButton(onPressed: () => openDevice(c, mac), child: const Text('open')))),
  ),
);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  setUpAll(_fonts);

  testWidgets('an FPV detection opens its transmitter’s page with what was heard of it, not the device page’s dashes', (t) async {
    await _app(t);
    _finds();
    await t.pumpWidget(_opener('FPV B8'));
    await t.tap(find.text('open'));
    await _settle(t);
    expect(find.byType(FpvDetail), findsOneWidget);
    expect(find.byType(DeviceDetail), findsNothing);
    expect(t.widget<Text>(find.byKey(const ValueKey('fpv-title'))).data, 'FPV B8');
    expect(find.textContaining('5866 MHz'), findsWidgets);
    expect(find.textContaining('Boscam B'), findsWidgets);
    expect(t.widget<Text>(find.byKey(const ValueKey('fpv-signal'))).data, '66%'); // the newest find's
    expect(t.widget<Text>(find.byKey(const ValueKey('fpv-last'))).data, 'now');
    expect(find.text('ON THE AIR'), findsWidgets); // its tag, and its section
    expect(find.text('strongest 90%'), findsOneWidget);
    expect(find.text('Recon'), findsWidgets); // heard by
    expect(find.byType(FpvDetRow), findsNWidgets(2), reason: 'B8’s finds only');
    expect(find.text('-'), findsNothing);
  });

  testWidgets('its name shows when it has one; Delete takes every find on the channel and closes the page', (t) async {
    await _app(t);
    _finds();
    m.ingestAliases({'FPV B8': 'my 5 inch'}, fromDash: false); // as a rename lands in the model
    await t.pumpWidget(_opener('FPV B8'));
    await t.tap(find.text('open'));
    await _settle(t);
    expect(t.widget<Text>(find.byKey(const ValueKey('fpv-title'))).data, 'my 5 inch');
    await t.tap(find.text('DELETE'));
    await _settle(t);
    expect(find.textContaining('Every find on B8 goes'), findsOneWidget);
    await t.tap(find.text('Delete this detection'));
    await _settle(t);
    expect(Fpv.I.dets.map((d) => fpvChannelName(d.channel)), ['R1']);
    expect(find.byType(FpvDetail), findsNothing, reason: 'the page closed with nothing left to show');
    await t.pump(const Duration(seconds: 2)); // the finds' save
  });

  testWidgets('a long press on the FPV detection in Detect deletes its channel’s finds', (t) async {
    await _app(t);
    _finds();
    final det = allDetections(m).firstWhere((d) => d.mac == 'FPV B8');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: DetRow(det))));
    await t.longPress(find.byType(DetRow));
    await _settle(t);
    expect(find.textContaining('Every find on B8 goes'), findsOneWidget);
    await t.tap(find.text('Delete this detection'));
    await _settle(t);
    expect(Fpv.I.dets.where((d) => fpvChannelName(d.channel) == 'B8'), isEmpty);
    expect(allDetections(m).where((d) => d.mac == 'FPV B8'), isEmpty);
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('a find’s row in the Drones tab or the Feed opens the page; Watch live asks for the FPV tab', (t) async {
    await _app(t);
    _finds();
    C5Gate.I.value = true;
    final d = Fpv.I.dets.first;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: FpvDetRow(d))));
    await t.tap(find.byType(FpvDetRow));
    await _settle(t);
    expect(find.byType(FpvDetail), findsOneWidget);
    int? asked;
    void l() => asked ??= fpvWatchAsked.value;
    fpvWatchAsked.addListener(l);
    addTearDown(() => fpvWatchAsked.removeListener(l));
    await t.tap(find.text('WATCH LIVE'));
    await _settle(t);
    expect(asked, d.channel);
    expect(Fpv.I.enabled, isTrue);
    expect(find.byType(FpvDetail), findsNothing, reason: 'back to the tabs');
    Fpv.I.setEnabled(false);
    await t.pump(const Duration(seconds: 2));
  });
}
