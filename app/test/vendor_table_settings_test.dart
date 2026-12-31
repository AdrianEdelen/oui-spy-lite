// Settings > Vendor table (views/vendor_table.dart): the table's counts, where from and its date,
// in Settings itself; Update, which runs only on a tap, says how it goes in plain words on the
// page (nothing pops up, nothing asks first), and on success the page shows the new table.
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/lookup_table.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

void _app() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
}

void _phone(WidgetTester t) {
  t.view.physicalSize = const Size(412 * 2.625, 2400 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
}

Finder get _list => find.byType(Scrollable).first;

Future<void> _to(WidgetTester t, Finder f) async {
  await t.scrollUntilVisible(f, 300, scrollable: _list);
  await t.pump(const Duration(milliseconds: 300));
}

void _nothingCut(WidgetTester t) {
  for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
    expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
  }
}

const tiny = {'MA-L': 1, 'MA-M': 1, 'MA-S': 1, 'IAB': 1, 'companies': 1, 'uuids': 1, 'appearances': 1};
const _head = 'Registry,Assignment,Organization Name,Organization Address\r\n';

/// A made-up IEEE and SIG: a 24-bit parent split into a 28- and a 36-bit block.
MockClient _good(List<http.Request> asked) => MockClient((r) async {
  asked.add(r);
  final body = switch (r.url.path) {
    '/oui/oui.csv' => '${_head}MA-L,F0E1D2,IEEE Registration Authority,\r\nMA-L,9C8B7A,Plain Maker Inc.,\r\n',
    '/oui28/mam.csv' => '${_head}MA-M,F0E1D2A,Twenty Eight Ltd,\r\n',
    '/oui36/oui36.csv' => '${_head}MA-S,F0E1D2B5C,Thirty Six GmbH,\r\n',
    '/iab/iab.csv' => '${_head}IAB,F0E1D2C00,Old Block Co,\r\n',
    final p when p.endsWith('company_identifiers.yaml') => "  - value: 0x004C\n    name: 'Made Up Fruit, Inc.'\n",
    final p when p.endsWith('_uuids.yaml') => ' - uuid: 0x180F\n   name: Battery\n',
    final p when p.endsWith('appearance_values.yaml') => ' - category: 0x003\n   name: Watch\n',
    _ => null,
  };
  return body == null ? http.Response('not here', 404) : http.Response(body, 200);
});

/// Update's work runs to its end: its file written for real between frames.
Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 300 && Lookup.I.busy; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 5)));
    await t.pump();
  }
  expect(Lookup.I.busy, isFalse);
  await t.pump();
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late Directory tmp;
  late File kept;

  setUpAll(_fonts);
  setUp(() async {
    tmp = Directory.systemTemp.createTempSync('vendortable');
    kept = File('${tmp.path}/lookup.ldb');
    Lookup.file = () async => kept;
    Lookup.build = (i) async => buildLookupTable(i);
    Lookup.minimum = tiny;
    await Lookup.I.load();
  });
  tearDown(() {
    Lookup.client = http.Client.new;
    Lookup.I.status = '';
    Lookup.I.failed = false;
    tmp.deleteSync(recursive: true);
  });

  testWidgets("Settings shows the table's counts, where from and its date, and Update; nothing cut short", (t) async {
    final asked = <http.Request>[];
    Lookup.client = () => _good(asked);
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.text('Update'));
    final tb = Lookup.I.table!;
    final n = Lookup.count;
    expect(find.text('VENDOR TABLE'), findsOneWidget);
    expect(find.text('${n(tb.macBlocks)} blocks from IEEE: ${n(tb.ouis)} MA-L, ${n(tb.ouis28)} MA-M, ${n(tb.ouis36)} MA-S and IAB'), findsOneWidget);
    expect(find.text('${n(tb.companies)} companies, ${n(tb.uuids)} service UUIDs, ${n(tb.appearances)} appearances from the Bluetooth SIG'), findsOneWidget);
    expect(find.text('${ldbDay(tb.macDate!)}, came with the app'), findsOneWidget);
    expect(find.textContaining('Only when you tap here.'), findsOneWidget);
    _nothingCut(t);

    // a while on the page: nothing fetched until a tap
    await t.pump(const Duration(seconds: 5));
    expect(asked, isEmpty, reason: 'never on its own');
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('Update that fails: the reason on the page in red, no popup, the table as it was', (t) async {
    final asked = <http.Request>[];
    Lookup.client = () => MockClient((r) async {
      asked.add(r);
      return http.Response('I am a teapot', 418);
    });
    final before = Lookup.I.table;
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.text('Update'));
    await t.tap(find.text('Update'));
    await _settle(t);
    expect(asked.map((r) => r.url.host).toSet(), {'standards-oui.ieee.org', 'www.wireshark.org'});
    const why = "Not updated: standards-oui.ieee.org refused the download (HTTP 418); Wireshark's copy of the IEEE lists failed too: www.wireshark.org refused the download (HTTP 418).";
    final line = find.textContaining(why);
    expect(line, findsOneWidget);
    expect(t.widget<Text>(line).style?.color, C.red);
    expect(find.textContaining('stays in use.'), findsOneWidget);
    for (final popup in [Dialog, AlertDialog, SimpleDialog, BottomSheet, SnackBar]) {
      expect(find.byType(popup), findsNothing, reason: 'no $popup');
    }
    expect(identical(Lookup.I.table, before), isTrue);
    expect(kept.existsSync(), isFalse);
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('Update that works: progress while it runs, then the new table on the page, updated on this phone', (t) async {
    final asked = <http.Request>[];
    Lookup.client = () => _good(asked);
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.text('Update'));
    await t.tap(find.text('Update'));
    await t.pump();
    expect(Lookup.I.busy, isTrue);
    expect(find.text('Updating'), findsOneWidget, reason: 'while it runs');
    expect(find.byType(CircularProgressIndicator), findsOneWidget);
    await _settle(t);
    expect(asked, hasLength(8));
    expect(find.text('Updated: 5 MAC vendor blocks and 1 Bluetooth companies, in use now.'), findsOneWidget);
    expect(t.widget<Text>(find.textContaining('Updated:')).style?.color, C.green);
    expect(find.text('5 blocks from IEEE: 2 MA-L, 1 MA-M, 2 MA-S and IAB'), findsOneWidget);
    expect(find.textContaining('updated on this phone'), findsOneWidget);
    expect(find.byType(CircularProgressIndicator), findsNothing);
    expect(Lookup.I.vendor('F0:E1:D2:B5:C0:00'), 'Thirty Six GmbH');
    expect(kept.existsSync(), isTrue);
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
  });
}
