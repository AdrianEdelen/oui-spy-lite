// The Recon's firmware from the app (firmware.dart: FwImage's C5 images, fwIsOlder, ReconFw,
// FwRun's C5 path; local_mesh.dart: the c5 ops and C5OTA lines): a C5 image read for what it is
// (its chip, its kind, its exact build, its date); a Recon's S3 image, which names its C5's two
// kinds, still the Recon's; a build older than the app's told from the same one or a newer one;
// what a Recon lacks of what the app carries; a Recon coming on the link read for it; the C5's
// scanner written through the Recon on the link (the C5 moved off its slot meanwhile and back,
// the slot's build read back); C5VRX written while the scanner runs; what is refused, and a C5
// put back on its slot when a write fails.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';

import 'fw_fixtures.dart';

Future<void> settle([int ms = 20]) => Future.delayed(Duration(milliseconds: ms));

/// What the app carries in these tests: the Recon's S3 build, its C5's scanner and C5VRX.
const carried = {
  'reconblue': {'build': 'Nov 29 2026 10:51:01'},
  'reconrid': {'elf': 'bd84e44d'},
  'reconvrx': {'elf': 'c5c5c5c0'},
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the images, and what a Recon lacks', () {
    test("a C5 image: its chip, its kind (the scanner by its marker, C5VRX by its app name), its exact build and its date; the Recon's S3 image still the Recon's; what the C5 does not take refused", () {
      final rid = FwImage.parse(fwC5Image(elf: 'bd84e44d'));
      expect((rid.chip, rid.c5, rid.kind, rid.elf), (chipEsp32c5, true, 'reconrid', 'bd84e44d'));
      expect(rid.build, 'Nov 29 2026 11:30:00', reason: "its own build stamp, not its library's date");
      final vrx = FwImage.parse(fwC5Image(kind: 'reconvrx', elf: '0a0b0c0d'));
      expect((vrx.kind, vrx.elf, vrx.project), ('reconvrx', '0a0b0c0d', 'c5vrx3'));
      // an S3 image naming its C5's two kinds and none of its own: the Recon's
      final s3 = fwImage(kind: 'reconvrx', size: 70000);
      s3.setRange(13000, 13000 + 'OUISPY-KIND=reconrid'.length, 'OUISPY-KIND=reconrid'.codeUnits);
      final r = FwImage.parse(s3);
      expect((r.kind, r.c5), ('reconblue', false));
      expect(() => FwImage.parse(fwC5Image(kind: 'xyz')), throwsA(isA<FwError>()), reason: 'a C5 image of no kind the C5 takes');
      expect(() => FwImage.parse(fwC5Image(size: fwMaxSizeC5 + 4)), throwsA(isA<FwError>()), reason: "more than a C5 slot");
    });

    test('a build older than the one carried: older, the same, newer (a board on a build of its own), across a new year, unreadable', () {
      expect(fwIsOlder('Nov29 10:10:05R', 'Nov 29 2026 10:51:01'), isTrue);
      expect(fwIsOlder('Nov29 10:51:01R', 'Nov 29 2026 10:51:01'), isFalse);
      expect(fwIsOlder('Nov29 10:52:00R', 'Nov 29 2026 10:51:01'), isFalse);
      expect(fwIsOlder('Dec30 09:00:00R', 'Jan  3 2027 08:00:00'), isTrue, reason: 'last year');
      expect(fwIsOlder('', 'Nov 29 2026 10:51:01'), isFalse);
      expect(fwIsOlder('Nov29 10:10:05R', ''), isFalse);
    });

    test("what a Recon lacks: its S3 older than the one carried, a C5 slot not holding the build carried (or empty); a C5 that does not say its builds runs a scanner from before; a silent C5 nothing known", () {
      Map<String, dynamic> c5(String sha) => {'run': 1, 'sha': sha};
      expect(ReconFw.behindOf('Nov29 10:51:01R', c5('c5c5c5c0,bd84e44d,77777777'), carried), isEmpty);
      expect(ReconFw.behindOf('Nov29 10:10:05R', c5('c5c5c5c0,bd84e44d,77777777'), carried), ['reconblue']);
      expect(ReconFw.behindOf('Nov29 10:51:01R', c5('c5c5c5c0,11111111,77777777'), carried), ['reconrid']);
      expect(ReconFw.behindOf('Nov29 10:51:01R', c5(',bd84e44d,'), carried), ['reconvrx'], reason: 'an empty slot');
      expect(ReconFw.behindOf('Nov29 10:51:01R', {'run': 1}, carried), ['reconrid']);
      expect(ReconFw.behindOf('Nov29 10:10:05R', null, carried), ['reconblue']);
      expect(ReconFw.behindOf('Nov29 10:10:05R', c5('x,y,z'), const {}), isEmpty, reason: 'nothing carried');
    });
  });

  group('the C5 written through the Recon on the link (FwRun)', () {
    late Model m;
    late ReconBoard board;
    late LocalMesh mesh;
    final waits = (LocalMesh.fwStatusWait, LocalMesh.fwBeginWait, LocalMesh.fwDataWait, LocalMesh.fwEndWait, LocalMesh.onSelfAfter);
    final runWaits = (FwRun.c5Poll, FwRun.c5BootWait, FwRun.c5WriteWait);

    setUp(() async {
      LocalMesh.fwStatusWait = const Duration(milliseconds: 120);
      LocalMesh.fwBeginWait = const Duration(milliseconds: 300);
      LocalMesh.fwDataWait = const Duration(milliseconds: 300);
      LocalMesh.fwEndWait = const Duration(milliseconds: 150);
      LocalMesh.onSelfAfter = const Duration(milliseconds: 30);
      FwRun.c5Poll = const Duration(milliseconds: 20);
      FwRun.c5BootWait = const Duration(seconds: 2);
      FwRun.c5WriteWait = const Duration(seconds: 2);
      ReconFw.I.resetForTest();
      ReconFw.I.bundledForTest = carried;
      LocalMesh.onSelf = (mm) => unawaited(ReconFw.I.check(mm));
      m = Model();
      final s = Settings();
      App.I = App.forTest(m, s, Dashboard(m, s));
      board = ReconBoard()..role = 'home';
      mesh = LocalMesh(m, board, store: MeshStore.test(null, false));
      App.I.ble = mesh;
      await mesh.start();
      board.hello();
      await settle(150);
    });
    tearDown(() async {
      LocalMesh.fwStatusWait = waits.$1;
      LocalMesh.fwBeginWait = waits.$2;
      LocalMesh.fwDataWait = waits.$3;
      LocalMesh.fwEndWait = waits.$4;
      LocalMesh.onSelfAfter = waits.$5;
      FwRun.c5Poll = runWaits.$1;
      FwRun.c5BootWait = runWaits.$2;
      FwRun.c5WriteWait = runWaits.$3;
      LocalMesh.onSelf = null;
      ReconFw.I.resetForTest();
      await mesh.stop();
      await board.stop();
    });

    test('a Recon coming on the link is read for what it runs against what the app carries: its S3 older, its scanner not the build carried, its C5VRX the one', () async {
      expect(ReconFw.I.id, board.id);
      expect(ReconFw.I.behind, ['reconblue', 'reconrid']);
      expect(board.sent, contains('c5'));
    });

    test('the scanner, which the C5 runs: the C5 to C5VRX meanwhile, the image into slot 1 with its progress, back on slot 1, its build read back', () async {
      final pcts = <int>[];
      void watch() {
        final p = FwRun.I.steps[board.id]?.pct;
        if (p != null && (pcts.isEmpty || pcts.last != p)) pcts.add(p);
      }

      FwRun.I.addListener(watch);
      await FwRun.I.run([board.id], img: FwImage.parse(fwC5Image(elf: 'bd84e44d'))).timeout(const Duration(seconds: 10));
      FwRun.I.removeListener(watch);
      final st = FwRun.I.steps[board.id]!;
      expect((st.state, FwRun.I.running), ('done', false));
      expect(st.detail, contains('runs'));
      expect(board.c5Boots, [0, 1], reason: 'off its slot, then back');
      expect((board.c5Run, board.c5Sha[1]), (1, 'bd84e44d'));
      expect(board.sent.where((l) => l == 'fwc5'), hasLength(1));
      expect(board.sent, isNot(contains('fwself')), reason: 'never installed on the S3');
      expect(pcts, contains(50), reason: 'the write said how far it was');
      await settle(5200); // the read after it (5 s on)
      expect(ReconFw.I.behind, ['reconblue'], reason: 'its scanner the build carried now');
    }, timeout: const Timeout(Duration(seconds: 20)));

    test('C5VRX, while the scanner runs: no move, written into slot 0, held there', () async {
      await FwRun.I.run([board.id], img: FwImage.parse(fwC5Image(kind: 'reconvrx', elf: '0a0b0c0d'))).timeout(const Duration(seconds: 10));
      final st = FwRun.I.steps[board.id]!;
      expect(st.state, 'done');
      expect(st.detail, contains('holds'));
      expect(board.c5Boots, isEmpty);
      expect((board.c5Run, board.c5Sha[0]), (1, '0a0b0c0d'));
    });

    test('refused: a C5 that does not answer (nothing written), a C5 image for a node not on the link; a C5 that never moves off its slot is not written', () async {
      board.c5Answers = false;
      await FwRun.I.run([board.id], img: FwImage.parse(fwC5Image())).timeout(const Duration(seconds: 10));
      expect(FwRun.I.steps[board.id]!.state, 'failed');
      expect(board.sent, isNot(contains('fwc5')));
      board.c5Answers = true;
      board.sent.clear();
      await FwRun.I.run(['712B3C'], img: FwImage.parse(fwC5Image())).timeout(const Duration(seconds: 10));
      expect(board.sent.where((l) => l.startsWith('fwbegin')), isEmpty, reason: 'nothing staged for a node not on the link');
      // a C5 that does not move to the other slot: the write never goes
      board.c5BootFor = const Duration(seconds: 30);
      await FwRun.I.run([board.id], img: FwImage.parse(fwC5Image())).timeout(const Duration(seconds: 10));
      expect(FwRun.I.steps[board.id]!.state, 'failed');
      expect(board.sent, isNot(contains('fwc5')));
    }, timeout: const Timeout(Duration(seconds: 30)));
  });
}
