// Every map layer is keyless (no key, token or account), a layer whose provider came to
// want one is moved to the keyless layer that does its job, and every map says whose
// pictures it shows: the providers' own credit in the corner, Esri's with "Powered by
// Esri", all of it a tap away.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/tiles.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_view.dart' show MapCredit;
import 'package:shared_preferences/shared_preferences.dart';

// The hosts a layer may use: each serves its tiles with no key, token or account.
const _keyless = {'server.arcgisonline.com', 'basemap.nationalmap.gov', 'tile.openstreetmap.org', 'a.tile.opentopomap.org'};

List<MapLayer> _everyLayer() => [
  for (final l in mapLayers) ...shownLayers(l),
];

void main() {
  test('no layer needs a key, a token or an account', () {
    for (final l in _everyLayer()) {
      final u = Uri.parse(l.tile(1, 0, 0));
      expect(_keyless, contains(u.host), reason: l.id);
      expect(u.query, isEmpty, reason: '${l.id}: no key or token in the URL');
      expect(l.url.toLowerCase(), isNot(matches(RegExp('key|token|cartocdn|mapbox|thunderforest|stadia|maptiler'))), reason: l.id);
      expect(l.credit, isNotEmpty, reason: '${l.id} says whose tiles they are');
      expect(l.esri, u.host.endsWith('arcgisonline.com'), reason: l.id);
    }
    // a base layer's labels are a real layer, not the fallback
    for (final l in mapLayers) {
      if (l.labels != null) expect(layerById(l.labels!).id, l.labels, reason: l.id);
    }
  });

  test('retired layers move to the keyless layer that does their job', () {
    expect(layerById('carto-dark').id, 'esri-dark');
    expect(layerById('carto-light').id, 'esri-light');
    for (final e in retiredLayers.entries) {
      expect(mapLayers.where((l) => l.id == e.key), isEmpty, reason: '${e.key} is gone from the picker');
      expect(mapLayers.where((l) => l.id == e.value), hasLength(1), reason: '${e.key} has a replacement');
    }
    expect(currentLayerId('esri-topo'), 'esri-topo');
  });

  test('a saved CARTO pick loads as its replacement', () async {
    SharedPreferences.setMockInitialValues({'tileLayer': 'carto-light'});
    final s = Settings();
    await s.load();
    expect(s.tileLayer, 'esri-light');
  });

  test("OpenStreetMap and OpenTopoMap: no saving areas (their policies forbid prefetching)", () {
    for (final id in ['osm', 'opentopo']) {
      expect(layerById(id).bulk, isFalse, reason: id);
    }
  });

  test('the credit line names each provider once', () {
    // the dark map and its labels are the same providers
    expect(creditLine(layerById('esri-dark')), layerById('esri-dark').credit);
    // imagery with labels: the imagery's providers and the labels'
    final h = creditLine(layerById('esri-hybrid'));
    expect(h, contains('Vantor'));
    expect(h, contains('OpenStreetMap'));
  });

  testWidgets('the credit is on the map, follows the layer picked, and all of it is a tap away', (t) async {
    SharedPreferences.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    await t.pumpWidget(MaterialApp(
      theme: buildTheme(),
      home: Scaffold(
        body: SizedBox(
          width: 400,
          height: 300,
          child: FlutterMap(
            options: const MapOptions(initialCenter: LatLng(35.6, -82.5), initialZoom: 12),
            children: const [MapCredit()],
          ),
        ),
      ),
    ));

    expect(s.tileLayer, 'esri-sat');
    expect(find.textContaining('Powered by Esri'), findsOneWidget);
    expect(find.textContaining('Vantor'), findsOneWidget);
    await t.tap(find.textContaining('Powered by Esri'));
    await t.pumpAndSettle();
    expect(find.text('MAP DATA: SATELLITE'), findsOneWidget);
    expect(find.text('Powered by Esri'), findsOneWidget, reason: 'in the sheet too');
    expect(find.text('https://goto.arcgisonline.com/maps/World_Imagery'), findsOneWidget);
    Navigator.of(t.element(find.text('MAP DATA: SATELLITE'))).pop();
    await t.pumpAndSettle();

    // a new layer picked (the map's Layer sheet saves it): the same map's credit follows
    s.tileLayer = 'osm';
    await s.save();
    await t.pump();
    expect(find.text('© OpenStreetMap contributors'), findsOneWidget);
    expect(find.textContaining('Powered by Esri'), findsNothing);
    await t.tap(find.text('© OpenStreetMap contributors'));
    await t.pumpAndSettle();
    expect(find.text('https://www.openstreetmap.org/copyright'), findsOneWidget);
  });
}
