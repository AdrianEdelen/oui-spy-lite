import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// Builds a valid ESP32-S3 ouispyblue image with a non-aligned tail length to
/// exercise partial trailing chunks for 4096, 1024, and 512 byte transfers.
FwImage _makeTestImage({
  int size = 65536 + 515,
  String buildStamp = 'Dec 31 2026 23:59:59',
}) {
  final b = Uint8List(size);
  for (var i = 0; i < size; i++) {
    b[i] = (i * 31 + (i >> 5) + 17) & 0xFF;
  }
  b[0] = 0xE9;
  final bd = ByteData.sublistView(b);
  bd.setUint16(12, chipEsp32s3, Endian.little);
  bd.setUint32(32, appDescMagic, Endian.little);
  // Zero app desc strings (version, project, time, date)
  for (var i = 48; i < 144; i++) {
    b[i] = 0;
  }
  final marker = ascii.encode('OUISPY-KIND=ouispyblue\x00$buildStamp\x00');
  b.setRange(256, 256 + marker.length, marker);
  return FwImage.parse(b, name: 'ouispyblue-test.bin');
}

class _FakeUsbConn implements UsbConn {
  _FakeUsbConn(this.onCommand);
  final void Function(String line, _FakeUsbConn conn) onCommand;
  final _in = StreamController<Uint8List>.broadcast();
  final _rxBuf = StringBuffer();
  bool closed = false;

  void emitLine(String line) {
    if (!closed && !_in.isClosed) {
      _in.add(Uint8List.fromList(utf8.encode('$line\n')));
    }
  }

  void drop() {
    if (closed) return;
    closed = true;
    unawaited(_in.close());
  }

  @override
  Stream<Uint8List> get input => _in.stream;

  @override
  Future<void> write(Uint8List bytes) async {
    if (closed) return;
    _rxBuf.write(utf8.decode(bytes, allowMalformed: true));
    final text = _rxBuf.toString();
    final parts = text.split('\n');
    _rxBuf
      ..clear()
      ..write(parts.removeLast());
    for (final raw in parts) {
      final line = raw.trim();
      if (line.isNotEmpty) onCommand(line, this);
    }
  }

  @override
  Future<void> close() async {
    if (closed) return;
    closed = true;
    if (!_in.isClosed) await _in.close();
  }
}

class _FakeUsbBoard extends UsbBoard {
  _FakeUsbBoard(this.onCommand);
  final void Function(String line, _FakeUsbConn conn) onCommand;
  _FakeUsbConn? lastConn;
  bool allowConnect = true;

  @override
  String get key => 'fake-usb-1';

  @override
  String get name => 'Fake OUI-SPY USB';

  @override
  Future<UsbConn?> connect(void Function(String) status) async {
    if (!allowConnect) {
      status('offline');
      return null;
    }
    final c = _FakeUsbConn(onCommand);
    lastConn = c;
    return c;
  }
}

class _FakeBleLink implements LineLink {
  _FakeBleLink(this.onCommand);
  final void Function(String line, _FakeBleLink link) onCommand;
  final _lines = StreamController<String>.broadcast();
  final _state = StreamController<bool>.broadcast();
  bool _open = false;
  bool _suppressWatchdog = false;

  void emitLine(String line) {
    if (!_lines.isClosed) _lines.add(line);
  }

  @override
  String get name => 'Fake OUI-SPY BLE';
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
    await _lines.close();
    await _state.close();
  }

  @override
  Future<void> send(String line) async {
    onCommand(line.trim(), this);
  }
}

class _BoardSim {
  _BoardSim({
    this.mode = 'detector',
    this.fast = false,
    this.b64Cap,
    this.onData,
    this.onFwSelf,
    this.onBlue,
  });

  final String id = 'A1B2C3';
  String fw = 'Dec01 10:00:00U';
  final String newFw = 'Dec31 23:59:59U';
  String mode;
  final bool fast;
  final int? b64Cap;
  final bool Function(String cmd, int off, List<int> chunk, void Function(String) emit)? onData;
  final void Function(void Function(String) emit)? onFwSelf;
  final bool Function(String target, void Function(String) emit)? onBlue;

  final commands = <String>[];
  final dataCommands = <String>[];
  final chunkSizes = <int>[];
  int expectedSize = 0;
  String expectedSha = '';
  final received = BytesBuilder(copy: false);
  bool staged = false;
  int stagedSize = 0;
  String stagedSha = '';

  String handle(String cmd, void Function(String) emit) {
    commands.add(cmd);
    if (cmd == 'status') {
      emit('RST {"node":"$id","fw":"$fw","boots":1,"up":42}');
      return '';
    }
    if (cmd == 'feed always') {
      emit('OK feed always (printing)');
      return '';
    }
    if (cmd.startsWith('rstatus ')) {
      emit('CMD {"op":"rstatus","id":1}');
      return '';
    }
    if (cmd == 'mode') {
      emit('OK mode $mode up');
      return '';
    }
    if (cmd.startsWith('blue ')) {
      final target = cmd.substring(5).trim();
      if (onBlue?.call(target, emit) == true) return '';
      mode = target == '-' ? 'none' : target;
      emit('OK blue $target (live)');
      return '';
    }
    if (cmd == 'fwstatus') {
      final extra = [
        if (fast) '"fast":1',
        if (b64Cap != null) '"b64":$b64Cap',
      ].join(',');
      final suffix = extra.isEmpty ? '' : ',$extra';
      emit('OTA {"state":"idle","staged":${staged ? 1 : 0},"size":$stagedSize,"sha":"$stagedSha","c5":0,"running":"app0","pending":0,"psram_free":4000000,"psram_largest":4000000$suffix}');
      return '';
    }
    if (cmd.startsWith('fwbegin ')) {
      final parts = cmd.split(' ');
      expectedSize = int.parse(parts[1]);
      expectedSha = parts[2].toLowerCase();
      received.clear();
      staged = false;
      emit('OK fwbegin');
      return '';
    }
    if (cmd.startsWith('fwdata64 ') || cmd.startsWith('fwdata ')) {
      dataCommands.add(cmd);
      final isB64 = cmd.startsWith('fwdata64 ');
      final parts = cmd.split(' ');
      final off = int.parse(parts[1]);
      final payload = parts[2];
      final bytes = isB64 ? base64Decode(payload) : _hexDecode(payload);
      final intercepted = onData?.call(cmd, off, bytes, emit) ?? false;
      if (intercepted) return '';
      if (off != received.length) {
        emit('ERR fwdata: expected offset ${received.length}');
        return '';
      }
      chunkSizes.add(bytes.length);
      received.add(bytes);
      emit('OK fwdata ${received.length}');
      return '';
    }
    if (cmd == 'fwend') {
      final data = received.toBytes();
      final actualSha = sha256.convert(data).toString().toLowerCase();
      if (data.length != expectedSize) {
        emit('ERR fwend: short image');
        return '';
      }
      if (actualSha != expectedSha) {
        emit('ERR fwend: SHA-256 mismatch');
        return '';
      }
      staged = true;
      stagedSize = data.length;
      stagedSha = actualSha;
      emit('OK fwend staged ${data.length} bytes');
      return '';
    }
    if (cmd == 'fwself') {
      fw = newFw;
      emit('OK installing the staged firmware on this node — rebooting');
      onFwSelf?.call(emit);
      return 'fwself';
    }
    return '';
  }

  static Uint8List _hexDecode(String hex) {
    final out = Uint8List(hex.length ~/ 2);
    for (var i = 0; i < out.length; i++) {
      out[i] = int.parse(hex.substring(i * 2, i * 2 + 2), radix: 16);
    }
    return out;
  }
}

Future<({Model m, LocalMesh mesh, UsbLink link, _FakeUsbBoard board})> _setupUsb(_BoardSim sim) async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  await s.load();
  final board = _FakeUsbBoard((cmd, conn) => sim.handle(cmd, conn.emitLine));
  final link = UsbLink(board);
  final mesh = LocalMesh(m, link);
  App.I = App.forTest(m, s, Dashboard(m, s))..usb = mesh;
  App.I.rewire();
  await mesh.start();
  board.lastConn!.emitLine('TLM {"v":1,"id":"${sim.id}","role":"solo","kind":"ouispyblue","app":"${sim.mode}"}');
  board.lastConn!.emitLine('RST {"node":"${sim.id}","fw":"${sim.fw}","boots":1,"up":42}');
  await Future<void>.delayed(const Duration(milliseconds: 25));
  return (m: m, mesh: mesh, link: link, board: board);
}

Future<void> _waitForRunDone() async {
  final deadline = DateTime.now().add(const Duration(seconds: 10));
  while (FwRun.I.running && DateTime.now().isBefore(deadline)) {
    await Future<void>.delayed(const Duration(milliseconds: 10));
  }
  expect(FwRun.I.running, isFalse, reason: 'FwRun did not finish in time (error=${FwRun.I.error})');
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  late Duration origConfirmEvery, origConfirmFor, origDataWait, origStatusWait;
  setUp(() {
    origConfirmEvery = FwRun.confirmEvery;
    origConfirmFor = FwRun.confirmFor;
    origDataWait = LocalMesh.fwDataWait;
    origStatusWait = LocalMesh.fwStatusWait;
    FwRun.confirmEvery = const Duration(milliseconds: 60);
    FwRun.confirmFor = const Duration(seconds: 3);
  });

  tearDown(() {
    FwRun.confirmEvery = origConfirmEvery;
    FwRun.confirmFor = origConfirmFor;
    LocalMesh.fwDataWait = origDataWait;
    LocalMesh.fwStatusWait = origStatusWait;
    Wardrive.I.cancelTimersForTest();
  });

  group('experimental fast USB/BLE flash', skip: !ExpFlags.fastUsbFlash ? 'ExpFlags.fastUsbFlash is false in Stable builds' : null, () {
  test('1. USB + new firmware negotiates fwdata64 at 4096 B chunks without pausing mode', () async {
    final img = _makeTestImage();
    final sim = _BoardSim(fast: true, b64Cap: 4096, mode: 'detector');
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sim.commands.any((c) => c.startsWith('blue ')), isFalse);
    expect(sim.dataCommands, isNotEmpty);
    expect(sim.dataCommands.every((c) => c.startsWith('fwdata64 ')), isTrue);
    expect(sim.chunkSizes.first, 4096);
    expect(sim.chunkSizes.last, img.size % 4096);
    expect(sim.staged, isTrue);
    expect(sim.stagedSha, img.sha256);
    expect(sim.received.toBytes(), img.bytes);
  });

  test('2. USB + old firmware pauses detector mode, uses 1024 B hex, and restores detector before fwself', () async {
    final img = _makeTestImage();
    final sim = _BoardSim(fast: false, b64Cap: null, mode: 'detector');
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    final pauseIdx = sim.commands.indexOf('blue -');
    final beginIdx = sim.commands.indexWhere((c) => c.startsWith('fwbegin '));
    final restoreIdx = sim.commands.indexOf('blue detector');
    final selfIdx = sim.commands.indexOf('fwself');
    expect(pauseIdx, greaterThanOrEqualTo(0));
    expect(beginIdx, greaterThan(pauseIdx));
    expect(restoreIdx, greaterThan(beginIdx));
    expect(selfIdx, greaterThan(restoreIdx));

    expect(sim.dataCommands.every((c) => c.startsWith('fwdata ')), isTrue);
    expect(sim.chunkSizes.first, 1024);
    expect(sim.chunkSizes.last, img.size % 1024);
    expect(sim.staged, isTrue);
    expect(sim.received.toBytes(), img.bytes);
  });

  test('3. USB + old firmware restores paused detector mode even when staging fails', () async {
    final img = _makeTestImage();
    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'detector',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          emit('ERR fwdata: flash write failed');
          return true;
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sim.commands.contains('blue -'), isTrue);
    expect(sim.commands.contains('blue detector'), isTrue);
    expect(sim.mode, 'detector');
    expect(FwRun.I.error, contains('flash write failed'));
  });

  test('4. self-healing fallback: bad b64 -> 1024 B hex, bad hex / offset-0 timeout -> 512 B hex', () async {
    // 4a: bad b64 -> 1024 B hex -> bad hex -> 512 B hex
    final img = _makeTestImage();
    var rejectB64 = true;
    var reject1024 = true;
    final simA = _BoardSim(
      fast: true,
      b64Cap: 4096,
      onData: (cmd, off, chunk, emit) {
        if (rejectB64 && cmd.startsWith('fwdata64 ')) {
          rejectB64 = false;
          emit('ERR fwdata: bad b64');
          return true;
        }
        if (reject1024 && cmd.startsWith('fwdata ') && chunk.length == 1024) {
          reject1024 = false;
          emit('ERR fwdata: bad hex');
          return true;
        }
        return false;
      },
    );
    final envA = await _setupUsb(simA);
    await FwRun.I.run([simA.id], img: img);
    await _waitForRunDone();
    expect(simA.staged, isTrue);
    expect(simA.received.toBytes(), img.bytes);
    expect(simA.chunkSizes.first, 512);
    await envA.mesh.stop();

    // 4b: offset-0 timeout on 1024 B hex drops down to 512 B hex
    LocalMesh.fwDataWait = const Duration(milliseconds: 120);
    var dropFirst = true;
    final simB = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'mesh',
      onData: (cmd, off, chunk, emit) {
        if (dropFirst && off == 0 && chunk.length == 1024) {
          dropFirst = false;
          return true; // silent drop -> timeout downgrade to 512 B
        }
        return false;
      },
    );
    final envB = await _setupUsb(simB);
    addTearDown(() => envB.mesh.stop());
    await FwRun.I.run([simB.id], img: img);
    await _waitForRunDone();
    expect(simB.staged, isTrue);
    expect(simB.received.toBytes(), img.bytes);
    expect(simB.chunkSizes.first, 512);
  });

  test('5. BLE link caps fwdata64 to 1024 B, stays at 512 B hex on old firmware, and never pauses mode', () async {
    final img = _makeTestImage();

    // New firmware over BLE
    final simNew = _BoardSim(fast: true, b64Cap: 4096, mode: 'detector');
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m1 = Model();
    final s1 = Settings();
    await s1.load();
    final bleNew = _FakeBleLink((cmd, l) => simNew.handle(cmd, l.emitLine));
    final meshNew = LocalMesh(m1, bleNew);
    App.I = App.forTest(m1, s1, Dashboard(m1, s1))..ble = meshNew;
    App.I.rewire();
    await meshNew.start();
    bleNew.emitLine('TLM {"v":1,"id":"${simNew.id}","role":"solo","kind":"ouispyblue","app":"detector"}');
    bleNew.emitLine('RST {"node":"${simNew.id}","fw":"${simNew.fw}","boots":1,"up":42}');
    await Future<void>.delayed(const Duration(milliseconds: 25));

    await FwRun.I.run([simNew.id], img: img);
    await _waitForRunDone();
    expect(simNew.commands.any((c) => c.startsWith('blue ')), isFalse);
    expect(simNew.dataCommands.every((c) => c.startsWith('fwdata64 ')), isTrue);
    expect(simNew.chunkSizes.first, 1024);
    expect(simNew.received.toBytes(), img.bytes);
    await meshNew.stop();

    // Old firmware over BLE
    final simOld = _BoardSim(fast: false, b64Cap: null, mode: 'detector');
    final m2 = Model();
    final s2 = Settings();
    await s2.load();
    final bleOld = _FakeBleLink((cmd, l) => simOld.handle(cmd, l.emitLine));
    final meshOld = LocalMesh(m2, bleOld);
    App.I = App.forTest(m2, s2, Dashboard(m2, s2))..ble = meshOld;
    App.I.rewire();
    await meshOld.start();
    bleOld.emitLine('TLM {"v":1,"id":"${simOld.id}","role":"solo","kind":"ouispyblue","app":"detector"}');
    bleOld.emitLine('RST {"node":"${simOld.id}","fw":"${simOld.fw}","boots":1,"up":42}');
    await Future<void>.delayed(const Duration(milliseconds: 25));

    await FwRun.I.run([simOld.id], img: img);
    await _waitForRunDone();
    expect(simOld.commands.any((c) => c.startsWith('blue ')), isFalse);
    expect(simOld.dataCommands.every((c) => c.startsWith('fwdata ')), isTrue);
    expect(simOld.chunkSizes.first, 512);
    expect(simOld.received.toBytes(), img.bytes);
    await meshOld.stop();
  });

  test('6. self-update _confirm polls immediately after USB reconnect instead of waiting 15 s', () async {
    FwRun.confirmEvery = const Duration(seconds: 15);
    FwRun.confirmFor = const Duration(seconds: 10);

    final img = _makeTestImage(buildStamp: 'Dec 31 2026 23:59:59');
    var rebooted = false;
    late _FakeUsbBoard board;
    final sim = _BoardSim(
      fast: true,
      b64Cap: 4096,
      mode: 'mesh',
      onFwSelf: (_) {
        rebooted = true;
        Future<void>.delayed(const Duration(milliseconds: 20), () {
          board.lastConn?.drop();
        });
      },
    );

    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    board = _FakeUsbBoard((cmd, conn) => sim.handle(cmd, conn.emitLine));
    final link = UsbLink(board);
    final mesh = LocalMesh(m, link);
    App.I = App.forTest(m, s, Dashboard(m, s))..usb = mesh;
    App.I.rewire();
    await mesh.start();
    addTearDown(() => mesh.stop());

    board.lastConn!.emitLine('TLM {"v":1,"id":"${sim.id}","role":"solo","kind":"ouispyblue","app":"mesh"}');
    board.lastConn!.emitLine('RST {"node":"${sim.id}","fw":"Dec01 10:00:00U","boots":1,"up":42}');
    await Future<void>.delayed(const Duration(milliseconds: 25));

    final runFut = FwRun.I.run([sim.id], img: img);
    final dropDeadline = DateTime.now().add(const Duration(seconds: 5));
    while (link.open && DateTime.now().isBefore(dropDeadline)) {
      await Future<void>.delayed(const Duration(milliseconds: 20));
    }
    expect(rebooted, isTrue);
    expect(link.open, isFalse);

    // Clear prior commands to verify status is sent right after reconnect.
    sim.commands.clear();
    // Wait long enough for _confirm to observe !link.open and set next = now().
    await Future<void>.delayed(const Duration(milliseconds: 1200));
    final reconnected = Stopwatch()..start();
    link.again(now: true);
    await _waitForRunDone();
    await runFut;
    reconnected.stop();

    expect(FwRun.I.steps[sim.id]?.state, 'done');
    expect(sim.commands.contains('status'), isTrue);
    expect(reconnected.elapsed, lessThan(const Duration(seconds: 4)));
  });

  test('8. sendQuiet is silenced while FwRun is active over USB', () async {
    final img = _makeTestImage();
    bool? quietSentResult;
    late LocalMesh meshRef;
    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'detector',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          unawaited(
            meshRef.sendQuiet('gps phone 36.0 -79.7 5 1700000000').then((ok) {
              quietSentResult = ok;
            }),
          );
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    meshRef = env.mesh;
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(quietSentResult, isFalse);
    expect(sim.commands.any((c) => c.startsWith('gps ')), isFalse);
  });

  test('9. UsbLink.send serializes concurrent writes strictly in FIFO order', () async {
    final started = <String>[];
    final finished = <String>[];

    final board = _SerialUsbBoard((_) async {});
    final link = UsbLink(board);
    addTearDown(() => link.stop());
    expect(await link.start(), isTrue);

    final gate = Completer<void>();
    board.onWrite = (bytes) async {
      final label = utf8.decode(bytes).trim();
      started.add(label);
      if (label == 'first') await gate.future;
      finished.add(label);
    };

    final f1 = link.send('first');
    final f2 = link.send('second');
    await Future<void>.delayed(const Duration(milliseconds: 20));
    expect(started, ['first']);
    expect(finished, isEmpty);

    gate.complete();
    await Future.wait([f1, f2]);
    expect(started, ['first', 'second']);
    expect(finished, ['first', 'second']);
  });

  test('10. dual USB + BLE suppresses both watchdogs during staging and restores after', () async {
    final img = _makeTestImage();
    late UsbLink usbLink;
    late _FakeBleLink bleLink;
    bool? usbSuppressedDuringData;
    bool? bleSuppressedDuringData;

    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'detector',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          usbSuppressedDuringData = usbLink.suppressWatchdog;
          bleSuppressedDuringData = bleLink.suppressWatchdog;
        }
        return false;
      },
    );

    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    final usbBoard = _FakeUsbBoard((cmd, conn) => sim.handle(cmd, conn.emitLine));
    usbLink = UsbLink(usbBoard);
    final usbMesh = LocalMesh(m, usbLink);
    bleLink = _FakeBleLink((_, _) {});
    final bleMesh = LocalMesh(m, bleLink);
    App.I = App.forTest(m, s, Dashboard(m, s))
      ..usb = usbMesh
      ..ble = bleMesh;
    App.I.rewire();
    await usbMesh.start();
    await bleMesh.start();
    addTearDown(() async {
      await usbMesh.stop();
      await bleMesh.stop();
    });

    usbBoard.lastConn!.emitLine('TLM {"v":1,"id":"${sim.id}","role":"solo","kind":"ouispyblue","app":"detector"}');
    usbBoard.lastConn!.emitLine('RST {"node":"${sim.id}","fw":"${sim.fw}","boots":1,"up":42}');
    await Future<void>.delayed(const Duration(milliseconds: 25));

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(usbSuppressedDuringData, isTrue);
    expect(bleSuppressedDuringData, isTrue);
    expect(usbLink.suppressWatchdog, isFalse);
    expect(bleLink.suppressWatchdog, isFalse);
  });

  test('11. mid-stream timeout downgrades 1024 B -> 512 B and bad hex downgrades 512 B -> 256 B', () async {
    LocalMesh.fwDataWait = const Duration(milliseconds: 80);
    final img = _makeTestImage();
    var midTimeoutsLeft = 2;
    var reject512 = true;
    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'mesh',
      onData: (cmd, off, chunk, emit) {
        if (off == 1024 && chunk.length == 1024 && midTimeoutsLeft > 0) {
          midTimeoutsLeft--;
          return true; // silent drop -> triggers mid-stream downgrade to 512 B on 2nd timeout
        }
        if (off == 1536 && chunk.length == 512 && reject512) {
          reject512 = false;
          emit('ERR fwdata: bad hex'); // triggers final downgrade to 256 B
          return true;
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sim.staged, isTrue);
    expect(sim.received.toBytes(), img.bytes);
    expect(sim.chunkSizes, containsAllInOrder([1024, 512, 256]));
    expect(sim.chunkSizes.last, img.size - (sim.chunkSizes.fold<int>(0, (a, b) => a + b) - sim.chunkSizes.last));
  });

  test('12. non-live rebooting blue - reply waits for reconnect and does not restore mode in finally', () async {
    final img = _makeTestImage();
    late _FakeUsbBoard board;
    late UsbLink link;
    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'detector',
      onBlue: (target, emit) {
        if (target == '-') {
          emit('OK blue - — rebooting');
          Future<void>.delayed(const Duration(milliseconds: 20), () {
            board.lastConn?.drop();
            Future<void>.delayed(const Duration(milliseconds: 80), () {
              link.again(now: true);
            });
          });
          return true;
        }
        return false;
      },
    );

    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    board = _FakeUsbBoard((cmd, conn) => sim.handle(cmd, conn.emitLine));
    link = UsbLink(board);
    final mesh = LocalMesh(m, link);
    App.I = App.forTest(m, s, Dashboard(m, s))..usb = mesh;
    App.I.rewire();
    await mesh.start();
    addTearDown(() => mesh.stop());

    board.lastConn!.emitLine('TLM {"v":1,"id":"${sim.id}","role":"solo","kind":"ouispyblue","app":"detector"}');
    board.lastConn!.emitLine('RST {"node":"${sim.id}","fw":"${sim.fw}","boots":1,"up":42}');
    await Future<void>.delayed(const Duration(milliseconds: 25));

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sim.commands.contains('blue -'), isTrue);
    expect(sim.commands.contains('blue detector'), isFalse);
    expect(sim.staged, isTrue);
    expect(sim.received.toBytes(), img.bytes);
  });

  test('13. recovers from torn TLM-interleaved fwdata replies while still failing fatal flash errors', () async {
    final img = _makeTestImage();
    var sentTornOkSuffix = false;
    var sentTornOkPrefix = false;
    var sentTornExpectedOff = false;
    var sentTornExpectedDigits = false;
    var resentAfterTorn = false;
    late final _BoardSim sim;
    sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'mesh',
      onData: (cmd, off, chunk, emit) {
        if (off == 0 && !sentTornOkSuffix) {
          sentTornOkSuffix = true;
          final end = off + chunk.length;
          sim.received.add(chunk);
          sim.chunkSizes.add(chunk.length);
          emit('OK fwdata ${end}TLM {"v":1,"id":"${sim.id}","up":130}');
          return true;
        }
        if (off == 1024 && !sentTornOkPrefix) {
          sentTornOkPrefix = true;
          final end = off + chunk.length;
          sim.received.add(chunk);
          sim.chunkSizes.add(chunk.length);
          emit('TLM {"v":1,"id":"${sim.id}","up":131}OK fwdata $end');
          return true;
        }
        if (off == 2048 && !sentTornExpectedOff) {
          sentTornExpectedOff = true;
          emit('ERR fwdata: expected offTLM {"v":1,"id":"${sim.id}","up":132}');
          return true;
        }
        if (off == 2048 && !sentTornExpectedDigits) {
          sentTornExpectedDigits = true;
          emit('ERR fwdata: expected offset 204TLM {"v":1,"id":"${sim.id}","up":133}');
          return true;
        }
        if (off == 2048 && sentTornExpectedDigits && !resentAfterTorn) {
          resentAfterTorn = true;
          emit('ERR fwdata: expected offset 2048');
          return true;
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sentTornOkSuffix, isTrue);
    expect(sentTornOkPrefix, isTrue);
    expect(sentTornExpectedOff, isTrue);
    expect(sentTornExpectedDigits, isTrue);
    expect(resentAfterTorn, isTrue);
    expect(sim.staged, isTrue);
    expect(sim.received.toBytes(), img.bytes);

    // Fatal flash write error must still abort immediately.
    final fatalSim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'mesh',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          emit('ERR fwdata: flash write failed');
          return true;
        }
        return false;
      },
    );
    final fatalEnv = await _setupUsb(fatalSim);
    addTearDown(() => fatalEnv.mesh.stop());
    await FwRun.I.run([fatalSim.id], img: img);
    await _waitForRunDone();
    expect(fatalSim.staged, isFalse);
    expect(FwRun.I.error, contains('flash write failed'));
  });
  });

  test('7. Stable build ignores fast/b64 advertisement, skips mode pause, and sends 512 B fwdata hex', skip: ExpFlags.fastUsbFlash ? 'Only applies when ExpFlags.fastUsbFlash is false' : null, () async {
    final img = _makeTestImage();
    final sim = _BoardSim(fast: true, b64Cap: 4096, mode: 'detector');
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(sim.commands.any((c) => c.startsWith('blue ')), isFalse);
    expect(sim.dataCommands, isNotEmpty);
    expect(sim.dataCommands.every((c) => c.startsWith('fwdata ')), isTrue);
    expect(sim.dataCommands.any((c) => c.startsWith('fwdata64 ')), isFalse);
    expect(sim.chunkSizes.first, 512);
    expect(sim.staged, isTrue);
    expect(sim.stagedSha, img.sha256);
    expect(sim.received.toBytes(), img.bytes);
  });

  test('Stable build leaves sendQuiet active during FwRun', skip: ExpFlags.fastUsbFlash ? 'Only applies when ExpFlags.fastUsbFlash is false' : null, () async {
    final img = _makeTestImage();
    bool? quietSentResult;
    late LocalMesh meshRef;
    final sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'detector',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          unawaited(
            meshRef.sendQuiet('gps phone 36.0 -79.7 5 1700000000').then((ok) {
              quietSentResult = ok;
            }),
          );
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    meshRef = env.mesh;
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();

    expect(quietSentResult, isTrue);
    expect(sim.commands.any((c) => c.startsWith('gps ')), isTrue);
  });

  test('Stable build preserves failure on torn expected offTLM reply', skip: ExpFlags.fastUsbFlash ? 'Only applies when ExpFlags.fastUsbFlash is false' : null, () async {
    final img = _makeTestImage();
    late final _BoardSim sim;
    sim = _BoardSim(
      fast: false,
      b64Cap: null,
      mode: 'mesh',
      onData: (cmd, off, chunk, emit) {
        if (off == 0) {
          emit('ERR fwdata: expected offTLM {"v":1,"id":"${sim.id}","up":130}');
          return true;
        }
        return false;
      },
    );
    final env = await _setupUsb(sim);
    addTearDown(() => env.mesh.stop());

    await FwRun.I.run([sim.id], img: img);
    await _waitForRunDone();
    expect(sim.staged, isFalse);
    expect(FwRun.I.error, contains('expected offTLM'));
  });
}

class _SerialUsbConn implements UsbConn {
  _SerialUsbConn(this.onWrite);
  Future<void> Function(Uint8List bytes) onWrite;
  final _in = StreamController<Uint8List>.broadcast();
  bool closed = false;

  @override
  Stream<Uint8List> get input => _in.stream;

  @override
  Future<void> write(Uint8List bytes) => onWrite(bytes);

  @override
  Future<void> close() async {
    if (closed) return;
    closed = true;
    if (!_in.isClosed) await _in.close();
  }
}

class _SerialUsbBoard extends UsbBoard {
  _SerialUsbBoard(this.onWrite);
  Future<void> Function(Uint8List bytes) onWrite;

  @override
  String get key => 'serial-usb-1';

  @override
  String get name => 'Serial Test USB';

  @override
  Future<UsbConn?> connect(void Function(String) status) async => _SerialUsbConn((b) => onWrite(b));
}
