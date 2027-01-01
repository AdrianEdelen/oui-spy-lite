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
import 'package:ouispy_mesh/data/board_doctor.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/det_kinds.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/console_view.dart';
import 'package:ouispy_mesh/views/doctor_view.dart';
import 'package:ouispy_mesh/views/follow_view.dart' show FollowSettings, setFollowMine, setKnownDevice;
import 'package:ouispy_mesh/views/lite_device_view.dart';
import 'package:ouispy_mesh/views/lite_firmware_view.dart';
import 'package:ouispy_mesh/views/lite_settings_view.dart';
import 'package:ouispy_mesh/views/lite_signatures_view.dart';
import 'package:ouispy_mesh/views/pairing_pin.dart';
import 'package:ouispy_mesh/views/saved_maps_view.dart';
import 'package:ouispy_mesh/views/track_view.dart' show TrackView, mergedSignals;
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
    expect((await b.setBuzzVol(50)).ok, isFalse);
    expect(b.buzzVol, isNull);
    expect((await b.setBuzzCat('flock', false)).ok, isFalse);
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
    expect(b.lastRxLine, 'OK blescan 50 % active');
    expect(b.lastRxAt, isNotNull);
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
    await tester.pump(const Duration(milliseconds: 150));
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

  testWidgets('9b. Header and side-rail Alerts bell button follows ExpFlags.hideHeaderAlertsBell', (tester) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    applyReconTheme(reconThemeIndex(s.theme));
    liteTab.value = 0;
    trackSegment.value = 0;
    addTearDown(() {
      liteTab.value = 0;
      trackSegment.value = 0;
    });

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

    // Phone layout (default width < railFrom), before any alert.
    if (ExpFlags.hideHeaderAlertsBell) {
      expect(find.byTooltip('Alerts'), findsNothing);
      expect(find.byIcon(Ph.bell), findsNothing);
      expect(find.byIcon(PhF.bellRinging), findsNothing);
    } else {
      expect(find.byTooltip('Alerts'), findsOneWidget);
      expect(find.byIcon(Ph.bell), findsOneWidget);
    }
    expect(find.byTooltip('Silence phone & board'), findsOneWidget);

    m.ingestDet({
      'id': 43,
      'ts': 1700000101.0,
      'node': 'OUI1',
      'mac': 'B4:1E:52:44:55:66',
      'type': 'OUI',
      'match': 'B41E52',
      'descr': 'Flock Safety ALPR camera',
      'rssi': -50,
      'is_new': true,
    });
    await tester.pump(const Duration(milliseconds: 150));
    await tester.pump();

    // After unacked alert: hidden in Experimental, ringing in Stable.
    if (ExpFlags.hideHeaderAlertsBell) {
      expect(find.byTooltip('Alerts'), findsNothing);
      expect(find.byIcon(Ph.bell), findsNothing);
      expect(find.byIcon(PhF.bellRinging), findsNothing);
    } else {
      expect(find.byTooltip('Alerts'), findsOneWidget);
      expect(find.byIcon(PhF.bellRinging), findsOneWidget);
    }
    expect(find.byTooltip('Silence phone & board'), findsOneWidget);
    expect(find.text('Flock / ALPR camera'), findsOneWidget);

    // Tapping the banner from another tab/segment jumps back to Track -> Alerts in both modes.
    liteTab.value = 2;
    trackSegment.value = 1;
    await tester.pump();
    await tester.tap(find.text('Flock / ALPR camera'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 150));
    expect(liteTab.value, 0);
    expect(trackSegment.value, 0);

    // Wide layout (>= railFrom): _SideRail hides Alerts cell only in Experimental.
    tester.view.physicalSize = const Size(1200, 800);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);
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
    if (ExpFlags.hideHeaderAlertsBell) {
      expect(find.byTooltip('Alerts'), findsNothing);
      expect(find.text('Alerts'), findsNothing);
    } else {
      expect(find.byTooltip('Alerts'), findsNWidgets(2));
      expect(find.text('Alerts'), findsOneWidget);
    }
  });

  test('10. LocalMesh sets selfId from RST on a solo board before any TLM arrives', () async {
    final link = _FakeLineLink();
    final mesh = LocalMesh(Model(), link, store: MeshStore.test(null, false));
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

  testWidgets('15. fresh offline startup shows Offline, No OUI-SPY connected, and 1-line Board Buzzer Volume row', (tester) async {
    tester.view.physicalSize = const Size(420, 1600);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final dash = Dashboard(m, s);
    App.I = App.forTest(m, s, dash);
    applyReconTheme(reconThemeIndex(s.theme));
    liteTab.value = 0;

    // Fresh startup with no board and useDash == false must leave Board.I detached.
    App.I.rewire();
    expect(Board.I.attached, isFalse);
    expect(Board.I.isTracking, isFalse);
    expect(Board.I.hasBackend, isFalse);

    // Explicitly attaching a stopped Dashboard must still report attached == false.
    Board.I.attach(dash);
    expect(Board.I.attached, isFalse);
    Board.I.detach();
    App.I.rewire();

    await tester.pumpWidget(
      const OuiSpyApp(
        home: Shell(
          pages: [TrackView(), SizedBox.shrink(), LiteSettingsView()],
        ),
      ),
    );
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));

    expect(find.text('Offline'), findsOneWidget);
    expect(find.text('Connected'), findsNothing);
    expect(find.text('Tracking'), findsNothing);
    expect(find.textContaining('RX #'), findsNothing);
    expect(find.text('No OUI-SPY connected'), findsOneWidget);
    expect(find.text('Start Tracking'), findsNothing);
    expect(find.text('Stock FW'), findsNothing);

    await tester.tap(find.text('Settings'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));

    expect(find.text('OUI-SPY Board'), findsOneWidget);
    expect(find.text('Board offline — connect over Bluetooth or USB to edit board settings.'), findsOneWidget);
    expect(find.text('This Phone'), findsOneWidget);
    expect(find.text('Board Buzzer'), findsNothing);
    expect(find.text('What to Detect'), findsNothing);
    expect(find.text('Stock firmware detected'), findsNothing);
    // Only the phone volume slider is shown when offline (no dead board slider).
    expect(find.byType(Slider), findsOneWidget);

    await tester.pumpWidget(const OuiSpyApp(home: LiteFirmwareView()));
    await tester.pumpAndSettle();
    expect(find.text('No board connected'), findsOneWidget);

    final rep = await BoardDoctor.fromLive(settings: s, sampleDuration: Duration.zero).run();
    final linkCheck = rep.checks.firstWhere((c) => c.id == 'link');
    expect(linkCheck.status, DoctorStatus.fail);
    expect(linkCheck.summary, 'No OUI-SPY board connected.');
    Wardrive.I.cancelTimersForTest();
  });

  testWidgets('16. closed LocalMesh stays Offline, shows stock install row, live RX tail on Lite TLM, and resets on link drop', (tester) async {
    tester.view.physicalSize = const Size(420, 1600);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final (link, bleMesh) = (await tester.runAsync(() async {
      final l = _FakeLineLink(label: 'fake-ble');
      return (l, LocalMesh(m, l, store: MeshStore.test(null, false)));
    }))!;
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    applyReconTheme(reconThemeIndex(s.theme));
    liteTab.value = 0;

    App.I.rewire();
    expect(Board.I.attached, isFalse);

    await tester.pumpWidget(
      const OuiSpyApp(
        home: Shell(
          pages: [TrackView(), SizedBox.shrink(), LiteSettingsView()],
        ),
      ),
    );
    await tester.pump();
    expect(find.text('Offline'), findsOneWidget);
    expect(find.text('No OUI-SPY connected'), findsOneWidget);

    await tester.runAsync(() => bleMesh.start());
    await tester.pump(const Duration(milliseconds: 150));
    expect(Board.I.attached, isTrue);

    // Connected without Lite TLM: 1-line install row, no dead board slider.
    await tester.tap(find.text('Settings'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.text('Board Buzzer Volume'), findsOneWidget);
    expect(find.text('Install OUI-SPY Lite firmware for more features'), findsOneWidget);
    expect(find.text('Install'), findsOneWidget);
    expect(find.byType(Slider), findsOneWidget);

    await tester.runAsync(() async {
      link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":1,"bvol":45,"bmask":127,"bon":1,"lon":1}');
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pump(const Duration(milliseconds: 150));
    await tester.pump();

    expect(Board.I.isTracking, isTrue);
    expect(Board.I.hasLiteFw, isTrue);
    expect(Board.I.buzzVol, 45);
    expect(find.text('Board Buzzer Volume'), findsOneWidget);
    expect(find.text('45%'), findsOneWidget);
    expect(find.byType(Slider), findsNWidgets(2));
    final volSlider = tester.widget<Slider>(find.byType(Slider).first);
    expect(volSlider.onChanged, isNotNull);

    await tester.tap(find.text('Track'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.textContaining('Tracking'), findsWidgets);
    expect(find.textContaining('RX #1'), findsOneWidget);

    // Drop link without calling Board.I.detach() — state must wipe and UI flip Offline.
    await tester.runAsync(() async {
      link.drop();
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pump(const Duration(milliseconds: 150));
    await tester.pump();

    expect(Board.I.attached, isFalse);
    expect(Board.I.isTracking, isFalse);
    expect(Board.I.hasLiteFw, isFalse);
    expect(Board.I.buzzVol, isNull);
    expect(Board.I.modeId, '');
    expect(Board.I.firmware, '');
    expect(Board.I.nodeId, '');
    expect(Board.I.lastRxLine, '');
    expect(Board.I.lastRxAt, isNull);
    expect(find.text('Offline'), findsOneWidget);
    expect(find.textContaining('RX #'), findsNothing);
    expect(find.text('No OUI-SPY connected'), findsOneWidget);

    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pump(const Duration(milliseconds: 150));
    Board.I.detach();
    await tester.runAsync(() => bleMesh.stop());
    Wardrive.I.cancelTimersForTest();
  });

  test('17. App.board prefers an open BLE link over a closed USB LocalMesh', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final usbLink = _FakeLineLink(label: 'fake-usb');
    final bleLink = _FakeLineLink(label: 'fake-ble');
    final usbMesh = LocalMesh(m, usbLink, store: MeshStore.test(null, false));
    final bleMesh = LocalMesh(m, bleLink, store: MeshStore.test(null, false));
    await bleMesh.start();

    App.I = App.forTest(m, s, Dashboard(m, s))
      ..usb = usbMesh
      ..ble = bleMesh;
    App.I.rewire();

    expect(Board.I.attached, isTrue);
    expect(Board.I.viaLabel, 'Bluetooth');

    await bleMesh.stop();
    await usbMesh.stop();
    Board.I.detach();
    Wardrive.I.cancelTimersForTest();
  });

  test('18. Board setters and setTracking are guarded when offline', () async {
    Board.I.detach();
    expect(Board.I.attached, isFalse);
    expect((await Board.I.setAudio(buzzer: false, led: false)).ok, isFalse);
    expect(Board.I.buzzerOn, isNull);
    expect(Board.I.ledOn, isNull);
    expect((await Board.I.setBuzzVol(80)).ok, isFalse);
    expect(Board.I.buzzVol, isNull);
    expect((await Board.I.setBuzzCat('flock', false)).ok, isFalse);
    expect(Board.I.buzzCatMask, isNull);
    expect((await Board.I.setBleScanPct(50)).ok, isFalse);
    expect(Board.I.bleScanPct, isNull);
    expect((await Board.I.setTracking(true)).ok, isFalse);
    expect(Board.I.ctl.wdOn, isNull);
  });

  test('19. call-and-response: timeout and ERR leave board state unchanged; OK confirms and updates state', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final link = _FakeLineLink(label: 'fake-ble');
    final bleMesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    await bleMesh.start();
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    App.I.rewire();

    link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":1,"bvol":45,"bmask":127,"bon":1,"lon":1}');
    await Future<void>.delayed(const Duration(milliseconds: 20));
    expect(Board.I.buzzerOn, isTrue);
    expect(Board.I.buzzVol, 45);
    expect(Board.I.ctl.wdOn, isTrue);

    // Timeout with no reply must fail and leave every getter unchanged.
    final audioTimeout = await Board.I.setAudio(buzzer: false, led: true, timeout: const Duration(milliseconds: 120));
    expect(audioTimeout.ok, isFalse);
    expect(Board.I.buzzerOn, isTrue);

    final volTimeout = await Board.I.setBuzzVol(80, timeout: const Duration(milliseconds: 120));
    expect(volTimeout.ok, isFalse);
    expect(Board.I.buzzVol, 45);

    final wdTimeout = await Board.I.setTracking(false, timeout: const Duration(milliseconds: 120));
    expect(wdTimeout.ok, isFalse);
    expect(Board.I.ctl.wdOn, isTrue);

    // ERR reply must fail and leave state unchanged.
    link.onSend = (cmd) {
      if (cmd == 'blescan 50') link.emit('ERR blescan invalid');
    };
    final scanErr = await Board.I.setBleScanPct(50);
    expect(scanErr.ok, isFalse);
    expect(scanErr.error, contains('blescan invalid'));
    expect(Board.I.bleScanPct, isNull);

    // OK replies must confirm and update board state + lastRxLine.
    link.onSend = (cmd) {
      switch (cmd) {
        case 'audio 0 1':
          link.emit('OK audio buzzer=0 led=1');
        case 'buzzvol 70':
          link.emit('OK buzzvol 70');
        case 'buzzcat flock 0':
          link.emit('OK buzzcat mask=0x7d');
        case 'blescan 50':
          link.emit('OK blescan 50 % active');
        case 'wd off':
          link.emit('OK wd off');
      }
    };

    expect((await Board.I.setAudio(buzzer: false, led: true)).ok, isTrue);
    expect(Board.I.buzzerOn, isFalse);
    expect(Board.I.ledOn, isTrue);

    expect((await Board.I.setBuzzVol(70)).ok, isTrue);
    expect(Board.I.buzzVol, 70);

    expect((await Board.I.setBuzzCat('flock', false)).ok, isTrue);
    expect(Board.I.buzzCatMask, 0x7d);

    expect((await Board.I.setBleScanPct(50)).ok, isTrue);
    expect(Board.I.bleScanPct, 50);

    expect((await Board.I.setTracking(false)).ok, isTrue);
    expect(Board.I.ctl.wdOn, isFalse);
    expect(Board.I.lastRxLine, 'OK wd off');

    await bleMesh.stop();
    Board.I.detach();
    Wardrive.I.cancelTimersForTest();
  });

  testWidgets('20. pre-TLM shows Syncing state with disabled switches; stock RST reports buzzer/led without Lite FW', (tester) async {
    tester.view.physicalSize = const Size(420, 1600);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final (link, bleMesh) = (await tester.runAsync(() async {
      final l = _FakeLineLink(label: 'fake-ble');
      return (l, LocalMesh(m, l, store: MeshStore.test(null, false)));
    }))!;
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    applyReconTheme(reconThemeIndex(s.theme));
    liteTab.value = 0;
    App.I.rewire();

    await tester.runAsync(() => bleMesh.start());
    await tester.pumpWidget(
      const OuiSpyApp(
        home: Shell(
          pages: [TrackView(), SizedBox.shrink(), LiteSettingsView()],
        ),
      ),
    );
    await tester.pump(const Duration(milliseconds: 50));

    expect(Board.I.attached, isTrue);
    expect(Board.I.isTracking, isFalse);
    expect(find.text('Syncing...'), findsWidgets);

    await tester.tap(find.text('Settings'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.text('Syncing from board...'), findsWidgets);

    Finder switchFor(String title) => find.descendant(
      of: find.ancestor(of: find.text(title), matching: find.byType(Tile)),
      matching: find.byType(Switch),
    );
    expect(switchFor('Board Buzzer'), findsOneWidget);
    expect(switchFor('Alert LED'), findsOneWidget);
    expect(tester.widget<Switch>(switchFor('Board Buzzer')).onChanged, isNull);
    expect(tester.widget<Switch>(switchFor('Alert LED')).onChanged, isNull);

    await tester.runAsync(() async {
      link.emit('RST {"node":"A1B2C3","fw":"Dec31 21:59:23U","role":"solo","ch":6,"buzzer":1,"led":0}');
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pump(const Duration(milliseconds: 150));

    expect(Board.I.hasLiteFw, isFalse);
    expect(Board.I.buzzerOn, isTrue);
    expect(Board.I.ledOn, isFalse);
    final postBuzzer = tester.widget<Switch>(switchFor('Board Buzzer'));
    final postLed = tester.widget<Switch>(switchFor('Alert LED'));
    expect(postBuzzer.value, isTrue);
    expect(postBuzzer.onChanged, isNotNull);
    expect(postLed.value, isFalse);
    expect(postLed.onChanged, isNotNull);

    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pump(const Duration(milliseconds: 150));
    Board.I.detach();
    await tester.runAsync(() => bleMesh.stop());
    Wardrive.I.cancelTimersForTest();
  });

  test('21. Lite connect avoids bmask overwrite; sendAndConfirm scopes ERR, rejects CRLF/NUL, handles send throw, enforces allowlists', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final link = _FakeLineLink(label: 'fake-ble');
    final bleMesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    await bleMesh.start();
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    App.I.rewire();

    link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":0,"bvol":50,"bmask":5,"bon":1,"lon":1}');
    await Future<void>.delayed(const Duration(milliseconds: 30));
    expect(Board.I.hasLiteFw, isTrue);
    expect(Board.I.buzzCatMask, 5);
    expect(link.sent.any((c) => c.contains('buzzcat mask')), isFalse);

    // Unrelated ERR must be ignored; matching OK confirms.
    link.onSend = (cmd) {
      if (cmd == 'buzzvol 60') {
        link.emit('ERR othercmd nope');
        Timer(const Duration(milliseconds: 25), () => link.emit('OK buzzvol 60'));
      } else if (cmd == 'buzzvol 61') {
        link.emit('ERR buzzvol bad');
      }
    };
    expect((await Board.I.setBuzzVol(60)).ok, isTrue);
    expect(Board.I.buzzVol, 60);
    expect((await Board.I.setBuzzVol(61)).ok, isFalse);
    expect(Board.I.buzzVol, 60);

    // CR/LF/NUL injection rejected before touching wire.
    final beforeInj = link.sent.length;
    expect((await Board.I.sendAndConfirm('buzzvol 60\nfoo', matchOk: (_) => true)).ok, isFalse);
    expect((await Board.I.sendAndConfirm('buzzvol 60\rfoo', matchOk: (_) => true)).ok, isFalse);
    expect((await Board.I.sendAndConfirm('buzzvol 60\x00foo', matchOk: (_) => true)).ok, isFalse);
    expect(link.sent.length, beforeInj);

    // link.send() throwing fails cleanly without uncaught error.
    link.throwOnSend = true;
    final throwRes = await Board.I.setBuzzVol(62);
    expect(throwRes.ok, isFalse);
    link.throwOnSend = false;

    // Allowlists reject unknown preset/category before touching wire.
    final beforeAllow = link.sent.length;
    expect((await Board.I.detSetPresetChecked('invalid_preset', true)).ok, isFalse);
    expect((await Board.I.setBuzzCat('bogus', true)).ok, isFalse);
    expect((await Board.I.testBoardBeep('bogus')).ok, isFalse);
    expect(link.sent.length, beforeAllow);

    await bleMesh.stop();
    Board.I.detach();
    Wardrive.I.cancelTimersForTest();
  });

  test('22. setBlePinConfirmed validates format, sends quietly, and redacts PIN everywhere', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final link = _FakeLineLink(label: 'fake-ble');
    final bleMesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    await bleMesh.start();
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    App.I.rewire();

    link.onSend = (cmd) {
      if (cmd == 'blepin 654321') link.emit('OK blepin 654321');
      if (cmd == 'blepin -') link.emit('OK blepin -');
    };

    final bad = await Board.I.setBlePinConfirmed('012345');
    expect(bad.ok, isFalse);
    expect(link.sent, isEmpty);

    final ok = await Board.I.setBlePinConfirmed('654321');
    expect(ok.ok, isTrue);
    expect(ok.reply ?? '', isNot(contains('654321')));
    expect(bleMesh.console.ring.any((l) => l.line.contains('654321')), isFalse);
    expect(Board.I.lines.oldestFirst.any((l) => l.line.contains('654321')), isFalse);
    expect(Board.I.lastRxSummary, isNot(contains('654321')));

    expect((await Board.I.setBlePinConfirmed('-')).ok, isTrue);

    await bleMesh.stop();
    Board.I.detach();
    Wardrive.I.cancelTimersForTest();
  });

  test('23. offline App.link, renameDevice, Quick Silence reconcile, and OTA suppressWatchdog', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final link = _FakeLineLink(label: 'fake-ble');
    final bleMesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    App.I.rewire();

    // Offline App.link must fall back to LocalMesh (phone store), never stopped Dashboard.
    expect(App.I.link, isA<LocalMesh>());

    // Offline renameDevice saves locally without failing.
    final offRen = await renameDevice('AA:BB:CC:DD:EE:11', 'Test Unit');
    expect(offRen.ok, isTrue);
    expect(m.aliasOf('AA:BB:CC:DD:EE:11'), 'Test Unit');

    // Offline setQuickSilence(true) records pendingBoardSilence without guessing ledOn.
    await setQuickSilence(true);
    expect(s.quickSilence, isTrue);
    expect(s.pendingBoardSilence, isTrue);
    expect(Board.I.ledOn, isNull);

    // Connect, wire board-state sync, emit TLM (bon:1, lon:0) -> must send audio 0 0 and clear pending.
    Board.I.onBoardStateSync = syncBoardStateForTest;
    link.onSend = (cmd) {
      if (cmd == 'audio 0 0') link.emit('OK audio buzzer=0 led=0');
      if (cmd == 'alias AA:BB:CC:DD:EE:11 Unit Two') {
        link.emit('ALIAS {"mac":"AA:BB:CC:DD:EE:11","name":"Unit Two"}');
      }
      if (cmd == 'fwabort') link.emit('OK');
    };
    await bleMesh.start();
    link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":0,"bvol":45,"bmask":127,"bon":1,"lon":0}');
    await Future<void>.delayed(const Duration(milliseconds: 60));
    expect(link.sent, contains('audio 0 0'));
    expect(s.pendingBoardSilence, isNull);
    expect(Board.I.buzzerOn, isFalse);
    expect(Board.I.ledOn, isFalse);

    // Online unified renameDevice confirms ALIAS JSON from board.
    final onRen = await renameDevice('AA:BB:CC:DD:EE:11', 'Unit Two');
    expect(onRen.ok, isTrue);
    expect(link.sent, contains('alias AA:BB:CC:DD:EE:11 Unit Two'));

    // OTA staging toggles link.suppressWatchdog.
    final stageFuture = bleMesh.nodeCmd(bleMesh.selfId, 'fw_stage', {
      'image': List<int>.filled(64, 7),
    });
    await Future<void>.delayed(const Duration(milliseconds: 20));
    expect(link.suppressWatchdog, isTrue);
    await bleMesh.fwAbort();
    await stageFuture;
    expect(link.suppressWatchdog, isFalse);

    Board.I.onBoardStateSync = null;
    await bleMesh.stop();
    Board.I.detach();
    Wardrive.I.cancelTimersForTest();
  });

  testWidgets('24. secondary views render cleanly at phone width with offline/redaction invariants', (tester) async {
    tester.view.physicalSize = const Size(390, 844);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);

    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.detach();
    final (link, bleMesh) = (await tester.runAsync(() async {
      final l = _FakeLineLink(label: 'fake-ble');
      return (l, LocalMesh(m, l, store: MeshStore.test(null, false)));
    }))!;
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = bleMesh;
    applyReconTheme(reconThemeIndex(s.theme));
    App.I.rewire();

    // LiteDeviceView (offline)
    await tester.pumpWidget(const OuiSpyApp(home: LiteDeviceView(mac: 'AA:BB:CC:DD:EE:01')));
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.takeException(), isNull);

    // LiteSignaturesView (offline)
    await tester.pumpWidget(const OuiSpyApp(home: LiteSignaturesView(nodeId: 'A1B2C3')));
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.takeException(), isNull);

    // ConsoleView (offline): disabled input, Lite verbs.
    await tester.pumpWidget(const OuiSpyApp(home: ConsoleView()));
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.text('Board offline'), findsWidgets);
    expect(find.text('status'), findsOneWidget);
    expect(find.text('buzzvol'), findsOneWidget);
    expect(tester.takeException(), isNull);

    // FollowSettings: no Fixed nodes / Back porch.
    await tester.pumpWidget(const OuiSpyApp(home: Scaffold(body: FollowSettings())));
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.textContaining('Fixed nodes'), findsNothing);
    expect(find.textContaining('Back porch'), findsNothing);
    expect(tester.takeException(), isNull);

    // PairingPinSettings (offline): obscured field, Board offline.
    await tester.pumpWidget(const OuiSpyApp(home: Scaffold(body: PairingPinSettings())));
    await tester.pump(const Duration(milliseconds: 50));
    final pinField = tester.widget<TextField>(find.byKey(const ValueKey('pairing-pin-field')));
    expect(pinField.obscureText, isTrue);
    expect(pinField.enabled, isFalse);
    expect(find.text('Board offline'), findsOneWidget);
    expect(tester.takeException(), isNull);

    // SavedMapsView: no SD card copy.
    await tester.pumpWidget(const OuiSpyApp(home: SavedMapsView()));
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.textContaining('SD card'), findsNothing);
    expect(tester.takeException(), isNull);

    // DoctorView (offline).
    await tester.pumpWidget(const OuiSpyApp(home: DoctorView()));
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.takeException(), isNull);

    // Online checks: ConsoleView redacted filter, PairingPinSettings default 123456 warning, LiteSignaturesView online.
    await tester.runAsync(() => bleMesh.start());
    App.I.rewire();
    expect(Board.I.attached, isTrue);
    await tester.runAsync(() async {
      link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":0,"bvol":45,"bmask":127,"bon":1,"lon":1}');
      link.emit('OK blepin 654321');
      link.emit('OK blepin 123456 default');
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pump(const Duration(milliseconds: 150));

    await tester.pumpWidget(const OuiSpyApp(home: ConsoleView()));
    await tester.pump(const Duration(milliseconds: 50));
    final filterFields = find.byType(TextField);
    await tester.enterText(filterFields.first, '654321');
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.text('No line matches'), findsOneWidget);
    expect(tester.takeException(), isNull);

    await tester.pumpWidget(const OuiSpyApp(home: Scaffold(body: PairingPinSettings())));
    await tester.pump(const Duration(milliseconds: 50));
    expect(find.textContaining('123456'), findsWidgets);
    expect(tester.takeException(), isNull);

    await tester.pumpWidget(const OuiSpyApp(home: LiteSignaturesView(nodeId: 'A1B2C3')));
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.takeException(), isNull);

    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pump(const Duration(milliseconds: 150));
    Board.I.detach();
    await tester.runAsync(() => bleMesh.stop());
    Wardrive.I.cancelTimersForTest();
  });

  testWidgets('25. LiteFirmwareView shows Stable and Experimental controls and switches cleanly', (tester) async {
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

    expect(find.text('Stable'), findsOneWidget);
    expect(find.text('Experimental'), findsOneWidget);

    final first = isExperimentalBuild ? ('Stable', 'stable') : ('Experimental', 'experimental');
    final second = isExperimentalBuild ? ('Experimental', 'experimental') : ('Stable', 'stable');
    await tester.tap(find.text(first.$1));
    await tester.pumpAndSettle();
    final prefs = await SharedPreferences.getInstance();
    expect(prefs.getString('lite_fw_channel'), first.$2);

    await tester.tap(find.text(second.$1));
    await tester.pumpAndSettle();
    expect(prefs.getString('lite_fw_channel'), second.$2);
    expect(tester.takeException(), isNull);
  });

  testWidgets('26. custom alert tones: BUZZCFG discovery, setBuzzTone/resetBuzzTones call-and-response, reset, and UI gating', (tester) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.reset();
    Board.I.detach();
    final link = _FakeLineLink(label: 'fake-usb');
    final usbMesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    await usbMesh.start();
    App.I = App.forTest(m, s, Dashboard(m, s))..usb = usbMesh;
    App.I.rewire();
    applyReconTheme(reconThemeIndex(s.theme));

    const buzzCfgLine =
        'BUZZCFG {"v":1,"vol":50,"on":1,"mask":127,'
        '"tones":[{"id":"off","label":"Silent"},{"id":"pip","label":"Single pip"},{"id":"quick_trill","label":"Quick trill"}],'
        '"cats":[{"id":"flock","label":"Flock / ALPR camera","bit":1,"on":1,"tone":"pip","default_tone":"pip"},'
        '{"id":"hit","label":"Other hits","bit":0,"on":1,"tone":"pip","default_tone":"pip"}]}';

    link.emit('TLM {"v":1,"id":"A1B2C3","kind":"ouispyblue","app":"detector","wdon":0,"bvol":50,"bmask":127,"bon":1,"lon":1}');
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
    link.emit(buzzCfgLine);
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));

    if (!ExpFlags.customAlertTones) {
      expect(Board.I.buzzCats, isNull);
      expect(Board.I.buzzTones, isNull);
      expect((await tester.runAsync(() => Board.I.setBuzzTone('flock', 'quick_trill')))!.ok, isFalse);
      expect((await tester.runAsync(() => Board.I.resetBuzzTones()))!.ok, isFalse);

      await tester.pumpWidget(const OuiSpyApp(home: ReconPage(title: 'Settings', body: LiteSettingsView())));
      await tester.pumpAndSettle();
      expect(find.text('Board Alert Tones'), findsNothing);
    } else {
      expect(Board.I.buzzCatCount, 2);
      expect(Board.I.buzzCats!.length, 2);
      expect(Board.I.buzzTones!.length, 3);
      expect(Board.I.buzzCatTone('flock'), 'pip');

      // Unknown category/tone rejected before touching wire.
      final sentBefore = link.sent.length;
      expect((await tester.runAsync(() => Board.I.setBuzzTone('bogus', 'pip')))!.ok, isFalse);
      expect((await tester.runAsync(() => Board.I.setBuzzTone('flock', 'bogus')))!.ok, isFalse);
      expect(link.sent.length, sentBefore);

      // ERR leaves board state unchanged.
      link.onSend = (cmd) {
        if (cmd == 'buzztone flock quick_trill') link.emit('ERR buzztone bad');
      };
      expect((await tester.runAsync(() => Board.I.setBuzzTone('flock', 'quick_trill')))!.ok, isFalse);
      expect(Board.I.buzzCatTone('flock'), 'pip');

      // OK confirms and updates state.
      link.onSend = (cmd) {
        if (cmd == 'buzztone flock quick_trill') link.emit('OK buzztone flock quick_trill');
        if (cmd == 'buzztest quick_trill') link.emit('OK buzztest tone:quick_trill');
        if (cmd == 'buzztone reset') link.emit('OK buzztone reset');
      };
      expect((await tester.runAsync(() => Board.I.setBuzzTone('flock', 'quick_trill')))!.ok, isTrue);
      expect(Board.I.buzzCatTone('flock'), 'quick_trill');
      expect((await tester.runAsync(() => Board.I.testBoardBeep('quick_trill')))!.ok, isTrue);

      await tester.pumpWidget(const OuiSpyApp(home: ReconPage(title: 'Settings', body: LiteSettingsView())));
      await tester.pumpAndSettle();
      expect(find.text('Board Alert Tones'), findsOneWidget);

      expect((await tester.runAsync(() => Board.I.resetBuzzTones()))!.ok, isTrue);
      expect(Board.I.buzzCatTone('flock'), 'pip');

      Board.I.reset();
      expect(Board.I.buzzTones, isNull);
      expect(Board.I.buzzCats, isNull);
      expect(Board.I.buzzCatCount, isNull);
    }

    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pump(const Duration(milliseconds: 150));
    Board.I.detach();
    await tester.runAsync(() => usbMesh.stop());
    await tester.pump(const Duration(seconds: 5));
    Wardrive.I.cancelTimersForTest();
  });
}

class _FakeLineLink implements LineLink {
  _FakeLineLink({this.label = 'fake-usb'});
  final String label;
  final sent = <String>[];
  bool throwOnSend = false;
  void Function(String cmd)? onSend;
  final _lines = StreamController<String>.broadcast();
  final _state = StreamController<bool>.broadcast();
  bool _open = false;
  bool _suppressWatchdog = false;

  @override
  String get name => label;
  @override
  bool get open => _open;
  @override
  bool get suppressWatchdog => _suppressWatchdog;
  @override
  set suppressWatchdog(bool v) => _suppressWatchdog = v;
  @override
  Stream<String> get lines => _lines.stream;
  @override
  Stream<bool> get state => _state.stream;

  void emit(String line) => _lines.add(line);

  void drop() {
    _open = false;
    if (!_state.isClosed) _state.add(false);
  }

  @override
  Future<bool> start() async {
    _open = true;
    _state.add(true);
    return true;
  }

  @override
  Future<void> stop() async {
    _open = false;
    if (!_state.isClosed) _state.add(false);
    if (!_lines.isClosed) unawaited(_lines.close());
    if (!_state.isClosed) unawaited(_state.close());
  }

  @override
  Future<void> send(String line) async {
    if (throwOnSend) throw StateError('simulated write failure');
    sent.add(line);
    onSend?.call(line);
  }
}
