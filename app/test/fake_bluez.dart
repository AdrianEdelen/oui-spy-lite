// A BlueZ (bluetoothd) for the Linux app's tests: its D-Bus objects on a private bus, laid out
// and named as the real one has them (bluez.git doc/org.bluez.*.rst), with boards that advertise
// while nothing holds them, pair by passkey entry through the agent of the app that asked (the
// board shows its PIN, the app types it), link, and talk:
//   - a board with the console (a Recon, the OUI SPY build of its firmware): the Nordic UART
//     service, every line written recorded, and "status" answered with a status line;
//   - a Meshtastic radio: ToRadio, FromRadio, FromNum, its setup sent after want_config.
// Not a test of its own (no _test.dart): linux_ble_test.dart drives it.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:dbus/dbus.dart';
import 'package:ouispy_mesh/data/meshtastic_ble.dart' show PbWriter;

const fakeNus = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const _nusRx = '6e400002-b5a3-f393-e0a9-e50e24dcca9e';
const _nusTx = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';
const fakeMt = '6ba1b218-15a8-461f-9fa8-5dcae273eafd';
const _mtTo = 'f75c76d2-129e-4dad-a1dd-7866124401e7';
const _mtFrom = '2c55e69e-4993-11ed-b878-0242ac120002';
const _mtNum = 'ed9da18c-a800-4f66-a670-aa7547e34453';

const _iDevice = 'org.bluez.Device1', _iChar = 'org.bluez.GattCharacteristic1';

DBusMethodErrorResponse _err(String name, String text) => DBusMethodErrorResponse('org.bluez.Error.$name', [DBusString(text)]);

class FakeBluez {
  FakeBluez._(this._server, this._address, this._dir);
  final DBusServer _server;
  final DBusAddress _address;
  final Directory _dir;

  /// bluetoothd's own connection (it owns org.bluez while it runs).
  DBusClient? bus;
  late FakeAdapter adapter;
  final boards = <FakeBoard>[];

  /// The agent the app registered: its connection, path and capability.
  String? agentOwner;
  DBusObjectPath? agentPath;
  String agentCapability = '';

  /// Every call made of BlueZ, in order: "StartDiscovery", "Pair AA:BB:..", "Disconnect AA:..".
  final calls = <String>[];

  static Future<FakeBluez> start({bool running = true, bool powered = true}) async {
    final dir = await Directory.systemTemp.createTemp('fbz');
    final server = DBusServer();
    final address = await server.listenAddress(DBusAddress.unix(dir: dir));
    final f = FakeBluez._(server, address, dir);
    if (running) await f.run(powered: powered);
    return f;
  }

  /// A new connection to this bus: the app's ([BluezIo]'s bus). It names a uid of its own for
  /// D-Bus's EXTERNAL login (the package finds one by itself on Linux only, so the tests run on
  /// a Mac too; this server does not check it), and passes no file descriptors.
  DBusClient connect() => DBusClient(_address, authClient: DBusAuthClient(uid: '1000', requestUnixFd: false));

  /// bluetoothd starts: org.bluez on the bus with its object manager, the agent manager and
  /// one adapter (none: [adapterless]); the paired boards are known from the start.
  Future<void> run({bool powered = true, bool adapterless = false}) async {
    final b = bus = connect();
    await b.requestName('org.bluez');
    await b.registerObject(DBusObject(DBusObjectPath('/'), isObjectManager: true));
    await b.registerObject(_AgentManager(this));
    if (adapterless) return;
    adapter = FakeAdapter(this, powered);
    await b.registerObject(adapter);
    for (final d in boards) {
      d._registered = false;
      if (d.paired) await d._register();
    }
  }

  /// bluetoothd stops: its name and all its objects gone.
  Future<void> stop() async {
    final b = bus;
    bus = null;
    agentOwner = null;
    for (final d in boards) {
      d._registered = false;
      d.connected = d.resolved = d.heard = false;
      d.client = null; // its next bluetoothd registers it afresh
      d._gatt.clear();
      d._tx = d._num = d._from = null;
    }
    await b?.close();
  }

  /// A board nearby: a console board (a Recon, an OUI SPY), or a Meshtastic [radio].
  /// [mtu]: the MTU its link agrees (247 as a Recon's; 23, the least, writes 20 bytes at a time).
  FakeBoard addBoard(String address, String name, {List<String>? uuids, int pin = 123456, int rssi = -55, bool paired = false, bool radio = false, int mtu = 247}) {
    final d = FakeBoard(this, address, name, uuids ?? [radio ? fakeMt : fakeNus], pin: pin, rssi: rssi, paired: paired, radio: radio, mtu: mtu);
    boards.add(d);
    if (paired && bus != null) unawaited(d._register());
    return d;
  }

  Future<void> close() async {
    await stop();
    await _server.close();
    try {
      await _dir.delete(recursive: true);
    } catch (_) {}
  }

  /// A call to the app's agent; the answer, or the error it gave.
  Future<DBusMethodSuccessResponse> callAgent(String name, List<DBusValue> values, String reply) =>
      bus!.callMethod(destination: agentOwner, path: agentPath!, interface: 'org.bluez.Agent1', name: name, values: values, replySignature: DBusSignature(reply));
}

class _AgentManager extends DBusObject {
  _AgentManager(this.f) : super(DBusObjectPath('/org/bluez'));
  final FakeBluez f;

  @override
  Map<String, Map<String, DBusValue>> get interfacesAndProperties => {'org.bluez.AgentManager1': {}};

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async {
    if (c.interface != 'org.bluez.AgentManager1') return DBusMethodErrorResponse.unknownInterface();
    f.calls.add(c.name);
    switch (c.name) {
      case 'RegisterAgent':
        if (f.agentOwner == c.sender) return _err('AlreadyExists', 'Already Exists');
        f.agentOwner = c.sender;
        f.agentPath = c.values[0].asObjectPath();
        f.agentCapability = c.values[1].asString();
        return DBusMethodSuccessResponse();
      case 'UnregisterAgent':
        f.agentOwner = null;
        return DBusMethodSuccessResponse();
      case 'RequestDefaultAgent':
        return DBusMethodSuccessResponse();
    }
    return DBusMethodErrorResponse.unknownMethod();
  }
}

class FakeAdapter extends DBusObject {
  FakeAdapter(this.f, this.powered) : super(DBusObjectPath('/org/bluez/hci0'));
  final FakeBluez f;
  bool powered, discovering = false;
  Map<String, DBusValue> filter = {};

  @override
  Map<String, Map<String, DBusValue>> get interfacesAndProperties => {
    'org.bluez.Adapter1': {
      'Address': const DBusString('00:1A:7D:DA:71:13'),
      'Powered': DBusBoolean(powered),
      'Discovering': DBusBoolean(discovering),
    },
  };

  Future<void> power(bool on) async {
    powered = on;
    await emitPropertiesChanged('org.bluez.Adapter1', changedProperties: {'Powered': DBusBoolean(on)});
  }

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async {
    if (c.interface != 'org.bluez.Adapter1') return DBusMethodErrorResponse.unknownInterface();
    f.calls.add(c.name);
    switch (c.name) {
      case 'SetDiscoveryFilter':
        filter = c.values[0].asStringVariantDict();
        return DBusMethodSuccessResponse();
      case 'StartDiscovery':
        if (!powered) return _err('NotReady', 'Resource Not Ready');
        discovering = true;
        // the boards in range and free are heard a moment after the answer
        Timer(const Duration(milliseconds: 20), () async {
          for (final d in f.boards) {
            if (discovering) await d.advertise();
          }
        });
        return DBusMethodSuccessResponse();
      case 'StopDiscovery':
        discovering = false;
        for (final d in f.boards) {
          await d._unheard();
        }
        return DBusMethodSuccessResponse();
    }
    return DBusMethodErrorResponse.unknownMethod();
  }
}

class FakeBoard extends DBusObject {
  FakeBoard(this.f, this.address, this.name, this.uuids, {required this.pin, required this.rssi, required this.paired, required this.radio, required this.mtu})
    : super(DBusObjectPath('/org/bluez/hci0/dev_${address.replaceAll(':', '_')}'));
  final FakeBluez f;
  final String address, name;
  final List<String> uuids;
  final bool radio;

  /// The PIN it shows; what the app types must match it.
  int pin, rssi;

  /// The MTU its link agrees.
  final int mtu;
  bool paired, connected = false, resolved = false, heard = false;

  /// In range: it advertises (while nothing holds it) and can be reached.
  bool inRange = true;
  bool _registered = false;
  Completer<void>? _cancel;
  final _gatt = <DBusObject>[];
  FakeChar? _tx, _num, _from;

  /// Console lines written to it, in order.
  final lines = <String>[];

  /// The next this many writes are never answered (a stalled stack, a link gone quiet).
  int stallWrites = 0;
  final _line = <int>[];

  /// Each write: its bytes and its type (request, command).
  final writes = <(List<int>, String)>[];

  /// What a Meshtastic radio has waiting in FromRadio.
  final _fromRadio = <List<int>>[];

  Map<String, DBusValue> get _props => {
    'Address': DBusString(address),
    'AddressType': const DBusString('public'),
    'Name': DBusString(name),
    'Alias': DBusString(name),
    'Adapter': f.adapter.path,
    'UUIDs': DBusArray.string(uuids),
    'Paired': DBusBoolean(paired),
    'Bonded': DBusBoolean(paired),
    'Trusted': const DBusBoolean(false),
    'Connected': DBusBoolean(connected),
    'ServicesResolved': DBusBoolean(resolved),
    if (heard) 'RSSI': DBusInt16(rssi),
  };

  @override
  Map<String, Map<String, DBusValue>> get interfacesAndProperties => {_iDevice: _props};

  Future<void> _register() async {
    if (_registered || f.bus == null) return;
    _registered = true;
    await f.bus!.registerObject(this);
  }

  Future<void> _set(Map<String, DBusValue> props) => _registered ? emitPropertiesChanged(_iDevice, changedProperties: props) : Future.value();

  /// Heard advertising (discovery on, nothing holding it): the object as BlueZ adds it, with
  /// its RSSI, or its RSSI again.
  Future<void> advertise() async {
    if (!inRange || connected) return;
    heard = true;
    if (!_registered) return _register();
    await _set({'RSSI': DBusInt16(rssi)});
  }

  /// Discovery over: its RSSI dropped, as BlueZ does.
  Future<void> _unheard() async {
    if (!heard) return;
    heard = false;
    if (_registered) await emitPropertiesChanged(_iDevice, invalidatedProperties: ['RSSI']);
  }

  /// The link drops from its side (out of range, restarted).
  Future<void> drop() => linkDown();

  Future<void> linkDown() async {
    if (!connected) return;
    connected = resolved = false;
    final g = List.of(_gatt);
    _gatt.clear();
    _tx = _num = _from = null;
    for (final o in g.reversed) {
      await f.bus?.unregisterObject(o);
    }
    await _set({'ServicesResolved': const DBusBoolean(false), 'Connected': const DBusBoolean(false)});
  }

  Future<void> _up() async {
    connected = true;
    await _set({'Connected': const DBusBoolean(true)});
  }

  /// Its services read: the GATT objects, then ServicesResolved.
  Future<void> _resolve() async {
    final svc = FakeService(this, DBusObjectPath('${path.value}/service000c'), radio ? fakeMt : fakeNus);
    final chars = radio
        ? [
            FakeChar(this, DBusObjectPath('${svc.path.value}/char000d'), _mtTo, svc, ['write']),
            _from = FakeChar(this, DBusObjectPath('${svc.path.value}/char000f'), _mtFrom, svc, ['read']),
            _num = FakeChar(this, DBusObjectPath('${svc.path.value}/char0011'), _mtNum, svc, ['read', 'notify']),
          ]
        : [
            FakeChar(this, DBusObjectPath('${svc.path.value}/char000d'), _nusRx, svc, ['write', 'write-without-response']),
            _tx = FakeChar(this, DBusObjectPath('${svc.path.value}/char000f'), _nusTx, svc, ['read', 'notify']),
          ];
    for (final o in [svc, ...chars]) {
      _gatt.add(o);
      await f.bus!.registerObject(o);
    }
    resolved = true;
    await _set({'ServicesResolved': const DBusBoolean(true)});
  }

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async {
    if (c.interface != _iDevice) return DBusMethodErrorResponse.unknownInterface();
    f.calls.add('${c.name} $address');
    switch (c.name) {
      case 'Pair':
        return _pair();
      case 'CancelPairing':
        final x = _cancel;
        if (x == null) return _err('DoesNotExist', 'Does Not Exist');
        if (!x.isCompleted) x.complete();
        return DBusMethodSuccessResponse();
      case 'Connect':
        if (connected) return DBusMethodSuccessResponse();
        if (!inRange) return _err('Failed', 'le-connection-abort-by-local');
        await _up();
        await _resolve();
        return DBusMethodSuccessResponse();
      case 'Disconnect':
        if (!connected) return _err('NotConnected', 'Not Connected');
        await linkDown();
        return DBusMethodSuccessResponse();
    }
    return DBusMethodErrorResponse.unknownMethod();
  }

  /// Pair: the link, then passkey entry (the board shows [pin]; the agent of the app that asked
  /// types it), then bonded and its services read.
  Future<DBusMethodResponse> _pair() async {
    if (paired) return _err('AlreadyExists', 'Already Exists');
    if (!inRange) return _err('ConnectionAttemptFailed', 'Page Timeout');
    if (f.agentOwner == null) return _err('AuthenticationFailed', 'Authentication Failed');
    await _up();
    final cancel = _cancel = Completer<void>();
    try {
      final asked = f.callAgent('RequestPasskey', [path], 'u');
      final got = await Future.any<DBusMethodSuccessResponse?>([asked, cancel.future.then((_) => null)]);
      if (got == null) {
        unawaited(f.callAgent('Cancel', [], '').then((_) {}, onError: (_) {}));
        await linkDown();
        return _err('AuthenticationCanceled', 'Authentication Canceled');
      }
      if (got.returnValues[0].asUint32() != pin) {
        f.calls.add('wrong PIN $address');
        await linkDown(); // the Recon drops a pairing that failed (PAIRING FAILED)
        return _err('AuthenticationFailed', 'Authentication Failed');
      }
    } on DBusMethodResponseException catch (e) {
      await linkDown();
      return e.errorName == 'org.bluez.Error.Canceled' ? _err('AuthenticationCanceled', 'Authentication Canceled') : _err('AuthenticationRejected', 'Authentication Rejected');
    } finally {
      _cancel = null;
    }
    paired = true;
    await _set({'Paired': const DBusBoolean(true), 'Bonded': const DBusBoolean(true)});
    await _resolve();
    return DBusMethodSuccessResponse();
  }

  /// Bytes on its console's TX (a notification), as many and as fast as asked.
  Future<void> notify(List<int> bytes) async => _tx?.notify(bytes);

  void _written(FakeChar ch, List<int> v, String type) {
    writes.add((v, type));
    if (radio) {
      // ToRadio: want_config (field 3) gets the radio's setup: its node, then config complete
      if (v.isNotEmpty && v[0] == (3 << 3)) {
        _fromRadio
          ..add((PbWriter()..message(3, PbWriter()..uint(1, 0x0BADF00D))).toBytes())
          ..add((PbWriter()..uint(7, 69420)).toBytes());
        unawaited(_num?.notify([1, 0, 0, 0]));
      }
      return;
    }
    for (final b in v) {
      if (b != 10) {
        _line.add(b);
        continue;
      }
      final l = utf8.decode(_line);
      _line.clear();
      lines.add(l);
      // a Recon answers status at once (the app's link is up on its first line)
      if (l == 'status') unawaited(notify(utf8.encode('[STATUS] mode=DETECTOR ble=1 up=42\n')));
    }
  }

  List<int> _read(FakeChar ch) => identical(ch, _from) ? (_fromRadio.isEmpty ? const [] : _fromRadio.removeAt(0)) : ch.value;
}

class FakeService extends DBusObject {
  FakeService(this.board, super.path, this.uuid);
  final FakeBoard board;
  final String uuid;

  @override
  Map<String, Map<String, DBusValue>> get interfacesAndProperties => {
    'org.bluez.GattService1': {'UUID': DBusString(uuid), 'Device': board.path, 'Primary': const DBusBoolean(true)},
  };
}

class FakeChar extends DBusObject {
  FakeChar(this.board, super.path, this.uuid, this.service, this.flags);
  final FakeBoard board;
  final String uuid;
  final FakeService service;
  final List<String> flags;
  bool notifying = false;
  List<int> value = const [];

  @override
  Map<String, Map<String, DBusValue>> get interfacesAndProperties => {
    _iChar: {
      'UUID': DBusString(uuid),
      'Service': service.path,
      'Flags': DBusArray.string(flags),
      'Notifying': DBusBoolean(notifying),
      'Value': DBusArray.byte(value),
      'MTU': DBusUint16(board.mtu),
    },
  };

  Future<void> notify(List<int> bytes) async {
    if (!notifying || board.f.bus == null) return;
    value = bytes;
    await emitPropertiesChanged(_iChar, changedProperties: {'Value': DBusArray.byte(bytes)});
  }

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async {
    if (c.interface != _iChar) return DBusMethodErrorResponse.unknownInterface();
    // the console wants an encrypted, authenticated link (WRITE_ENC, READ_ENC): a paired board
    if (!board.paired && c.name != 'StartNotify') return _err('NotPermitted', 'Insufficient Authentication');
    switch (c.name) {
      case 'StartNotify':
        board.f.calls.add('StartNotify $uuid');
        notifying = true;
        await emitPropertiesChanged(_iChar, changedProperties: {'Notifying': const DBusBoolean(true)});
        return DBusMethodSuccessResponse();
      case 'StopNotify':
        board.f.calls.add('StopNotify $uuid');
        notifying = false;
        return DBusMethodSuccessResponse();
      case 'WriteValue':
        if (board.stallWrites > 0) {
          board.stallWrites--;
          await Completer<void>().future; // no answer, ever
        }
        final v = c.values[0].asByteArray().toList();
        final type = c.values[1].asStringVariantDict()['type']?.asString() ?? 'request';
        if (type == 'command' && !flags.contains('write-without-response')) return _err('NotSupported', 'Operation is not supported');
        board._written(this, v, type);
        return DBusMethodSuccessResponse();
      case 'ReadValue':
        return DBusMethodSuccessResponse([DBusArray.byte(board._read(this))]);
    }
    return DBusMethodErrorResponse.unknownMethod();
  }
}
