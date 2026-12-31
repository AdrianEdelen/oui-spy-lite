// Board > Mesh on a Recon: its fleet key from the phone, the same tile as an OUI SPY's (a new
// random key or one typed into a masked field, sent quietly, its status as the board says it), and
// nothing else of its mesh. The Recon is the fleet's home: no mesh switch and no channel here, and
// nothing that changes its mesh, role or channel, nor a restart, ever goes to it from this group
// (the key comes into use at once: rb_mesh.cpp rbmesh_set_key).
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fleet_key.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;
import 'ouispy_board_test.dart' show reconTlm;

/// A board reached through the dashboard, not on this phone's own link.
class _Dash implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  @override
  String get label => 'dash';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

void main() {
  late Model m;
  late FakeLink link;
  final said = <String>[];

  setUp(() {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    said.clear();
    m.toasts.listen(said.add);
    link = FakeLink();
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  // the Recon on this phone's Bluetooth, its status saying [cfg] of its fleet key
  LocalMesh onPhone({Map<String, dynamic>? cfg, String tlm = reconTlm}) {
    final mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    Board.I.attach(mesh);
    Board.I.feed(tlm);
    if (cfg != null) m.nodes['49709C'] = FleetNode({'id': '49709C', 'cfg': {'node': '49709C', ...cfg}});
    return mesh;
  }

  Future<void> show(WidgetTester t) async {
    // tall enough that the whole page is built (a list builds what is near the screen)
    t.view.physicalSize = const Size(412 * 3, 8000 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    expect(Board.I.family, BoardFamily.recon);
    expect(Board.I.ouiSpy, isFalse);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BoardBody())));
    await t.pump(const Duration(milliseconds: 50));
  }

  Future<void> done(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 3));
  }

  final group = find.byWidgetPredicate((w) => w is Group && w.title == 'Mesh');
  // what the key, its mesh or a restart sends (the page asks the Recon other things as it opens)
  bool meshLine(String l) => l.startsWith('meshkey') || l.startsWith('mesh ') || l == 'reboot' || l == 'status';

  testWidgets('a Recon: a Mesh group with the fleet key alone, no mesh switch and no channel, its status as the Recon says it', (t) async {
    onPhone(cfg: {'key': 1, 'kfp': 'C0FFEE42'});
    await show(t);
    expect(group, findsOneWidget);
    final tiles = find.descendant(of: group, matching: find.byType(Tile));
    expect(tiles, findsOneWidget, reason: 'the fleet key, nothing else');
    expect(t.widget<Tile>(tiles).title, 'Fleet key');
    expect(t.widget<Tile>(tiles).off, isFalse);
    expect(find.descendant(of: group, matching: find.byType(Switch)), findsNothing);
    expect(find.text("On the fleet's mesh"), findsNothing);
    expect(find.textContaining('the same as the fleet\'s home'), findsNothing, reason: 'no channel picker');
    expect(find.text("Set (fingerprint C0FFEE42): the same as every node's, or it hears nothing"), findsOneWidget);
    await done(t);
  });

  testWidgets('its status: none, weak, and asking before it has said', (t) async {
    onPhone(cfg: {'key': 0});
    await show(t);
    expect(find.text("None: the fleet's frames cannot be read without it"), findsOneWidget);
    m.nodes['49709C'] = FleetNode({'id': '49709C', 'cfg': {'node': '49709C', 'key': 1, 'kfp': 'C0FFEE42', 'kweak': 1}});
    Board.I.feed('RST {"node":"49709C","role":"home","mode":"scan","ch":4,"key":1,"kfp":"C0FFEE42","kweak":1,"fw":"Dec07 17:22:17R"}');
    await t.pump(const Duration(milliseconds: 300));
    expect(find.textContaining('Set (fingerprint C0FFEE42), weak: a typed key can be guessed'), findsOneWidget);
    m.nodes.remove('49709C');
    Board.I.feed(reconTlm);
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Asking the board...'), findsOneWidget);
    await done(t);
  });

  testWidgets('a typed key: masked, sent to the Recon quietly, then its status asked; never its mesh, channel or a restart', (t) async {
    final mesh = onPhone(cfg: {'key': 0}, tlm: reconTlm.replaceFirst('"mstate":"on"', '"mstate":"nokey"'));
    await show(t);
    await t.tap(find.text('Fleet key'));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('New random key'), findsOneWidget);
    await t.tap(find.text('Type a key'));
    await t.pump(const Duration(milliseconds: 300));
    expect(t.widget<TextField>(find.byType(TextField)).obscureText, isTrue);
    const typed = 'correcthorsebatterystaple'; // weak: the board counts it so too
    await t.enterText(find.byType(TextField), typed);
    await t.tap(find.text('Save'));
    await t.pump(const Duration(milliseconds: 700));
    expect(link.sent.where(meshLine), ['meshkey $typed', 'status'], reason: 'never its mesh, channel or a restart');
    expect(mesh.console.ring.where((c) => c.line.contains(typed)), isEmpty, reason: 'the key never goes into the console');
    expect(said, ['Fleet key set. It is weak: a random one cannot be guessed']);
    await done(t);
  });

  testWidgets('a new random key: the one shown is the one sent, and a strong one says nothing more', (t) async {
    onPhone(cfg: {'key': 1, 'kfp': 'C0FFEE42'});
    await show(t);
    await t.tap(find.text('Fleet key'));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.text('New random key'));
    await t.pump(const Duration(milliseconds: 300));
    final shown = t.widget<SelectableText>(find.descendant(of: find.byType(AlertDialog), matching: find.byType(SelectableText))).textSpan!.toPlainText();
    expect(isMadeFleetKey(shown), isTrue);
    expect(find.textContaining('cannot hear Recon'), findsOneWidget);
    await t.tap(find.text('Set'));
    await t.pump(const Duration(milliseconds: 700));
    expect(link.sent.where(meshLine), ['meshkey $shown', 'status']);
    expect(said, isEmpty);
    await done(t);
  });

  testWidgets('a key that is not one: said so, nothing sent', (t) async {
    onPhone(cfg: {'key': 0});
    await show(t);
    await t.tap(find.text('Fleet key'));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.text('Type a key'));
    await t.pump(const Duration(milliseconds: 300));
    await t.enterText(find.byType(TextField), 'short');
    await t.tap(find.text('Save'));
    await t.pump(const Duration(milliseconds: 700));
    expect(link.sent.where(meshLine), isEmpty);
    expect(said, ['A fleet key is 8 to 63 characters, no spaces']);
    await done(t);
  });

  testWidgets('a Recon reached through the dashboard: the key is not sent, and the app says so (never that it is set)', (t) async {
    final dash = _Dash();
    Board.I.attach(dash);
    Board.I.feed(reconTlm);
    await show(t);
    await t.tap(find.text('Fleet key'));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.text('Type a key'));
    await t.pump(const Duration(milliseconds: 300));
    await t.enterText(find.byType(TextField), 'correcthorsebatterystaple');
    await t.tap(find.text('Save'));
    await t.pump(const Duration(milliseconds: 700));
    expect(dash.sent.where(meshLine), isEmpty, reason: 'no key, and no status asked as if one were set');
    expect(said, ['Fleet key not sent: the Recon is not linked to this phone by USB or Bluetooth']);
    await done(t);
  });
}
