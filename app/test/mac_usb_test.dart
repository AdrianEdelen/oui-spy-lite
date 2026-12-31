// The Mac's Board on USB with a fake serial backend: a Recon's two Espressif ports, the S3
// told by its TLM line before anything is written, the C5 never written to, a known S3 used
// at once, the port released when switched off, and LocalMesh over the USB link.
import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart' show fwKinds;
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mac_serial.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:shared_preferences/shared_preferences.dart';

const s3Serial = '7C:0C:5F:49:70:9C', c5Serial = 'D0:CF:13:E2:10:64';
const s3Path = '/dev/cu.usbmodem1101', c5Path = '/dev/cu.usbmodem1201';
const s3Tlm = 'TLM {"v":1,"id":"49709C","role":"home","mode":"scan","mesh":1,"kind":"reconblue","nodes":[]}';
const c5Tlm = 'TLM {"v":1,"id":"E21064","role":"remote","kind":"fpv58","mode":"scan"}';

class FakeOpen implements SerialOpen {
  FakeOpen(this.path);
  final String path;
  final _c = StreamController<Uint8List>();
  final written = <List<int>>[];
  bool closed = false;
  @override
  Stream<Uint8List> get data => _c.stream;
  @override
  Future<void> write(Uint8List b) async {
    if (closed) throw StateError('closed');
    written.add(List.of(b));
  }

  @override
  Future<void> close() async {
    closed = true;
    if (!_c.isClosed) await _c.close();
  }

  void say(String line) {
    if (!closed) _c.add(Uint8List.fromList(utf8.encode('$line\r\n')));
  }

  void bytes(List<int> b) {
    if (!closed) _c.add(Uint8List.fromList(b));
  }
}

class FakeSerial implements SerialBackend {
  final ports = <SerialInfo>[];
  final opens = <FakeOpen>[];
  final busy = <String>{};

  /// What a port prints as soon as it is opened.
  final greet = <String, void Function(FakeOpen)>{};
  @override
  String lastError = '';

  @override
  Future<List<SerialInfo>> list() async => List.of(ports);

  @override
  Future<SerialOpen?> open(String path) async {
    if (busy.contains(path)) {
      lastError = 'busy: another program has it';
      return null;
    }
    final o = FakeOpen(path);
    opens.add(o);
    final g = greet[path];
    if (g != null) scheduleMicrotask(() => g(o));
    return o;
  }

  Iterable<FakeOpen> of(String path) => opens.where((o) => o.path == path);
}

SerialInfo s3Port() => const SerialInfo(s3Path, vid: espVid, pid: 0x1001, serial: s3Serial, product: 'USB JTAG/serial debug unit');
SerialInfo c5Port() => const SerialInfo(c5Path, vid: espVid, pid: 0x1001, serial: c5Serial, product: 'USB JTAG/serial debug unit');

Future<void> tick([int ms = 20]) => Future.delayed(Duration(milliseconds: ms));

/// Waits for [f] to hold (the finder's listening runs on real timers).
Future<void> until(bool Function() f, {int ms = 3000}) async {
  final end = DateTime.now().add(Duration(milliseconds: ms));
  while (!f()) {
    if (DateTime.now().isAfter(end)) throw TimeoutException('never happened');
    await tick(10);
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUp(() => SharedPreferences.setMockInitialValues({}));

  test('the TLM kind tells the S3 from the C5', () {
    expect(MacUsb.tlmKind(s3Tlm), 'reconblue');
    expect(MacUsb.tlmKind(c5Tlm), 'fpv58');
    expect(MacUsb.tlmKind('TLM {"v":1,"id":"49709C","kind":"reconblue","app":"x","nod'), 'reconblue'); // cut short
    expect(MacUsb.tlmKind('TLM {"v":1,"id":"49709C"'), isNull); // says nothing: not a verdict
    expect(MacUsb.tlmKind('RST {"node":"AB12CD"}'), isNull);
    expect(MacUsb.tlmKind('[WD] wifi 6 found 3'), isNull);
  });

  test('a Recon: the S3 found by its TLM, nothing written before, the C5 never written to', () async {
    final io = FakeSerial()
      ..ports.addAll([c5Port(), s3Port()])
      ..greet[c5Path] = ((o) => o.say(c5Tlm))
      ..greet[s3Path] = ((o) {
        o.say('[GPS] waiting');
        o.say(s3Tlm);
      });
    final f = MacUsb(io, every: const Duration(hours: 1));
    final found = f.events.first;
    await f.enable(true);
    await found.timeout(const Duration(seconds: 3));
    expect(f.board, isNotNull);
    expect(f.board!.info.serial, s3Serial);
    expect(f.s3, {s3Serial});
    expect(f.other, {c5Serial});
    // the C5 was listened to only: closed, nothing written
    for (final o in io.of(c5Path)) {
      expect(o.written, isEmpty);
      expect(o.closed, isTrue);
    }
    // the S3 is still open (handed on as it is) and nothing has been written to it yet
    final s3 = io.of(s3Path).single;
    expect(s3.closed, isFalse);
    expect(s3.written, isEmpty);

    // the link: a blank line first, the lines the search heard are not lost
    final link = UsbLink(f.board!);
    final lines = <String>[];
    link.lines.listen(lines.add);
    expect(await link.start(), isTrue);
    expect(io.of(s3Path).length, 1, reason: 'the port the search opened is used, not opened again');
    expect(s3.written.first, [10]);
    await tick();
    expect(lines, ['[GPS] waiting', s3Tlm]);
    await link.send('status');
    expect(utf8.decode(s3.written.last), 'status\n');

    // switched off: the port is closed at once
    await link.stop();
    await f.enable(false);
    expect(s3.closed, isTrue);
    expect(io.of(c5Path).every((o) => o.written.isEmpty), isTrue);
  });

  test('a known S3 is used at once and no other port is opened', () async {
    SharedPreferences.setMockInitialValues({'usbS3Serials': [s3Serial]});
    final io = FakeSerial()..ports.addAll([c5Port(), s3Port()]);
    final f = MacUsb(io, every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.board!.info.path, s3Path);
    expect(io.opens, isEmpty, reason: 'nothing is opened until the link opens it');
    final link = UsbLink(f.board!);
    expect(await link.start(), isTrue);
    expect(io.opens.map((o) => o.path), [s3Path]);
    await link.stop();
    expect(io.opens.single.closed, isTrue);
    await f.enable(false);
  });

  test('a silent port is let go and not marked, a busy one waits', () async {
    final io = FakeSerial()
      ..ports.addAll([c5Port(), s3Port()])
      ..busy.add(s3Path);
    final f = MacUsb(io, listenFor: const Duration(milliseconds: 150), every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => io.of(c5Path).isNotEmpty && io.of(c5Path).every((o) => o.closed));
    await until(() => f.status.contains('busy'));
    expect(f.board, isNull);
    expect(f.other, isEmpty, reason: 'silence says nothing about what a port is');
    expect(io.opens.every((o) => o.written.isEmpty), isTrue);
    // the S3 freed (flashing done), its status line on: found on a later scan
    io.busy.clear();
    io.greet[s3Path] = (o) => o.say(s3Tlm);
    // the retry time has not come yet for either port: nothing opened
    final n = io.opens.length;
    await f.scan();
    expect(io.opens.length, n);
    await f.enable(false);
    await f.enable(true); // switched on again: tried afresh
    await until(() => f.board != null);
    expect(f.board!.info.serial, s3Serial);
    await f.enable(false);
    expect(io.opens.every((o) => o.closed), isTrue);
  });

  test('switched off while listening: the port is closed, nothing found', () async {
    final io = FakeSerial()..ports.add(s3Port());
    final f = MacUsb(io, listenFor: const Duration(seconds: 10), every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => io.opens.isNotEmpty);
    await f.enable(false);
    expect(io.opens.single.closed, isTrue);
    io.opens.single.say(s3Tlm); // too late
    await tick(300);
    expect(f.board, isNull);
    expect(f.s3, isEmpty);
  });

  test('link packets passed through by the S3 do not decide anything', () async {
    final io = FakeSerial()
      ..ports.add(s3Port())
      ..greet[s3Path] = ((o) {
        o.bytes([0xA5, 0x5A, 1, 0, 0, 2, 9, 9, 0, 0]); // a C5 status packet, passed through
        o.say(s3Tlm);
      });
    final f = MacUsb(io, every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => f.board != null);
    expect(f.s3, {s3Serial});
    await f.enable(false);
  });

  test('unplugged: the S3 is gone and the app is told', () async {
    SharedPreferences.setMockInitialValues({'usbS3Serials': [s3Serial]});
    final io = FakeSerial()..ports.add(s3Port());
    final f = MacUsb(io, every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => f.board != null);
    final gone = f.events.first;
    io.ports.clear();
    await f.scan();
    await gone.timeout(const Duration(seconds: 1));
    expect(f.board, isNull);
    await f.enable(false);
  });

  test('LocalMesh over the Mac USB link reads the Recon', () async {
    final io = FakeSerial()
      ..ports.add(s3Port())
      ..greet[s3Path] = ((o) => o.say(s3Tlm));
    final f = MacUsb(io, every: const Duration(hours: 1));
    await f.enable(true);
    await until(() => f.board != null);
    final m = Model();
    final mesh = LocalMesh(m, UsbLink(f.board!));
    await mesh.start();
    await tick(50);
    expect(mesh.c.title, 'OUI-SPY Recon · USB');
    final s3 = io.of(s3Path).single;
    s3.say('TLM {"v":1,"id":"49709C","role":"home","mode":"scan","mesh":1,"kind":"reconblue","nodes":[{"id":"AD5484","rssi":-60}]}');
    await tick(50);
    expect(mesh.c.up, isTrue);
    expect(s3.written.first, [10], reason: 'a blank line goes first');
    await mesh.stop();
    await f.enable(false);
    expect(s3.closed, isTrue);
  });

  group('an OUI SPY on the Mac', () {
    const ouiSerial = 'D8:85:AC:00:00:01', ouiPath = '/dev/cu.usbmodem1301';
    const ouiTlm = 'TLM {"v":1,"id":"000001","role":"remote","mode":"scan","mesh":1,"ch":4,"kind":"detector","nodes":[]}';
    SerialInfo ouiPort() => const SerialInfo(ouiPath, vid: espVid, pid: 0x1001, serial: ouiSerial, product: 'USB JTAG/serial debug unit');

    test('found by its TLM kind like a Recon, its kind kept, named as itself', () async {
      final io = FakeSerial()
        ..ports.add(ouiPort())
        ..greet[ouiPath] = ((o) => o.say(ouiTlm));
      final f = MacUsb(io, every: const Duration(hours: 1));
      await f.enable(true);
      await until(() => f.board != null);
      expect(f.board!.info.serial, ouiSerial);
      expect(f.s3, {ouiSerial});
      expect(f.kinds[ouiSerial], 'detector');
      expect(f.board!.name, 'OUI SPY (USB)');
      expect(io.of(ouiPath).single.written, isEmpty, reason: 'nothing written while it was proven');
      final m = Model();
      final mesh = LocalMesh(m, UsbLink(f.board!));
      await mesh.start();
      await tick(50);
      expect(mesh.c.title, 'OUI-SPY · USB');
      await mesh.stop();
      await f.enable(false);
      // the next launch: known at once, with its kind
      final f2 = MacUsb(io, every: const Duration(hours: 1));
      await f2.enable(true);
      await until(() => f2.board != null);
      expect(f2.kinds[ouiSerial], 'detector');
      await f2.enable(false);
    });

    for (final k in MacUsb.boardKinds) {
      test('every build the app drives counts ($k); the Recon\'s C5 does not', () async {
        final io = FakeSerial()
          ..ports.addAll([c5Port(), ouiPort()])
          ..greet[c5Path] = ((o) => o.say(c5Tlm))
          ..greet[ouiPath] = ((o) => o.say(ouiTlm.replaceFirst('"detector"', '"$k"')));
        final f = MacUsb(io, every: const Duration(hours: 1));
        await f.enable(true);
        await until(() => f.board != null);
        expect(f.board!.info.serial, ouiSerial);
        expect(f.other, {c5Serial});
        expect(io.of(c5Path).every((o) => o.written.isEmpty), isTrue);
        await f.enable(false);
      });
    }

    test('a Recon and an OUI SPY both known: the Recon is used', () async {
      SharedPreferences.setMockInitialValues({
        'usbS3Serials': [ouiSerial, s3Serial],
        'usbBoardKinds': ['$ouiSerial=skyspy', '$s3Serial=reconblue'],
      });
      final io = FakeSerial()..ports.addAll([ouiPort(), s3Port()]);
      final f = MacUsb(io, every: const Duration(hours: 1));
      await f.enable(true);
      await until(() => f.board != null);
      expect(f.board!.info.serial, s3Serial);
      expect(f.board!.name, 'Recon (USB)');
      expect(io.opens, isEmpty, reason: 'no port opened to choose');
      await f.enable(false);
    });

    test('a board refused before OUI SPY boards counted is listened to again', () async {
      SharedPreferences.setMockInitialValues({'usbOtherSerials': [ouiSerial]});
      final io = FakeSerial()
        ..ports.add(ouiPort())
        ..greet[ouiPath] = ((o) => o.say(ouiTlm));
      final f = MacUsb(io, every: const Duration(hours: 1));
      await f.enable(true);
      await until(() => f.board != null);
      expect(f.board!.info.serial, ouiSerial);
      await f.enable(false);
    });

    test('the kinds are the firmware library\'s, but a mesh sensor\'s (no board the app drives)', () {
      expect(MacUsb.boardKinds, fwKinds.toSet().difference({'sensor'}));
      expect(MacUsb.boardKinds, isNot(contains('sensor')));
    });
  });
}
