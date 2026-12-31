// Board > Mesh on an OUI SPY, before the board has said its mesh channel: the app took it to be on
// channel 4, and turning the mesh on from there moved the board to channel 4. The firmware's
// default is 6 (oui_mesh mesh.cpp mesh_loadConfig: "mesh_ch" 6, and the Recon's firmware on an
// OUI SPY loads the same). The channel is now the board's own (its `mesh` answer, else what its
// telemetry says it is on), else that default.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'ouispy_board_test.dart' show blueTlm;

class _Board implements Backend {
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
  late _Board board;
  setUp(() {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    board = _Board();
    Board.I.attach(board);
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  // an OUI SPY on the Recon's firmware that has not said its channel
  Future<void> show(WidgetTester t) async {
    t.view.physicalSize = const Size(412 * 3, 8000 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    board.console.add(blueTlm.replaceFirst('"app":"foxhunter"', '"app":""').replaceFirst('"ch":4,', ''));
    await t.pump(const Duration(milliseconds: 300));
    expect(Board.I.ouiSpy, isTrue);
    expect(Board.I.meshCh, isNull, reason: 'it has not said its channel');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BoardBody())));
    await t.pump(const Duration(milliseconds: 50));
  }

  testWidgets("not said yet: the firmware's default channel, and the switch sends that channel, not another", (t) async {
    await show(t);
    expect(meshDefaultChannel, 6);
    expect(find.text("Channel 6: the same as the fleet's home"), findsOneWidget);
    final on = find.descendant(of: find.ancestor(of: find.text("On the fleet's mesh"), matching: find.byType(Tile)), matching: find.byType(Switch));
    await t.tap(on);
    await t.pump(const Duration(milliseconds: 500));
    expect(board.sent.where((l) => l.startsWith('mesh ')), [matches(RegExp(r'^mesh [01] remote 6$'))]);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 3));
  });

  testWidgets('its telemetry on the fleet says its channel: that one', (t) async {
    m.ingestFleet({
      'nodes': [
        {'id': '759A74', 'online': true, 'age': 1, 'cfg': {'ch': 3}},
      ],
    }, src: 'ble');
    await show(t);
    expect(find.text("Channel 3: the same as the fleet's home"), findsOneWidget);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 3));
  });
}
