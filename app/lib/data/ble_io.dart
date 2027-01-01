// The calls the app makes of Bluetooth LE (ble_link.dart), behind one face through
// flutter_reactive_ble (Android's plugin). Tests can swap [debugIo].
import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

abstract class BleIo {
  static BleIo get I => _test ?? (_reactive ??= ReactiveBleIo());
  static BleIo? _test, _reactive;

  /// Tests: [io] in place of this platform's; null puts it back.
  @visibleForTesting
  static set debugIo(BleIo? io) => _test = io;

  /// No-op on Android (kept for Updater.beforeRestart hook compatibility).
  static Future<void> letGoAll() async {}

  /// The adapter's state now and as it changes (ready, off, missing, not allowed).
  Stream<BleStatus> get statusStream;

  /// Boards advertising, while listened to; [withServices] (empty: all) narrows it to those
  /// advertising one of them.
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true});

  /// A link to board [id] while listened to: connecting, connected, then disconnected (with
  /// the reason when it never came up). Cancelling lets the link go.
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout});

  /// A characteristic's notifications while listened to; it ends with the link.
  Stream<List<int>> subscribeToCharacteristic(QualifiedCharacteristic characteristic);

  Future<List<int>> readCharacteristic(QualifiedCharacteristic characteristic);

  Future<void> writeCharacteristicWithResponse(QualifiedCharacteristic characteristic, {required List<int> value});

  Future<void> writeCharacteristicWithoutResponse(QualifiedCharacteristic characteristic, {required List<int> value});

  /// The MTU asked for; the one agreed comes back.
  Future<int> requestMtu({required String deviceId, required int mtu});

  /// Android's cached copy of a board's services thrown away.
  Future<void> clearGattCache(String deviceId);
}

/// Android: every call straight to flutter_reactive_ble. The plugin is made at the first call.
class ReactiveBleIo implements BleIo {
  FlutterReactiveBle get _r => FlutterReactiveBle();

  @override
  Stream<BleStatus> get statusStream => _r.statusStream;

  @override
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true}) =>
      _r.scanForDevices(withServices: withServices, scanMode: scanMode, requireLocationServicesEnabled: requireLocationServicesEnabled);

  @override
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout}) =>
      _r.connectToDevice(id: id, servicesWithCharacteristicsToDiscover: servicesWithCharacteristicsToDiscover, connectionTimeout: connectionTimeout);

  @override
  Stream<List<int>> subscribeToCharacteristic(QualifiedCharacteristic characteristic) => _r.subscribeToCharacteristic(characteristic);

  @override
  Future<List<int>> readCharacteristic(QualifiedCharacteristic characteristic) => _r.readCharacteristic(characteristic);

  @override
  Future<void> writeCharacteristicWithResponse(QualifiedCharacteristic characteristic, {required List<int> value}) =>
      _r.writeCharacteristicWithResponse(characteristic, value: value);

  @override
  Future<void> writeCharacteristicWithoutResponse(QualifiedCharacteristic characteristic, {required List<int> value}) =>
      _r.writeCharacteristicWithoutResponse(characteristic, value: value);

  @override
  Future<int> requestMtu({required String deviceId, required int mtu}) => _r.requestMtu(deviceId: deviceId, mtu: mtu);

  @override
  Future<void> clearGattCache(String deviceId) => _r.clearGattCache(deviceId);
}
