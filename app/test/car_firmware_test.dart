// FIRMWARE on a car's screen (car_harness.dart), from the picking to the end of a run: the Recon's own
// three builds beside what the app carries, one of them written; four nodes with no home heard, the upload
// to the Recon, each row on its own step, stopped half-way; an image from a file. The run is the app's own
// (FwRun over LocalMesh) against a made-up Recon (fw_fixtures.dart), in the test's own time.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart' show rootBundle;
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/firmware_view.dart';

import 'car_harness.dart';
import 'fw_fixtures.dart';

/// What the app carries here: its builds' names, and the one for the Recon's C5 that is written.
const _carried = {
  'reconblue': {'build': 'Nov 29 2026 10:51:01', 'size': 3407872},
  'reconrid': {'elf': 'bd84e44d', 'build': 'Nov 29 2026 11:30:00', 'size': 1507328},
  'reconvrx': {'elf': 'c5c5c5c0', 'build': 'Nov 29 2026 10:52:27', 'size': 1310720},
  'skyspy': {'build': 'Nov 29 2026 10:40:12', 'size': 1407440},
  'detector': {'build': 'Nov 29 2026 10:41:55', 'size': 1398112},
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('a firmware run on a car\'s screen, every state of it', bare: true, (r) async {
    final t = r.t, run = FwRun.I;
    FwRun.now = () => t.binding.clock.now(); // the run's clocks in the test's time
    addTearDown(() => FwRun.now = DateTime.now);
    // (the repo carries no builds: the app's own list of them, and the one that is written, are the test's)
    final assets = Platform.environment['UNIT_TEST_ASSETS']!;
    rootBundle.clear();
    t.binding.defaultBinaryMessenger.setMockMessageHandler('flutter/assets', (msg) async {
      final key = Uri.decodeFull(utf8.decode(msg!.buffer.asUint8List(msg.offsetInBytes, msg.lengthInBytes)));
      if (key == 'assets/firmware/manifest.json') return ByteData.sublistView(utf8.encode(jsonEncode(_carried)));
      if (key == 'assets/firmware/reconrid.bin') return ByteData.sublistView(fwC5Image());
      final f = File('$assets/$key');
      return f.existsSync() ? ByteData.sublistView(f.readAsBytesSync()) : null;
    });
    addTearDown(rootBundle.clear);

    // the Recon is a remote out in the field; four nodes on its mesh, no home among them
    final board = ReconBoard(step: const Duration(seconds: 2))
      ..bytesPerStep = 24000
      ..offerSteps = 30
      ..restartFor = const Duration(seconds: 4)
      ..add(FwNode('A2C406', fw: 'Nov05 20:55:34', alias: 'arroyo'))
      ..add(FwNode('A2C408', fw: 'Nov05 20:55:34', alias: 'mesa', then: 'no-offer'))
      ..add(FwNode('A2C407', fw: 'Nov05 20:55:34', alias: 'A cactus with a long name', holdAt: 47))
      ..add(FwNode('A2C405', fw: 'Nov05 20:55:34', alias: 'porch'))
      ..direct = 0
      ..dataDelay = const Duration(milliseconds: 12);
    final mesh = LocalMesh(r.m, board, store: MeshStore.test(null, false));
    App.I.usb = mesh;
    await mesh.start();
    board.hello();
    await r.settle();
    expect(App.I.link, same(mesh));

    /// The test's clock on, a second at a time, till [there].
    Future<void> till(String what, bool Function() there, {int s = 400}) async {
      for (var i = 0; i < s && !there(); i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 2))); // (an image is read on the side)
        await t.pump(const Duration(seconds: 1));
      }
      expect(there(), isTrue, reason: what);
    }

    await r.each({
      // ---- the Recon's own three builds: one behind, updated (a tap, and another)
      'OWN': () async {
        await r.push(const FirmwareView());
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        unawaited(ReconFw.I.check(mesh));
        await r.settle(20);
        expect(find.text('Your Recon', skipOffstage: false).evaluate().isNotEmpty || find.text('YOUR RECON', skipOffstage: false).evaluate().isNotEmpty, isTrue);
        await r.look('fw');
        await r.down('fw');
        final go = r.key('recon-fw-go-reconrid');
        await r.tap(go);
        await r.look('fw-own-armed');
        await r.tap(go);
        await r.look('fw-own-run');
        await till('the C5\'s build written', () => !run.running && run.steps.isNotEmpty);
        expect(run.steps[board.id]!.state, 'done', reason: run.steps[board.id]!.detail);
        await r.look('fw-own-done');
        await r.down('fw-own-done');
      },

      // ---- four nodes and no home: said before, then the run to its middle, and stopped
      'NODES': () async {
        board.hello(); // (the pages before this one took minutes)
        await r.push(const FirmwareView());
        await r.settle(20);
        for (final n in ['arroyo', 'mesa', 'A cactus with a long name', 'porch']) {
          await r.tap(
            find.descendant(
              of: find.ancestor(of: find.text(n, skipOffstage: false), matching: find.byWidgetPredicate((w) => w is Row && w.children.isNotEmpty && w.children.first is Checkbox, skipOffstage: false)),
              matching: find.byType(Checkbox, skipOffstage: false),
              skipOffstage: false,
            ),
          );
        }
        await r.to(find.text('No home heard', skipOffstage: false));
        await r.look('fw-no-home');
        await r.word('Make Recon the home');
        await r.look('fw-no-home-armed');
        await t.pump(const Duration(seconds: 5));

        final done = run.run(['A2C406', 'A2C408', 'A2C407', 'A2C405'], img: FwImage.parse(fwImage(size: 1407440)));
        await till('the upload', () => run.stage == 'upload' && run.stagePct >= 30);
        await r.look('fw-upload');
        await r.down('fw-upload');
        await till('the third node half-way', () => run.steps['A2C407']?.state == 'sending' && (run.steps['A2C407']?.pct ?? 0) >= 47);
        await t.pump(const Duration(seconds: 3));
        expect([for (final id in ['A2C406', 'A2C408', 'A2C407', 'A2C405']) run.steps[id]!.state], ['confirming', 'failed', 'sending', 'waiting']);
        await r.look('fw-run');
        await r.down('fw-run');
        await r.word('Stop the update');
        await till('stopped', () => !run.running);
        await done;
        await r.look('fw-stopped');
        await r.down('fw-stopped');
      },

      // ---- one node's page, and an image from a file that is not one
      'FILE': () async {
        File('${r.dir.path}/firmware/a-build-of-a-long-name-for-the-hall-radar-nov-29.bin')
          ..createSync(recursive: true)
          ..writeAsBytesSync(fwImage(kind: 'detector'));
        await r.push(const FirmwareView(node: 'A2C406'));
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        await r.settle(10);
        await r.look('fw-node');
        await r.down('fw-node');
        await r.word('A .BIN FILE');
        await r.look('fw-file');
        final img = File('${r.dir.path}/skyspy-of-a-long-name-nov-29.bin')..writeAsBytesSync(fwImage());
        await r.opens('fw-path', () => r.word('Path or URL'), typed: true, then: () async {
          await t.enterText(r.on(find.byType(TextField)), img.path);
          await r.settle(2);
          await r.tap(find.byWidgetPredicate((w) => w is Text && const ['OK', 'Save', 'Load', 'SAVE'].contains(w.data)));
        });
        for (var i = 0; i < 40 && find.text('SHA-256', skipOffstage: false).evaluate().isEmpty && find.text('SHA-256'.toUpperCase(), skipOffstage: false).evaluate().isEmpty; i++) {
          await r.settle(2);
        }
        await r.look('fw-file-loaded');
        await r.down('fw-file-loaded');
      },
    });
    await r.home();
    App.I.usb = null;
    unawaited(mesh.stop());
    await board.stop();
    await t.pump(const Duration(minutes: 1)); // every timer run out
  });
}
