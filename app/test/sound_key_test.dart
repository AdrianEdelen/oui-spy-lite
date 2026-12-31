// The sound key from the phone: Board > Mesh > Fleet key gives the board's own key by sound (a
// Recon, or the OUI SPY build) to the Recon held next to it, or a Recon takes one, in a sheet that
// follows the board's SKEY lines (firmware skey_link.cpp; data/sound_key.dart, views/
// sound_key_view.dart). The key itself never comes into the app: only the verbs go out, and only
// fingerprints come back. The fingerprints here are made up.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sound_key.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/sound_key_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;
import 'ouispy_board_test.dart' show blueTlm, reconTlm;

/// A SKEY line as the board prints it (skey_link.cpp announce).
String skey({
  String role = 'give',
  String st = 'beep',
  String end = '',
  String fp = 'c0ffee42',
  String have = '00000000',
  int heard = 0,
  int gbtn = 0,
  int hears = 0,
  int ch = 4,
  int mch = 0,
  int left = 60,
  int joined = 0,
}) =>
    'SKEY {"role":"$role","st":"$st","end":"$end","fp":"$fp","have":"$have","heard":$heard,"gbtn":$gbtn,'
    '"hears":$hears,"ch":$ch,"mch":$mch,"left":$left,"joined":$joined}';

/// A board on a backend of its own, on a clock the test moves.
class _Plain implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  @override
  String get label => 'plain';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

void main() {
  group('the lines', () {
    test('a giver: its steps, its key\'s fingerprint (none for all zeros), what each says', () {
      final c = ReconCtl();
      expect(c.parse(skey(), 10), '', reason: 'read here, not a mode\'s line');
      final k = c.skey;
      expect(k.giving, isTrue);
      expect(k.running, isTrue);
      expect(k.fp, 'C0FFEE42');
      expect(k.have, '', reason: 'all zeros: no key');
      expect(k.steps, SoundKeyState.giveSteps);
      expect((k.stepAt, k.title, k.tone), (0, 'Giving', SoundKeyTone.going));
      expect(k.hint('OUI SPY'), contains('next to this OUI SPY'));
      c.parse(skey(st: 'check'), 11);
      expect((k.stepAt, k.title), (1, 'A Recon answered'));
      c.parse(skey(st: 'press'), 12);
      expect((k.stepAt, k.title), (1, 'Press Send'));
      expect(k.hint('OUI SPY'), contains("a short press of the OUI SPY's button"));
      expect(k.hint('Recon'), 'The other Recon says to press: Send gives it the key');
      c.parse(skey(st: 'send'), 13);
      expect((k.stepAt, k.title), (2, 'Sending the key'));
      c.parse(skey(st: 'done', end: 'given', left: 0), 14);
      expect(k.over, isTrue);
      expect(k.running, isFalse);
      expect((k.title, k.hint('OUI SPY'), k.tone), ('Key given', 'The other Recon has the key', SoundKeyTone.good));
      expect(k.leftAt(20), 0);
    });

    test('a taker: the key that came, set against its own; how it ended', () {
      final c = ReconCtl();
      final k = c.skey;
      c.parse(skey(role: 'take', st: 'listen', fp: '00000000', have: 'a1b2c3d4', left: 60), 100);
      expect((k.giving, k.stepAt, k.title, k.fp, k.have), (false, 0, 'Listening', '', 'A1B2C3D4'));
      expect(k.steps, SoundKeyState.takeSteps);
      expect(k.leftAt(103.5), 57);
      c.parse(skey(role: 'take', st: 'heard', fp: '00000000', heard: 1, gbtn: 1), 101);
      expect(k.title, 'Heard the giver', reason: 'an OUI SPY (it has a button, no microphone)');
      c.parse(skey(role: 'take', st: 'heard', fp: '00000000', heard: 1), 101);
      expect(k.title, 'Heard a Recon');
      c.parse(skey(role: 'take', st: 'press', fp: '00000000', heard: 1, gbtn: 1), 102);
      expect((k.stepAt, k.title), (3, "Press the giver's button"));
      c.parse(skey(role: 'take', st: 'ask', fp: 'c0ffee42', have: 'a1b2c3d4', heard: 1, mch: 6, left: 30), 103);
      expect((k.stepAt, k.title, k.tone), (4, 'Take this key?', SoundKeyTone.ask));
      expect(k.hint('Recon'), 'Same as on the giver? It replaces A1B2C3D4');
      c.parse(skey(role: 'take', st: 'ask', fp: 'c0ffee42', have: '00000000', heard: 1, mch: 6), 103);
      expect(k.hint('Recon'), 'Same as on the giver? The mesh then joins channel 6', reason: 'a Recon with no key yet');
      c.parse(skey(role: 'take', st: 'ask', fp: 'c0ffee42', have: 'c0ffee42', heard: 1, mch: 6), 103);
      expect((k.title, k.hint('Recon')), ('The same key', 'This Recon has it already'));
      c.parse(skey(role: 'take', st: 'done', end: 'taken', fp: 'c0ffee42', heard: 1, mch: 6, joined: 1), 104);
      expect((k.title, k.hint('Recon'), k.tone), ('Key set', 'The mesh is on it, channel 6', SoundKeyTone.good));
      c.parse(skey(role: 'take', st: 'done', end: 'taken', fp: 'c0ffee42', heard: 1, mch: 6), 104);
      expect((k.title, k.tone), ('Key refused', SoundKeyTone.bad));
      c.parse(skey(role: 'take', st: 'done', end: 'timed out', fp: '00000000'), 105);
      expect((k.title, k.tone), ('Nothing heard', SoundKeyTone.warn));
      c.parse(skey(role: 'take', st: 'done', end: 'the key went to another board', fp: '00000000', heard: 1), 105);
      expect((k.title, k.hint('Recon'), k.tone), ('The key went elsewhere', 'Another board got the key: make a new fleet key for the fleet', SoundKeyTone.bad));
      c.parse(skey(role: 'take', st: 'done', end: 'declined', heard: 1), 106);
      expect((k.title, k.hint('Recon')), ('Not taken', 'Nothing changed'));
      c.parse(skey(role: '', st: 'idle', fp: '00000000'), 107);
      expect((k.running, k.over), (false, false));
    });

    test('its replies: an ERR says why, firmware without it is named; never a mode verb\'s reply', () {
      final c = ReconCtl();
      expect(c.parse('OK skey give: beeping; hold the Recon that takes it next to this board', 5), '');
      expect(c.skey.err, '');
      expect(c.skey.heardTs, 5);
      expect(c.parse('ERR skey: the radio is on wi-fi for a moment (map, update, faa): try again', 6), '');
      expect(c.skey.err, 'the radio is on wi-fi for a moment (map, update, faa): try again');
      expect(c.skey.errTs, 6);
      expect(c.parse('ERR usage: skey [give|take|stop|go|accept|decline|stats] (the fleet key by sound)', 7), '');
      expect(c.skey.err, 'its firmware gives no sound key');
      expect(c.lastReply, '', reason: 'not a mode verb\'s reply under the mode controls');
      c.parse(skey(), 8);
      c.clear();
      expect((c.skey.err, c.skey.st, c.skey.role, c.skey.fp), ('', 'idle', '', ''));
    });
  });

  group('the sheet', () {
    late Model m;
    late FakeLink link;

    setUp(() {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      final s = Settings();
      App.I = App.forTest(m, s, Dashboard(m, s));
      link = FakeLink();
    });
    tearDown(() {
      Board.I.detach();
      Board.I.reset();
    });

    // the board on this phone's Bluetooth: its telemetry, and its status saying [cfg] of its key
    void onPhone(String tlm, String id, Map<String, dynamic> cfg) {
      Board.I.attach(LocalMesh(m, link, store: MeshStore.test(null, false)));
      Board.I.feed(tlm);
      m.nodes[id] = FleetNode({'id': id, 'cfg': {'node': id, ...cfg}});
    }

    Future<void> show(WidgetTester t) async {
      t.view.physicalSize = const Size(412 * 3, 8000 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BoardBody())));
      await t.pump(const Duration(milliseconds: 50));
    }

    Future<void> done(WidgetTester t) async {
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 3));
    }

    Future<void> feed(WidgetTester t, String l) async {
      Board.I.feed(l);
      await t.pump(const Duration(milliseconds: 50));
    }

    // an option of the Fleet key dialog picked, and the sheet in place (its entrance played out)
    Future<void> pick(WidgetTester t, String option) async {
      await t.tap(find.text(option));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
    }

    String title(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).data!;
    Iterable<String> skeyLines() => link.sent.where((l) => l.startsWith('skey'));

    testWidgets('an OUI SPY gives its key: asked, its steps followed, Send when the Recon waits for it, the end as it says', (t) async {
      onPhone(blueTlm, '759A74', {'key': 1, 'kfp': 'C0FFEE42'});
      expect(Board.I.unified && Board.I.ouiSpy, isTrue);
      await show(t);
      await t.tap(find.text('Fleet key'));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('Give it by sound'), findsOneWidget);
      expect(find.text('To the Recon held next to this OUI SPY'), findsOneWidget);
      expect(find.text('Take one by sound'), findsNothing, reason: 'an OUI SPY has no microphone: it gives, never takes');
      await pick(t, 'Give it by sound');
      expect(skeyLines(), ['skey give']);
      expect(find.text('Give by sound'), findsOneWidget);
      expect(title(t), 'Starting');
      await feed(t, skey());
      expect(title(t), 'Giving');
      expect(find.byKey(const ValueKey('skeyFp')), findsOneWidget);
      expect(find.text('C0FFEE42'), findsOneWidget, reason: 'the key\'s fingerprint, large: the Recon shows the same');
      expect(find.text('60 s left'), findsOneWidget);
      expect(find.text('Send key'), findsNothing, reason: 'not before the Recon says to press');
      await feed(t, skey(st: 'check'));
      expect(title(t), 'A Recon answered');
      await feed(t, skey(st: 'press'));
      expect(title(t), 'Press Send');
      await t.tap(find.text('Send key'));
      await t.pump(const Duration(milliseconds: 100));
      expect(skeyLines(), ['skey give', 'skey go']);
      await feed(t, 'OK skey go: the key is going');
      await feed(t, skey(st: 'send'));
      expect(title(t), 'Sending the key');
      await feed(t, skey(st: 'done', end: 'given', left: 0));
      expect(title(t), 'Key given');
      expect(t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).style!.color, C.green);
      await t.tap(find.text('Done'));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      expect(find.text('Give by sound'), findsNothing);
      expect(skeyLines(), ['skey give', 'skey go'], reason: 'over: nothing to stop');
      await done(t);
    });

    testWidgets('a Recon takes a key: the one that came set against its own, taken, its status asked; no giving without a key', (t) async {
      onPhone(reconTlm, '49709C', {'key': 0});
      await show(t);
      await t.tap(find.text('Fleet key'));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('Give it by sound'), findsNothing, reason: 'no key to give');
      await pick(t, 'Take one by sound');
      expect(skeyLines(), ['skey take']);
      expect(find.text('Take by sound'), findsOneWidget);
      await feed(t, skey(role: 'take', st: 'listen', fp: '00000000'));
      expect(title(t), 'Listening');
      expect(find.byKey(const ValueKey('skeyFp')), findsNothing, reason: 'no key has come yet');
      await feed(t, skey(role: 'take', st: 'heard', fp: '00000000', heard: 1, gbtn: 1));
      await feed(t, skey(role: 'take', st: 'press', fp: '00000000', heard: 1, gbtn: 1));
      expect(title(t), "Press the giver's button");
      await feed(t, skey(role: 'take', st: 'ask', fp: 'c0ffee42', have: '00000000', heard: 1, gbtn: 1, mch: 6, left: 30));
      expect(title(t), 'Take this key?');
      expect(find.text('C0FFEE42'), findsOneWidget);
      expect(find.text('Same as on the giver? The mesh then joins channel 6'), findsOneWidget);
      expect(find.byType(AlertDialog), findsNothing, reason: 'the check is a step of its own, not a warning box');
      await t.tap(find.text('Take key'));
      await t.pump(const Duration(milliseconds: 100));
      expect(skeyLines(), ['skey take', 'skey accept']);
      await feed(t, 'OK skey accept: the key is set, the mesh joins its channel');
      await feed(t, skey(role: 'take', st: 'done', end: 'taken', fp: 'c0ffee42', heard: 1, gbtn: 1, mch: 6, left: 0, joined: 1));
      expect(title(t), 'Key set');
      expect(find.text('The mesh is on it, channel 6'), findsOneWidget);
      await t.pump(const Duration(milliseconds: 600));
      expect(link.sent.where((l) => l == 'status'), isNotEmpty, reason: 'its status: the new key\'s fingerprint on the tile');
      expect(link.sent.where((l) => l.startsWith('meshkey')), isEmpty, reason: 'the key goes board to board, never through the app');
      await done(t);
    });

    testWidgets('closed before the end, the board stops too; not this one says no', (t) async {
      onPhone(reconTlm, '49709C', {'key': 1, 'kfp': 'A1B2C3D4'});
      await show(t);
      await t.tap(find.text('Fleet key'));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('Give it by sound'), findsOneWidget);
      await pick(t, 'Take one by sound');
      await feed(t, skey(role: 'take', st: 'ask', fp: 'c0ffee42', have: 'a1b2c3d4', heard: 1, mch: 6, left: 30));
      expect(find.text('Same as on the giver? It replaces A1B2C3D4'), findsOneWidget);
      await t.tap(find.text('Not this one'));
      await t.pump(const Duration(milliseconds: 100));
      expect(skeyLines(), ['skey take', 'skey decline']);
      await feed(t, skey(role: 'take', st: 'done', end: 'declined', fp: 'c0ffee42', have: 'a1b2c3d4', heard: 1, left: 0));
      expect(title(t), 'Not taken');
      // again, then closed mid-way: the Recon stops listening
      await t.tap(find.text('Again'));
      await t.pump(const Duration(milliseconds: 100));
      expect(skeyLines().last, 'skey take');
      expect(title(t), 'Starting', reason: 'the last session\'s end is not this one\'s');
      await feed(t, skey(role: '', st: 'idle', fp: '00000000'));
      await feed(t, skey(role: 'take', st: 'listen', fp: '00000000'));
      expect(title(t), 'Listening');
      await t.tapAt(const Offset(10, 10)); // off the sheet: it closes
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      expect(find.text('Take by sound'), findsNothing);
      expect(skeyLines().last, 'skey stop');
      await done(t);
    });

    testWidgets('stopped on the Recon\'s own screen: said so', (t) async {
      onPhone(reconTlm, '49709C', {'key': 1, 'kfp': 'A1B2C3D4'});
      await show(t);
      await t.tap(find.text('Fleet key'));
      await t.pump(const Duration(milliseconds: 300));
      await pick(t, 'Give it by sound');
      await feed(t, skey(fp: 'a1b2c3d4', hears: 1));
      expect(title(t), 'Giving');
      await feed(t, skey(role: '', st: 'idle', fp: '00000000'));
      expect(title(t), 'Stopped');
      expect(find.text('Stopped on the Recon'), findsOneWidget);
      await done(t);
    });

    testWidgets('the board refuses: why, as it says; a board that never answers: said so', (t) async {
      var now = 1000.0;
      final board = Board(clock: () => now);
      final plain = _Plain();
      board.attach(plain);
      board.feed(blueTlm);
      addTearDown(board.dispose);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: SoundKeySheet(board, give: true))));
      await t.pump(const Duration(milliseconds: 50));
      expect(plain.sent, ['skey give']);
      expect(t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).data, 'Starting');
      now += soundKeyNoAnswerS + 1;
      await t.pump(const Duration(seconds: 1));
      expect(t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).data, 'No answer');
      expect(find.textContaining('older than the sound key'), findsOneWidget);
      await t.tap(find.text('Try again'));
      await t.pump(const Duration(milliseconds: 50));
      expect(plain.sent, ['skey give', 'skey give']);
      expect(t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).data, 'Starting');
      board.feed('ERR skey: no fleet key to give');
      await t.pump(const Duration(milliseconds: 50));
      expect(t.widget<Text>(find.byKey(const ValueKey('skeyTitle'))).data, 'Not started');
      expect(find.text('No fleet key to give'), findsOneWidget);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(milliseconds: 300));
      expect(plain.sent.last, 'skey stop', reason: 'closed: nothing left running');
    });
  });
}
