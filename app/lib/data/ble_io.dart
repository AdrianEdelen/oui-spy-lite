// The calls the app makes of Bluetooth LE (ble_link.dart, meshtastic_ble.dart), behind one face:
// the phones and the Mac through flutter_reactive_ble (Android's and CoreBluetooth's plugin, as
// before), Linux through BlueZ over D-Bus (bluez.dart), since flutter_reactive_ble has no Linux
// side. The names, arguments and model types are flutter_reactive_ble's own, so the links' code
// reads the same on every platform and the phones' and the Mac's calls go to the plugin unchanged.
import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

import 'bluez.dart';

abstract class BleIo {
  /// This platform's: BlueZ on Linux, flutter_reactive_ble elsewhere. Each is made on first
  /// use, so Linux never makes the plugin (it has no Linux side, and starting it throws) and
  /// the phones and the Mac never open D-Bus. Read at each call: tests switch the platform.
  static BleIo get I => _test ?? (defaultTargetPlatform == TargetPlatform.linux ? (_bluez ??= BluezIo()) : (_reactive ??= ReactiveBleIo()));
  static BleIo? _test, _reactive;
  static BluezIo? _bluez;

  /// Tests: [io] in place of this platform's (a BlueZ on a fake D-Bus); null puts it back.
  @visibleForTesting
  static set debugIo(BleIo? io) => _test = io;

  /// Linux at its exit: the links BlueZ holds for the app let go. BlueZ keeps a link up after
  /// the app that made it has quit (macOS and Android let go with the app), and a Recon takes
  /// one link at a time: one left up keeps the phone off it. Nothing anywhere else.
  static Future<void> letGoAll() async {
    final z = _test is BluezIo ? _test as BluezIo : _bluez;
    if (z != null) await z.letGoAll();
  }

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

  /// Android's cached copy of a board's services thrown away (nothing elsewhere).
  Future<void> clearGattCache(String deviceId);
}

/// The phones and the Mac: every call straight to flutter_reactive_ble, as the links made them
/// before this face was there. The plugin is made at the first call.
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
