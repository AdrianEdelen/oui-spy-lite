// A board on the Mac's USB port (or Linux's: the same search over LinuxSerialBackend): a Recon
// or an OUI SPY. A Recon shows up as two USB serial ports with the same Espressif IDs
// (303A:1001, "USB JTAG_serial debug unit"): its S3, the
// console the phone reads over Bluetooth, and its C5 co-processor. An OUI SPY is one S3, the
// same IDs. Only an S3 is ever used, and nothing is written to a port before it has shown it
// is one by printing its TLM line with the kind of a build the app drives ([MacUsb.boardKinds]:
// "reconblue", or an OUI SPY's "ouispyblue", "detector", "skyspy", "wardrive", "meshlink"...). The Recon's
// C5 prints a TLM of another kind ("fpv58"), or nothing; it is never written to. A port proven
// to be a board is known by its USB serial number (the chip's MAC), kept here with its kind,
// so the next time it is plugged in it is used at once and no other port is opened.
//
// Several boards can be on USB at once (a Recon, OUI SPY boards, mesh sensor nodes on their first
// flash). Every Espressif port is listed with what it is ([MacUsb.seen]: Settings > Connections),
// and the board the app uses is picked there ([MacUsb.choose], kept for the next launch) or left
// automatic: the board it was using, else a Recon, else an OUI SPY. Picking another board lets go
// of the one in use at once; a port not known yet is listened to only when it is the one picked
// (or, on automatic, while no board is in use). A board in use that goes away (unplugged, or
// restarting after an update) is waited for ([MacUsb.regrace]) before automatic takes another.
//
// A port is opened plainly: the OS asserts DTR and RTS together on open, nothing here ever
// sets one of them on its own (on the XIAO S3 that resets the chip or drops it into download
// mode), and they are left alone on close. While the app holds the S3's port it holds it
// exclusively, so flashing and the oui-spy-recon MCP bridge cannot open it until it is
// released: let go of in Settings ([MacUsb.letGo]: no port is opened until it is taken back),
// or Board on USB switched off.
import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:shared_preferences/shared_preferences.dart';

import 'desk.dart' show thisMachine;
import 'steady.dart';
import 'usb_link.dart';

/// One serial port the OS lists.
class SerialInfo {
  const SerialInfo(this.path, {this.vid, this.pid, this.serial = '', this.product = ''});
  final String path; // /dev/cu.usbmodem...
  final int? vid, pid;
  final String serial; // the USB serial number: an ESP32's MAC
  final String product;

  /// Who it is across replugs (the path can change, the serial does not).
  String get key => serial.isNotEmpty ? serial : path;

  /// Its chip's MAC (an ESP32's USB-Serial/JTAG port gives it as its serial number), or ''.
  String get mac => macOfSerial(serial);
}

/// [s] as a MAC (7C:0C:5F:49:70:9C), when it is one (with or without separators), else ''.
String macOfSerial(String s) {
  final h = s.replaceAll(RegExp('[:-]'), '');
  if (!RegExp(r'^[0-9A-Fa-f]{12}$').hasMatch(h)) return '';
  return [for (var i = 0; i < 12; i += 2) h.substring(i, i + 2)].join(':').toUpperCase();
}

/// An open port: bytes in, bytes out.
abstract class SerialOpen {
  Stream<Uint8List> get data;
  Future<void> write(Uint8List bytes);
  Future<void> close();
}

/// The OS's serial ports (mac_serial_port.dart in the app, a fake in the tests).
abstract class SerialBackend {
  Future<List<SerialInfo>> list();

  /// Opens [path] for reading and writing, or null with [lastError] saying why (busy: another
  /// program has it).
  Future<SerialOpen?> open(String path);
  String get lastError;
}

/// What a port on USB is now (Settings > Connections lists them).
enum UsbPortState {
  /// The board the app uses now.
  inUse,

  /// The board that was in use, let go on demand: its port is free until it is taken back.
  letGo,

  /// The board picked, not plugged in: waited for.
  away,

  /// A board the app drives, not in use: it can be picked.
  board,

  /// Being listened to now for its status line (nothing is written).
  listening,

  /// Another program has it (a flash, the MCP bridge): tried again later.
  busy,

  /// Listened to and said nothing yet: tried again later.
  silent,

  /// Not listened to yet.
  unknown,

  /// Not a board the app drives (a Recon's C5, a mesh sensor node): never written to.
  notBoard,
}

/// One Espressif port on USB, or the board picked while it is not plugged in.
class UsbPortSeen {
  const UsbPortSeen(this.key, this.state, {this.info, this.kind = '', this.id = '', this.why = ''});
  final String key;
  final UsbPortState state;

  /// The port, or null: the board picked, not plugged in.
  final SerialInfo? info;

  /// What its status line said it runs ('reconblue', 'ouispyblue', 'sensor', 'fpv58'...), '' not yet known.
  final String kind;

  /// Its mesh node id (its status line's, else its MAC's last three bytes), '' unknown.
  final String id;

  /// Why it was not opened (busy: another program has it), or ''.
  final String why;

  String get mac => macOfSerial(info?.serial ?? key);
  String get path => info?.path ?? '';
  bool get here => info != null;

  /// What the app may use: a board, or a port that may turn out to be one (it is listened to
  /// first). A port proven not to be a board never is.
  bool get pickable => state != UsbPortState.notBoard;
}

/// Finds the board's S3 (a Recon's, or an OUI SPY) among the Espressif ports and hands it to
/// [UsbLink].
class MacUsb {
  MacUsb(
    this.io, {
    this.listenFor = const Duration(seconds: 15),
    this.every = const Duration(seconds: 2),
    this.regrace = const Duration(seconds: 20),
  });

  static MacUsb? I;

  final SerialBackend io;

  /// How long a port that is not known yet is listened to for the S3's TLM line (it prints
  /// one every 5 s while its mesh is on or a phone is linked over Bluetooth).
  final Duration listenFor;

  /// How often the ports are listed (the OS sends no plug events to the app).
  final Duration every;

  /// How long automatic waits for the board in use when it goes away (unplugged, or restarting
  /// after an update: its port comes back in seconds) before it takes another board.
  final Duration regrace;

  final _events = StreamController<void>.broadcast();

  /// The S3 came or went: the app picks its connections again.
  Stream<void> get events => _events.stream;

  /// The S3, once it is known and plugged in.
  MacBoard? board;

  /// What is happening, in words (Settings shows it while nothing is connected).
  String get status => _status;
  String _status = '';
  set status(String v) {
    if (v == _status) return;
    _status = v;
    onStatus?.call();
  }

  /// [status] changed, or the ports, or what one of them is (the app redraws Settings).
  void Function()? onStatus;

  /// The TLM kinds of the builds the app drives: a Recon's S3 and every OUI SPY build (the
  /// kinds firmware.dart's fwKinds names). Any other kind (the Recon's C5: fpv58) is not a board,
  /// nor a mesh sensor node (TLM kind sensor): it reaches the app through the mesh, and one on USB
  /// for its first flash must never take the board's place.
  static const boardKinds = {'reconblue', 'detector', 'skyspy', 'wardrive', 'meshlink', 'gps', 'gpswd', 'ouispyblue', 'meshdetect'};

  /// USB serials proven to be a board's S3, and ones proven not to be (a C5, another board).
  final s3 = <String>{}, other = <String>{};

  /// The kind each port said it was (its TLM's): a board's (a Recon is taken first when two are
  /// plugged in), and one proven not to be a board ('fpv58', 'sensor').
  final kinds = <String, String>{};

  /// The mesh node id each port's TLM gave, this run.
  final ids = <String, String>{};

  /// The Espressif ports on USB, as last listed (listing opens nothing).
  List<SerialInfo> ports = const [];

  /// The board picked in Settings (its key: its USB serial number), or '' for automatic.
  String get pick => _pick;
  String _pick = '';

  /// Let go of on demand ([letGo]): no port is held or opened until [takeBack] or a pick.
  bool get letGone => _letGo;
  bool _letGo = false;

  /// The board let go of ('' none, or nothing was in use).
  String get letGoKey => _letGoKey;
  String _letGoKey = '';

  /// The port being listened to now, '' none.
  String get listening => _probeKey;
  String _probeKey = '';

  bool _on = false, _again = false, _loaded = false;
  Future<void>? _scanning; // the passes running now
  int _gen = 0; // a pick, a let go or a take back: a pass in flight stops and another runs
  Timer? _timer;
  _Held? _probe; // a port being listened to
  final _retry = <String, DateTime>{}; // a silent or busy port: not opened again before this
  final _backoff = <String, int>{};
  final _busy = <String, String>{}; // why a port could not be opened, until it is
  final _silent = <String>{}; // listened to, said nothing, until it does
  String _last = ''; // the board in use most lately: automatic takes it back first
  (String, DateTime)? _lost; // the board in use that went away, and when

  // (the ports proven "not a board" before OUI SPY boards counted were kept under
  // 'usbOtherSerials': an OUI SPY among them would never be listened to again, so that list is
  // left behind and the ports are proven afresh)
  static const _kS3 = 'usbS3Serials', _kOther = 'usbOtherSerials2', _kKinds = 'usbBoardKinds', _kPick = 'usbPick';

  Future<void> _load() async {
    if (_loaded) return;
    _loaded = true;
    try {
      final p = await SharedPreferences.getInstance();
      s3.addAll(p.getStringList(_kS3) ?? const []);
      other.addAll(p.getStringList(_kOther) ?? const []);
      for (final e in p.getStringList(_kKinds) ?? const <String>[]) {
        final i = e.lastIndexOf('=');
        if (i > 0) kinds[e.substring(0, i)] = e.substring(i + 1);
      }
      _pick = p.getString(_kPick) ?? '';
    } catch (_) {}
    // a kind the app drives now that it did not when the port was turned away: a board
    for (final k in other.toList()) {
      if (boardKinds.contains(kinds[k])) {
        other.remove(k);
        s3.add(k);
      }
    }
    // a board proven before kinds were kept (before OUI SPY boards counted, 2026-11-20) was a
    // Recon: only a TLM of kind reconblue proved one then
    for (final k in s3) {
      kinds.putIfAbsent(k, () => 'reconblue');
    }
  }

  /// What the board in use said on its link (its TLM: [MacBoard] listens for it when the kind
  /// kept for it may be old). A board reflashed to a build the app does not drive is let go of
  /// at once, never written to again.
  void _learned(MacBoard b, String kind, String id) {
    final k = b.info.key;
    if (id.isNotEmpty) ids[k] = id;
    if (kinds[k] == kind) return;
    kinds[k] = kind;
    if (!boardKinds.contains(kind)) {
      s3.remove(k);
      other.add(k);
      if (identical(board, b)) {
        board = null;
        _events.add(null);
      }
    }
    unawaited(_save());
    onStatus?.call();
  }

  Future<void> _save() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setStringList(_kS3, s3.toList());
      await p.setStringList(_kOther, other.toList());
      await p.setStringList(_kKinds, [for (final e in kinds.entries) '${e.key}=${e.value}']);
      await p.setString(_kPick, _pick);
    } catch (_) {}
  }

  /// Switches the search on (Board on USB on) or off. Off closes a port being listened to at
  /// once, and forgets a port let go of (on again takes a board); the S3's own connection is
  /// closed by its [UsbLink].
  Future<void> enable(bool on) async {
    if (on == _on) return;
    _on = on;
    _gen++;
    if (on) {
      await _load();
      _timer = Timer.periodic(every, (_) => scan());
      unawaited(scan());
    } else {
      _timer?.cancel();
      _timer = null;
      await _closeProbe();
      await board?._drop();
      board = null;
      status = '';
      _retry.clear();
      _backoff.clear();
      _busy.clear();
      _silent.clear();
      _letGo = false;
      _letGoKey = '';
      _lost = null;
    }
  }

  bool get enabled => _on;

  /// Uses the board [key] from now on ('' automatic), kept for the next launch. Another board in
  /// use is let go of at once (automatic keeps the one in use); a port not known yet, or busy or
  /// silent before, is listened to now (nothing written) and used if it shows it is a board. A
  /// port let go of is taken back.
  Future<void> choose(String key) async {
    if (key.isNotEmpty && other.contains(key)) return; // never a board: never written to
    _gen++;
    _pick = key;
    _letGo = false;
    _letGoKey = '';
    if (key.isNotEmpty) _fresh(key);
    await _save();
    if (key.isNotEmpty && _probeKey.isNotEmpty && _probeKey != key) await _closeProbe();
    final b = board;
    if (b != null && key.isNotEmpty && b.key != key) {
      board = null;
      await b._drop();
      _events.add(null);
    }
    onStatus?.call();
    unawaited(scan());
  }

  /// Lets go of the board in use (and a port being listened to): its port is free for a flash
  /// or the MCP bridge, and no port is opened until [takeBack] or a pick. The connection over the
  /// port is closed by its [UsbLink] (App.letGoUsb).
  Future<void> letGo() async {
    _gen++;
    _letGo = true;
    _letGoKey = board?.key ?? (_probeKey.isNotEmpty ? _probeKey : _pick);
    await _closeProbe();
    final b = board;
    board = null;
    await b?._drop();
    status = 'let go';
    onStatus?.call();
    if (b != null) _events.add(null);
  }

  /// Takes back the board let go of ([letGo]): it is used again (picked or automatic), the
  /// search as before.
  Future<void> takeBack() async {
    if (!_letGo) return;
    _gen++;
    final k = _letGoKey;
    _letGo = false;
    _letGoKey = '';
    if (k.isNotEmpty) {
      _last = k; // automatic takes this one back, not whichever comes first
      _fresh(k);
    }
    status = '';
    onStatus?.call();
    unawaited(scan());
  }

  /// [key] tried afresh: no wait, nothing said about it before.
  void _fresh(String key) {
    _retry.remove(key);
    _backoff.remove(key);
    _busy.remove(key);
    _silent.remove(key);
  }

  Future<void> _closeProbe() async {
    final p = _probe;
    _probe = null;
    _probeKey = '';
    await p?.close();
  }

  Future<List<SerialInfo>> _esp() async {
    try {
      return [
        for (final p in await io.list())
          if (p.vid == espVid) p,
      ];
    } catch (_) {
      return const [];
    }
  }

  void _setPorts(List<SerialInfo> now) {
    String sig(List<SerialInfo> l) => [for (final p in l) '${p.path}=${p.key}'].join('|');
    if (sig(now) == sig(ports)) return;
    ports = now;
    onStatus?.call();
  }

  /// Lists the ports: the S3 gone, or one to find (the board picked, or on automatic the best).
  /// One pass at a time: called while one runs, another runs after it, and this waits for both.
  Future<void> scan() {
    if (!_on) return Future.value();
    final cur = _scanning;
    if (cur != null) {
      _again = true;
      return cur;
    }
    return _scanning = _passes().whenComplete(() => _scanning = null);
  }

  Future<void> _passes() async {
    do {
      _again = false;
      await _pass();
    } while (_again && _on);
  }

  Future<void> _pass() async {
    final gen = _gen;
    final ports = await _esp();
    if (!_on) return;
    _setPorts(ports);
    final now = timeNow();
    final b = board;
    if (b != null) {
      final here = ports.any((p) => p.path == b.info.path && p.key == b.info.key);
      // while the board is here (and still the one wanted) no other port is opened
      if (here && !_letGo && (_pick.isEmpty || _pick == b.key)) return;
      board = null;
      unawaited(b._drop());
      if (!here) {
        // unplugged, or restarting (an update): waited for before automatic takes another
        _lost = (b.key, now);
        _status = 'unplugged';
      }
      onStatus?.call();
      _events.add(null);
    }
    if (_letGo || gen != _gen) return;
    if (_pick.isNotEmpty) {
      await _picked(ports, now);
      return;
    }
    // a known S3: used at once, no other port opened. The board in use that went away a
    // moment ago first (back from a restart), else the one used last, else a Recon
    final known = [
      for (final p in ports)
        if (p.serial.isNotEmpty && s3.contains(p.serial)) p,
    ]..sort((a, b) => (kinds[b.serial] == 'reconblue' ? 1 : 0) - (kinds[a.serial] == 'reconblue' ? 1 : 0));
    final lost = _lost;
    if (lost != null) {
      if (known.where((p) => p.key == lost.$1).firstOrNull case final back?) {
        _use(back);
        return;
      }
      if (now.difference(lost.$2) < regrace) {
        status = 'the board in use went away (unplugged, or restarting): waiting ${regrace.inSeconds} s for it before another';
        return;
      }
      _lost = null;
    }
    if (ports.isEmpty) {
      status = 'plug a Recon or an OUI SPY into $thisMachine';
      return;
    }
    final last = known.where((p) => p.key == _last).firstOrNull;
    if (last ?? known.firstOrNull case final k?) {
      _use(k);
      return;
    }
    final todo = [
      for (final p in ports)
        if (!other.contains(p.key) && !(_retry[p.key]?.isAfter(now) ?? false)) p,
    ];
    if (todo.isEmpty) {
      status = ports.every((p) => other.contains(p.key))
          ? 'no board here: the ports on USB are not a Recon\'s or an OUI SPY\'s console'
          : 'listening for a board\'s console: it prints its status line while its mesh is on or a phone is linked';
      return;
    }
    for (final p in todo) {
      if (!_on || board != null || _letGo || gen != _gen) return;
      await _listen(p);
    }
  }

  /// The board picked: used once it is here and known; listened to first if it is not known yet.
  Future<void> _picked(List<SerialInfo> ports, DateTime now) async {
    final p = ports.where((p) => p.key == _pick).firstOrNull;
    if (p == null) {
      status = 'the board picked is not plugged in: waiting for it';
      return;
    }
    if (s3.contains(p.key)) {
      _use(p);
      return;
    }
    if (other.contains(p.key)) {
      status = 'the port picked is not a board the app drives';
      return;
    }
    if (_retry[p.key]?.isAfter(now) ?? false) {
      final why = _busy[p.key];
      status = why != null ? 'the port picked could not be opened ($why): trying it again shortly' : 'the port picked said nothing yet: trying it again shortly';
      return;
    }
    await _listen(p);
  }

  void _use(SerialInfo p, {_Held? held}) {
    board = MacBoard._(this, p, held: held);
    _last = p.key;
    _lost = null;
    _busy.remove(p.key);
    _silent.remove(p.key);
    _status = 'found';
    onStatus?.call(); // (another board in use: the list changed, whatever the status said)
    _events.add(null);
  }

  void _later(SerialInfo p) {
    final n = (_backoff[p.key] ?? 0) + 1;
    _backoff[p.key] = n;
    final s = (10 * (1 << (n - 1).clamp(0, 4))).clamp(10, 120); // 10, 20, 40, 80, 120 s
    _retry[p.key] = timeNow().add(Duration(seconds: s));
  }

  /// [p] still wanted: the search on, nothing let go of, and it the board picked or automatic.
  bool _wants(SerialInfo p) => _on && !_letGo && (_pick.isEmpty || _pick == p.key);

  /// Listens to [p], writing nothing, until it shows what it is.
  Future<void> _listen(SerialInfo p) async {
    status = 'listening on ${_short(p.path)} for a board\'s console';
    final raw = await io.open(p.path);
    if (raw == null) {
      final e = io.lastError;
      status = 'could not open ${_short(p.path)}: $e';
      _busy[p.key] = e;
      _silent.remove(p.key);
      _later(p);
      onStatus?.call();
      return;
    }
    if (!_wants(p)) {
      await raw.close();
      return;
    }
    _busy.remove(p.key);
    final o = _Held(raw);
    _probe = o;
    _probeKey = p.key;
    onStatus?.call();
    final verdict = Completer<bool?>(); // true: a board's S3; false: not; null: silent / gone
    void say(bool? v) {
      if (!verdict.isCompleted) verdict.complete(v);
    }

    var heard = '', id = '';
    final demux = ConsoleDemux((l) {
      final k = tlmKind(l);
      if (k != null && !verdict.isCompleted) {
        heard = k;
        id = tlmId(l);
        say(boardKinds.contains(k));
      }
    }, (_) {}); // a Recon's S3 passes the C5's link packets through: they say nothing here
    o.probe = demux.feed;
    o.probeEnd = () => say(null);
    final t = Timer(listenFor, () => say(null));
    final off = Timer.periodic(const Duration(milliseconds: 200), (_) {
      if (!_wants(p) || !identical(_probe, o)) say(null);
    });
    final v = await verdict.future;
    t.cancel();
    off.cancel();
    o.probe = null;
    o.probeEnd = null;
    if (!identical(_probe, o)) return; // switched off or let go of meanwhile: closed there
    _probe = null;
    _probeKey = '';
    if (heard.isNotEmpty) {
      kinds[p.key] = heard;
      if (id.isNotEmpty) ids[p.key] = id;
      _silent.remove(p.key);
    }
    if (v == true) {
      if (p.serial.isNotEmpty) {
        s3.add(p.serial);
        other.remove(p.serial);
        await _save();
      }
      if (_wants(p)) {
        _use(p, held: o);
        return;
      }
      await o.close(); // a board, but another was picked meanwhile
      onStatus?.call();
      return;
    }
    await o.close();
    if (v == false) {
      other.add(p.key);
      if (_pick == p.key) {
        // picked, but not a board the app drives (a Recon's C5, a mesh sensor node): never
        // written to, and the app is back on automatic
        _pick = '';
        status = '${_short(p.path)} is not a board the app drives ($heard): back on automatic';
        _again = true;
      }
      await _save();
    } else if (_wants(p)) {
      _silent.add(p.key);
      _later(p);
    }
    onStatus?.call();
  }

  /// Every Espressif port on USB, and the board picked while it is not plugged in, with what
  /// each is now: the one in use (or let go of) first, then the boards, then the ports not known
  /// yet, then the ones that are not boards.
  List<UsbPortSeen> get seen {
    final out = [
      for (final p in ports) _seenOf(p.key, p),
      if (_pick.isNotEmpty && !ports.any((p) => p.key == _pick)) _seenOf(_pick, null),
    ];
    final ix = {for (final (i, p) in out.indexed) p.key: i};
    out.sort((a, b) {
      final o = a.state.index - b.state.index;
      return o != 0 ? o : ix[a.key]! - ix[b.key]!;
    });
    return out;
  }

  UsbPortSeen _seenOf(String k, SerialInfo? p) {
    final st = p == null
        ? UsbPortState.away
        : board?.key == k
        ? UsbPortState.inUse
        : _letGo && _letGoKey == k
        ? UsbPortState.letGo
        : _probeKey == k
        ? UsbPortState.listening
        : s3.contains(k)
        ? UsbPortState.board
        : other.contains(k)
        ? UsbPortState.notBoard
        : _busy.containsKey(k)
        ? UsbPortState.busy
        : _silent.contains(k)
        ? UsbPortState.silent
        : UsbPortState.unknown;
    return UsbPortSeen(k, st, info: p, kind: kinds[k] ?? '', id: idOf(k), why: _busy[k] ?? '');
  }

  /// [key]'s mesh node id: its TLM's, else its MAC's last three bytes, else ''.
  String idOf(String key) {
    final t = ids[key];
    if (t != null && t.isNotEmpty) return t;
    final m = macOfSerial(key);
    return m.isEmpty ? '' : m.replaceAll(':', '').substring(6);
  }

  static String _short(String path) => path.split('/').last;

  /// The `kind` of a TLM line, or null for any other line (or a TLM line that does not say).
  static String? tlmKind(String line) {
    if (!line.startsWith('TLM {')) return null;
    try {
      final j = jsonDecode(line.substring(4));
      if (j is Map) {
        final k = '${j['kind'] ?? ''}';
        return k.isEmpty ? null : k;
      }
    } catch (_) {}
    // cut short or garbled: its kind if it still shows, else nothing said
    final m = RegExp(r'"kind"\s*:\s*"([^"]+)"').firstMatch(line);
    return m?.group(1);
  }

  /// The node `id` of a TLM line (upper case), or ''.
  static String tlmId(String line) {
    if (!line.startsWith('TLM {')) return '';
    final m = RegExp(r'"id"\s*:\s*"([0-9A-Fa-f]{6})"').firstMatch(line);
    return m?.group(1)?.toUpperCase() ?? '';
  }
}

/// The board's S3 on the Mac's (or Linux's) USB: a Recon's, or an OUI SPY.
class MacBoard extends UsbBoard {
  MacBoard._(this._finder, this.info, {_Held? held}) : _held = held;
  final MacUsb _finder;
  final SerialInfo info;
  _Held? _held; // the port as the search left it open, with what it heard

  @override
  String get key => info.key;
  @override
  String get name => info.product.isNotEmpty && !info.product.contains('JTAG')
      ? info.product
      : (_finder.kinds[info.serial] ?? 'reconblue') == 'reconblue'
      ? 'Recon (USB)'
      : 'OUI SPY (USB)';

  @override
  Future<UsbConn?> connect(void Function(String) status) async {
    final h = _held;
    if (h != null) {
      _held = null;
      return h; // (its TLM was heard a moment ago: its kind is current)
    }
    final o = await _finder.io.open(info.path);
    if (o == null) {
      final e = _finder.io.lastError;
      status(e.toLowerCase().contains('busy')
          ? 'the port is busy (flashing or the MCP bridge has it): retrying'
          : 'could not open the USB port ($e): retrying');
      return null;
    }
    // a known board, used without listening: its first TLM on the link says what it runs now
    // (an OUI SPY reflashed from a legacy build, a kind kept by an older app)
    final n = _Held(o);
    n.onTlm = (l) {
      final k = MacUsb.tlmKind(l);
      if (k == null) return;
      n.onTlm = null;
      _finder._learned(this, k, MacUsb.tlmId(l));
    };
    return n;
  }

  /// Unplugged or switched off: a port the search left open is closed.
  Future<void> _drop() async {
    final h = _held;
    _held = null;
    await h?.close();
  }
}

/// An open port, read from the moment it opens: the search listens to it first, then the
/// link takes it with what was heard meanwhile (the TLM line that told it), in order.
class _Held implements UsbConn {
  _Held(this._o) {
    _sub = _o.data.listen(_in, onError: (_) => _end(), onDone: _end);
  }
  final SerialOpen _o;
  late final StreamSubscription<Uint8List> _sub;
  final _buf = <Uint8List>[];
  var _size = 0;
  bool _ended = false, _closed = false;
  StreamController<Uint8List>? _out;

  /// The search's ear, while it listens.
  void Function(Uint8List)? probe;
  void Function()? probeEnd;

  /// Each TLM line read, while set (the search learning what a board in use runs). Text only: a
  /// link packet is not taken apart here (its voice or mic would reach their players twice), so
  /// a line run into one is found by where its TLM starts.
  void Function(String line)? onTlm;
  final _line = BytesBuilder(copy: false);

  void _tlmLines(Uint8List d) {
    for (final b in d) {
      if (b == 10) {
        final l = utf8.decode(_line.takeBytes(), allowMalformed: true);
        final i = l.indexOf('TLM {');
        if (i >= 0) onTlm?.call(l.substring(i).trim());
        if (onTlm == null) return;
      } else if (b != 13) {
        _line.addByte(b);
        if (_line.length > 8192) _line.clear(); // no line that long: junk
      }
    }
  }

  void _in(Uint8List d) {
    probe?.call(d);
    if (onTlm != null) _tlmLines(d);
    final out = _out;
    if (out != null && out.hasListener) {
      out.add(d);
    } else if (_size < 65536) {
      _buf.add(d);
      _size += d.length;
    }
  }

  void _end() {
    _ended = true;
    probeEnd?.call();
    final out = _out;
    if (out != null && out.hasListener && !out.isClosed) unawaited(out.close());
  }

  @override
  Stream<Uint8List> get input {
    late final StreamController<Uint8List> c;
    c = StreamController<Uint8List>(
      onListen: () {
        for (final d in _buf) {
          c.add(d);
        }
        _buf.clear();
        _size = 0;
        if (_ended) unawaited(c.close());
      },
    );
    _out = c;
    return c.stream;
  }

  @override
  Future<void> write(Uint8List b) => _o.write(b);

  @override
  Future<void> close() async {
    if (_closed) return;
    _closed = true;
    await _sub.cancel();
    await _o.close();
    final out = _out;
    if (out != null && !out.isClosed) unawaited(out.close());
  }
}
