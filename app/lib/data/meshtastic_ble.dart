// A Meshtastic radio over Bluetooth LE, spoken directly (no Meshtastic app needed): the
// radio's phone API (meshtastic.org/docs/development/device/client-api), only what the
// OUI-SPY link needs: the config handshake, its node number, its channels, sending a text
// on a channel, and hearing texts.
//
//   service    6ba1b218-15a8-461f-9fa8-5dcae273eafd
//   ToRadio    f75c76d2-129e-4dad-a1dd-7866124401e7  write: one ToRadio protobuf
//   FromRadio  2c55e69e-4993-11ed-b878-0242ac120002  read: one FromRadio, empty when drained
//   FromNum    ed9da18c-a800-4f66-a670-aa7547e34453  notify: something waits in FromRadio
//
// The protobufs are encoded by hand (a few fields); their numbers were checked against the
// meshtastic Python package's generated classes (test/meshtastic_test.dart holds bytes it made).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

import 'ble_io.dart';
import 'ble_link.dart' show bleHere;
import 'steady.dart';

final mtService = Uuid.parse('6ba1b218-15a8-461f-9fa8-5dcae273eafd');
final mtToRadio = Uuid.parse('f75c76d2-129e-4dad-a1dd-7866124401e7');
final mtFromRadio = Uuid.parse('2c55e69e-4993-11ed-b878-0242ac120002');
final mtFromNum = Uuid.parse('ed9da18c-a800-4f66-a670-aa7547e34453');

const mtBroadcast = 0xFFFFFFFF;
const portText = 1; // TEXT_MESSAGE_APP

// ------------------------------------------------------------------ protobuf, by hand

class PbWriter {
  final _b = BytesBuilder();
  void _varint(int v) {
    var x = v & 0xFFFFFFFFFFFFFFFF;
    while (true) {
      final byte = x & 0x7F;
      x = x >>> 7;
      if (x == 0) {
        _b.addByte(byte);
        return;
      }
      _b.addByte(byte | 0x80);
    }
  }

  void _key(int field, int wire) => _varint((field << 3) | wire);
  void uint(int field, int v) {
    _key(field, 0);
    _varint(v);
  }

  void boolean(int field, bool v) => uint(field, v ? 1 : 0);
  void fixed32(int field, int v) {
    _key(field, 5);
    _b.add([v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF]);
  }

  void bytes(int field, List<int> v) {
    _key(field, 2);
    _varint(v.length);
    _b.add(v);
  }

  void message(int field, PbWriter m) => bytes(field, m.toBytes());
  Uint8List toBytes() => _b.toBytes();
}

/// One decoded field: varints and fixed values as [v], length-delimited ones as [b].
class PbField {
  PbField(this.n, this.wire, {this.v = 0, this.b});
  final int n, wire, v;
  final Uint8List? b;
  String get str => utf8.decode(b ?? const [], allowMalformed: true);
  double get f32 => ByteData.sublistView(Uint8List.fromList([v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF])).getFloat32(0, Endian.little);
}

/// The fields of one message, in order. Throws FormatException on malformed input.
List<PbField> pbRead(Uint8List d) {
  final out = <PbField>[];
  var i = 0;
  int varint() {
    var r = 0, s = 0;
    while (true) {
      if (i >= d.length) throw const FormatException('truncated varint');
      final c = d[i++];
      r |= (c & 0x7F) << s;
      if (c & 0x80 == 0) return r;
      s += 7;
      if (s > 63) throw const FormatException('varint too long');
    }
  }

  while (i < d.length) {
    final k = varint();
    final n = k >> 3, w = k & 7;
    switch (w) {
      case 0:
        out.add(PbField(n, w, v: varint()));
      case 1:
        if (i + 8 > d.length) throw const FormatException('truncated fixed64');
        out.add(PbField(n, w, v: ByteData.sublistView(d, i, i + 8).getUint64(0, Endian.little)));
        i += 8;
      case 2:
        final len = varint();
        if (i + len > d.length) throw const FormatException('truncated bytes');
        out.add(PbField(n, w, b: Uint8List.sublistView(d, i, i + len)));
        i += len;
      case 5:
        if (i + 4 > d.length) throw const FormatException('truncated fixed32');
        out.add(PbField(n, w, v: ByteData.sublistView(d, i, i + 4).getUint32(0, Endian.little)));
        i += 4;
      default:
        throw FormatException('wire type $w');
    }
  }
  return out;
}

// ------------------------------------------------------------------ the messages we use

/// ToRadio{want_config_id}: the radio answers with its node info, channels, ..., then
/// config_complete_id with the same number.
Uint8List toRadioWantConfig(int id) => (PbWriter()..uint(3, id)).toBytes();

/// ToRadio{packet: MeshPacket{to, channel, id, hop_limit, want_ack, decoded: Data{TEXT, payload}}}.
Uint8List toRadioText(String text, {int to = mtBroadcast, int channel = 0, required int id, int hopLimit = 3}) {
  final data = PbWriter()
    ..uint(1, portText)
    ..bytes(2, utf8.encode(text));
  final pkt = PbWriter()
    ..fixed32(2, to)
    ..uint(3, channel)
    ..message(4, data)
    ..fixed32(6, id)
    ..uint(9, hopLimit);
  if (to != mtBroadcast) pkt.boolean(10, true); // want_ack: direct messages only (proto3 leaves out false)
  return (PbWriter()..message(1, pkt)).toBytes();
}

/// A text heard: from (node number), channel, the text, signal.
class MtText {
  MtText(this.from, this.to, this.channel, this.text, {this.rssi, this.snr});
  final int from, to, channel;
  final String text;
  final int? rssi;
  final double? snr;
  String get fromId => '!${from.toRadixString(16).padLeft(8, '0')}';
}

class MtChannel {
  MtChannel(this.index, this.role, this.name, this.psk);
  final int index, role; // role 0 disabled, 1 primary, 2 secondary
  final String name;
  final Uint8List psk;

  /// Encrypted with a key of its own: not empty, and not the public default (one byte, 1).
  bool get private => psk.isNotEmpty && !(psk.length == 1 && psk[0] == 1);
  String get label => name.isNotEmpty ? name : (index == 0 ? 'LongFast' : 'channel $index');
}

/// One FromRadio, as far as the link cares.
class MtFrom {
  int? myNode, configComplete;
  MtText? text;
  MtChannel? channel;
  (int, String, String)? nodeInfo; // num, long name, short name
  bool rebooted = false;
}

MtFrom parseFromRadio(Uint8List d) {
  final out = MtFrom();
  for (final f in pbRead(d)) {
    switch (f.n) {
      case 2: // packet
        int from = 0, to = 0, ch = 0, port = 0;
        int? rssi;
        double? snr;
        Uint8List? payload;
        for (final p in pbRead(f.b!)) {
          switch (p.n) {
            case 1:
              from = p.v;
            case 2:
              to = p.v;
            case 3:
              ch = p.v;
            case 4:
              for (final q in pbRead(p.b!)) {
                if (q.n == 1) port = q.v;
                if (q.n == 2) payload = q.b;
              }
            case 8:
              snr = p.f32;
            case 12:
              rssi = p.v.toSigned(32);
          }
        }
        if (port == portText && payload != null) out.text = MtText(from, to, ch, utf8.decode(payload, allowMalformed: true), rssi: rssi, snr: snr);
      case 3: // my_info
        for (final p in pbRead(f.b!)) {
          if (p.n == 1) out.myNode = p.v;
        }
      case 4: // node_info
        int num = 0;
        var long = '', short = '';
        for (final p in pbRead(f.b!)) {
          if (p.n == 1) num = p.v;
          if (p.n == 2) {
            for (final u in pbRead(p.b!)) {
              if (u.n == 2) long = u.str;
              if (u.n == 3) short = u.str;
            }
          }
        }
        out.nodeInfo = (num, long, short);
      case 7:
        out.configComplete = f.v;
      case 8:
        out.rebooted = f.v != 0;
      case 10: // channel
        int idx = 0, role = 0;
        var name = '';
        var psk = Uint8List(0);
        for (final p in pbRead(f.b!)) {
          if (p.n == 1) idx = p.v;
          if (p.n == 3) role = p.v;
          if (p.n == 2) {
            for (final s in pbRead(p.b!)) {
              if (s.n == 2) psk = Uint8List.fromList(s.b!);
              if (s.n == 3) name = s.str;
            }
          }
        }
        out.channel = MtChannel(idx, role, name, psk);
    }
  }
  return out;
}

// ------------------------------------------------------------------ the radio

/// flutter_reactive_ble on the phones and the Mac, BlueZ on Linux (ble_io.dart).
BleIo get _ble => BleIo.I;

/// A Meshtastic radio in range.
class MtRadioFound {
  MtRadioFound(this.id, this.name, this.rssi);
  final String id, name;
  final int rssi;
}

/// Meshtastic radios advertising their service, for [wait].
Future<List<MtRadioFound>> scanMeshtastic({Duration wait = const Duration(seconds: 6)}) async {
  if (!bleHere) return [];
  final found = <String, MtRadioFound>{};
  StreamSubscription<DiscoveredDevice>? sub;
  try {
    sub = _ble.scanForDevices(withServices: [mtService], scanMode: ScanMode.lowLatency, requireLocationServicesEnabled: false).listen((d) {
      found[d.id] = MtRadioFound(d.id, d.name.isEmpty ? d.id : d.name, d.rssi);
    }, onError: (_) {});
    await Future.delayed(wait);
  } catch (_) {
  } finally {
    await sub?.cancel();
  }
  return found.values.toList()..sort((a, b) => b.rssi.compareTo(a.rssi));
}

/// One connected radio: [texts] as they are heard, [state] true while it is usable.
class MtRadio {
  MtRadio(this.id);
  final String id;
  StreamSubscription<ConnectionStateUpdate>? _conn;
  StreamSubscription<List<int>>? _notify;
  final _texts = StreamController<MtText>.broadcast();
  final _state = StreamController<bool>.broadcast();
  Stream<MtText> get texts => _texts.stream;
  Stream<bool> get state => _state.stream;

  int myNode = 0;
  String longName = '', shortName = '';
  final channels = <int, MtChannel>{};
  bool ready = false;
  bool _draining = false, _again = false;
  final _rnd = math.Random();

  QualifiedCharacteristic _c(Uuid c) => QualifiedCharacteristic(serviceId: mtService, characteristicId: c, deviceId: id);

  /// What the connect is doing now, for the screen ("pairing", "reading its setup", ...).
  void Function(String stage)? onStage;

  /// Why the last [start] failed, in words.
  String failWhy = '';
  bool _handshaking = false;

  /// ToRadio want_config with this nonce asks for the config only (my_info, channels,
  /// settings), not the whole node database: a radio that has heard a busy mesh holds
  /// hundreds of nodes, and over BLE that took longer than the wait. Older firmware treats
  /// it as any other nonce and sends everything, which still ends with the same number.
  static const configOnlyNonce = 69420;

  /// Connects and runs the config handshake; true when the radio answered it. Every step
  /// has a time limit, and the whole try ends within 90 s: a step that never answered
  /// (a read stuck on Android's pairing prompt, a connect that never completed) used to
  /// leave the link on "connecting" for ever.
  Future<bool> start() async {
    if (!bleHere) {
      failWhy = 'Bluetooth radios connect from the phone, the Mac app or the Linux app (this build has no Bluetooth)';
      return false;
    }
    final done = Completer<bool>();
    failWhy = '';
    void finish(bool ok, [String why = '']) {
      if (done.isCompleted) return;
      if (!ok && failWhy.isEmpty) failWhy = why;
      done.complete(ok);
    }

    onStage?.call('looking for the radio');
    _conn = _ble
        .connectToDevice(
          id: id,
          servicesWithCharacteristicsToDiscover: {
            mtService: [mtToRadio, mtFromRadio, mtFromNum],
          },
          connectionTimeout: const Duration(seconds: 20),
        )
        .listen(
          (u) async {
            if (u.connectionState == DeviceConnectionState.connected) {
              if (_handshaking || ready) return;
              _handshaking = true;
              try {
                await _handshake();
                finish(ready, 'the radio connected but never finished sending its setup');
              } on TimeoutException {
                finish(false, Platform.isLinux ? 'the radio stopped answering' : 'the radio stopped answering (pair it: Android asks for its PIN, 123456 unless it was changed)');
              } catch (e) {
                finish(false, 'the radio refused the connection ($e)');
              } finally {
                _handshaking = false;
              }
            } else if (u.connectionState == DeviceConnectionState.disconnected) {
              _lost();
              // Linux: why BlueZ gave (a wrong PIN, out of range, ...)
              final why = Platform.isLinux && u.failure != null ? ' (${u.failure!.message})' : '';
              finish(false, "couldn't reach the radio: out of range, or held by another phone or the Meshtastic app (close it)$why");
            }
          },
          onError: (Object e) {
            _lost();
            finish(false, "couldn't reach the radio ($e)");
          },
        );
    final ok = await done.future.timeout(
      const Duration(seconds: 90),
      onTimeout: () {
        finish(false, 'the radio never answered');
        return false;
      },
    );
    if (ok) {
      _state.add(true);
    } else {
      await stop();
    }
    return ok;
  }

  Future<void> _handshake() async {
    if (Platform.isAndroid) {
      try {
        await _ble.requestMtu(deviceId: id, mtu: 512).timeout(const Duration(seconds: 5));
      } catch (_) {} // the default MTU still works, just in smaller reads
    }
    // the first read of FromRadio is where a radio with a PIN asks to pair: give the
    // person time to type it in (Linux: the app paired it while it linked, its own PIN box)
    onStage?.call(Platform.isLinux ? 'reading the radio' : 'pairing: if Android asks, type the radio\'s PIN (123456 unless it was changed)');
    await _ble.readCharacteristic(_c(mtFromRadio)).timeout(const Duration(seconds: 45));
    _notify = _ble.subscribeToCharacteristic(_c(mtFromNum)).listen((_) => _drain().catchError((_) {}), onError: (_) {});
    onStage?.call('reading its setup');
    await _ble.writeCharacteristicWithResponse(_c(mtToRadio), value: toRadioWantConfig(configOnlyNonce)).timeout(const Duration(seconds: 10));
    final end = timeNow().add(const Duration(seconds: 30));
    while (!ready && timeNow().isBefore(end)) {
      await _drain(waitFor: configOnlyNonce);
      if (!ready) await Future.delayed(const Duration(milliseconds: 300));
    }
  }

  void _lost() {
    final was = ready;
    ready = false;
    if (was) _state.add(false);
  }

  /// Reads FromRadio until it is empty.
  Future<void> _drain({int? waitFor}) async {
    if (_draining) {
      _again = true;
      return;
    }
    _draining = true;
    try {
      do {
        _again = false;
        for (var n = 0; n < 200; n++) {
          final v = Uint8List.fromList(await _ble.readCharacteristic(_c(mtFromRadio)).timeout(const Duration(seconds: 8)));
          if (v.isEmpty) break;
          MtFrom f;
          try {
            f = parseFromRadio(v);
          } catch (_) {
            continue;
          }
          if (f.myNode != null) myNode = f.myNode!;
          if (f.channel != null) channels[f.channel!.index] = f.channel!;
          if (f.nodeInfo != null && f.nodeInfo!.$1 == myNode) {
            longName = f.nodeInfo!.$2;
            shortName = f.nodeInfo!.$3;
          }
          if (f.configComplete != null && (waitFor == null || f.configComplete == waitFor)) ready = true;
          if (f.text != null) _texts.add(f.text!);
        }
      } while (_again);
    } finally {
      _draining = false;
    }
  }

  /// Sends [text] on [channel] (or to one node); false when the radio isn't up.
  Future<bool> sendText(String text, {int channel = 0, int to = mtBroadcast}) async {
    if (!ready) return false;
    try {
      await _ble.writeCharacteristicWithResponse(
        _c(mtToRadio),
        value: toRadioText(text, to: to, channel: channel, id: 1 + _rnd.nextInt(0x7FFFFFF0)),
      );
      return true;
    } catch (_) {
      return false;
    }
  }

  Future<void> stop() async {
    await _notify?.cancel();
    await _conn?.cancel();
    _lost();
  }
}
