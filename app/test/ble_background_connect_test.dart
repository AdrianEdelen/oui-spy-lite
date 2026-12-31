// A phone paired with its board links it through Android's background connect (ble_link.dart
// BleLink._bg): no listen first and no time limit, so the phone's Bluetooth links the board the
// moment it is in range, screen off or not. Everything else keeps the listen-then-connect it had.
// And a link that is wanted always has a next try coming: a no on the permission, an ask that never
// answers, a try that throws, or a retry that comes due while a try is under way never leave it
// down with nothing to bring it back.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/ble_link.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

const _id = 'AA:BB:CC:DD:EE:FF';
const _label = 'OUI-SPY Recon 49709C';

/// The plugin as the link sees it: every connect asked for (its time limit), every listen, and
/// a board that answers the status ask.
class _Io implements BleIo {
  final connects = <Duration?>[];
  final scans = <List<Uuid>>[];
  final modes = <ScanMode>[];
  final writes = <String>[];
  int cancels = 0;
  int throwsLeft = 0; // connects that throw at once, as a plugin that is gone does
  List<DiscoveredDevice> heard = [];
  StreamController<ConnectionStateUpdate>? conn;
  StreamController<List<int>>? rx;

  @override
  Stream<BleStatus> get statusStream => Stream.value(BleStatus.ready);

  @override
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true}) {
    scans.add(withServices);
    modes.add(scanMode);
    return Stream.fromIterable(heard);
  }

  @override
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout}) {
    connects.add(connectionTimeout);
    if (throwsLeft > 0) {
      throwsLeft--;
      throw StateError('the plugin is gone');
    }
    final c = StreamController<ConnectionStateUpdate>(onCancel: () => cancels++);
    conn = c;
    return c.stream;
  }

  @override
  Stream<List<int>> subscribeToCharacteristic(QualifiedCharacteristic characteristic) {
    final c = StreamController<List<int>>();
    rx = c;
    return c.stream;
  }

  @override
  Future<List<int>> readCharacteristic(QualifiedCharacteristic characteristic) async => const [];

  @override
  Future<void> writeCharacteristicWithResponse(QualifiedCharacteristic characteristic, {required List<int> value}) async {
    writes.add(utf8.decode(value));
    Timer.run(() => rx?.add(utf8.encode('OK status\n'))); // the board answers at once
  }

  @override
  Future<void> writeCharacteristicWithoutResponse(QualifiedCharacteristic characteristic, {required List<int> value}) async => writes.add(utf8.decode(value));

  @override
  Future<int> requestMtu({required String deviceId, required int mtu}) async => mtu;

  @override
  Future<void> clearGattCache(String deviceId) async {}

  void up() => conn!.add(const ConnectionStateUpdate(deviceId: _id, connectionState: DeviceConnectionState.connected, failure: null));

  void gone() => conn!.add(const ConnectionStateUpdate(
        deviceId: _id,
        connectionState: DeviceConnectionState.disconnected,
        failure: GenericFailure(code: ConnectionError.failedToConnect, message: 'Bluetooth went off'),
      ));
}

Future<void> _until(bool Function() ok, {String what = '', int secs = 5}) async {
  final end = DateTime.now().add(Duration(seconds: secs));
  while (!ok()) {
    if (DateTime.now().isAfter(end)) fail('not $what in $secs s');
    await Future<void>.delayed(const Duration(milliseconds: 10));
  }
}

/// The board advertising (a Recon advertises only while nothing is linked to it).
final _board = DiscoveredDevice(id: _id, name: '', serviceData: const {}, manufacturerData: Uint8List(0), rssi: -50, serviceUuids: [nusService]);

void main() {
  late _Io io;
  late Duration answer;
  late Duration permLimit;
  late Duration lookEvery;
  late Duration grace;

  setUp(() {
    io = _Io();
    BleIo.debugIo = io;
    answer = BleLink.bgAnswer;
    permLimit = BleLink.permLimit;
    lookEvery = BleLink.bgLookEvery;
    grace = BleLink.bgGrace;
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    BleLink.debugPaired = (_) async => true;
  });

  tearDown(() {
    BleIo.debugIo = null;
    BleLink.debugPaired = null;
    BleLink.bgAnswer = answer;
    BleLink.debugPermission = null;
    BleLink.permLimit = permLimit;
    BleLink.bgLookEvery = lookEvery;
    BleLink.bgGrace = grace;
    debugDefaultTargetPlatformOverride = null;
  });

  test('a paired board: one background connect, no listen first, up when it comes in range', () async {
    final link = BleLink(_id, _label);
    final started = link.start();
    await pumpEventQueue();
    expect(io.scans, isEmpty, reason: "no listen: the phone's Bluetooth looks for it");
    expect(io.connects, [Duration.zero], reason: "no time limit: Android's background connect");
    expect(link.trying, isTrue, reason: "the app's own board scan waits meanwhile");
    io.up();
    expect(await started, isTrue);
    expect(link.open, isTrue);
    expect(link.trying, isFalse);
    expect(io.writes.first, 'status\n');
    await pumpEventQueue();
    // (in 20-byte writes: the least MTU here)
    expect(RegExp(r'phonestat ble .* a1 ').hasMatch(io.writes.join()), isTrue, reason: 'the Recon log says it came through a background connect');
    await link.stop();
    expect(io.cancels, 1);
  });

  test('a paired link that drops: its background connect is asked for again at once, not after a wait', () async {
    final link = BleLink(_id, _label);
    final started = link.start();
    await pumpEventQueue();
    io.up();
    expect(await started, isTrue);
    io.gone(); // the board let it go, or restarted
    await pumpEventQueue();
    expect(io.connects, [Duration.zero, Duration.zero], reason: 'no timer between: a dozing phone may not run one until it wakes');
    expect(link.trying, isTrue);
    io.up();
    await _until(() => link.open, what: 'up again');
    await link.stop();
  });

  test('the caller is answered within the limit and the connect goes on until the board is back', () async {
    BleLink.bgAnswer = const Duration(milliseconds: 50);
    final link = BleLink(_id, _label);
    expect(await link.start(), isFalse, reason: 'not yet: the app is not held up while the board is away');
    expect(io.cancels, 0, reason: 'the background connect is still waiting');
    expect(link.trying, isTrue);
    await link.kick(); // the app back in front, just after
    expect(io.connects, hasLength(1), reason: 'a fresh background connect is left to Android');
    io.up(); // in range again, minutes later
    await _until(() => link.open, what: 'up');
    expect(io.connects, hasLength(1));
    await link.stop();
  });

  test('a background connect that fails is asked for again, as a background connect', () async {
    final link = BleLink(_id, _label);
    unawaited(link.start());
    await pumpEventQueue();
    io.gone();
    await _until(() => io.connects.length == 2, what: 'asked again');
    expect(io.connects, [Duration.zero, Duration.zero]);
    expect(io.scans, isEmpty);
    await link.stop();
  });

  test('not paired, or not Android: a listen first, then a connect with a time limit, as before', () async {
    io.heard = [
      DiscoveredDevice(id: _id, name: '', serviceData: const {}, manufacturerData: Uint8List(0), rssi: -50, serviceUuids: [nusService]),
    ];
    BleLink.debugPaired = (_) async => false;
    final unpaired = BleLink(_id, _label);
    unawaited(unpaired.start());
    await _until(() => io.connects.isNotEmpty, what: 'a connect');
    expect(io.scans, [
      [nusService],
    ]);
    expect(io.connects.single, const Duration(seconds: 6));
    await unpaired.stop();

    BleLink.debugPaired = (_) async => true;
    debugDefaultTargetPlatformOverride = TargetPlatform.iOS;
    final iphone = BleLink(_id, _label);
    unawaited(iphone.start());
    await _until(() => io.connects.length == 2, what: "the iPhone's connect");
    expect(io.scans, hasLength(2));
    expect(io.connects.last, const Duration(seconds: 6));
    await iphone.stop();
  });

  group('a wanted link always has a next try coming', () {
    test('a no on the Bluetooth permission is asked again after the backoff', () async {
      var asks = 0;
      BleLink.debugPermission = () async => asks++ > 0; // no, then yes (the person allowed it)
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse);
      expect(io.connects, isEmpty);
      expect(link.debugRetrying, isTrue, reason: 'a next try is coming');
      await _until(() => io.connects.isNotEmpty, what: 'asked again');
      expect(asks, 2);
      io.up();
      await _until(() => link.open, what: 'up');
      await link.stop();
    });

    test('a permission ask that never answers does not hold the link', () async {
      var asks = 0;
      BleLink.permLimit = const Duration(milliseconds: 50);
      BleLink.debugPermission = () => asks++ == 0 ? Completer<bool>().future : Future.value(true);
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse);
      await _until(() => io.connects.isNotEmpty, what: 'a connect after the ask was given up');
      io.up();
      await _until(() => link.open, what: 'up');
      await link.stop();
    });

    test('a try that throws is followed by another', () async {
      io.throwsLeft = 1;
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse, reason: 'answered, not thrown at the caller');
      await _until(() => io.connects.length == 2, what: 'tried again');
      expect(link.trying, isTrue);
      io.up();
      await _until(() => link.open, what: 'up');
      await link.stop();
    });

    test("a retry that comes due while a try is under way leaves that try's connect alone", () async {
      io.heard = [
        DiscoveredDevice(id: _id, name: '', serviceData: const {}, manufacturerData: Uint8List(0), rssi: -50, serviceUuids: [nusService]),
      ];
      BleLink.debugPaired = (_) async => false; // a connect with a time limit, after a listen
      final link = BleLink(_id, _label);
      unawaited(link.start());
      await _until(() => io.connects.isNotEmpty, what: 'a connect');
      link.debugDrop(wasUp: false); // a retry asked for meanwhile (300 ms)
      await Future<void>.delayed(const Duration(milliseconds: 600));
      expect(io.cancels, 0, reason: 'the connect under way was not let go');
      expect(io.connects, hasLength(1));
      io.up();
      await _until(() => link.open, what: 'up');
      await link.stop();
    });
  });

  // 2026-12-08: a Recon switched off and on in the field was not linked again until the phone's
  // Bluetooth was switched off and on. Its background connect was left waiting, and nothing else
  // asked while the app stayed open. The app now listens for the board while one waits.
  group('a background connect that never links a board it can hear', () {
    setUp(() {
      BleLink.bgAnswer = const Duration(milliseconds: 50);
      BleLink.bgLookEvery = const Duration(milliseconds: 100);
      BleLink.bgGrace = const Duration(milliseconds: 100);
    });

    test('is let go, and the board connected directly', () async {
      io.heard = [_board];
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse);
      expect(io.connects, [Duration.zero]);
      await _until(() => io.connects.length == 2, what: 'a direct connect');
      expect(io.cancels, 1, reason: 'the background connect let go first');
      expect(io.connects.last, const Duration(seconds: 6), reason: 'a connect with a time limit, as for a board not paired');
      expect(io.modes, [ScanMode.balanced, ScanMode.lowLatency], reason: "the app's look, then the direct try's own listen");
      io.up();
      await _until(() => link.open, what: 'up');
      await pumpEventQueue();
      expect(RegExp(r'phonestat ble .* d1 ').hasMatch(io.writes.join()), isTrue, reason: 'the Recon log says it came through a direct connect');
      io.gone(); // and when that link drops, a background connect again, at once
      await pumpEventQueue();
      expect(io.connects, [Duration.zero, const Duration(seconds: 6), Duration.zero]);
      await link.stop();
    });

    test('a board not heard: the background connect is left to wait', () async {
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse);
      await _until(() => io.scans.length >= 2, what: 'two looks', secs: 10);
      expect(io.connects, [Duration.zero]);
      expect(io.cancels, 0);
      await link.stop();
    });

    test('one that links the board while the app waits on it is left alone', () async {
      BleLink.bgGrace = const Duration(milliseconds: 400);
      io.heard = [_board];
      final link = BleLink(_id, _label);
      expect(await link.start(), isFalse);
      await _until(() => io.scans.isNotEmpty, what: 'a look');
      io.up(); // the phone's Bluetooth links it after all
      await _until(() => link.open, what: 'up');
      await Future<void>.delayed(const Duration(milliseconds: 600));
      expect(io.connects, [Duration.zero], reason: 'no direct connect');
      expect(io.cancels, 0);
      await link.stop();
    });

    test('a direct try that fails is followed by a background connect again', () async {
      io.heard = [_board];
      final link = BleLink(_id, _label);
      await link.start();
      await _until(() => io.connects.length == 2, what: 'a direct connect');
      io.gone(); // the direct connect fails
      await _until(() => io.connects.length == 3, what: 'the next try');
      expect(io.connects.last, Duration.zero);
      await link.stop();
    });

    test('nothing more after the link is let go', () async {
      io.heard = [_board];
      final link = BleLink(_id, _label);
      await link.start();
      await link.stop();
      final scans = io.scans.length;
      await Future<void>.delayed(const Duration(milliseconds: 500));
      expect(io.scans.length, scans, reason: 'no look');
      expect(io.connects, [Duration.zero]);
    });
  });
}
