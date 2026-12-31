import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart';
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/alerts.dart';
import 'package:ouispy_mesh/data/ble_link.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/det_kinds.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:shared_preferences/shared_preferences.dart';

Det _det({
  String type = 'OUI',
  String match = '',
  String descr = '',
  String name = '',
  String mac = 'AA:BB:CC:DD:EE:01',
}) =>
    Det.fromJson({
      'id': 1,
      'ts': 1700000000.0,
      'node': 'ouispy1',
      'mac': mac,
      'type': type,
      'match': match,
      'descr': descr,
      'name': name,
      'rssi': -55,
      'is_new': true,
    });

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('1. category classification, alertSfx mapping, and Sounds.allowed muting', () {
    final cases = <(Det, Alert Function(Det), DetKind?, Sfx, void Function(Settings, bool))>[
      (
        _det(type: 'OUI', match: 'F4:CF:A2', descr: 'Flock Safety ALPR camera'),
        (d) => Alert(d),
        DetKind.flock,
        Sfx.flock,
        (s, v) => s.sndFlock = v,
      ),
      (
        _det(type: 'OUI', match: '00:25:DF', descr: 'Axon body cam'),
        (d) => Alert(d),
        DetKind.police,
        Sfx.police,
        (s, v) => s.sndPolice = v,
      ),
      (
        _det(type: 'SVC', match: 'FD5F', descr: 'Meta Ray-Ban glasses'),
        (d) => Alert(d),
        DetKind.glasses,
        Sfx.glasses,
        (s, v) => s.sndGlasses = v,
      ),
      (
        _det(type: 'MFR', match: '004C:121910', descr: 'Apple AirTag tracker'),
        (d) => Alert(d),
        DetKind.tracker,
        Sfx.tracker,
        (s, v) => s.sndTracker = v,
      ),
      (
        _det(type: 'OUI', match: '11:22:33', descr: 'Generic device'),
        (d) => Alert(d, follow: 'seen 4 times over 1.2 km'),
        null,
        Sfx.follow,
        (s, v) => s.sndFollow = v,
      ),
      (
        _det(type: 'RID', match: 'RID', descr: 'DJI Mavic'),
        (d) => Alert(d),
        DetKind.drone,
        Sfx.drone,
        (s, v) => s.sndDrone = v,
      ),
      (
        _det(type: 'OUI', match: 'AA:BB:CC', descr: 'Watched beacon'),
        (d) => Alert(d, watch: 'My watch rule'),
        null,
        Sfx.watch,
        (s, v) => s.sndWatch = v,
      ),
      (
        _det(type: 'OUI', match: 'DE:AD:BE', descr: 'Unknown custom hit'),
        (d) => Alert(d),
        null,
        Sfx.hit,
        (s, v) => s.sndHit = v,
      ),
    ];

    for (final (d, makeAlert, expectedKind, expectedSfx, setCat) in cases) {
      final cls = classifyDetection(
        type: d.type,
        match: d.match,
        descr: d.descr,
        name: d.name,
        mac: d.mac,
      );
      if (expectedKind != null) {
        expect(cls?.kind, expectedKind, reason: 'classifyDetection failed for ${d.descr}');
      }
      final a = makeAlert(d);
      final sfx = alertSfx(a);
      expect(sfx, expectedSfx, reason: 'alertSfx failed for ${d.descr}');

      final s = Settings()..alertSound = true;
      final m = Model()..muteAll = false;
      Sounds.I
        ..s = s
        ..m = m;
      setCat(s, true);
      expect(Sounds.I.allowed(sfx), isTrue, reason: '$sfx should sound when enabled');
      setCat(s, false);
      expect(Sounds.I.allowed(sfx), isFalse, reason: '$sfx should mute when category switch is off');
      setCat(s, true);
      s.alertSound = false;
      expect(Sounds.I.allowed(sfx), isFalse, reason: '$sfx should mute when alertSound is off');
      s.alertSound = true;
      m.muteAll = true;
      expect(Sounds.I.allowed(sfx), isFalse, reason: '$sfx should mute when muteAll is on');
    }
  });

  test('2. toneWav produces valid RIFF/WAVE and all 60 res/raw WAVs exist and are non-empty', () {
    for (final e in Sfx.values) {
      final wav = toneWav(tunes[e]!, 60);
      expect(wav.length, greaterThan(44), reason: '$e WAV too short');
      expect(ascii.decode(wav.sublist(0, 4)), 'RIFF', reason: '$e missing RIFF header');
      expect(ascii.decode(wav.sublist(8, 12)), 'WAVE', reason: '$e missing WAVE header');
      expect(ascii.decode(wav.sublist(12, 16)), 'fmt ', reason: '$e missing fmt chunk');
      expect(ascii.decode(wav.sublist(36, 40)), 'data', reason: '$e missing data chunk');
    }

    expect(Sfx.values.length * volumes.length, 60);
    for (final e in Sfx.values) {
      for (final v in volumes) {
        final f = File('android/app/src/main/res/raw/${toneName(e, v)}.wav');
        expect(f.existsSync(), isTrue, reason: 'Missing ${f.path}');
        expect(f.lengthSync(), greaterThan(44), reason: 'Empty ${f.path}');
      }
    }
  });

  test('3. BleLink.connectLimitFor returns 75s unpaired and 25s paired', () {
    expect(BleLink.connectLimitFor(paired: false), const Duration(seconds: 75));
    expect(BleLink.connectLimitFor(paired: true), const Duration(seconds: 25));
  });

  test('4. Board.retryDetCommand retries on RB_BUSY and succeeds on OK det', () async {
    var calls = 0;
    var reply = '';
    var replyTs = 0.0;
    final res = await Board.retryDetCommand(
      sendCmd: () async {
        calls++;
        replyTs += 1.0;
        if (calls < 3) {
          reply = 'ERR det would not stop';
        } else {
          reply = 'OK det preset flock=1';
        }
        return true;
      },
      readReply: () => reply,
      readReplyTs: () => replyTs,
      maxRetries: 4,
      wait: const Duration(milliseconds: 300),
      backoff: const Duration(milliseconds: 10),
    );
    expect(calls, 3);
    expect(res.ok, isTrue);
    expect(res.err, isNull);
  });

  test('5. Board.feed parses TLM bvol/bmask and OK buzzvol / OK buzzcat', () {
    final b = Board.I;
    b.reset();
    expect(b.hasLiteFw, isFalse);

    b.feed('TLM {"kind":"ouispyblue","bvol":45,"bmask":127,"app":"detector"}');
    expect(b.buzzVol, 45);
    expect(b.buzzCatMask, 127);
    expect(b.hasLiteFw, isTrue);
    expect(b.buzzCatOn(0), isTrue);
    expect(b.buzzCatOn(6), isTrue);

    b.feed('OK buzzvol 30');
    expect(b.buzzVol, 30);

    b.feed('OK buzzcat mask=0x3f');
    expect(b.buzzCatMask, 0x3f);
    expect(b.buzzCatOn(0), isTrue);
    expect(b.buzzCatOn(5), isTrue);
    expect(b.buzzCatOn(6), isFalse);
  });

  test('6. bundled firmware manifest has only ouispyblue and FwImage.parse accepts it', () {
    final manifestFile = File('assets/firmware/manifest.json');
    expect(manifestFile.existsSync(), isTrue);
    final manifest = jsonDecode(manifestFile.readAsStringSync()) as Map<String, dynamic>;
    expect(manifest.keys.toList(), ['ouispyblue']);

    final entry = manifest['ouispyblue'] as Map<String, dynamic>;
    final binFile = File('assets/firmware/${entry['file']}');
    expect(binFile.existsSync(), isTrue);

    final bytes = binFile.readAsBytesSync();
    final digest = sha256.convert(bytes).toString();
    expect(entry['size'], bytes.length);
    expect(entry['sha256'], digest);
    expect(entry['chip'], 9);

    final img = FwImage.parse(bytes, name: 'ouispyblue.bin');
    expect(img.size, bytes.length);
    expect(img.sha256, digest);
    expect(img.chip, 9);
    expect(img.elf, entry['elf']);
    expect(img.kind, 'ouispyblue');
  });

  testWidgets('7. 3-tab Shell renders Track, Map, Settings, switches tabs, and uses no assets/art clipart', (tester) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    applyReconTheme(reconThemeIndex(s.theme));
    liteTab.value = 0;

    await tester.pumpWidget(
      const OuiSpyApp(
        home: Shell(
          pages: [
            Center(child: Text('TrackBody')),
            Center(child: Text('MapBody')),
            Center(child: Text('SettingsBody')),
          ],
        ),
      ),
    );
    await tester.pump();

    expect(find.text('Track'), findsOneWidget);
    expect(find.text('Map'), findsOneWidget);
    expect(find.text('Settings'), findsOneWidget);
    expect(find.text('TrackBody'), findsOneWidget);

    // No clipart images from assets/art/
    for (final img in tester.widgetList<Image>(find.byType(Image))) {
      final p = img.image;
      if (p is AssetImage) {
        expect(p.assetName.startsWith('assets/art/'), isFalse, reason: 'Unexpected clipart: ${p.assetName}');
      }
    }

    await tester.tap(find.text('Map'));
    await tester.pump();
    expect(find.text('MapBody'), findsOneWidget);

    await tester.tap(find.text('Settings'));
    await tester.pump();
    expect(find.text('SettingsBody'), findsOneWidget);

    await tester.tap(find.text('Track'));
    await tester.pump();
    expect(find.text('TrackBody'), findsOneWidget);
  });
}
