import 'dart:async';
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
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/follow_view.dart' show setFollowMine, setKnownDevice;
import 'package:ouispy_mesh/views/lite_firmware_view.dart';
import 'package:ouispy_mesh/views/track_view.dart' show mergedSignals;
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

  test('5. Board guards Lite setters on stock FW and parses TLM bvol/bmask/bon/lon, OK audio, OK blescan', () async {
    final b = Board.I;
    b.reset();
    expect(b.hasLiteFw, isFalse);

    // Stock FW guard: mutating volume or category before Lite FW is detected must be rejected.
    expect(await b.setBuzzVol(50), isFalse);
    expect(b.buzzVol, isNull);
    expect(await b.setBuzzCat('flock', false), isFalse);
    expect(b.hasLiteFw, isFalse);

    b.feed('TLM {"kind":"ouispyblue","bvol":45,"bmask":127,"bon":1,"lon":0,"app":"detector"}');
    expect(b.buzzVol, 45);
    expect(b.buzzCatMask, 127);
    expect(b.buzzerOn, isTrue);
    expect(b.ledOn, isFalse);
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

    b.feed('OK audio buzzer=0 led=1');
    expect(b.buzzerOn, isFalse);
    expect(b.ledOn, isTrue);

    b.feed('OK blescan 50 % active');
    expect(b.bleScanPct, 50);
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
    if (entry['build'] != null) {
      expect(img.build, entry['build']);
    }
  });

  test('7. Board.catMaskFromSettings matches firmware RbAlertCat bit layout', () {
    final s = Settings()
      ..sndHit = false
      ..sndFlock = true
      ..sndPolice = false
      ..sndGlasses = true
      ..sndTracker = false
      ..sndDrone = true
      ..sndFollow = true;
    final mask = Board.catMaskFromSettings(s);
    expect(mask & (1 << 0), 0); // hit
    expect(mask & (1 << 1), isNonZero); // flock
    expect(mask & (1 << 2), 0); // police
    expect(mask & (1 << 3), isNonZero); // glasses
    expect(mask & (1 << 4), 0); // tracker
    expect(mask & (1 << 5), isNonZero); // drone
    expect(mask & (1 << 6), isNonZero); // follow
  });

  testWidgets('8. 3-tab Shell renders Track, Map, Settings, switches tabs, and uses no assets/art clipart', (tester) async {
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

  testWidgets('9. Alert banner renders in ReconFrame when unacked alerts exist', (tester) async {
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
    expect(find.text('Flock / ALPR camera'), findsNothing);

    m.ingestDet({
      'id': 42,
      'ts': 1700000100.0,
      'node': 'OUI1',
      'mac': 'B4:1E:52:11:22:33',
      'type': 'OUI',
      'match': 'B41E52',
      'descr': 'Flock Safety ALPR camera',
      'rssi': -52,
      'is_new': true,
    });
    await tester.pump(const Duration(milliseconds: 150));
    await tester.pump();
    expect(find.text('Flock / ALPR camera'), findsOneWidget);
  });

  test('10. LocalMesh sets selfId from RST on a solo board before any TLM arrives', () async {
    final link = _FakeLineLink();
    final mesh = LocalMesh(Model(), link);
    await mesh.start();
    link.emit('RST {"node":"a1b2c3","fw":"Dec31 21:59:23U","role":"remote","ch":6}');
    await Future<void>.delayed(Duration.zero);
    expect(mesh.selfId, 'A1B2C3');
    await mesh.stop();
  });

  testWidgets('11. LiteFirmwareView renders cleanly and explains why flashing is disabled offline', (tester) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.reset();
    Board.I.detach();
    App.I = App.forTest(m, s, Dashboard(m, s));
    applyReconTheme(reconThemeIndex(s.theme));

    await tester.pumpWidget(const OuiSpyApp(home: LiteFirmwareView()));
    await tester.pumpAndSettle();

    expect(find.text('Board Firmware'), findsOneWidget);
    expect(find.text('No board connected'), findsOneWidget);
    expect(find.text('Connect your OUI-SPY via Bluetooth or USB in Settings first.'), findsOneWidget);
  });

  test('12. Quick Silence persists across Settings reload and syncs muteAll', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.reset();
    Board.I.detach();
    App.I = App.forTest(m, s, Dashboard(m, s));

    expect(s.quickSilence, isFalse);
    expect(m.muteAll, isFalse);

    await setQuickSilence(true);
    expect(s.quickSilence, isTrue);
    expect(m.muteAll, isTrue);

    final reloaded = Settings();
    await reloaded.load();
    expect(reloaded.quickSilence, isTrue);

    await setQuickSilence(false);
    expect(s.quickSilence, isFalse);
    expect(m.muteAll, isFalse);
    expect(s.preSilenceBoardBuzzer, isNull);
  });

  test('13. setKnownDevice mutes alerts and is mutually exclusive with setFollowMine', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));

    const mac = 'aa:bb:cc:11:22:33';
    final upper = mac.toUpperCase();

    setFollowMine(mac, true);
    expect(s.followMine, contains(upper));
    expect(s.knownDevices, isNot(contains(upper)));

    setKnownDevice(mac, true);
    expect(s.knownDevices, contains(upper));
    expect(s.followMine, isNot(contains(upper)));
    expect(m.muted, contains(upper));
    expect(s.muted, contains(upper));

    setFollowMine(mac, true);
    expect(s.followMine, contains(upper));
    expect(s.knownDevices, isNot(contains(upper)));

    setKnownDevice(mac, true);
    setKnownDevice(mac, false);
    expect(s.knownDevices, isNot(contains(upper)));
    expect(m.muted, isNot(contains(upper)));
  });

  test('14. mergedSignals includes DET-only alerts without a matching WD packet', () {
    final m = Model();
    final wd = Wardrive.I;
    wd.devices.clear();
    m.ingestDet({
      'id': 99,
      'ts': 1700000500.0,
      'node': 'OUI1',
      'mac': 'FE:DC:BA:98:76:54',
      'type': 'OUI',
      'match': 'FEDCBA',
      'descr': 'Flock Safety ALPR camera',
      'rssi': -48,
      'is_new': true,
    });

    final entries = mergedSignals(m, wd);
    final hit = entries.where((e) => e.mac.toUpperCase() == 'FE:DC:BA:98:76:54').firstOrNull;
    expect(hit, isNotNull);
    expect(hit!.hasAlert, isTrue);
    expect(hit.alertLabel, 'Flock / ALPR camera');
  });
}

class _FakeLineLink implements LineLink {
  final _lines = StreamController<String>.broadcast();
  final _state = StreamController<bool>.broadcast();
  bool _open = false;

  @override
  String get name => 'fake-usb';
  @override
  bool get open => _open;
  @override
  Stream<String> get lines => _lines.stream;
  @override
  Stream<bool> get state => _state.stream;

  void emit(String line) => _lines.add(line);

  @override
  Future<bool> start() async {
    _open = true;
    _state.add(true);
    return true;
  }

  @override
  Future<void> stop() async {
    _open = false;
    _state.add(false);
    await _lines.close();
    await _state.close();
  }

  @override
  Future<void> send(String line) async {}
}
