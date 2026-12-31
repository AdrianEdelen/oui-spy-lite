// A Bluetooth advert read out (data/ble_adv.dart), as the capture's PKT "adv" carries it: its
// structures, what the device is (trackers by the Recon's own rules, Apple's Continuity
// messages, Microsoft's beacons, Fast Pair, Eddystone), the kind of address, and adverts that
// are torn or no hex at all.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_adv.dart';
import 'package:ouispy_mesh/data/lookup.dart';

BleAdv _adv(String hex) => BleAdv.fromHex(hex.replaceAll(' ', ''))!;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(Lookup.I.load);

  group('structures', () {
    test('flags, names, TX power, appearance, UUIDs of every size', () {
      final a = _adv(
        '02 01 06 '
        '05 08 4F 55 49 00 '
        '06 09 43 61 66 C3 A9 '
        '02 0A F4 '
        '03 19 40 00 '
        '05 03 0F 18 0A 18 '
        '05 05 78 56 34 12 '
        '11 07 FB 34 9B 5F 80 00 00 80 00 10 00 00 0D 18 00 00',
      );
      expect(a.torn, isFalse);
      expect(a.flags, 6);
      expect(a.flagsText, 'Discoverable, Bluetooth LE only');
      expect(a.names, ['OUI', 'Caf\u00e9'], reason: 'a control byte is left out, UTF-8 read whole');
      expect(a.tx, -12);
      expect(a.appearance, 0x40);
      expect(a.appearanceName, isNotEmpty);
      expect(a.uuids, ['180F', '180A', '12345678', '0000180D00001000800000805F9B34FB']);
      expect(BleAdv.uuidLabel('180F'), endsWith('(180F)'));
      expect(BleAdv.uuidLabel('0000180D00001000800000805F9B34FB'), endsWith('(180D)'), reason: 'on the base UUID: a 16-bit one');
      expect(BleAdv.uuidLabel('6BA1B21815A8461F9FA85DCAE273EAFD'), '6BA1B218-15A8-461F-9FA8-5DCAE273EAFD');
      final rows = {for (final (k, v) in a.rows()) k: v};
      expect(rows['Broadcast name'], 'OUI, Caf\u00e9');
      expect(rows['TX power'], '-12 dBm');
      expect(rows['Flags'], 'Discoverable, Bluetooth LE only');
      expect(rows['Services']!.split('\n'), hasLength(4));
    });

    test('a structure that runs past the end stops the reading; padding ends it; no hex is none', () {
      final t = _adv('02 01 06 14 09 41 42');
      expect(t.torn, isTrue);
      expect(t.flags, 6);
      expect(t.names, isEmpty);
      expect(t.hexLines, '02 01 06\n14 09 41 42');
      final p = _adv('02 01 1A 00 05 09 41 42 43 44');
      expect(p.torn, isFalse);
      expect(p.names, isEmpty, reason: 'after a zero length the rest is padding');
      expect(p.flagsText, 'Discoverable, LE and Classic Bluetooth');
      expect(_adv('02 01 05').flagsText, 'Briefly discoverable, Bluetooth LE only');
      expect(_adv('02 01 04').flagsText, 'Not discoverable, Bluetooth LE only');
      for (final bad in ['', 'XYZ1', '0201060', '02 01 0G']) {
        expect(BleAdv.fromHex(bad), isNull, reason: bad);
      }
      // the shortest company data and service data, and empty ones: read, never a throw
      expect(_adv('03 FF 4C 00').says.single.line, 'Company data from Apple');
      expect(_adv('01 FF').mfr, isEmpty);
      expect(_adv('03 16 2C FE').svcData.single.$2, isEmpty);
    });

    test('the raw advert a structure a line', () {
      final a = _adv('02 01 06 0A FF 4C 00 10 05 0B 1C 6E 2B 3F');
      expect(a.hexLines, '02 01 06\n0A FF 4C 00 10 05 0B 1C 6E 2B 3F');
    });
  });

  group('what it is', () {
    test('Apple: Nearby Info and Handoff, an Apple device', () {
      final a = _adv('02 01 1A 0A FF 4C 00 10 05 0B 1C 6E 2B 3F');
      expect(a.company, 'Apple');
      expect(a.what, 'Apple device');
      expect(a.says.single.line, 'Nearby Info: an iPhone, iPad, Mac or Apple Watch nearby');
      expect(a.tracker, isFalse);
      final b = _adv('1A FF 4C 00 0C 0E 00 C1 2D 4A 6B 79 9E 1F 0F 7A 5D 21 8C 77 10 05 01 18 1A 2B 3C');
      expect([for (final s in b.says) s.line], [
        'Handoff: an iPhone, iPad or Mac offering what it was doing',
        'Nearby Info: an iPhone, iPad, Mac or Apple Watch nearby',
      ]);
      expect({for (final (k, v) in b.rows()) k: v}['Company'], 'Apple, Inc.');
    });

    test('Apple Find My away from its owner: the Recon\'s tracker rules (AirTag, AirPods, an accessory, a phone)', () {
      String findMy(String status) => '1E FF 4C 00 12 19 $status ${'AB ' * 22}01 00';
      final tag = _adv(findMy('10'));
      expect(tag.what, 'AirTag');
      expect(tag.tracker, isTrue);
      expect(tag.says.single.line, 'Find My, away from its owner: AirTag');
      expect(_adv(findMy('30')).what, 'AirPods');
      expect(_adv(findMy('20')).what, 'Find My accessory');
      final phone = _adv(findMy('00'));
      expect(phone.tracker, isFalse);
      expect(phone.says.single.line, 'Find My, away from its owner: an iPhone, iPad or Mac');
      final near = _adv('07 FF 4C 00 12 02 34 02');
      expect(near.what, 'Find My device');
      expect(near.says.single.line, 'Find My, near its owner');
      // cut short by the line: still read from what is there
      expect(_adv('1E FF 4C 00 12 19 10 AB AB').torn, isTrue);
    });

    test('Apple: iBeacon, AirPods or Beats, AirPlay, HomeKit, Instant Hotspot, an unknown message', () {
      final b = _adv('1A FF 4C 00 02 15 E2 C5 6D B5 DF FB 48 D2 B0 60 D0 F5 A7 10 96 E0 00 01 00 02 C5');
      expect(b.what, 'iBeacon');
      expect(b.says.single.line, 'iBeacon E2C56DB5-DFFB-48D2-B060-D0F5A71096E0, major 1, minor 2, -59 dBm at 1 m');
      expect(_adv('1E FF 4C 00 07 19 01 0E 20 2B 99 8F 01 00 05 ${'00 ' * 16}').what, 'AirPods or Beats');
      expect(_adv('0A FF 4C 00 09 05 03 00 C0 A8 01').what, 'AirPlay receiver');
      expect(_adv('0A FF 4C 00 06 05 01 02 03 04 05').what, 'HomeKit accessory');
      expect(_adv('0B FF 4C 00 0E 06 00 00 01 02 03 04').what, 'iPhone or iPad');
      expect(_adv('06 FF 4C 00 0B 01 00').what, 'Apple Watch');
      final u = _adv('06 FF 4C 00 2A 01 00');
      expect(u.what, 'Apple device');
      expect(u.says.single.line, 'Apple message 0x2A');
    });

    test('Microsoft: the Connected Devices beacon says what it is; Swift Pair', () {
      String cdp(String type) => '1E FF 06 00 01 $type 20 02 ${'5A ' * 23}';
      final desk = _adv(cdp('09'));
      expect(desk.bytes.length, 31);
      expect(desk.what, 'Windows desktop');
      expect(desk.says.single.line, 'Microsoft Connected Devices beacon: a Windows desktop');
      expect(_adv(cdp('0F')).what, 'Windows laptop');
      expect(_adv(cdp('10')).what, 'Windows tablet');
      expect(_adv(cdp('01')).what, 'Xbox');
      expect(_adv(cdp('08')).what, 'Android phone');
      expect(_adv(cdp('06')).what, 'iPhone');
      expect(_adv(cdp('06')).says.single.line, 'Microsoft Connected Devices beacon: an iPhone');
      expect(_adv(cdp('49')).what, 'Windows desktop', reason: 'the version bits above the type');
      expect(_adv(cdp('3E')).what, 'Windows device');
      expect(_adv('06 FF 06 00 03 00 80').what, 'Swift Pair accessory');
      expect(_adv('05 FF 06 00 22 00').says.single.line, 'Microsoft beacon 0x22');
    });

    test('Google Fast Pair, Eddystone (URL read out), Find Hub', () {
      final fp = _adv('06 16 2C FE 0A 0B 0C');
      expect(fp.what, 'Fast Pair accessory');
      expect(fp.says.single.line, 'Google Fast Pair: an accessory ready to pair (model 0A0B0C)');
      expect(_adv('0A 16 2C FE 00 41 11 22 33 44 55').says.single.line, 'Google Fast Pair: an accessory paired to an account');
      final url = _adv('03 03 AA FE 0D 16 AA FE 10 EE 03 67 6F 6F 67 6C 65 07');
      expect(url.what, 'Eddystone beacon');
      expect(url.says.single.line, 'Eddystone URL beacon: https://google.com');
      expect(_adv('04 16 AA FE 20').says.single.line, startsWith('Eddystone TLM'));
      final hub = _adv('0C 16 AA FE 40 01 02 03 04 05 06 07 08');
      expect(hub.what, 'Google Find Hub tag');
      expect(hub.tracker, isTrue);
      expect(_adv('0C 16 AA FE 41 01 02 03 04 05 06 07 08').what, 'Google Find Hub tag, separated');
    });

    test('trackers by service UUID, listed or carrying data; a Meshtastic node by its 128-bit one', () {
      expect(_adv('02 01 06 03 03 ED FE').what, 'Tile');
      expect(_adv('03 03 EC FE').what, 'Tile, not activated');
      expect(_adv('05 16 5A FD 01 02').what, 'Samsung SmartTag');
      expect(_adv('03 02 33 FE').what, 'Chipolo');
      expect(_adv('03 03 B2 FC').what, 'tracker (DULT standard)');
      final mesh = _adv('11 07 FD EA 73 E2 CA 5D A8 9F 1F 46 A8 15 18 B2 A1 6B');
      expect(mesh.uuids.single, '6BA1B21815A8461F9FA85DCAE273EAFD');
      expect(mesh.what, 'Meshtastic node');
      // a tracker wins over whose it is
      expect(_adv('03 03 ED FE 05 FF 75 00 01 02').what, 'Tile');
    });

    test('only whose it is: the company; nothing at all: nothing', () {
      final s = _adv('05 FF 75 00 01 02');
      expect(s.company, contains('Samsung'));
      expect(s.what, '${s.company} device');
      expect(s.says.single.line, 'Company data from ${s.company}');
      final none = _adv('02 01 06 05 09 54 45 53 54');
      expect(none.what, '');
      expect(none.says, isEmpty);
      expect({for (final (k, _) in none.rows()) k}, {'Broadcast name', 'Flags'});
    });
  });

  test('the kind of Bluetooth address: its top two bits when random, never the Wi-Fi bit', () {
    expect(bleAddressKind('7F:47:00:1F:67:FF', random: true), startsWith('Resolvable private'));
    expect(bleAddressKind('05:75:1C:6A:DE:03', random: true), startsWith('Non-resolvable private'));
    expect(bleAddressKind('08:DB:7C:74:B6:C1', random: true), startsWith('Non-resolvable private'));
    expect(bleAddressKind('C4:11:22:33:44:55', random: true), startsWith('Random static'));
    expect(bleAddressKind('BF:11:22:33:44:55', random: true), 'Random (a reserved kind)');
    expect(bleAddressKind('F4:9D:8A:82:7E:08', random: false), startsWith('Public'));
  });
}
