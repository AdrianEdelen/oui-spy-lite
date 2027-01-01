// A node over Bluetooth LE: the same console lines as USB (usb_link.dart), carried by the
// Nordic UART service, so the app is the dashboard with no cable (and on iPhones, which
// can't open USB serial at all). The node side is a GATT server with:
//   service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E
//   RX      6E400002-...  write (without response): lines in, "\n"-terminated
//   TX      6E400003-...  notify: every line the console prints, "\n"-terminated, chunked
// OUI-SPY (src/) and OUI-SPY Recon Blue (the display S3) both get it
// (docs/FIRMWARE-NEEDS.md). Bonded pairing; the fleet key never crosses it.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'dart:io';

import 'package:flutter/services.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

import 'ble_io.dart';
import 'fpv.dart';
import 'steady.dart';
import 'usb_link.dart';

export 'package:flutter_reactive_ble/flutter_reactive_ble.dart' show BleStatus;

final nusService = Uuid.parse('6E400001-B5A3-F393-E0A9-E50E24DCCA9E');
final nusRx = Uuid.parse('6E400002-B5A3-F393-E0A9-E50E24DCCA9E');
final nusTx = Uuid.parse('6E400003-B5A3-F393-E0A9-E50E24DCCA9E');

/// flutter_reactive_ble on the phones and the Mac, BlueZ on Linux (ble_io.dart).
BleIo get _ble => BleIo.I;

/// The link's story in the phone's log (logcat, tag flutter, "BLE ..."): each try and how it
/// went, drops, retries, the adapter. One line each, so a link that will not come back can be
/// read off the phone afterwards (`adb logcat | grep 'BLE '`).
void bleLog(String s) => debugPrint('BLE ${DateTime.now().toIso8601String().substring(11, 23)} $s');

/// [s] let go, waiting for the plugin's answer [wait] at most: a cancel left unanswered must
/// never hold up a reconnect behind it (everything after it would wait with it).
Future<void> _letGo(StreamSubscription<Object?>? s, [Duration wait = const Duration(seconds: 3)]) async {
  if (s == null) return;
  try {
    await s.cancel().timeout(wait);
  } catch (_) {}
}

/// Bluetooth to boards: the phones and the Mac (flutter_reactive_ble's macOS side, CoreBluetooth),
/// and Linux (BlueZ over D-Bus, bluez.dart). Windows builds have no Bluetooth and never start it.
/// The Mac app leaves Bluetooth alone until it is switched on in Settings (no prompt at launch:
/// [App.watchBle]), and switching it on opens the board list rather than taking the closest
/// board by itself ([bleByPick]); the Linux app does the same. A Recon takes one link at a time
/// (it advertises only while nothing is linked), so a computer finds it only while the phone is
/// off its link.
/// Tests run as a phone unless they set debugDefaultTargetPlatformOverride.
bool get bleHere => switch (defaultTargetPlatform) {
  TargetPlatform.android || TargetPlatform.iOS || TargetPlatform.macOS || TargetPlatform.linux => true,
  _ => false,
};

/// The Mac app takes a board's link only when the person asks for it (switching Board over
/// Bluetooth on, or picking the board), never by itself: not at launch, not after a drop or a
/// Recon restart, not back in front, not when Bluetooth comes back on, and no automatic pick.
/// A link it loses is let go and Board over Bluetooth goes off ([BleLink.onLost]). A Recon
/// takes one link at a time and advertises only while nothing holds it, so a Mac app that
/// reconnected by itself took the Recon back whenever the phone's link dropped: on 2026-11-17
/// a flash restarted the Recon, the Mac app (open since the day before) got in first, and the
/// phone could not reach it until the Mac app was quit. Phones reconnect by themselves. The
/// Linux app keeps the same rules, and lets go of its links when it quits (BlueZ would hold
/// them up after it: [BleIo.letGoAll]).
bool get bleByPick => switch (defaultTargetPlatform) {
  TargetPlatform.macOS || TargetPlatform.windows || TargetPlatform.linux => true,
  _ => false,
};

/// What an MTU ask answered, as the link's MTU (a link writes 3 bytes less): Android and BlueZ
/// answer with the MTU itself; on the Mac (and an iPhone) the plugin answers with the longest
/// write CoreBluetooth allows (maximumWriteValueLength, without response), the MTU less 3. No
/// answer, or less than the least: the least, 23.
int mtuOf(int answer) {
  final apple = defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS;
  final m = apple ? answer + 3 : answer;
  return m < 23 ? 23 : m;
}

/// A board found nearby. [hidden]: its advert has the console service and no name (our
/// firmware keeps its name out of other people's scans once a phone is paired with it), so it is
/// listed as [hiddenBoardName].
class BleBoard {
  BleBoard(this.id, this.name, this.rssi, {this.hidden = false});
  final String id, name;
  final int rssi;
  final bool hidden;
}

/// A board heard with its name hidden: the Recon's firmware and its OUI SPY build show their name
/// only while a phone may pair (a pairing window: 3 minutes after an OUI SPY powers up, a Recon
/// while no phone is paired, or SETTINGS > PHONE > NAME IN SCANS), so a scanner nearby reads no
/// name. A phone paired with it has to tell its private addresses apart with the pairing's key:
/// the Android phone this was tried on did not, and linked again only once the name was shown,
/// which is why NAME IN SCANS is on by default.
const hiddenBoardName = 'OUI-SPY board, name hidden';

/// A Recon by its name.
bool isReconName(String name) => name.toUpperCase().contains('RECON');

const _perm = MethodChannel('ouispy/perm');

/// Android's runtime Bluetooth permission (Nearby devices on 12+, location before): asks
/// once when it is missing ([ask]), and says whether the app has it. Without it a scan
/// finds nothing and says nothing. Not Android: true.
Future<bool> blePermission({bool ask = true}) async {
  if (!Platform.isAndroid) return true;
  try {
    return await _perm.invokeMethod<bool>(ask ? 'ble' : 'bleGranted') ?? false;
  } catch (_) {
    return false;
  }
}

/// The board named [name] puts the console service in its advert, so a listen for that service
/// finds it: a Recon ("OUI-SPY Recon" and its id) and the OUI SPY build of the Recon's firmware
/// ("OUI-SPY" and 6 hex digits, its own rb_ble.cpp; the mesh detect "OUI-SPY MeshDet" and them), and either of them with its name hidden
/// ([hiddenBoardName]: found by that service). The mesh link ("OUI-SPY Link" and its id) and
/// nothing picked do not, and keep the listen for everything.
bool advertisesConsole(String name) {
  final n = name.toLowerCase();
  return n.contains('recon') || RegExp(r'^oui-spy (meshdet )?[0-9a-f]{6}$').hasMatch(n.trim()) || name == hiddenBoardName;
}

/// OUI-SPY boards in range for [wait]: ones offering the console service, or named OUI-SPY (one
/// with the service and no name: [hiddenBoardName]).
/// With [settle], it returns that long after the first board is heard instead (long enough
/// for a closer one advertising every 20-30 ms to show up too), so connecting starts
/// within a second of the board being in range rather than after the whole scan.
Future<List<BleBoard>> scanBoards({Duration wait = const Duration(seconds: 6), Duration? settle}) async {
  if (!bleHere) return [];
  final found = <String, BleBoard>{};
  StreamSubscription<DiscoveredDevice>? sub;
  final early = Completer<void>();
  Timer? settleT;
  try {
    sub = _ble.scanForDevices(withServices: const [], scanMode: ScanMode.lowLatency, requireLocationServicesEnabled: false).listen((d) {
      final named = d.name.toUpperCase().contains('OUI-SPY') || d.name.toUpperCase().contains('OUI SPY') || d.name.toUpperCase().startsWith('RECON');
      if (named || d.serviceUuids.contains(nusService)) {
        final hidden = d.name.trim().isEmpty;
        found[d.id] = BleBoard(d.id, hidden ? hiddenBoardName : d.name, d.rssi, hidden: hidden);
        if (settle != null) settleT ??= Timer(settle, () => early.isCompleted ? null : early.complete());
      }
    }, onError: (_) {});
    await Future.any([Future.delayed(wait), early.future]);
  } catch (_) {
  } finally {
    settleT?.cancel();
    await _letGo(sub);
  }
  return found.values.toList()..sort((a, b) => b.rssi.compareTo(a.rssi));
}

/// Android's pairing with board [id] (its MAC): whether there is one, and dropping it.
/// Elsewhere (iPhone: no API for it) false.
Future<bool> bleBonded(String id) async {
  if (!Platform.isAndroid) return false;
  try {
    return await _perm.invokeMethod<bool>('bleBonded', {'id': id}) ?? false;
  } catch (_) {
    return false;
  }
}

/// The app's last crash (Android's stack trace, OuiSpyApp.kt), once; null when there was none.
Future<String?> lastCrash() async {
  if (!Platform.isAndroid) return null;
  try {
    return await _perm.invokeMethod<String>('lastCrash');
  } catch (_) {
    return null;
  }
}

/// The crash in one line: the exception and the first frames that are not the platform's.
String crashSummary(String trace) {
  final lines = trace.split('\n').map((l) => l.trim()).where((l) => l.isNotEmpty).toList();
  if (lines.length < 2) return lines.join(' ');
  final head = lines[1];
  final frames = lines.skip(2).where((l) => l.startsWith('at ')).take(3).map((l) => l.substring(3));
  final s = [head, ...frames].join(' | ');
  return s.length > 400 ? s.substring(0, 400) : s;
}

Future<bool> bleUnbond(String id) async {
  if (!Platform.isAndroid) return false;
  try {
    return await _perm.invokeMethod<bool>('bleUnbond', {'id': id}) ?? false;
  } catch (_) {
    return false;
  }
}

/// The phone's Bluetooth as it is now, updated the moment it changes (the header reads it:
/// "Bluetooth off" while it is off, never "Connecting"). [watchBleAdapter] starts it.
final bleAdapter = ValueNotifier<BleStatus>(BleStatus.unknown);
StreamSubscription<BleStatus>? _adapterSub;

/// Follow the phone's Bluetooth; [onReady] runs each time it comes (back) on.
void watchBleAdapter({void Function()? onChange, void Function()? onReady}) {
  if (!bleHere) return;
  _adapterSub ??= _ble.statusStream.listen((st) {
    final was = bleAdapter.value;
    if (st != was) bleLog('adapter ${was.name} -> ${st.name}');
    bleAdapter.value = st;
    onChange?.call();
    if (st == BleStatus.ready && was != BleStatus.ready) onReady?.call();
  }, onError: (_) {});
}

/// Stay running while linked to a board (Android's LinkService): not frozen in the
/// background, the link and its feed carry on. Off when the link is let go.
Future<void> keepRunning(bool on, {String name = 'your board'}) async {
  if (!Platform.isAndroid) return;
  try {
    await _perm.invokeMethod<bool>('keep', {'on': on, 'name': name});
  } catch (_) {}
}

/// Whether Bluetooth is usable here at all (off, unauthorised or missing: false). [wait] is how
/// long an answer may take: the Mac's first use waits for the person to answer macOS's
/// Bluetooth prompt, which holds the adapter's state at unknown until then.
Future<BleStatus> bleStatus({Duration wait = const Duration(seconds: 3)}) async {
  if (!bleHere) return BleStatus.unsupported;
  try {
    return await _ble.statusStream.firstWhere((s) => s != BleStatus.unknown).timeout(wait);
  } catch (_) {
    return BleStatus.unknown;
  }
}

/// Where a background connect is ([BleLink._bg]): none, waiting for the board to be in range,
/// or linked and being set up (pairing, the console's subscription, the first line).
enum _Bg { none, waiting, linking }

class BleLink implements LineLink {
  BleLink(this.id, this.label);
  final String id, label;
  StreamSubscription<ConnectionStateUpdate>? _conn;
  StreamSubscription<List<int>>? _rx;
  final _lines = StreamController<String>.broadcast();
  final _state = StreamController<bool>.broadcast();
  bool _open = false, _want = false;
  bool get wanted => _want;
  DateTime lastUp = DateTime.fromMillisecondsSinceEpoch(0); // when it was last up (the auto pick leaves a reconnect alone)

  /// The Mac ([bleByPick]): this link was given up and does not come back by itself. Lost
  /// after it was up ([lastUp] says so), or the person's ask failed three tries running.
  void Function()? onLost;

  /// When this board was last heard advertising (its own listen, or the app's auto pick).
  DateTime lastSeen = DateTime.fromMillisecondsSinceEpoch(0);
  void seen() => lastSeen = timeNow();

  /// A connect is under way (its listen, the connect, pairing, the first line), or the phone's
  /// Bluetooth is linking a paired board by itself ([_bg]): a second one must not start beside
  /// it, and the app's own board scan waits (one scan at a time: a new one stops the other).
  bool get trying => _trying || _bg != _Bg.none;
  bool _trying = false;

  /// Android, a board this phone is paired with: the connect is handed to the phone's Bluetooth
  /// (a background connect, no time limit), which links the board the moment it is in range,
  /// screen off or not (seen within 1-3 s of a Recon showing up again). It looks for the board's
  /// own address: the Android phone this was tried on did not follow the private addresses of a
  /// board keeping its name hidden ([hiddenBoardName]). [_bgAt]: when it was asked for.
  _Bg _bg = _Bg.none;
  DateTime _bgAt = DateTime.fromMillisecondsSinceEpoch(0);
  bool _lastBg = false; // the last try's board is paired (Android): its next try is a background connect

  /// Tests: whether the phone is paired with the board, in place of Android's answer.
  @visibleForTesting
  static Future<bool> Function(String id)? debugPaired;

  /// Tests: the answer on the Bluetooth permission, in place of Android's.
  @visibleForTesting
  static Future<bool> Function()? debugPermission;

  /// How long a try waits on the Bluetooth permission ask before it counts as a no (Android's
  /// box may still be up: the next try asks again).
  @visibleForTesting
  static Duration permLimit = const Duration(seconds: 30);

  /// How long [start] waits on a background connect before it answers "not yet" (the connect
  /// goes on: the board may be out of range for hours).
  @visibleForTesting
  static Duration bgAnswer = _connectLimit;

  /// A background connect asked for longer ago than this is asked for afresh when the app comes
  /// to the front or Bluetooth comes back on ([kick]); a newer one is left to it.
  static const _bgFresh = Duration(seconds: 20);

  /// While a background connect waits, the app listens for the board itself ([_bgLook]): this
  /// often for the first [_bgLookFast] after it was asked for (a board switched off and on
  /// nearby), four times as far apart after that (a board away for hours costs little).
  @visibleForTesting
  static Duration bgLookEvery = const Duration(seconds: 15);
  static const _bgLookFast = Duration(minutes: 2);

  /// The board heard advertising while its background connect waits: this long more for that
  /// connect to link it, then the board is connected directly ([_bgLook]).
  @visibleForTesting
  static Duration bgGrace = const Duration(seconds: 6);

  Timer? _bgLookT;
  bool _bgLooking = false;
  bool _direct = false; // the next try connects directly, not through a background connect ([_bgLook])

  /// A Recon advertises the console service: its listen asks for that service, which
  /// Android keeps delivering with the screen off (a listen for everything gets nothing
  /// then) and an iPhone needs in the background. So does the OUI SPY build of its firmware
  /// ([advertisesConsole]).
  bool get _recon => advertisesConsole(label);
  int _mtu = 23;
  Timer? _retry;

  // Getting back quickly: the first retries come fast, then back off (a board out of
  // range isn't hammered). Any byte from the board starts the ladder again.
  // each try scans up to 10 s (it connects the moment the board is heard); spaced so Android's
  // limit of about 5 scan starts in 30 s is never hit (past it, scans silently find nothing)
  static const _backoffMs = [300, 1000, 2000, 4000, 6000];
  int _tries = 0;

  // A link that drops before the board said anything, again and again, can be a pairing
  // the two sides disagree on (the phone kept keys the Recon forgot): after several in a
  // row the app says how to pair fresh. It never clears the pairing itself: a rebooting
  // board drops links the same way, and that forced a new PIN after every restart.
  DateTime? _upAt;
  bool _heard = false;
  int _quickDrops = 0;

  // A link can stay up while nothing comes over it (the board lost track of this phone's
  // subscription, a stack that wedged): a board prints its status every ~20 s, so a minute
  // of silence gets a nudge (a newline) and a minute and a half a fresh connection.
  DateTime _lastByte = timeNow();
  final _rxWatch = Stopwatch();
  bool _suppressWatchdog = false;
  Timer? _watch;
  static const _quiet = Duration(seconds: 12), _dead = Duration(seconds: 20); // a Recon prints a line every few seconds

  @override
  bool get suppressWatchdog => _suppressWatchdog;
  @override
  set suppressWatchdog(bool v) {
    _suppressWatchdog = v;
    if (!v && _open) _rxWatch..reset()..start();
  }

  void _watchdog() {
    _watch?.cancel();
    _rxWatch..reset()..start();
    _watch = Timer.periodic(const Duration(seconds: 5), (_) async {
      if (!_want || !_open || _suppressWatchdog) return;
      final idle = _rxWatch.elapsed;
      if (idle > _dead) {
        bleLog('$label: nothing for ${idle.inSeconds} s, connecting afresh');
        _lastByte = timeNow();
        _rxWatch..reset()..start();
        await _letGo(_conn);
        _conn = null;
        _drop(); // reconnects while wanted
      } else if (idle > _quiet) {
        unawaited(send('').catchError((_) {}));
      }
    });
  }

  @override
  String get name => label;
  @override
  bool get open => _open;
  @override
  Stream<String> get lines => _lines.stream;
  @override
  Stream<bool> get state => _state.stream;

  QualifiedCharacteristic _c(Uuid c) => QualifiedCharacteristic(serviceId: nusService, characteristicId: c, deviceId: id);

  @override
  Future<bool> start() {
    bleLog('$label: start ($id)');
    _want = true;
    return _connect();
  }
  final DateTime _made = timeNow(); // when this link was made (the toggle): what came before the connect

  /// Back in front after a while away: a link that says it is up is asked for its status, and
  /// only if nothing at all comes back in 4 s is it connected afresh (the time away is not
  /// counted as silence: a frozen app hears nothing, the link was fine). One that is down
  /// reconnects at once. Not on the Mac ([bleByPick]): its window coming to the front is no
  /// ask, and its watchdog lets a dead link go.
  Future<void> resume() async {
    if (!_want || bleByPick) return;
    if (!_open) return kick();
    final asked = timeNow();
    _lastByte = asked;
    unawaited(send('status').catchError((_) {}));
    await Future<void>.delayed(const Duration(seconds: 4));
    if (!_want || !_open) return;
    if (!_lastByte.isAfter(asked)) {
      bleLog('$label: no answer after coming back, connecting afresh');
      await _letGo(_conn);
      _conn = null;
      _drop(); // fresh connect (retries while wanted)
    }
  }

  /// Try now (the app came back to the front, Bluetooth turned on): a link that is wanted
  /// and down reconnects at once, not after whatever backoff it was waiting out. Never on
  /// the Mac ([bleByPick]): it connects only when the person asks.
  Future<void> kick() async {
    if (!_want || _open || _trying || bleByPick) return; // a try under way connects by itself
    // the phone's Bluetooth is setting the link up, or was asked to only just now
    if (_bg == _Bg.linking || (_bg == _Bg.waiting && timeNow().difference(_bgAt) < _bgFresh)) return;
    _retry?.cancel();
    _retry = null;
    _tries = 0;
    bleLog('$label: kick (now, not after the backoff)');
    await _letGo(_conn);
    _conn = null;
    await _connect();
  }

  /// A background connect that has not linked the board yet: is the board there? Android's
  /// background connect links a board within seconds of it showing up (1-4 s on the S25+ with
  /// the Recon's name shown), and a Recon advertises only while nothing is linked to it. So the
  /// board heard advertising, and still not linked [bgGrace] later, means the phone's Bluetooth is
  /// not going to link it: that connect is let go and the board connected directly, one try (a
  /// listen, then a connect with a time limit); the tries after it are background connects again.
  /// Before, a background connect that never linked was left waiting for as long as the app stayed
  /// open: only the phone's Bluetooth switched off and on, or the app coming back to the front,
  /// asked again (2026-12-08: a Recon switched off and on in the field stayed unlinked until the
  /// phone's Bluetooth was toggled).
  Future<void> _bgLook() async {
    _bgLookT = null;
    if (_bg != _Bg.waiting || !_want || bleByPick) return; // (a new background connect starts its own)
    _bgLookNext();
    if (_open || _trying || _bgLooking) return;
    _bgLooking = true;
    try {
      // (lower power than a connect's listen: the board advertises every 20-30 ms, so one of the
      // scan's windows in 3 s hears it)
      if (!await _hear(const Duration(seconds: 3), mode: ScanMode.balanced) || !_bgStill()) return;
      bleLog('$label: heard advertising while its background connect waits: ${bgGrace.inSeconds} s more for it');
      await Future<void>.delayed(bgGrace);
      if (!_bgStill()) return;
      bleLog('$label: its background connect never linked it, connecting directly');
      _bgLookT?.cancel();
      _bgLookT = null;
      _retry?.cancel();
      _retry = null;
      _tries = 0;
      _direct = true;
      final c = _conn;
      _conn = null;
      _bg = _Bg.none;
      unawaited(_letGo(c)); // (let go now: nothing more comes from it)
      await _connect();
    } catch (e) {
      bleLog('$label: look failed ($e)');
    } finally {
      _bgLooking = false;
    }
  }

  bool _bgStill() => _want && !_open && !_trying && _bg == _Bg.waiting;

  void _bgLookNext() {
    _bgLookT?.cancel();
    final fast = timeNow().difference(_bgAt) < _bgLookFast;
    _bgLookT = Timer(fast ? bgLookEvery : bgLookEvery * 4, () => unawaited(_bgLook()));
  }

  /// One connect, all of it within [_connectLimit]: a step that never answers (an MTU
  /// request, the first write to a characteristic waiting on pairing) must not leave the
  /// caller waiting for ever. Never sets [_want]: a stop while a retry runs stays stopped.
  static const _connectLimit = Duration(seconds: 25), _stepLimit = Duration(seconds: 2); // an MTU or priority ask unanswered in 2 s goes on without it (8 s each held connects 16 s)

  /// The first write to the console is where pairing happens: the person reads the PIN
  /// (a Recon shows a new one on its screen for 60 s) and types it into Android's box (an
  /// iPhone's: iOS's own).
  static const _pairLimit = Duration(seconds: 75);

  /// Unpaired connects get the full pairing timeout so typing PIN 123456 never drops mid-entry.
  static Duration connectLimitFor({required bool paired}) => paired ? _connectLimit : _pairLimit;

  int _attempt = 0;

  /// Said while a connect waits on pairing ('' when not): where the PIN is. Shown by the app.
  static void Function(String hint)? onPairing;
  String get pinHint => label.toLowerCase().contains('recon')
      ? "Pairing: type the 6-digit PIN shown on the Recon's screen, or your own if you set one"
      : "Pairing: type the board's 6-digit PIN: 123456, or your own if you set one";

  int _fails = 0; // connects in a row that did not come up
  int _failSteps = 0; // tries that failed before this connect came up (reported, then reset)
  String _lastFail = '-'; // the step the last failed try got to
  Map<String, int> _tm = {}; // this connect's steps, ms from its start (sent to the board's log)
  DateTime _t0 = timeNow();
  void _mark(String k) => _tm[k] = timeNow().difference(_t0).inMilliseconds;

  /// Scan until this board is heard (true) or [limit] passes (false: connect anyway, Android
  /// may still reach it); the scan stops the moment it is heard.
  Future<bool> _hear(Duration limit, {ScanMode mode = ScanMode.lowLatency}) async {
    if (!bleHere) return false;
    final got = Completer<bool>();
    StreamSubscription<DiscoveredDevice>? scan;
    try {
      scan = _ble.scanForDevices(withServices: _recon ? [nusService] : const [], scanMode: mode).listen((d) {
        if (d.id != id) return;
        seen();
        if (!got.isCompleted) got.complete(true);
      }, onError: (_) {
        if (!got.isCompleted) got.complete(false);
      });
      return await got.future.timeout(limit, onTimeout: () => false);
    } catch (_) {
      return false;
    } finally {
      await _letGo(scan);
    }
  }

  Future<bool> _connect() async {
    if (_trying) return false; // one at a time: the one under way connects
    _trying = true;
    try {
      return await _connectOnce();
    } catch (e) {
      // a try that failed in a way none of its steps expected still ends in the next one: before,
      // nothing came after it, and a wanted link stayed down until the app next came to the front
      bleLog('$label: try failed ($e)');
      _bg = _Bg.none;
      if (_want && !_open) _drop();
      return false;
    } finally {
      _trying = false;
    }
  }

  Future<bool> _connectOnce() async {
    if (!_want || !bleHere) return false;
    // No Bluetooth permission (yet: Android's box may be up): asked again after the backoff. A no
    // used to end the tries there, the link wanted and down until the app next came to the
    // front, and an ask that never answered held this try, and so every one after it, for ever.
    if (!await (debugPermission?.call() ?? blePermission()).timeout(permLimit, onTimeout: () => false)) {
      bleLog('$label: no Bluetooth permission yet, asking again after the backoff');
      if (_want) _drop();
      return false;
    }
    if (!_want) return false;
    await _letGo(_conn);
    _conn = null;
    _bg = _Bg.none;
    // two failures in a row: Android's cached copy of the Recon's services may be stale (a
    // reflash under the same address, a mode change): read them fresh
    if (Platform.isAndroid && _fails >= 2 && _fails % 2 == 0) {
      try {
        await _ble.clearGattCache(id).timeout(const Duration(seconds: 3));
      } catch (_) {}
    }
    final attempt = ++_attempt;
    final done = Completer<bool>();
    // Hear it first, then connect (a Recon advertises every 20-30 ms, so this takes well under a
    // second): a blind connect to the saved address hangs while the board reboots or Android's
    // state is stale. Our own scan, stopped the instant the board is heard: the library's
    // connectToAdvertisingDevice scans its whole prescan (10 s) before connecting at all.
    // every try listens for it first: on the phone a connect straight to the saved address
    // failed every time and its retry, which had heard the board (in ~45 ms), came up at once
    // (seen on the Recon's log: t0 failed, t1 h1 c59). The listen stops the instant it is heard;
    // 3 s at most, then a connect anyway.
    // A board this phone is paired with (Android): no listen, a background connect ([_bg]). The
    // listen and the connect above run only while the app is awake and give up after seconds; a
    // background connect is the phone's Bluetooth's own and waits until the board is in range.
    // (3 s at most: an ask left unanswered would hold this try, and every try after it, for ever)
    // A paired board heard advertising while its background connect never linked it ([_bgLook]):
    // this one try connects directly.
    final direct = _direct;
    _direct = false;
    final paired = defaultTargetPlatform == TargetPlatform.android &&
        await (debugPaired ?? bleBonded)(id).timeout(const Duration(seconds: 3), onTimeout: () => false);
    if (!_want) return false;
    final bg = paired && !direct;
    _lastBg = paired; // (its next try is a background connect: after a drop, asked for at once)
    final t0 = timeNow();
    final heard = bg ? false : await _hear(const Duration(seconds: 3));
    if (!_want) return false;
    _tm = {
      'try': _tries,
      'pre': t0.difference(_made).inMilliseconds,
      'scan': timeNow().difference(t0).inMilliseconds,
      'heard': heard ? 1 : 0,
      if (bg) 'auto': 1,
      if (direct) 'direct': 1,
    };
    _t0 = t0;
    bleLog(bg
        ? '$label: try $_tries, paired: a background connect (the phone links it when it is in range)'
        : '$label: try $_tries, ${direct ? 'directly (its background connect never linked it), ' : ''}'
            '${heard ? 'heard in ${_tm['scan']} ms' : 'not heard in 3 s'}, connecting');
    if (bg) {
      _bg = _Bg.waiting;
      _bgAt = timeNow();
      _bgLookNext(); // (the app looks for the board itself meanwhile)
    }
    _conn = _ble
        .connectToDevice(
          id: id,
          servicesWithCharacteristicsToDiscover: {
            nusService: [nusRx, nusTx],
          },
          // none: Android's background connect (autoConnect), which waits as long as it takes
          connectionTimeout: bg ? Duration.zero : Duration(seconds: _tries == 0 ? 6 : 8),
        )
        .listen(
          (u) async {
            if (u.connectionState == DeviceConnectionState.connected) {
              if (_bg == _Bg.waiting) _bg = _Bg.linking;
              _upAt = timeNow();
              _mark('conn');
              _heard = false;
              if (done.isCompleted) return; // timed out meanwhile
              if (!_want) {
                _bg = _Bg.none;
                return done.complete(false); // stopped meanwhile
              }
              try {
                if (Platform.isAndroid) {
                  // Pairing first, nothing else on the link meanwhile: the Recon asks for it the
                  // moment it is connected, and Android stalls (or fails with 133) any GATT step
                  // sent while its PIN box is up. A bonded phone is encrypted in a few hundred ms.
                  if (!await bleBonded(id)) {
                    final hint = Timer(const Duration(milliseconds: 800), () {
                      if (attempt == _attempt && !done.isCompleted) onPairing?.call(pinHint);
                    });
                    try {
                      final until = timeNow().add(_pairLimit);
                      while (!await bleBonded(id)) {
                        if (attempt != _attempt || done.isCompleted || !_want || timeNow().isAfter(until)) throw TimeoutException('pairing');
                        await Future<void>.delayed(const Duration(milliseconds: 250));
                      }
                    } finally {
                      hint.cancel();
                      if (attempt == _attempt) onPairing?.call('');
                    }
                  }
                  // no answer: the default MTU still works (in smaller chunks)
                  _mark('bond');
                  _mtu = await _ble.requestMtu(deviceId: id, mtu: 247).timeout(_stepLimit, onTimeout: () => 23);
                  _mark('mtu');
                  // the shortest connection interval: the FPV picture needs every byte BLE can carry
                  // no connection-priority ask: Android takes ~2 s over it and holds every GATT step
                  // behind it (awaited, or not: the first write then waited 2 s instead); the Recon
                  // asks for the same short interval itself (rb_ble.cpp linkFast)
                } else if (defaultTargetPlatform == TargetPlatform.linux || defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS) {
                  // a computer and an iPhone: the MTU is agreed by the system itself (BlueZ on
                  // Linux, which paired as it linked; CoreBluetooth on the Mac and the iPhone), so
                  // it is read, not asked for: a line goes in as few writes as the link allows, not
                  // in the least MTU's 20-byte pieces ([mtuOf] reads CoreBluetooth's answer)
                  try {
                    _mtu = mtuOf(await _ble.requestMtu(deviceId: id, mtu: 247).timeout(_stepLimit, onTimeout: () => 0));
                  } catch (_) {} // no answer: the least MTU's 20-byte writes, as before, never a dropped link
                  _mark('mtu');
                }
                if (done.isCompleted) return;
                if (!_want) {
                  _bg = _Bg.none;
                  return done.complete(false);
                }
                await _letGo(_rx);
                final heard = Completer<void>();
                _rx = _ble.subscribeToCharacteristic(_c(nusTx)).listen((d) {
                  if (!heard.isCompleted) heard.complete();
                  _bytes(d);
                }, onError: (_) => _drop());
                // a newline with a response: it waits for the link to be secure (and is where
                // pairing happens on a phone that reached here unpaired), unlike a write
                // without response, which a not-yet-secure Recon drops without a word
                _mark('sub');
                // an iPhone has no word on its pairing for an app: a write still waiting after
                // 800 ms waits on iOS's PIN box, so where the PIN is shows meanwhile (a paired
                // iPhone's write is back long before)
                final iosHint = defaultTargetPlatform == TargetPlatform.iOS ? Timer(const Duration(milliseconds: 800), () => onPairing?.call(pinHint)) : null;
                // ask for its status: an answer comes at once on this subscribed link (the status a
                // Recon sends when the link turns secure comes before the phone has subscribed,
                // so it reaches no one, and waiting for its next line dropped good links)
                try {
                  await _ble.writeCharacteristicWithResponse(_c(nusRx), value: utf8.encode('status\n')).timeout(_pairLimit);
                } finally {
                  if (iosHint != null) {
                    final shown = !iosHint.isActive;
                    iosHint.cancel();
                    if (shown) onPairing?.call('');
                  }
                }
                _mark('write');
                // up only once the Recon has said something (it sends its status the moment the
                // link is secure): a link that is half up fails here in seconds, not minutes
                await heard.future.timeout(const Duration(seconds: 6));
                _mark('first');
                if (done.isCompleted) return;
                _bg = _Bg.none;
                _open = true;
                bleLog('$label: up (${_tm.entries.map((e) => '${e.key} ${e.value}').join(', ')})');
                _fails = 0;
                lastUp = timeNow();
                _lastByte = timeNow();
                _watchdog();
                _state.add(true);
                unawaited(keepRunning(true, name: label));
                if (!done.isCompleted) done.complete(true);
                // the MTU ask again once the link is settled (it can go unanswered while pairing
                // or discovery are still busy, and 23 bytes a packet starves FPV); the Mac's
                // answer too, should its exchange have come after the first read
                if ((Platform.isAndroid || defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS) && _mtu < 100) {
                  unawaited(Future<void>.delayed(const Duration(milliseconds: 600)).then((_) async {
                    try {
                      final m = mtuOf(await _ble.requestMtu(deviceId: id, mtu: 247).timeout(const Duration(seconds: 4)));
                      if (m > _mtu) _mtu = m;
                    } catch (_) {}
                  }));
                }
                // where the time went, on the Recon's log too (PHONESTAT lines are printed there)
                // short: the board's console takes lines of limited length (the long form never arrived);
                // n = tries that failed first, x = the step the last of them got to
                unawaited(send('phonestat ble ${_tm.entries.map((e) => '${e.key[0]}${e.value}').join(' ')} n$_failSteps x$_lastFail').catchError((_) {}));
                _failSteps = 0;
                _lastFail = '-';
              } catch (e) {
                _fails++;
                _failSteps++;
                // the step it failed after (the last mark), for the next report
                _lastFail = _tm.keys.isEmpty ? '?' : _tm.keys.last[0];
                bleLog('$label: connected, then failed after ${_tm.keys.isEmpty ? '?' : _tm.keys.last}: $e');
                _bg = _Bg.none;
                _drop();
                if (!done.isCompleted) done.complete(false);
              }
            } else if (u.connectionState == DeviceConnectionState.disconnected) {
              _bg = _Bg.none;
              if (!done.isCompleted) {
                // never came up: the connect itself failed (timeout, GATT 133 ...)
                _failSteps++;
                _lastFail = 'c${u.failure?.code.index ?? 0}';
                bleLog('$label: connect failed (${u.failure?.message ?? 'no reason'})');
              } else if (_open) {
                bleLog('$label: link lost (${u.failure?.message ?? 'disconnected'})');
              }
              _drop();
              if (!done.isCompleted) done.complete(false);
            }
          },
          onError: (Object e) {
            bleLog('$label: connection error $e');
            _bg = _Bg.none;
            _drop();
            if (!done.isCompleted) done.complete(false);
          },
        );
    // a background connect: the caller ([start], a retry) is answered within the usual limit, and
    // the connect goes on until the board is in range (or the link is let go)
    if (bg) return Future.any([done.future, Future<bool>.delayed(bgAnswer, () => false)]);
    final limit = connectLimitFor(paired: paired);
    return done.future.timeout(
      limit,
      onTimeout: () {
        if (attempt != _attempt) return false;
        bleLog('$label: no link in ${limit.inSeconds} s, giving this try up');
        _failSteps++;
        _lastFail = 'T';
        _conn?.cancel();
        _conn = null;
        _drop(); // (retries while wanted)
        if (!done.isCompleted) done.complete(false);
        return false;
      },
    );
  }

  // a Recon's receiver over Bluetooth: tagged, so FPV takes it only while attached to this link
  late final _demux = ConsoleDemux((l) {
    linesIn++;
    _lines.add(l);
  }, (p) => Fpv.I.feedBytes(p, from: 'ble'));

  /// Lines the board sent over this link (the health report, main.dart).
  int linesIn = 0;
  Duration get silentFor => timeNow().difference(_lastByte);

  void _bytes(List<int> data) {
    _lastByte = timeNow();
    _rxWatch..reset()..start();
    if (!_heard) {
      _heard = true;
      _tries = 0;
      _quickDrops = 0;
    }
    _demux.feed(data);
  }

  /// Said when the phone's pairing was cleared, or can't be: the app shows it.
  static void Function(String note)? onPairingReset;

  Future<void> _staleCheck() async {
    final up = _upAt;
    _upAt = null;
    if (up == null || _heard || timeNow().difference(up) > const Duration(seconds: 20)) return;
    _quickDrops++;
    // A board rebooting drops a link or two the same way, so the phone's pairing is never
    // cleared from here (that forced a fresh PIN after every Recon restart): after several
    // drops in a row it only says what to do.
    if (_quickDrops < 4) return;
    _quickDrops = 0;
    onPairingReset?.call(Platform.isAndroid
        ? "Can't reach $label: if its screen shows PAIRING FAILED, forget it in the phone's Bluetooth settings and connect again"
        : "Can't reach $label: if its screen shows PAIRING FAILED, in iPhone Settings > Bluetooth tap (i) next to it, Forget This Device, then connect again");
  }

  void _drop() {
    final was = _open;
    _open = false;
    _sendsOff();
    _rx?.cancel();
    _rx = null;
    if (was) _state.add(false);
    // the Mac ([bleByPick]) never takes a link back: one that was up and is lost (out of
    // range, the Recon restarted, the watchdog found it dead) is let go for good, and the
    // person's ask gets [_pickTries] tries (a pick that met a passing failure), then is let go
    if (_want && bleByPick && (was || _tries >= _pickTries - 1)) return _giveUp(was ? 'link lost' : 'no link in $_pickTries tries');
    // reconnect while wanted: the board went out of range or rebooted
    if (_want) {
      _retry?.cancel();
      // a paired board's link that was up (out of range, restarted, let go by the board): its
      // background connect is asked for again at once, while the phone is still awake from the
      // drop (with the screen off a timer may not run again until something wakes the phone)
      final wait = was && _lastBg ? 0 : _backoffMs[_tries < _backoffMs.length ? _tries : _backoffMs.length - 1];
      _tries++;
      if (was) bleLog('$label: down, again in $wait ms');
      _retry = Timer(Duration(milliseconds: wait), () async {
        // A try under way, or a link Android is setting up, ends in a link or in a drop (and its
        // own retry) by itself: this one must leave its connect alone. Letting it go cancelled a
        // connect mid-way, which the Bluetooth plugin's queue then kept for good
        // (native/reactive_ble_mobile), and left that try waiting out its limit for nothing.
        if (!_want || _open || _trying || _bg == _Bg.linking) return;
        try {
          await _staleCheck();
          if (!_want || _open || _trying || _bg == _Bg.linking) return;
          await _letGo(_conn);
          await _connect(); // (not start: a stop meanwhile must not be undone)
        } catch (e) {
          // never a link left wanted and down with nothing to bring it back
          bleLog('$label: retry failed ($e)');
          if (_want && !_open && !_trying) _drop();
        }
      });
    } else {
      _upAt = null;
    }
  }

  /// The Mac's tries of the person's ask: enough for a passing failure. A Recon the phone
  /// holds is not advertising, so more would only wait for the phone's link to drop.
  static const _pickTries = 3;

  /// The Mac: the link let go and left down, so the Recon's one slot is free at once (a link
  /// half up too), and the app is told ([onLost]).
  void _giveUp(String why) {
    bleLog('$label: $why, not again until the board is picked (the Mac takes no link by itself)');
    _want = false;
    _bg = _Bg.none;
    _upAt = null;
    _retry?.cancel();
    _retry = null;
    _watch?.cancel();
    _watch = null;
    _bgLookT?.cancel();
    _bgLookT = null;
    final c = _conn;
    _conn = null;
    unawaited(_letGo(c));
    unawaited(keepRunning(false));
    onLost?.call();
  }

  /// Tests: wanted, then lost as the plugin reports it (up and dropped, or a try that
  /// failed), without the plugin.
  @visibleForTesting
  void debugDrop({required bool wasUp}) {
    _want = true;
    _open = wasUp;
    _drop();
  }

  /// Tests: a try waits out its backoff.
  @visibleForTesting
  bool get debugRetrying => _retry?.isActive ?? false;

  @override
  Future<void> stop() async {
    bleLog('$label: stop');
    _want = false;
    _bg = _Bg.none;
    _direct = false;
    _sendsOff();
    unawaited(keepRunning(false));
    _retry?.cancel();
    _retry = null;
    _watch?.cancel();
    _watch = null;
    _bgLookT?.cancel();
    _bgLookT = null;
    await _letGo(_rx);
    _rx = null;
    await _letGo(_conn);
    _conn = null;
    _open = false;
  }

  /// The line being written, and every one asked for before it: each line waits for its turn.
  /// Started afresh when the link closes or is let go ([_sendsOff]).
  Future<void> _sending = Future<void>.value();

  /// Which link the lines are for: bumped when it closes, so a line asked for on a link that has
  /// gone is dropped when its turn comes, never written on a later link.
  int _sendGen = 0;

  /// How long one write may take before its line counts as failed: a write that never answers
  /// (the plugin stalled, a link gone without a word) costs that line, not every line after it.
  static const _writeLimit = Duration(seconds: 3);

  /// One line to the board, whole: all its pieces go before the next line's first. Two lines
  /// sent at once used to interleave their pieces wherever a line took more than one write (on
  /// the Mac, at the least MTU, every line over 20 bytes): the board read the two mixed
  /// ("phonestat ble t0 p1 blepin show and then..."). A line that fails, or whose write does not
  /// answer within [_writeLimit], does not hold up the next.
  @override
  Future<void> send(String line) {
    final gen = _sendGen;
    final f = _sending.then((_) => _write(line, gen));
    _sending = f.then((_) {}, onError: (_) {});
    return f;
  }

  /// The link closed or was let go: the next link's lines wait on nothing of this one's, and this
  /// one's still waiting are dropped when their turn comes.
  void _sendsOff() {
    _sendGen++;
    _sending = Future<void>.value();
  }

  Future<void> _write(String line, int gen) async {
    assertSingleLineCmd(line);
    if (!_open || gen != _sendGen) return;
    final b = utf8.encode('${line.trim()}\n');
    final chunk = (_mtu - 3).clamp(20, 244);
    for (var i = 0; i < b.length; i += chunk) {
      if (gen != _sendGen) return; // the link closed mid-line
      final part = b.sublist(i, i + chunk > b.length ? b.length : i + chunk);
      try {
        await _ble.writeCharacteristicWithoutResponse(_c(nusRx), value: part).timeout(_writeLimit);
      } on TimeoutException {
        rethrow; // no answer: the line has failed (a write with response after it could send the piece twice)
      } catch (_) {
        await _ble.writeCharacteristicWithResponse(_c(nusRx), value: part).timeout(_writeLimit);
      }
    }
  }
}
