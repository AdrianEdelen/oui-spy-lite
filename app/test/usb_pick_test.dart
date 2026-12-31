// The board picker on a computer (Settings > Connections > Boards on USB), with the fake serial
// backend: every Espressif port listed with what it is, the board picked used at once and kept
// for the next launch, a port not known yet listened to before it is used, the board in use let
// go of on demand and taken back, unplugging and replugging (a restart is waited for), and never
// a write to a port that has not shown it is a board.
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/mac_serial.dart';
import 'package:ouispy_mesh/data/mcp_relay.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:ouispy_mesh/views/usb_boards.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mac_usb_test.dart' show FakeSerial, FakeOpen, s3Port, c5Port, s3Serial, c5Serial, s3Path, c5Path, s3Tlm, until, tick;

// the car node (an OUI SPY on the Recon's firmware) and a radar kit (a XIAO ESP32-C6 mesh sensor)
const ouiSerial = '44:B1:76:AD:54:84', ouiPath = '/dev/cu.usbmodem1301';
const ouiTlm = 'TLM {"v":1,"id":"AD5484","role":"remote","mode":"scan","mesh":1,"ch":4,"kind":"ouispyblue","nodes":[]}';
const kitSerial = '58:E6:C5:19:8D:1C', kitPath = '/dev/cu.usbmodem1401';
const kitTlm = 'TLM {"v":1,"id":"198D1C","role":"remote","kind":"sensor","nodes":[]}';
SerialInfo ouiPort() => const SerialInfo(ouiPath, vid: espVid, pid: 0x1001, serial: ouiSerial, product: 'USB JTAG/serial debug unit');
SerialInfo kitPort() => const SerialInfo(kitPath, vid: espVid, pid: 0x1001, serial: kitSerial, product: 'USB JTAG/serial debug unit');
SerialInfo ftdiPort() => const SerialInfo('/dev/cu.usbserial-A10', vid: 0x0403, pid: 0x6001, serial: 'A10K2B', product: 'FT232R USB UART');

const hour = Duration(hours: 1);

/// The fake backend, with ports that can go: opening a port not listed fails, as it does when a
/// board has gone off the bus.
class _Gone extends FakeSerial {
  /// Every open asked for, by path, whether it opened or not.
  final tried = <String>[];
  @override
  Future<SerialOpen?> open(String path) async {
    tried.add(path);
    if (!ports.any((p) => p.path == path)) {
      lastError = 'could not open it (errno 2)';
      return null;
    }
    return super.open(path);
  }
}

extension on FakeOpen {
  /// The port gone from under its reader (unplugged, or a restart).
  void end() => close();
}

/// What an earlier run proved: the Recon's S3 and the car node are boards, the Recon's C5 is not.
Map<String, Object> proven({String? pick}) => {
  'usbS3Serials': [s3Serial, ouiSerial],
  'usbOtherSerials2': [c5Serial],
  'usbBoardKinds': ['$s3Serial=reconblue', '$ouiSerial=ouispyblue', '$c5Serial=fpv58'],
  'usbPick': ?pick,
};

/// Nothing was written to any port but [boards]'.
void onlyTo(FakeSerial io, [Set<String> boards = const {}]) {
  for (final o in io.opens) {
    if (!boards.contains(o.path)) expect(o.written, isEmpty, reason: 'written to ${o.path}');
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUp(() => SharedPreferences.setMockInitialValues({}));

  test('a MAC from a USB serial number, a node id from the MAC or the TLM', () {
    expect(macOfSerial('7C:0C:5F:49:70:9C'), '7C:0C:5F:49:70:9C');
    expect(macOfSerial('7c0c5f49709c'), '7C:0C:5F:49:70:9C');
    expect(macOfSerial('7C-0C-5F-49-70-9C'), '7C:0C:5F:49:70:9C');
    expect(macOfSerial('A10K2B'), '');
    expect(macOfSerial(''), '');
    final f = MacUsb(FakeSerial());
    expect(f.idOf(s3Serial), '49709C');
    expect(f.idOf('/dev/cu.usbmodem1101'), '');
    expect(MacUsb.tlmId(s3Tlm), '49709C');
    expect(MacUsb.tlmId('TLM {"v":1,"id":"ad5484","kind":"x"}'), 'AD5484');
    expect(MacUsb.tlmId('[GPS] waiting'), '');
  });

  test('every Espressif port is listed with what it is, the one in use first; listing opens nothing', () async {
    SharedPreferences.setMockInitialValues(proven());
    final io = FakeSerial()..ports.addAll([c5Port(), kitPort(), ouiPort(), s3Port(), ftdiPort()]);
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.board!.key, s3Serial, reason: 'automatic: a Recon first');
    final seen = f.seen;
    expect(seen.map((p) => p.key), [s3Serial, ouiSerial, kitSerial, c5Serial], reason: 'the FTDI adapter is no Espressif port');
    expect(seen.map((p) => p.state), [UsbPortState.inUse, UsbPortState.board, UsbPortState.unknown, UsbPortState.notBoard]);
    expect([for (final p in seen) p.kind], ['reconblue', 'ouispyblue', '', 'fpv58']);
    expect([for (final p in seen) p.id], ['49709C', 'AD5484', '198D1C', 'E21064']);
    expect([for (final p in seen) p.mac], [s3Serial, ouiSerial, kitSerial, c5Serial]);
    expect(seen.first.path, s3Path);
    expect([for (final p in seen) p.pickable], [true, true, true, false], reason: 'the C5 is never written to');
    expect(io.opens, isEmpty, reason: 'a known board is used without opening any port; the kit is not listened to while a board is in use');
    await f.enable(false);
  });

  test('a board picked is used at once and the one in use let go of; the pick is kept for the next launch, over a Recon', () async {
    SharedPreferences.setMockInitialValues(proven());
    final io = FakeSerial()..ports.addAll([c5Port(), ouiPort(), s3Port()]);
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board?.key == s3Serial);
    final recon = UsbLink(f.board!);
    expect(await recon.start(), isTrue);
    var events = 0;
    final sub = f.events.listen((_) => events++);
    await f.choose(ouiSerial);
    expect(f.board, isNull, reason: 'the Recon let go of at once');
    await f.scan();
    expect(f.board?.key, ouiSerial);
    expect(f.pick, ouiSerial);
    expect(events, 2, reason: 'one for the board let go of, one for the board picked');
    expect(io.of(ouiPath), isEmpty, reason: 'a known board is opened by its link, not by the search');
    expect(f.seen.map((p) => (p.key, p.state)), [(ouiSerial, UsbPortState.inUse), (s3Serial, UsbPortState.board), (c5Serial, UsbPortState.notBoard)]);
    await recon.stop(); // the app closes the Recon's link (App.pickUsb)
    expect(io.of(s3Path).single.closed, isTrue);
    final car = UsbLink(f.board!);
    expect(await car.start(), isTrue);
    expect(io.of(ouiPath).single.written.first, [10]);
    await car.stop();
    onlyTo(io, {s3Path, ouiPath}); // each by its own link, after it showed it is a board
    await sub.cancel();
    await f.enable(false);
    expect((await SharedPreferences.getInstance()).getString('usbPick'), ouiSerial);

    // the next launch: the board picked at once, though a Recon is known
    final f2 = MacUsb(io, every: hour);
    await f2.enable(true);
    await until(() => f2.board != null);
    expect(f2.board!.key, ouiSerial);
    expect(f2.pick, ouiSerial);
    // automatic again: the board in use stays
    await f2.choose('');
    await f2.scan();
    expect(f2.board?.key, ouiSerial);
    expect((await SharedPreferences.getInstance()).getString('usbPick'), '');
    await f2.enable(false);
  });

  test('a port not known yet, picked: listened to with nothing written, used once it shows it is a board; no other port opened', () async {
    SharedPreferences.setMockInitialValues({
      'usbS3Serials': [s3Serial],
      'usbBoardKinds': ['$s3Serial=reconblue'],
    });
    final io = FakeSerial()
      ..ports.addAll([kitPort(), ouiPort(), s3Port()])
      ..greet[ouiPath] = ((o) => o.say(ouiTlm))
      ..greet[kitPath] = ((o) => o.say(kitTlm));
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board?.key == s3Serial);
    expect(f.seen.firstWhere((p) => p.key == ouiSerial).state, UsbPortState.unknown);
    await f.choose(ouiSerial);
    await until(() => f.board?.key == ouiSerial);
    expect(io.of(kitPath), isEmpty, reason: 'only the port picked is listened to');
    final car = io.of(ouiPath).single;
    expect(car.written, isEmpty, reason: 'nothing written while it showed what it is');
    expect(car.closed, isFalse, reason: 'handed on to its link as it is');
    expect(f.s3, contains(ouiSerial));
    expect(f.kinds[ouiSerial], 'ouispyblue');
    expect(f.ids[ouiSerial], 'AD5484');
    expect(f.seen.first.state, UsbPortState.inUse);
    await f.enable(false);
    expect(car.closed, isTrue, reason: 'switched off: the port the search left open is closed');
  });

  test('a port picked that is not a board (a radar kit): never written to, and the app back on automatic', () async {
    SharedPreferences.setMockInitialValues({
      'usbS3Serials': [s3Serial],
      'usbBoardKinds': ['$s3Serial=reconblue'],
    });
    final io = FakeSerial()
      ..ports.addAll([kitPort(), s3Port()])
      ..greet[kitPath] = ((o) => o.say(kitTlm));
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board?.key == s3Serial);
    await f.choose(kitSerial);
    await f.scan();
    expect(f.other, contains(kitSerial));
    expect(f.kinds[kitSerial], 'sensor');
    expect(f.pick, '', reason: 'a pick that can never be used is not kept');
    expect(f.board?.key, s3Serial, reason: 'automatic: the Recon again');
    final kit = io.of(kitPath).single;
    expect(kit.written, isEmpty);
    expect(kit.closed, isTrue);
    expect(f.seen.map((p) => (p.key, p.state)), [(s3Serial, UsbPortState.inUse), (kitSerial, UsbPortState.notBoard)]);
    // and it cannot be picked again
    await f.choose(kitSerial);
    expect(f.pick, '');
    expect(f.board?.key, s3Serial);
    expect((await SharedPreferences.getInstance()).getStringList('usbBoardKinds'), contains('$kitSerial=sensor'));
    await f.enable(false);
  });

  test('the board picked unplugged: waited for, no other board taken and nothing opened; plugged back in, used at once', () async {
    SharedPreferences.setMockInitialValues(proven(pick: ouiSerial));
    final io = FakeSerial()..ports.addAll([c5Port(), ouiPort(), s3Port(), kitPort()]);
    final f = MacUsb(io, every: hour, regrace: Duration.zero);
    await f.enable(true);
    await until(() => f.board?.key == ouiSerial);
    io.ports.removeWhere((p) => p.key == ouiSerial);
    await f.scan();
    expect(f.board, isNull);
    expect(f.status, contains('not plugged in'));
    final away = f.seen.first;
    expect((away.key, away.state, away.here, away.mac), (ouiSerial, UsbPortState.away, false, ouiSerial));
    await f.scan();
    await f.scan();
    expect(f.board, isNull, reason: 'the Recon is not taken in its place');
    expect(io.opens, isEmpty, reason: 'nor is the kit listened to');
    io.ports.add(ouiPort());
    await f.scan();
    expect(f.board?.key, ouiSerial);
    await f.enable(false);
  });

  test('automatic: the board in use restarting is waited for and taken back, not another; gone longer, another is taken', () async {
    SharedPreferences.setMockInitialValues(proven());
    final io = FakeSerial()..ports.addAll([ouiPort(), s3Port()]);
    final f = MacUsb(io, every: hour, regrace: const Duration(milliseconds: 300));
    await f.enable(true);
    await until(() => f.board?.key == s3Serial);
    await f.choose(ouiSerial);
    await f.scan();
    await f.choose(''); // automatic, the car node in use
    await f.scan();
    expect((f.pick, f.board?.key), ('', ouiSerial));
    // it restarts (an update from the app): its port goes, and comes back
    io.ports.removeWhere((p) => p.key == ouiSerial);
    await f.scan();
    expect(f.board, isNull);
    await f.scan();
    expect(f.board, isNull, reason: 'the Recon is known, but the board in use is waited for');
    expect(f.status, contains('waiting'));
    io.ports.add(ouiPort());
    await f.scan();
    expect(f.board?.key, ouiSerial, reason: 'back from its restart: taken back');
    // gone for longer than the wait: the Recon
    io.ports.removeWhere((p) => p.key == ouiSerial);
    await f.scan();
    expect(f.board, isNull);
    await tick(350);
    await f.scan();
    expect(f.board?.key, s3Serial);
    expect(io.opens, isEmpty);
    await f.enable(false);
  });

  test('let go of: its port closed, no port opened until it is taken back, then the same board, not a Recon', () async {
    SharedPreferences.setMockInitialValues(proven());
    final io = FakeSerial()
      ..ports.addAll([c5Port(), ouiPort(), s3Port(), kitPort()])
      ..greet[kitPath] = ((o) => o.say(kitTlm));
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board?.key == s3Serial);
    await f.choose(ouiSerial);
    await f.scan();
    await f.choose(''); // automatic, the car node in use
    await f.scan();
    expect(f.board?.key, ouiSerial);
    final car = UsbLink(f.board!);
    expect(await car.start(), isTrue);
    final port = io.of(ouiPath).single;
    await f.letGo();
    await car.stop(); // the app closes its link (App.letGoUsb)
    expect(port.closed, isTrue);
    expect((f.board, f.letGone, f.letGoKey), (null, true, ouiSerial));
    expect(f.seen.first.state, UsbPortState.letGo);
    // flashed meanwhile: its port goes and comes back; nothing is opened, nothing taken
    io.ports.removeWhere((p) => p.key == ouiSerial);
    await f.scan();
    io.ports.add(ouiPort());
    await f.scan();
    await f.scan();
    expect(f.board, isNull);
    expect(io.opens, [port], reason: 'only the link\'s own open: nothing while let go of, the kit neither');
    await f.takeBack();
    await f.scan();
    expect(f.board?.key, ouiSerial, reason: 'the board let go of, not the Recon');
    expect(f.letGone, isFalse);
    onlyTo(io, {ouiPath});
    await f.enable(false);
  });

  test('let go of while a port is listened to: closed at once, nothing heard after counts', () async {
    final io = FakeSerial()..ports.add(ouiPort());
    final f = MacUsb(io, listenFor: const Duration(seconds: 10), every: hour);
    await f.enable(true);
    await until(() => io.opens.isNotEmpty);
    expect(f.seen.single.state, UsbPortState.listening);
    await f.letGo();
    final o = io.opens.single;
    expect(o.closed, isTrue);
    o.say(ouiTlm); // too late
    await tick(300);
    expect(f.board, isNull);
    expect(f.s3, isEmpty);
    expect(o.written, isEmpty);
    // switched off and on: taken again
    await f.enable(false);
    io.greet[ouiPath] = (o) => o.say(ouiTlm);
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.letGone, isFalse);
    await f.enable(false);
  });

  test('a kind the app came to drive: a port turned away before is a board now', () async {
    SharedPreferences.setMockInitialValues({
      'usbOtherSerials2': [ouiSerial],
      'usbBoardKinds': ['$ouiSerial=ouispyblue'],
    });
    final io = FakeSerial()..ports.add(ouiPort());
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.s3, {ouiSerial});
    expect(f.other, isEmpty);
    expect(io.opens, isEmpty);
    await f.enable(false);
  });

  test('a board proven before kinds were kept (only a Recon was, then) is listed as a Recon and taken first', () async {
    // the user's Mac: the Recon proven by an app before 2026-11-20, two OUI SPYs since
    SharedPreferences.setMockInitialValues({
      'usbS3Serials': [ouiSerial, s3Serial],
      'usbBoardKinds': ['$ouiSerial=ouispyblue'],
    });
    final io = FakeSerial()..ports.addAll([ouiPort(), s3Port()]);
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.board!.key, s3Serial, reason: 'automatic: a Recon first');
    expect(f.seen.first.kind, 'reconblue');
    expect(f.board!.name, 'Recon (USB)');
    expect(io.opens, isEmpty);
    await f.enable(false);
  });

  test('a known board used without listening: what it runs now learned from its link, its voice packets passed on once', () async {
    SharedPreferences.setMockInitialValues({
      'usbS3Serials': [ouiSerial],
      'usbBoardKinds': ['$ouiSerial=detector'], // a legacy build when it was proven
    });
    final io = FakeSerial()..ports.add(ouiPort());
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.kinds[ouiSerial], 'detector');
    final voice = <List<int>>[];
    ConsoleDemux.onVoice = voice.add;
    addTearDown(() => ConsoleDemux.onVoice = null);
    final link = UsbLink(f.board!);
    final lines = <String>[];
    link.lines.listen(lines.add);
    expect(await link.start(), isTrue);
    final o = io.of(ouiPath).single;
    // a voice packet (type 0x31) with a newline byte in it, then the status line
    o.bytes([0xA5, 0x5A, 0x31, 0, 0, 3, 0x0A, 0x41, 0x42, 0x00, 0x00]);
    o.say(ouiTlm);
    await until(() => f.kinds[ouiSerial] == 'ouispyblue');
    expect(f.ids[ouiSerial], 'AD5484');
    expect(lines, contains(ouiTlm), reason: 'the link has every line as before');
    expect(voice.length, 1, reason: 'the voice packet reached its player once');
    expect((await SharedPreferences.getInstance()).getStringList('usbBoardKinds'), contains('$ouiSerial=ouispyblue'));
    expect(f.board?.key, ouiSerial);
    await link.stop();
    await f.enable(false);
  });

  test('a known board reflashed to a build the app does not drive: let go of at once, never written to again', () async {
    SharedPreferences.setMockInitialValues({
      'usbS3Serials': [ouiSerial],
      'usbBoardKinds': ['$ouiSerial=ouispyblue'],
    });
    final io = FakeSerial()..ports.add(ouiPort());
    final f = MacUsb(io, every: hour);
    await f.enable(true);
    await until(() => f.board != null);
    var events = 0;
    final sub = f.events.listen((_) => events++);
    final link = UsbLink(f.board!);
    expect(await link.start(), isTrue);
    io.of(ouiPath).single.say(kitTlm.replaceFirst('198D1C', 'AD5484'));
    await until(() => f.board == null);
    expect(events, 1, reason: 'the app is told, and stops the link');
    expect(f.other, {ouiSerial});
    expect(f.s3, isEmpty);
    expect(f.seen.single.state, UsbPortState.notBoard);
    await link.stop();
    await f.scan();
    expect(f.board, isNull);
    expect(io.opens.length, 1, reason: 'not opened again');
    await sub.cancel();
    await f.enable(false);
  });

  group('the app', () {
    late Directory tmp;
    setUp(() {
      tmp = Directory.systemTemp.createTempSync('usbpick');
      McpRelay.fileForTests = '${tmp.path}/relay.json';
    });
    tearDown(() {
      McpRelay.fileForTests = null;
      MacUsb.I = null;
      tmp.deleteSync(recursive: true);
    });

    test('a pick links the board picked, the one in use let go of at once; let go of closes the port and opens none; taken back, linked again', () async {
      SharedPreferences.setMockInitialValues(proven());
      final m = Model(), s = Settings();
      s.useDash = false;
      s.useUsb = true;
      App.I = App.forTest(m, s, Dashboard(m, s));
      final io = FakeSerial()..ports.addAll([c5Port(), ouiPort(), s3Port()]);
      final f = MacUsb.I = MacUsb(io, every: hour);
      final sub = f.events.listen((_) => App.I.pick()); // as main.dart wires it
      String? linked() {
        final l = App.I.usb?.link;
        return l is UsbLink ? l.key : null;
      }

      await App.I.pick();
      await until(() => linked() == s3Serial && io.of(s3Path).isNotEmpty);
      await App.I.pickUsb(ouiSerial);
      expect(io.of(s3Path).single.closed, isTrue, reason: 'the Recon let go of at once');
      await until(() => linked() == ouiSerial && io.of(ouiPath).isNotEmpty);
      final car = io.of(ouiPath).single;
      expect(car.closed, isFalse);

      await App.I.letGoUsb();
      expect(App.I.usb, isNull);
      expect(car.closed, isTrue, reason: 'its port free for a flash or the MCP bridge');
      final n = io.opens.length;
      await f.scan();
      await App.I.pick();
      await tick(700);
      expect(io.opens.length, n, reason: 'nothing opened while let go of');
      expect(App.I.usb, isNull);

      await App.I.takeBackUsb();
      await until(() => linked() == ouiSerial && io.of(ouiPath).length == 2);
      expect(io.of(ouiPath).last.closed, isFalse);
      expect(io.of(c5Path), isEmpty, reason: 'the C5 never opened');

      // Board on USB switched off (its switch sets it, then lets go)
      s.useUsb = false;
      await App.I.releaseUsb();
      expect(App.I.usb, isNull);
      expect(io.opens.every((o) => o.closed), isTrue);
      expect(f.enabled, isFalse);
      await sub.cancel();
    });
  });

  group('the app, unplugged and back', () {
    late Directory tmp;
    setUp(() {
      tmp = Directory.systemTemp.createTempSync('usbpick');
      McpRelay.fileForTests = '${tmp.path}/relay.json';
    });
    tearDown(() {
      McpRelay.fileForTests = null;
      MacUsb.I = null;
      tmp.deleteSync(recursive: true);
    });

    test('a board back at another path (Linux numbers its ttyACM ports afresh): its link starts over there', () async {
      SharedPreferences.setMockInitialValues(proven());
      final m = Model(), s = Settings();
      s.useDash = false;
      s.useUsb = true;
      App.I = App.forTest(m, s, Dashboard(m, s));
      const acm0 = '/dev/ttyACM0', acm1 = '/dev/ttyACM1';
      final io = _Gone()..ports.add(const SerialInfo(acm0, vid: espVid, pid: 0x1001, serial: ouiSerial, product: 'USB JTAG/serial debug unit'));
      final f = MacUsb.I = MacUsb(io, every: hour);
      final sub = f.events.listen((_) => App.I.pick());
      UsbLink? link() => App.I.usb?.link is UsbLink ? App.I.usb!.link as UsbLink : null;
      await App.I.pick();
      await until(() => link() != null && io.of(acm0).isNotEmpty);
      final first = link();
      // it restarts (an update): the old port goes, the board comes back as ttyACM1
      io.ports
        ..clear()
        ..add(const SerialInfo(acm1, vid: espVid, pid: 0x1001, serial: ouiSerial, product: 'USB JTAG/serial debug unit'));
      io.of(acm0).single.end();
      await f.scan();
      await until(() => link() != null && !identical(link(), first) && io.of(acm1).isNotEmpty);
      expect(link()!.key, ouiSerial);
      expect(io.of(acm1).single.closed, isFalse);
      expect(io.of(acm0).every((o) => o.closed), isTrue);
      final asked = io.tried.where((p) => p == acm0).length;
      await tick(3500); // past the old link's reconnect time: it was stopped, nothing asks for ttyACM0
      expect(io.tried.where((p) => p == acm0).length, asked);
      expect(io.of(acm1).single.closed, isFalse);
      s.useUsb = false;
      await App.I.releaseUsb();
      await sub.cancel();
    });
  });

  group('Settings > Connections', () {
    Future<void> fonts() async {
      final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
      for (final f in manifest.cast<Map<String, dynamic>>()) {
        final loader = FontLoader(f['family'] as String);
        for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
          loader.addFont(rootBundle.load(a['asset'] as String));
        }
        await loader.load();
      }
    }

    setUpAll(fonts);
    tearDown(() => MacUsb.I = null);

    void nothingCut(WidgetTester t) {
      for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
        expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
      }
    }

    Finder row(String key) => find.byKey(ValueKey('usb-port-$key'));

    testWidgets('the boards on USB by name, kind and MAC, the one in use; a pick, a let go and a take back from there', (t) async {
      t.view.physicalSize = const Size(1440, 2600);
      t.view.devicePixelRatio = 1;
      addTearDown(t.view.reset);
      SharedPreferences.setMockInitialValues(proven());
      FlutterSecureStorage.setMockInitialValues({});
      final m = Model(), s = Settings();
      s.useDash = false;
      s.useUsb = true;
      App.I = App.forTest(m, s, Dashboard(m, s));
      MeshStore.I.nodes['AD5484'] = {'alias': 'car node'};
      final io = FakeSerial()
        ..ports.addAll([c5Port(), kitPort(), ouiPort(), s3Port()]);
      final f = MacUsb.I = MacUsb(io, listenFor: const Duration(seconds: 30), every: hour)..onStatus = m.changed; // as main.dart wires it
      await t.runAsync(() async {
        await f.enable(true);
        await until(() => f.board != null);
        // what follows the connections attached once, here: the taps' picks then attach nothing new
        App.I.rewire();
        await tick(200); // the model's redraw (120 ms after a change) done in this zone
      });
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
      await t.pump(const Duration(milliseconds: 300));
      await t.scrollUntilVisible(find.text('BOARDS ON USB'), 300, scrollable: find.byType(Scrollable).first);
      await t.pump(const Duration(milliseconds: 300));

      // the Recon in use (its link opening), the car node by its fleet name, the kit not yet
      // known, the C5 greyed
      expect(find.descendant(of: row(s3Serial), matching: find.text('Recon 49709C')), findsOneWidget);
      expect(find.descendant(of: row(s3Serial), matching: find.text('OPENING')), findsOneWidget);
      expect(find.descendant(of: row(s3Serial), matching: find.textContaining(s3Serial)), findsOneWidget);
      expect(find.descendant(of: row(s3Serial), matching: find.byKey(ValueKey('usb-letgo-$s3Serial'))), findsOneWidget);
      expect(find.descendant(of: row(ouiSerial), matching: find.text('car node')), findsOneWidget);
      expect(find.descendant(of: row(ouiSerial), matching: find.text('READY')), findsOneWidget);
      expect(find.descendant(of: row(ouiSerial), matching: find.text('OUI SPY (Unified Blue)')), findsOneWidget);
      expect(find.descendant(of: row(kitSerial), matching: find.text('Board 198D1C')), findsOneWidget);
      expect(find.descendant(of: row(kitSerial), matching: find.text('NOT YET KNOWN')), findsOneWidget);
      expect(find.descendant(of: row(kitSerial), matching: find.text('Kind not yet known')), findsOneWidget);
      expect(find.descendant(of: row(c5Serial), matching: find.text('NOT A BOARD')), findsOneWidget);
      expect(find.descendant(of: row(c5Serial), matching: find.byType(IgnorePointer)), findsWidgets);
      expect(find.text('Automatic'), findsWidgets);
      expect(find.text('Boards on USB'.toUpperCase()), findsOneWidget);
      nothingCut(t);
      // the header names the board in use
      expect(usbInUseName(), '49709C', reason: 'no fleet name: its node id, beside what it is');

      // a pick: the car node (no port opened by the search: it is known)
      await t.tap(row(ouiSerial));
      for (var i = 0; i < 5; i++) {
        await t.pump(const Duration(milliseconds: 150)); // the model redraws 120 ms after a change
      }
      expect(f.pick, ouiSerial);
      expect(f.board?.key, ouiSerial);
      expect(find.descendant(of: row(ouiSerial), matching: find.byKey(ValueKey('usb-letgo-$ouiSerial'))), findsOneWidget);
      expect(find.descendant(of: row(s3Serial), matching: find.text('READY')), findsOneWidget);
      expect(usbInUseName(), 'car node');

      // let go of: no board, its row says so with Take back
      await t.tap(find.byKey(ValueKey('usb-letgo-$ouiSerial')));
      for (var i = 0; i < 5; i++) {
        await t.pump(const Duration(milliseconds: 150)); // the model redraws 120 ms after a change
      }
      expect(f.letGone, isTrue);
      expect(f.board, isNull);
      expect(find.descendant(of: row(ouiSerial), matching: find.text('LET GO')), findsOneWidget);
      expect(find.byKey(ValueKey('usb-takeback-$ouiSerial')), findsOneWidget);
      nothingCut(t);

      // taken back
      await t.tap(find.byKey(ValueKey('usb-takeback-$ouiSerial')));
      for (var i = 0; i < 5; i++) {
        await t.pump(const Duration(milliseconds: 150)); // the model redraws 120 ms after a change
      }
      expect(f.letGone, isFalse);
      expect(f.board?.key, ouiSerial);
      onlyTo(io);
      expect(io.opens, isEmpty, reason: 'the search opened nothing: both boards were known, the kit never listened to');

      await t.runAsync(() => f.enable(false));
      await t.pumpWidget(const SizedBox());
    }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));
  });
}
