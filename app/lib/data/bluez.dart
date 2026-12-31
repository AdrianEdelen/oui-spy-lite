// Bluetooth LE on Linux: BlueZ (bluetoothd) over the system D-Bus, spoken directly with
// package:dbus (pure Dart: no plugin, nothing native to build or ship). It answers the calls the
// app makes of flutter_reactive_ble on the phones and the Mac (ble_io.dart): boards advertising,
// a link to the one picked with its pairing, the Nordic UART console's notifications and writes,
// a Meshtastic radio's reads.
//
// BlueZ's objects (bus name org.bluez; bluez.git doc/org.bluez.*.rst):
//   /                    ObjectManager: every object below with its properties, then
//                        InterfacesAdded and InterfacesRemoved as they come and go
//   /org/bluez           AgentManager1: RegisterAgent (who is asked for a pairing's PIN)
//   /org/bluez/hci0      Adapter1: Powered; SetDiscoveryFilter, StartDiscovery, StopDiscovery
//   .../dev_AA_BB_..     Device1: Address, Name, RSSI, UUIDs, Paired, Connected,
//                        ServicesResolved; Pair, CancelPairing, Connect, Disconnect
//   .../serviceNNNN      GattService1: UUID
//   .../charNNNN         GattCharacteristic1: UUID, Service, MTU (BlueZ 5.62 on), and Value:
//                        each notification comes as a PropertiesChanged of Value with the
//                        bytes in it; ReadValue, WriteValue, StartNotify, StopNotify
//
// Pairing: a Recon asks for security the moment a link is up, and its PIN is on its screen
// (passkey entry: the Recon displays, the computer types). BlueZ takes that request to the agent
// of whoever asked for the pairing, else to the desktop's default agent; with neither the pairing
// fails and the Recon shows PAIRING FAILED. So the app registers an agent of its own and pairs
// first (Pair makes the link itself) when the board is not paired yet: the PIN request becomes the
// app's PIN box ([blePinAsk]). A board paired before only connects.
//
// The notifications are read from the signal that carries them, never from a cached Value (two
// notifications in one read of the socket would give the second twice and lose the first).
import 'dart:async';

import 'package:dbus/dbus.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

import 'ble_io.dart';
import 'steady.dart';

const _bluez = 'org.bluez';
const _iAdapter = 'org.bluez.Adapter1';
const _iDevice = 'org.bluez.Device1';
const _iService = 'org.bluez.GattService1';
const _iChar = 'org.bluez.GattCharacteristic1';
const _iAgent = 'org.bluez.Agent1';

/// A Meshtastic radio's service (meshtastic_ble.dart mtService): its PIN is the radio's own.
const _meshtasticService = '6ba1b218-15a8-461f-9fa8-5dcae273eafd';

/// One line in the log (as ble_link.dart's bleLog: `adb logcat`'s "BLE ..." on a phone, the
/// terminal's output on Linux).
void _log(String s) => debugPrint('BLE ${DateTime.now().toIso8601String().substring(11, 23)} bluez: $s');

/// A pairing's question for the person, while BlueZ waits on it: the board's PIN to type
/// ([passkey] null), or whether the number [passkey] is the one the board shows.
class BlePinAsk {
  BlePinAsk(this.id, this.name, this.hint, {this.passkey});

  /// The board: its address, and its name (the address when it gave none).
  final String id, name;

  /// Where its PIN is: [pinHintFor].
  final String hint;
  final int? passkey;
  final _done = Completer<int?>();

  /// The PIN typed (for a number to compare: [passkey], it matches); null: refused, cancelled,
  /// or BlueZ gave up meanwhile.
  void answer(int? pin) {
    if (!_done.isCompleted) _done.complete(pin);
  }

  bool get answered => _done.isCompleted;
  Future<int?> get reply => _done.future;
}

/// The pairing that waits on the person now, null when none: the app shows its PIN box while it
/// is set, and takes it down when it goes (answered, cancelled by BlueZ, or the link gone).
final blePinAsk = ValueNotifier<BlePinAsk?>(null);

/// Where board [name]'s PIN is (ble_link.dart BleLink.pinHint, in the same words): a Recon shows
/// a new one on its screen for 60 s, an OUI SPY has 123456, and either has its owner's own once one is
/// set (Settings > Pairing PIN: pairing_pin.dart); a Meshtastic radio ([radio]) shows one on its
/// screen, or has 123456 unless it was changed.
String pinHintFor(String name, {bool radio = false}) {
  if (radio) return "Type the radio's PIN: the one on its screen, or 123456 unless it was changed";
  if (name.toLowerCase().contains('recon')) return "Type the 6-digit PIN shown on the Recon's screen, or your own if you set one";
  return "Type the board's 6-digit PIN: 123456, or your own if you set one";
}

enum _Kind { added, changed, removed }

/// One thing BlueZ told of: an object's interface added ([props]: all its properties), changed
/// ([props]: the new values, [gone]: those dropped) or removed.
class _Change {
  _Change(this.path, this.iface, this.kind, [this.props = const {}, this.gone = const []]);
  final DBusObjectPath path;
  final String iface;
  final _Kind kind;
  final Map<String, DBusValue> props;
  final List<String> gone;
}

/// BlueZ behind ble_io.dart's face: one D-Bus connection to bluetoothd, its objects kept in step
/// (GetManagedObjects, then its signals), and the app's pairing agent.
class BluezIo implements BleIo {
  /// [bus] makes the connection BlueZ is reached on: the system bus (tests: a fake BlueZ's own).
  BluezIo({DBusClient Function()? bus}) : _makeBus = bus ?? DBusClient.system;
  final DBusClient Function() _makeBus;

  DBusClient? _bus;
  StreamSubscription<DBusSignal>? _sigSub;
  StreamSubscription<DBusNameOwnerChangedEvent>? _ownerSub;

  /// bluetoothd's unique name while it runs and its objects are loaded; null: not reached.
  String? _owner;
  final _objs = <DBusObjectPath, Map<String, Map<String, DBusValue>>>{};
  DBusObjectPath? _adapter;
  List<DBusSignal>? _held; // signals that came while the objects loaded, applied after them
  Future<bool>? _loading;
  DateTime _failedAt = DateTime.fromMillisecondsSinceEpoch(0);
  bool _denied = false;

  /// Every change, as it is applied: delivered at once, so a listener reads the objects as
  /// they are right after it.
  final _changes = StreamController<_Change>.broadcast(sync: true);

  BleStatus _status = BleStatus.unknown;
  final _statusCtl = StreamController<BleStatus>.broadcast();

  /// The links made and not let go ([letGoAll]), and each device's let-go under way (a new
  /// link to it waits for that: a late Disconnect would cut the new one).
  final _links = <_Linking>{};
  final _lettingGo = <String, Future<void>>{};

  static const _callLimit = Duration(seconds: 30), _loadLimit = Duration(seconds: 5), _short = Duration(seconds: 2);

  // ------------------------------------------------------------------ BlueZ reached

  /// BlueZ reached and its objects loaded; false when it cannot be (no system bus, no
  /// bluetoothd, not allowed), and tried again by a later call.
  Future<bool> _ready() {
    if (_owner != null) return Future.value(true);
    final l = _loading;
    if (l != null) return l;
    if (timeNow().difference(_failedAt) < const Duration(seconds: 2)) return Future.value(false);
    final f = _load();
    _loading = f;
    return f.whenComplete(() => _loading = null);
  }

  Future<bool> _load() async {
    try {
      final bus = _bus ??= _makeBus();
      _ownerSub ??= bus.nameOwnerChanged.listen(_ownerChanged, onError: (_) {});
      _held = [];
      _sigSub ??= DBusSignalStream(bus, sender: _bluez).listen(_signal, onError: (_) {});
      final owner = await bus.getNameOwner(_bluez).timeout(_loadLimit);
      if (owner == null) throw const _NoBluez();
      final objs = await DBusRemoteObjectManager(bus, name: _bluez, path: DBusObjectPath('/')).getManagedObjects().timeout(_loadLimit);
      _objs
        ..clear()
        ..addAll({
          for (final o in objs.entries) o.key: {for (final i in o.value.entries) i.key: Map.of(i.value)},
        });
      _owner = owner;
      _denied = false;
      _pickAdapter();
      final held = _held ?? const <DBusSignal>[];
      _held = null;
      for (final s in held) {
        _apply(s);
      }
      _log('bluetoothd reached: ${_adapter?.value ?? 'no adapter'}');
      _statusNow();
      return true;
    } catch (e) {
      _held = null;
      _owner = null;
      _failedAt = timeNow();
      _denied = e is DBusAccessDeniedException;
      if (e is _NoBluez) {
        _log('bluetoothd is not running');
      } else if (_denied) {
        _log('BlueZ refused this user: $e');
      } else if (e is DBusMethodResponseException || e is TimeoutException) {
        // bluetoothd there but not answering yet (it takes its name before its objects are
        // up): again shortly, by itself, so its adapter is not missed until the next call
        _log('BlueZ not ready: $e');
        _retry ??= Timer(const Duration(seconds: 2), () {
          _retry = null;
          _failedAt = DateTime.fromMillisecondsSinceEpoch(0);
          if (_bus != null && _owner == null) unawaited(_ready());
        });
      } else {
        // the bus itself failed (no system bus, or it went): a new connection next time
        _log('BlueZ not reached: $e');
        await _dropBus();
      }
      _statusNow();
      return false;
    }
  }

  Timer? _retry;

  Future<void> _dropBus() async {
    final b = _bus, s = _sigSub, o = _ownerSub;
    _bus = null;
    _sigSub = null;
    _ownerSub = null;
    _agent = null;
    _agentUp = false;
    for (final c in [s?.cancel(), o?.cancel(), b?.close()]) {
      try {
        await c?.timeout(_short);
      } catch (_) {}
    }
  }

  void _ownerChanged(DBusNameOwnerChangedEvent e) {
    if (e.name != _bluez) return;
    if (_owner != null && e.newOwner != _owner) {
      _log('bluetoothd ${e.newOwner == null ? 'stopped' : 'restarted'}');
      _gone();
    }
    if (e.newOwner != null && _owner == null) {
      _failedAt = DateTime.fromMillisecondsSinceEpoch(0);
      unawaited(_ready());
    }
  }

  /// bluetoothd stopped (or restarted): all it held is gone, the links and scans with it.
  void _gone() {
    final all = [
      for (final o in _objs.entries)
        for (final i in o.value.keys) (o.key, i),
    ];
    _owner = null;
    _objs.clear();
    _adapter = null;
    _agentUp = false;
    _discovering = false;
    _failedAt = DateTime.fromMillisecondsSinceEpoch(0);
    for (final (p, i) in all) {
      _changes.add(_Change(p, i, _Kind.removed));
    }
    _statusNow();
  }

  void _signal(DBusSignal s) {
    final h = _held;
    if (h != null) {
      h.add(s);
    } else if (_owner != null) {
      _apply(s);
    }
  }

  void _apply(DBusSignal s) {
    try {
      if (s.interface == 'org.freedesktop.DBus.ObjectManager' && s.name == 'InterfacesAdded' && s.signature == DBusSignature('oa{sa{sv}}')) {
        final path = s.values[0].asObjectPath();
        final o = _objs.putIfAbsent(path, () => {});
        for (final i in s.values[1].asDict().entries) {
          final props = i.value.asStringVariantDict();
          o[i.key.asString()] = Map.of(props);
          _changed(_Change(path, i.key.asString(), _Kind.added, props));
        }
      } else if (s.interface == 'org.freedesktop.DBus.ObjectManager' && s.name == 'InterfacesRemoved' && s.signature == DBusSignature('oas')) {
        final path = s.values[0].asObjectPath();
        final o = _objs[path];
        for (final i in s.values[1].asStringArray()) {
          o?.remove(i);
          if (o != null && o.isEmpty) _objs.remove(path);
          _changed(_Change(path, i, _Kind.removed));
        }
      } else if (s.interface == 'org.freedesktop.DBus.Properties' && s.name == 'PropertiesChanged' && s.signature == DBusSignature('sa{sv}as')) {
        final i = s.values[0].asString();
        final o = _objs[s.path]?[i];
        if (o == null) return; // an object not known: it comes whole with its InterfacesAdded
        final ch = s.values[1].asStringVariantDict();
        final gone = s.values[2].asStringArray().toList();
        o.addAll(ch);
        for (final g in gone) {
          o.remove(g);
        }
        _changed(_Change(s.path, i, _Kind.changed, ch, gone));
      }
    } catch (e) {
      _log('a signal not understood: ${s.interface}.${s.name} on ${s.path.value}: $e');
    }
  }

  void _changed(_Change c) {
    if (c.iface == _iAdapter) {
      // off (or gone): BlueZ ends the app's discovery with it, the next scan starts it again
      final on = c.props['Powered'];
      if (c.kind == _Kind.removed || (on is DBusBoolean && !on.value)) _discovering = false;
      _pickAdapter();
      _statusNow();
    }
    _changes.add(c);
  }

  /// The adapter used: the first one powered (hci0 before hci1), else the first.
  void _pickAdapter() {
    final all = [
      for (final o in _objs.entries)
        if (o.value.containsKey(_iAdapter)) o.key,
    ]..sort((a, b) => a.value.compareTo(b.value));
    _adapter = all.isEmpty ? null : all.firstWhere((a) => _flag(a, _iAdapter, 'Powered'), orElse: () => all.first);
  }

  void _statusNow() {
    final a = _adapter;
    final s = _denied
        ? BleStatus.unauthorized
        : _owner == null || a == null
        ? BleStatus.unsupported
        : _flag(a, _iAdapter, 'Powered')
        ? BleStatus.ready
        : BleStatus.poweredOff;
    if (s == _status) return;
    _status = s;
    _statusCtl.add(s);
  }

  bool _flag(DBusObjectPath p, String iface, String name) {
    final v = _objs[p]?[iface]?[name];
    return v is DBusBoolean && v.value;
  }

  static bool _under(DBusObjectPath p, DBusObjectPath parent) => p.value.startsWith('${parent.value}/');

  static Uuid? _uuidOf(DBusValue? v) {
    if (v is! DBusString) return null;
    try {
      return Uuid.parse(v.value).expanded;
    } catch (_) {
      return null;
    }
  }

  /// Board [id] (its address) as BlueZ knows it on the adapter used: heard lately, or paired.
  DBusObjectPath? _device(String id) {
    final a = _adapter;
    if (a == null) return null;
    final want = id.toUpperCase();
    for (final o in _objs.entries) {
      final d = o.value[_iDevice];
      final addr = d?['Address'];
      if (d != null && _under(o.key, a) && addr is DBusString && addr.value.toUpperCase() == want) return o.key;
    }
    return null;
  }

  final _charAt = <QualifiedCharacteristic, DBusObjectPath>{};

  /// The characteristic [q] once its board's services are read.
  DBusObjectPath? _char(QualifiedCharacteristic q) {
    final svc = q.serviceId.expanded, chr = q.characteristicId.expanded;
    bool fits(DBusObjectPath p) {
      final c = _objs[p]?[_iChar];
      if (c == null || _uuidOf(c['UUID']) != chr) return false;
      final s = c['Service'];
      return s is DBusObjectPath && _uuidOf(_objs[s]?[_iService]?['UUID']) == svc;
    }

    final known = _charAt[q];
    if (known != null && fits(known)) return known;
    final dev = _device(q.deviceId);
    if (dev == null) return null;
    for (final p in _objs.keys) {
      if (_under(p, dev) && fits(p)) return _charAt[q] = p;
    }
    return null;
  }

  Future<List<DBusValue>> _call(DBusObjectPath path, String iface, String name, [List<DBusValue> values = const [], Duration? limit = _callLimit]) async {
    final bus = _bus;
    if (bus == null || _owner == null) throw StateError('BlueZ not reached');
    final f = bus.callMethod(destination: _bluez, path: path, interface: iface, name: name, values: values);
    final r = limit == null ? await f : await f.timeout(limit);
    return r.returnValues;
  }

  // ------------------------------------------------------------------ the adapter

  @override
  Stream<BleStatus> get statusStream {
    StreamSubscription<BleStatus>? sub;
    late final StreamController<BleStatus> out;
    out = StreamController<BleStatus>(
      onListen: () {
        sub = _statusCtl.stream.listen(out.add);
        unawaited(_ready().then((_) => out.add(_status)));
      },
      onCancel: () => sub?.cancel(),
    );
    return out.stream;
  }

  // ------------------------------------------------------------------ boards advertising

  int _scans = 0;
  bool _discovering = false;
  Future<void> _scanQueue = Future.value();

  /// One step of discovery at a time (a start and a stop crossing would leave it wrong).
  Future<T> _inTurn<T>(Future<T> Function() step) {
    final r = _scanQueue.then((_) => step());
    _scanQueue = r.then((_) {}, onError: (_) {});
    return r;
  }

  /// A scan begins: discovery on if it is not (LE only, every advert); the error when it
  /// could not start.
  Future<Object?> _scanOn() => _inTurn(() async {
    _scans++;
    if (_discovering) return null;
    final a = _adapter;
    if (a == null) return StateError('no Bluetooth adapter');
    try {
      await _call(a, _iAdapter, 'SetDiscoveryFilter', [
        DBusDict.stringVariant({'Transport': const DBusString('le'), 'DuplicateData': const DBusBoolean(true)}),
      ]);
    } catch (_) {} // an older BlueZ: discovery without the filter finds the boards too
    try {
      await _call(a, _iAdapter, 'StartDiscovery');
    } on DBusMethodResponseException catch (e) {
      if (e.errorName != 'org.bluez.Error.InProgress') return e;
    } catch (e) {
      return e;
    }
    _discovering = true;
    return null;
  });

  /// A scan ends: discovery off once none is left.
  Future<void> _scanOff() => _inTurn(() async {
    if (_scans > 0) _scans--;
    if (_scans > 0 || !_discovering) return;
    _discovering = false;
    final a = _adapter;
    if (a == null || _owner == null) return;
    try {
      await _call(a, _iAdapter, 'StopDiscovery', const [], _short);
    } catch (_) {}
  });

  /// [c] means the device was heard just now: an advert's RSSI, its data, or its name or
  /// services while it is not linked (a scan response).
  bool _advert(_Change c) {
    final p = c.props;
    if (c.kind == _Kind.added) return p.containsKey('RSSI');
    if (c.kind != _Kind.changed) return false;
    if (p.containsKey('RSSI') || p.containsKey('ManufacturerData') || p.containsKey('ServiceData') || p.containsKey('TxPower')) return true;
    return (p.containsKey('Name') || p.containsKey('UUIDs')) && !_flag(c.path, _iDevice, 'Connected');
  }

  static DiscoveredDevice _found(Map<String, DBusValue> d) {
    final svc = <Uuid, Uint8List>{};
    var mfr = Uint8List(0);
    final uuids = <Uuid>[];
    var rssi = -100;
    try {
      final sd = d['ServiceData'];
      if (sd is DBusDict) {
        for (final e in sd.children.entries) {
          final u = _uuidOf(e.key);
          if (u != null) svc[u] = Uint8List.fromList(e.value.asVariant().asByteArray().toList());
        }
      }
      final md = d['ManufacturerData'];
      if (md is DBusDict && md.children.isNotEmpty) {
        final e = md.children.entries.first;
        final co = e.key.asUint16();
        mfr = Uint8List.fromList([co & 0xFF, co >> 8, ...e.value.asVariant().asByteArray()]);
      }
      for (final u in d['UUIDs']?.asStringArray() ?? const <String>[]) {
        try {
          uuids.add(Uuid.parse(u));
        } catch (_) {}
      }
      final r = d['RSSI'];
      if (r is DBusInt16) rssi = r.value;
    } catch (_) {}
    final addr = d['Address'], name = d['Name'];
    return DiscoveredDevice(
      id: addr is DBusString ? addr.value.toUpperCase() : '',
      name: name is DBusString ? name.value : '',
      serviceData: svc,
      manufacturerData: mfr,
      rssi: rssi,
      serviceUuids: uuids,
    );
  }

  @override
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true}) {
    final want = {for (final u in withServices) u.expanded};
    StreamSubscription<_Change>? sub;
    var on = false, over = false;
    late final StreamController<DiscoveredDevice> out;
    void heard(DBusObjectPath p) {
      final d = _objs[p]?[_iDevice], a = _adapter;
      if (over || d == null || a == null || !_under(p, a)) return;
      if (want.isNotEmpty) {
        final has = [for (final u in d['UUIDs']?.asStringArray() ?? const <String>[]) _uuidOf(DBusString(u))];
        if (!has.any(want.contains)) return;
      }
      out.add(_found(d));
    }

    out = StreamController<DiscoveredDevice>(
      onListen: () async {
        if (!await _ready()) {
          if (!over) out.addError(StateError('Bluetooth is not available (${_status.name})'));
          return;
        }
        if (over) return;
        sub = _changes.stream.listen((c) {
          if (c.iface == _iDevice && _advert(c)) heard(c.path);
        });
        // heard already, by a discovery under way (another app's, the desktop's): BlueZ keeps a
        // device's RSSI only while the discovery that heard it runs
        for (final p in [
          for (final o in _objs.entries)
            if (o.value[_iDevice]?.containsKey('RSSI') ?? false) o.key,
        ]) {
          heard(p);
        }
        on = true;
        final err = await _scanOn();
        if (err != null && !over) out.addError(err);
      },
      onCancel: () async {
        over = true;
        await sub?.cancel();
        if (on) await _scanOff();
      },
    );
    return out.stream;
  }

  // ------------------------------------------------------------------ links

  @override
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout}) {
    _Linking? link;
    late final StreamController<ConnectionStateUpdate> out;
    out = StreamController<ConnectionStateUpdate>(
      onListen: () {
        final l = link = _Linking(this, id, out, connectionTimeout ?? const Duration(seconds: 20));
        _links.add(l);
        unawaited(l.run());
      },
      onCancel: () async {
        final l = link;
        if (l == null) return;
        _links.remove(l);
        await l.cancel();
      },
    );
    return out.stream;
  }

  /// Every link the app made let go: Linux at the app's exit (BlueZ would hold them up after it).
  Future<void> letGoAll() async {
    final all = _links.toList();
    _links.clear();
    if (all.isEmpty) return;
    _log('letting go of ${all.length} link${all.length == 1 ? '' : 's'}');
    await Future.wait([for (final l in all) l.cancel()]).timeout(const Duration(seconds: 3), onTimeout: () => const []);
  }

  /// Board [id] let go when BlueZ holds a link to it that this run of the app did not make:
  /// one an earlier run left up (killed before it could let go). True when there was one.
  Future<bool> releaseHeld(String id) async {
    if (id.isEmpty || !await _ready()) return false;
    final d = _device(id);
    if (d == null || !_flag(d, _iDevice, 'Connected') || _links.any((l) => l.dev == d)) return false;
    _log('$id: a link left up by an earlier run, let go');
    try {
      await _call(d, _iDevice, 'Disconnect', const [], _short);
    } catch (_) {}
    return true;
  }

  // ------------------------------------------------------------------ the console

  @override
  Stream<List<int>> subscribeToCharacteristic(QualifiedCharacteristic characteristic) {
    StreamSubscription<_Change>? sub;
    DBusObjectPath? ch;
    var on = false;
    late final StreamController<List<int>> out;
    out = StreamController<List<int>>(
      onListen: () async {
        final c = ch = _char(characteristic);
        if (c == null) {
          out.addError(Exception('Characteristic not found or discovered: $characteristic'));
          return;
        }
        final dev = _device(characteristic.deviceId);
        sub = _changes.stream.listen((e) {
          if (out.isClosed) return;
          if (e.path == c && e.iface == _iChar) {
            final v = e.props['Value'];
            if (v is DBusArray) out.add(v.mapByte().toList());
            if (e.kind == _Kind.removed) unawaited(out.close());
          } else if (e.path == dev && e.iface == _iDevice) {
            // it ends with the link, as the plugin's does
            final up = e.props['Connected'];
            if (e.kind == _Kind.removed || (up is DBusBoolean && !up.value)) unawaited(out.close());
          }
        });
        try {
          await _call(c, _iChar, 'StartNotify');
          on = true;
        } on DBusMethodResponseException catch (e) {
          if (e.errorName == 'org.bluez.Error.InProgress') {
            on = true; // this connection's session is starting already
          } else if (!out.isClosed) {
            out.addError(e);
          }
        } catch (e) {
          if (!out.isClosed) out.addError(e); // (not when the link went meanwhile: ended already)
        }
      },
      onCancel: () async {
        await sub?.cancel();
        final c = ch;
        if (!on || c == null || !(_objs[c]?.containsKey(_iChar) ?? false)) return;
        try {
          await _call(c, _iChar, 'StopNotify', const [], _short);
        } catch (_) {}
      },
    );
    return out.stream;
  }

  DBusObjectPath _charOrThrow(QualifiedCharacteristic q) => _char(q) ?? (throw Exception('Characteristic not found or discovered: $q'));

  @override
  Future<List<int>> readCharacteristic(QualifiedCharacteristic characteristic) async {
    final r = await _call(_charOrThrow(characteristic), _iChar, 'ReadValue', [DBusDict.stringVariant({})]);
    return r.first.asByteArray().toList();
  }

  Future<void> _write(QualifiedCharacteristic q, List<int> value, String type) async {
    // type: request (answered), command (unanswered); BlueZ before 5.51 makes each a request
    await _call(_charOrThrow(q), _iChar, 'WriteValue', [
      DBusArray.byte(value),
      DBusDict.stringVariant({'type': DBusString(type)}),
    ]);
  }

  @override
  Future<void> writeCharacteristicWithResponse(QualifiedCharacteristic characteristic, {required List<int> value}) => _write(characteristic, value, 'request');

  @override
  Future<void> writeCharacteristicWithoutResponse(QualifiedCharacteristic characteristic, {required List<int> value}) => _write(characteristic, value, 'command');

  /// BlueZ agrees the MTU itself when it links (up to 517), nothing to ask: what was agreed, as
  /// its characteristics say (BlueZ 5.62 on), else the least.
  @override
  Future<int> requestMtu({required String deviceId, required int mtu}) async {
    final dev = _device(deviceId);
    if (dev != null) {
      for (final o in _objs.entries) {
        final m = o.value[_iChar]?['MTU'];
        if (m is DBusUint16 && _under(o.key, dev)) return m.value;
      }
    }
    return 23;
  }

  /// Android's alone.
  @override
  Future<void> clearGattCache(String deviceId) async {}

  // ------------------------------------------------------------------ pairing

  _Agent? _agent;
  bool _agentUp = false;
  BlePinAsk? _asking;

  /// The app's agent registered with BlueZ (once for each bluetoothd): the PIN request of a
  /// pairing the app asks for comes to the app. Not the default agent: other pairings stay the
  /// desktop's.
  Future<void> _agentOn() async {
    final bus = _bus;
    if (_agentUp || bus == null) return;
    try {
      final a = _agent ??= _Agent(this);
      if (a.client == null) await bus.registerObject(a);
      await _call(DBusObjectPath('/org/bluez'), 'org.bluez.AgentManager1', 'RegisterAgent', [a.path, const DBusString('KeyboardDisplay')], _loadLimit);
      _agentUp = true;
    } on DBusMethodResponseException catch (e) {
      if (e.errorName == 'org.bluez.Error.AlreadyExists') {
        _agentUp = true; // this connection's, registered before
      } else {
        _log("agent not registered: $e (the desktop's own agent gets the PIN request)");
      }
    } catch (e) {
      _log("agent not registered: $e (the desktop's own agent gets the PIN request)");
    }
  }

  /// BlueZ asks for the PIN of the board at [dev] (or whether [passkey] matches what it shows):
  /// the app's box, until it is answered or BlueZ gives up.
  Future<int?> _ask(DBusObjectPath dev, {int? passkey}) async {
    final d = _objs[dev]?[_iDevice];
    final addr = d?['Address'], nm = d?['Name'];
    final id = addr is DBusString ? addr.value.toUpperCase() : dev.value;
    final name = nm is DBusString && nm.value.isNotEmpty ? nm.value : id;
    final radio = [for (final u in d?['UUIDs']?.asStringArray() ?? const <String>[]) u.toLowerCase()].contains(_meshtasticService);
    final ask = BlePinAsk(id, name, pinHintFor(name, radio: radio), passkey: passkey);
    _asking?.answer(null);
    _asking = ask;
    blePinAsk.value = ask;
    _log('$id: ${passkey == null ? 'its PIN asked' : 'is $passkey its number?'}');
    try {
      // BlueZ gives up on an agent after a minute (it says Cancel): a little longer here
      return await ask.reply.timeout(const Duration(seconds: 70), onTimeout: () => null);
    } finally {
      if (identical(_asking, ask)) _asking = null;
      if (identical(blePinAsk.value, ask)) blePinAsk.value = null;
    }
  }

  // ------------------------------------------------------------------ tests

  /// Tests: the connection to the fake BlueZ closed, and what waited on it let go.
  @visibleForTesting
  Future<void> close() async {
    _retry?.cancel();
    _retry = null;
    await letGoAll();
    await _dropBus();
    _owner = null;
    _objs.clear();
  }
}

class _NoBluez implements Exception {
  const _NoBluez();
}

/// One link being made and held for [BluezIo.connectToDevice]: paired first when the board is
/// not (the link comes up with the pairing), else connected; up once its services are read;
/// then watched until it ends.
class _Linking {
  _Linking(this.io, this.id, this.out, this.reach);
  final BluezIo io;
  final String id;
  final StreamController<ConnectionStateUpdate> out;

  /// How long the board may take to answer at all (the caller's connection timeout). A pairing
  /// waiting on the person's PIN is past it: the link is up by then.
  final Duration reach;

  DBusObjectPath? dev;
  StreamSubscription<_Change>? _watch;
  Timer? _reachT;
  Completer<bool>? _resolved;
  bool _over = false, _up = false, _pairing = false;

  void _say(DeviceConnectionState s, [String? why]) {
    if (out.isClosed) return;
    out.add(ConnectionStateUpdate(deviceId: id, connectionState: s, failure: why == null ? null : GenericFailure(code: ConnectionError.failedToConnect, message: why)));
  }

  /// Over (down, or never up): said once, and the stream ends.
  void _end([String? why]) {
    if (_over) return;
    _over = true;
    _reachT?.cancel();
    unawaited(_watch?.cancel());
    final r = _resolved;
    if (r != null && !r.isCompleted) r.complete(false);
    _say(DeviceConnectionState.disconnected, why);
    unawaited(out.close());
  }

  /// Never came up: said, and what BlueZ holds of the try let go.
  void _fail(String why) {
    if (_over) return;
    _log('$id: $why');
    _end(why);
    unawaited(_letGo());
  }

  Future<void> run() async {
    _say(DeviceConnectionState.connecting);
    await io._lettingGo[id.toUpperCase()];
    if (_over) return;
    if (!await io._ready()) return _fail('Bluetooth is not available (${io._status.name})');
    if (_over) return;
    final d = dev = io._device(id);
    if (d == null) return _fail('BlueZ has not heard it (out of range, or not advertising)');
    _watch = io._changes.stream.listen(_onChange);
    _reachT = Timer(reach, () => _fail('no answer in ${reach.inSeconds} s'));
    try {
      if (!io._flag(d, _iDevice, 'Paired')) {
        await io._agentOn();
        if (_over) return;
        _log('$id: pairing');
        _pairing = true;
        try {
          await io._call(d, _iDevice, 'Pair', const [], null);
        } on DBusMethodResponseException catch (e) {
          if (e.errorName != 'org.bluez.Error.AlreadyExists') rethrow; // paired meanwhile
        } finally {
          _pairing = false;
        }
      }
      // paired before (or a pairing that left no link up): a link. (BlueZ's word that it is up can
      // come after its answer to the call before: linked already is linked.)
      if (!_over && !io._flag(d, _iDevice, 'Connected')) {
        try {
          await io._call(d, _iDevice, 'Connect', const [], null);
        } on DBusMethodResponseException catch (e) {
          if (e.errorName != 'org.bluez.Error.AlreadyConnected') rethrow;
        }
      }
    } catch (e) {
      return _fail(_why(e));
    }
    if (_over) return;
    // its services read: Connect answers once they are, a pairing may answer before
    if (!io._flag(d, _iDevice, 'ServicesResolved')) {
      final r = _resolved = Completer<bool>();
      if (!await r.future.timeout(const Duration(seconds: 10), onTimeout: () => false)) return _fail('its services were never read');
    }
    if (_over) return;
    _reachT?.cancel();
    _up = true;
    _log('$id: up');
    _say(DeviceConnectionState.connected);
  }

  void _onChange(_Change c) {
    if (_over || c.path != dev || c.iface != _iDevice) return;
    if (c.kind == _Kind.removed) {
      if (_up) _log('$id: gone from BlueZ');
      return _up ? _end() : _fail('BlueZ dropped it');
    }
    final on = c.props['Connected'];
    if (on is DBusBoolean) {
      if (on.value) {
        _reachT?.cancel(); // reached: a pairing now waits on the person's PIN (the caller's own limit holds)
      } else if (_up) {
        _log('$id: link lost');
        return _end();
      } else {
        final r = _resolved;
        if (r != null && !r.isCompleted) r.complete(false);
      }
    }
    final res = c.props['ServicesResolved'];
    if (res is DBusBoolean && res.value) {
      final r = _resolved;
      if (r != null && !r.isCompleted) r.complete(true);
    }
  }

  /// The caller let go: so is the link (or the try), whatever state it is in.
  Future<void> cancel() async {
    final was = _over;
    _over = true;
    _reachT?.cancel();
    final r = _resolved;
    if (r != null && !r.isCompleted) r.complete(false);
    await _watch?.cancel();
    if (!was) await _letGo();
  }

  Future<void> _letGo() {
    final d = dev;
    if (d == null || io._owner == null) return Future.value();
    final key = id.toUpperCase();
    final f = () async {
      if (_pairing) {
        try {
          await io._call(d, _iDevice, 'CancelPairing', const [], BluezIo._short);
        } catch (_) {}
      }
      try {
        await io._call(d, _iDevice, 'Disconnect', const [], BluezIo._short);
      } catch (_) {}
    }();
    io._lettingGo[key] = f;
    return f.whenComplete(() {
      if (identical(io._lettingGo[key], f)) io._lettingGo.remove(key);
    });
  }

  static String _why(Object e) {
    if (e is DBusMethodResponseException) {
      final v = e.response.values;
      final m = v.isNotEmpty && v.first is DBusString ? v.first.asString() : '';
      switch (e.errorName) {
        case 'org.bluez.Error.AuthenticationFailed':
          return 'pairing failed: a wrong PIN, or the board no longer knows this computer';
        case 'org.bluez.Error.AuthenticationCanceled':
          return 'pairing cancelled';
        case 'org.bluez.Error.AuthenticationRejected':
          return 'pairing refused';
        case 'org.bluez.Error.AuthenticationTimeout':
          return 'no PIN in time';
        case 'org.bluez.Error.ConnectionAttemptFailed':
          return 'could not reach it${m.isEmpty ? '' : ' ($m)'}';
        case 'org.bluez.Error.InProgress':
          return 'BlueZ is linking to it already';
        case 'org.bluez.Error.NotReady':
          return 'Bluetooth is off';
        case 'org.freedesktop.DBus.Error.AccessDenied':
          return 'BlueZ refused this user';
      }
      return m.isEmpty ? e.errorName : '${e.errorName.split('.').last}: $m';
    }
    if (e is TimeoutException) return 'BlueZ did not answer';
    return '$e';
  }
}

/// The app's pairing agent (org.bluez.Agent1), on the app's own connection.
class _Agent extends DBusObject {
  _Agent(this.io) : super(DBusObjectPath('/com/colonelpanic/ouispy/agent'));
  final BluezIo io;

  static final _canceled = DBusMethodErrorResponse('org.bluez.Error.Canceled');
  static final _rejected = DBusMethodErrorResponse('org.bluez.Error.Rejected');

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall methodCall) async {
    if (methodCall.interface != _iAgent) return DBusMethodErrorResponse.unknownInterface();
    // bluetoothd's calls only (the system bus lets no one else call an agent either)
    if (io._owner == null || methodCall.sender != io._owner) return DBusMethodErrorResponse.accessDenied();
    final sig = methodCall.signature, v = methodCall.values;
    switch (methodCall.name) {
      case 'RequestPasskey' when sig == DBusSignature('o'):
        final pin = await io._ask(v[0].asObjectPath());
        return pin == null ? _canceled : DBusMethodSuccessResponse([DBusUint32(pin)]);
      case 'RequestPinCode' when sig == DBusSignature('o'): // a board on legacy pairing: the same PIN, as text
        final pin = await io._ask(v[0].asObjectPath());
        return pin == null ? _canceled : DBusMethodSuccessResponse([DBusString('$pin'.padLeft(6, '0'))]);
      case 'RequestConfirmation' when sig == DBusSignature('ou'):
        final ok = await io._ask(v[0].asObjectPath(), passkey: v[1].asUint32());
        return ok == null ? _rejected : DBusMethodSuccessResponse();
      case 'RequestAuthorization' when sig == DBusSignature('o'):
        return DBusMethodSuccessResponse(); // a pairing the app asked for, with nothing to type or compare
      case 'AuthorizeService':
        return _rejected; // only the desktop's agent lets devices in
      case 'DisplayPasskey' || 'DisplayPinCode':
        return DBusMethodSuccessResponse(); // the board types, the app has nothing to show
      case 'Cancel':
        io._asking?.answer(null);
        return DBusMethodSuccessResponse();
      case 'Release':
        io._agentUp = false;
        return DBusMethodSuccessResponse();
    }
    return DBusMethodErrorResponse.unknownMethod();
  }
}
