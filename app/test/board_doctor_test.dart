import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/board_doctor.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';

void main() {
  test('1. disconnected board fails link, skips board checks, checks phone GPS', () async {
    final doc = BoardDoctor(
      attached: () => false,
      transport: () => '',
      send: (_) async => false,
      consoleStream: () => null,
      gpsProvider: () => const GpsSample(lat: 37.7749, lon: -122.4194, accuracyM: 12, ageS: 5),
      sampleDuration: Duration.zero,
      probeTimeout: Duration.zero,
    );

    final rep = await doc.run();
    final byId = {for (final c in rep.checks) c.id: c};
    expect(rep.checks.length, 10);
    expect(byId['link']!.status, DoctorStatus.fail);
    expect(byId['identity']!.status, DoctorStatus.skip);
    expect(byId['memory']!.status, DoctorStatus.skip);
    expect(byId['stability']!.status, DoctorStatus.skip);
    expect(byId['ble']!.status, DoctorStatus.skip);
    expect(byId['detector']!.status, DoctorStatus.skip);
    expect(byId['wifi_rf']!.status, DoctorStatus.skip);
    expect(byId['ble_rf']!.status, DoctorStatus.skip);
    expect(byId['buzzer']!.status, DoctorStatus.skip);
    expect(byId['phone_gps']!.status, DoctorStatus.pass);
  });

  test('2. healthy Lite board passes all 10 checks with live RF deltas and redacts secrets', () async {
    final console = StreamController<ConsoleLine>.broadcast();
    var tlmSent = 0;
    final doc = BoardDoctor(
      attached: () => true,
      transport: () => 'USB',
      send: (cmd) async {
        if (cmd == 'diag') {
          console.add(ConsoleLine(
            1,
            'serial',
            'DIAG {"v":1,"id":"712B3C","kind":"ouispyblue","fw":"Dec 31 2026 23:10:18","chip_rev":2,"cores":2,"mhz":240,"flash_mb":8,"part":"app0","ota_pending":0,"reset":1,"crash":"","up_s":120,"heap":145000,"heap_min":120000,"heap_big":90000,"psram":0,"psram_big":0,"nvs_free":320,"nvs_used":180,"nvs_tot":500,"mode":"detector","wd":1,"filters":18,"bvol":45,"bmask":127,"bon":1,"lon":1,"ble_pct":50,"ble_passive":0}',
          ));
          console.add(ConsoleLine(2, 'serial', 'blepin 123456'));
          console.add(ConsoleLine(3, 'serial', 'ap_pass=TopSecretPw'));
        } else if (cmd == 'tlm') {
          tlmSent++;
          final w = tlmSent == 1 ? 10 : 19;
          final b = tlmSent == 1 ? 20 : 34;
          console.add(ConsoleLine(
            4,
            'serial',
            'TLM {"v":1,"id":"712B3C","kind":"ouispyblue","app":"detector","up":120,"heap":145000,"nvs":320,"filters":18,"wdon":1,"wd":[$w,$b],"bvol":45,"bmask":127,"bon":1,"lon":1}',
          ));
        }
        return true;
      },
      consoleStream: () => console.stream,
      expectedBuzzMask: 127,
      gpsProvider: () => const GpsSample(lat: 37.7749, lon: -122.4194, accuracyM: 10, ageS: 4),
      sampleDuration: const Duration(milliseconds: 20),
      probeTimeout: const Duration(milliseconds: 20),
    );

    final rep = await doc.run();
    await console.close();

    expect(rep.failCount, 0);
    expect(rep.warnCount, 0);
    expect(rep.skipCount, 0);
    expect(rep.passCount, 10);
    expect(rep.snapshot.wdWifiDelta, 9);
    expect(rep.snapshot.wdBleDelta, 14);
    final text = rep.toPlainText();
    expect(text, isNot(contains('123456')));
    expect(text, isNot(contains('TopSecretPw')));
    expect(text, isNot(contains('37.77490')));
    expect(text, isNot(contains('-122.41940')));
    expect(text, contains('blepin ***'));
    expect(text, contains('ap_pass=***'));
  });

  test('3. stock ouispyblue warns on identity and skips Lite-only checks', () async {
    final console = StreamController<ConsoleLine>.broadcast();
    final doc = BoardDoctor(
      attached: () => true,
      transport: () => 'BLE',
      send: (cmd) async {
        if (cmd == 'tlm') {
          console.add(ConsoleLine(
            1,
            'ble',
            'TLM {"v":1,"id":"AABBCC","kind":"ouispyblue","app":"detector","up":60,"heap":130000,"nvs":250,"filters":12,"wdon":1,"wd":[5,8]}',
          ));
        } else if (cmd == 'blescan') {
          console.add(ConsoleLine(2, 'ble', 'OK blescan 50 % active (while a phone is linked; the whole radio otherwise)'));
          console.add(ConsoleLine(3, 'ble', 'OK audio buzzer=1 led=0'));
          console.add(ConsoleLine(4, 'ble', 'RST {"node":"AABBCC","fw":"Dec31 23:10:18U"}'));
        }
        return true;
      },
      consoleStream: () => console.stream,
      sampleDuration: Duration.zero,
      probeTimeout: const Duration(milliseconds: 20),
    );

    final rep = await doc.run();
    await console.close();
    final byId = {for (final c in rep.checks) c.id: c};
    expect(byId['identity']!.status, DoctorStatus.warn);
    expect(byId['stability']!.status, DoctorStatus.skip);
    expect(byId['buzzer']!.status, DoctorStatus.skip);
    expect(byId['ble']!.status, DoctorStatus.pass);
    expect(byId['detector']!.status, DoctorStatus.pass);
    expect(rep.snapshot.nodeId, 'AABBCC');
    expect(rep.snapshot.blePassive, isFalse);
    expect(rep.snapshot.buzzerOn, isTrue);
    expect(rep.snapshot.ledOn, isFalse);
  });

  test('4. unhealthy board fails memory, stability, ble, detector and ignores independent phone mask', () {
    final snap = BoardSnapshot(transport: 'USB')
      ..applyDiag({
        'v': 1,
        'id': 'DEAD01',
        'kind': 'ouispyblue',
        'fw': 'Dec 31 2026 23:10:18',
        'reset': 4,
        'crash': 'Guru Meditation',
        'up_s': 4,
        'heap': 20000,
        'heap_min': 10000,
        'heap_big': 8000,
        'nvs_free': 12,
        'nvs_tot': 500,
        'mode': 'detector',
        'wd': 1,
        'filters': 0,
        'bvol': 45,
        'bmask': 0x05,
        'bon': 1,
        'lon': 1,
        'ble_pct': 10,
        'ble_passive': 1,
      });

    final checks = BoardDoctor.evaluateChecks(snap, linesHeard: 3, expectedBuzzMask: 0x7f);
    final byId = {for (final c in checks) c.id: c};
    expect(byId['memory']!.status, DoctorStatus.fail);
    expect(byId['stability']!.status, DoctorStatus.fail);
    expect(byId['ble']!.status, DoctorStatus.fail);
    expect(byId['detector']!.status, DoctorStatus.fail);
    expect(byId['buzzer']!.status, DoctorStatus.pass);
    expect(byId['buzzer']!.summary, contains('0x05'));
  });

  test('5. echoed phone lines do not count as board RX and negative RF deltas warn', () async {
    final console = StreamController<ConsoleLine>.broadcast();
    final doc = BoardDoctor(
      attached: () => true,
      transport: () => 'BLE',
      send: (cmd) async {
        console.add(ConsoleLine(1, 'phone', cmd));
        return true;
      },
      consoleStream: () => console.stream,
      sampleDuration: Duration.zero,
      probeTimeout: const Duration(milliseconds: 20),
    );
    final rep = await doc.run();
    await console.close();
    final byId = {for (final c in rep.checks) c.id: c};
    expect(byId['link']!.status, DoctorStatus.fail);

    final rebootSnap = BoardSnapshot(transport: 'USB')
      ..applyTlm({'id': '712B3C', 'kind': 'ouispyblue', 'app': 'detector', 'wdon': 1, 'wd': [50, 80]})
      ..applyTlm({'id': '712B3C', 'kind': 'ouispyblue', 'app': 'detector', 'wdon': 1, 'wd': [5, 10]});
    final rChecks = BoardDoctor.evaluateChecks(rebootSnap, linesHeard: 2);
    final rById = {for (final c in rChecks) c.id: c};
    expect(rById['wifi_rf']!.status, DoctorStatus.warn);
    expect(rById['wifi_rf']!.summary, contains('reset'));
    expect(rById['ble_rf']!.status, DoctorStatus.warn);
    expect(rById['ble_rf']!.summary, contains('reset'));
  });

  test('6. BUZZCFG dynamic categories parse when customAlertTones is enabled', () async {
    final console = StreamController<ConsoleLine>.broadcast();
    final sent = <String>[];
    final doc = BoardDoctor(
      attached: () => true,
      transport: () => 'USB',
      send: (cmd) async {
        sent.add(cmd);
        if (cmd == 'buzzcfg') {
          Timer(
            const Duration(milliseconds: 5),
            () => console.add(ConsoleLine(
              1,
              'board',
              'BUZZCFG {"v":1,"vol":55,"on":1,"mask":255,"tones":[{"id":"off","label":"Silent"},{"id":"pip","label":"Single pip"}],"cats":['
              '{"id":"hit","label":"Other hits","bit":0,"on":1,"tone":"pip","default_tone":"pip"},'
              '{"id":"custom8","label":"Custom 8","bit":7,"on":1,"tone":"pip","default_tone":"pip"}]}',
            )),
          );
        }
        return true;
      },
      consoleStream: () => console.stream,
      initialFw: 'Jan01 00:00:00U',
      initialNodeId: 'A1B2C3',
      initialMode: 'detector',
      initialKind: 'ouispyblue',
      sampleDuration: Duration.zero,
      probeTimeout: const Duration(milliseconds: 40),
    );
    final rep = await doc.run();
    await console.close();
    if (ExpFlags.customAlertTones) {
      expect(sent, contains('buzzcfg'));
      expect(rep.snapshot.buzzVol, 55);
      expect(rep.snapshot.buzzMask, 255);
      expect(rep.snapshot.buzzCatCount, 2);
      expect(rep.snapshot.buzzCatIds, ['hit', 'custom8']);
    } else {
      expect(sent, isNot(contains('buzzcfg')));
      expect(rep.snapshot.buzzCatCount, isNull);
    }
  });
}
