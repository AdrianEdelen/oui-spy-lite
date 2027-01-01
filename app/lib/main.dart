import 'dart:async';
import 'dart:convert';
import 'dart:io' show ProcessSignal, exit;
import 'dart:math' as math;
import 'dart:ui' show AppExitResponse;

import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:flutter/scheduler.dart' show SchedulerBinding, SchedulerPhase;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart' show databaseFactoryFfi, sqfliteFfiInit;

import 'auto/auto_desk.dart';
import 'auto/auto_keyboard.dart';
import 'data/remote_play.dart';
import 'data/recon_sync.dart';
import 'data/alerts.dart';
import 'data/app_front.dart';
import 'data/geofence.dart';
import 'data/atak.dart';
import 'data/home_assistant.dart';
import 'data/rotor_mic.dart';
import 'data/talk.dart';
import 'data/talk_chat.dart';
import 'data/backend.dart';
import 'data/ble_io.dart';
import 'data/ble_link.dart';
import 'data/bluez.dart';
import 'data/capture.dart';
import 'data/net_finder.dart';
import 'data/probes.dart';
import 'data/blue_modes.dart';
import 'data/car_mode.dart';
import 'data/car_screen.dart';
import 'data/dashboard.dart';
import 'data/desk.dart';
import 'data/desk_keep.dart';
import 'data/desk_linux.dart';
import 'data/linux_location.dart';
import 'data/firmware.dart';
import 'data/follow.dart';
import 'data/fpv.dart';
import 'data/hunt_deletes.dart';
import 'data/local_mesh.dart';
import 'data/macdb.dart';
import 'data/lookup.dart';
import 'data/mcp.dart';
import 'data/mcp_app_tools.dart';
import 'data/mcp_chat.dart';
import 'data/mcp_grants.dart';
import 'data/mcp_intel.dart';
import 'data/mcp_llm.dart';
import 'data/mcp_relay.dart';
import 'data/mcp_reports.dart';
import 'data/mcp_settings.dart';
import 'data/sounds.dart';
import 'data/temp_unit.dart';
import 'data/mesh_link.dart';
import 'data/model.dart';
import 'data/settings.dart';
import 'data/store.dart';
import 'data/rid_lookup.dart';
import 'data/saved_maps.dart' show showArea;
import 'data/sdr.dart';
import 'data/tri.dart';
import 'data/updater.dart';
import 'data/mac_serial.dart';
import 'data/mac_serial_port.dart';
import 'data/usb_link.dart';
import 'data/drone_log.dart';
import 'data/dronescout.dart';
import 'data/recon_gps.dart';
import 'data/sync.dart';
import 'data/wardrive.dart';
import 'data/watch.dart';
import 'car_pace.dart';
import 'theme.dart';
import 'views/search_view.dart';
import 'views/alerts_view.dart';
import 'views/car_view.dart';
import 'views/common.dart' show agoText;
import 'views/map_view.dart';
import 'views/pin_box.dart';
import 'views/sdr_view.dart';
import 'views/theme_picker.dart' show askReconTheme, followReconTheme;
import 'views/shown.dart';
import 'views/follow_view.dart' show wireFollow;
import 'views/air_map.dart' show AirFeed;
import 'views/console_view.dart';
import 'views/doctor_view.dart';
import 'views/lite_settings_view.dart';
import 'views/track_view.dart';
import 'views/wd_flag.dart' show WdMapPrefs, wireWardrive;

/// Active tab index in the 3-tab OUI-SPY Lite shell: 0 Track, 1 Map, 2 Settings.
final liteTab = ValueNotifier<int>(0);

/// Everything the views share.
class App {
  App._(this.m, this.s, this.dash);

  /// An app with no connections running (tests that draw the frame).
  @visibleForTesting
  App.forTest(this.m, this.s, this.dash);

  /// What a map in an engine beside the app's takes for the app (auto/auto_map.dart).
  App.beside(this.m, this.s, this.dash);
  static App? _i;

  /// The app: set once at start (or by a test).
  static App get I => _i ?? (throw StateError('App.I is not set yet'));
  static set I(App a) => _i = a;

  /// Whether [I] is set: a screen drawn on its own (some tests) can be without it.
  static bool get ready => _i != null;
  final Model m;
  final Settings s;

  /// The home dashboard client. Map tiles come through it when it is reachable.
  final Dashboard dash;

  /// The board on the phone's USB, and the one over Bluetooth, when those connections run.
  LocalMesh? usb, ble;

  /// The board in use is on this device's USB.
  bool get onCable => usb?.link.open ?? false;

  /// Bluetooth links only to the board picked in Settings ([Settings.bleId]): the app never takes
  /// a board by itself, the closest or any other (the user's call, 2026-12-08: the board is
  /// picked, never found for them). A phone looks for its board every [bleLookEvery] while its
  /// link is down: the moment it is heard again it connects, however loud another is. The Mac
  /// app links only when asked ([bleByPick]).
  static const bleLookEvery = Duration(seconds: 15), bleLookGap = Duration(seconds: 20);
  DateTime _bleSince = DateTime.fromMillisecondsSinceEpoch(0);
  bool _lookBusy = false, _permAsked = false;
  Timer? _lookT;

  /// Follow the Bluetooth adapter: the header says so the moment it goes off, and a phone's
  /// board reconnects the moment it comes back on (the Mac's does not: [bleByPick]). A phone
  /// does from launch; the Mac app once
  /// Bluetooth to a board is switched on ([pick]), so it asks for Bluetooth when first used,
  /// not at every launch. Once is enough ([watchBleAdapter] keeps the first).
  void watchBle() => watchBleAdapter(
    onChange: m.changed,
    onReady: () {
      final l = ble?.link;
      if (l is BleLink) unawaited(l.kick());
    },
  );

  void startBleLook() {
    if (!bleHere || bleByPick) return; // a build with no Bluetooth (Windows); the Mac and Linux
    _lookT ??= Timer.periodic(bleLookEvery, (_) => lookBle());
    unawaited(lookBle());
  }

  /// The board picked, looked for while its link is down; never another.
  Future<void> lookBle() async {
    if (!bleHere || bleByPick || _lookBusy || !s.useBle || s.bleId.isEmpty) return;
    final cur = ble;
    final link = cur?.link is BleLink ? cur!.link as BleLink : null;
    if (cur != null && (cur.link.open || timeNow().difference(_bleSince) < bleLookGap)) return;
    // its own reconnect is mid-try (a listen, then the connect): a scan here would stop that
    // listen (one scan at a time) and eat Android's few scan starts
    if (link != null && link.trying) return;
    // Android's Nearby devices permission, missing: asked once a run, not at each look;
    // without it a scan finds nothing and says nothing
    if (!await blePermission(ask: false)) {
      if (_permAsked) return;
      _permAsked = true;
      if (!await blePermission()) return;
    }
    if (await bleStatus() != BleStatus.ready) return;
    _lookBusy = true;
    try {
      final found = await scanBoards(wait: const Duration(seconds: 4), settle: const Duration(milliseconds: 600));
      if (!s.useBle || s.bleId.isEmpty) return;
      // its board is in range: connect to it now (out of any backoff), whatever is louder
      final mine = found.where((b) => b.id == s.bleId).firstOrNull;
      if (mine == null) return;
      if (link != null && link.id == mine.id) {
        link.seen();
        unawaited(link.kick());
      } else {
        await pick();
      }
    } finally {
      _lookBusy = false;
    }
  }

  /// Any mix runs at once (Settings > Connections); they all feed the one model. The views
  /// act through the primary: the dashboard while it is up (names, marks and groups then
  /// land where the web dashboard and the Tab5 see them), else the board on USB, else the
  /// one over Bluetooth.
  Backend get link {
    if (s.useDash && dash.c.up) return dash;
    final u = usb?.isVrx == true ? null : usb; // a bare FPV receiver has no mesh to act on
    for (final l in [u, ble]) {
      if (l != null && l.c.up) return l;
    }
    return u ?? ble ?? usb ?? dash;
  }

  /// The board on the phone itself (USB first), for what only it can do: its mode, its FPV.
  LocalMesh? get local => usb ?? ble;

  /// Where board settings go: the board on the phone (preferring an actually open link), past a
  /// bare FPV receiver on USB to the node over Bluetooth when there is one.
  LocalMesh? get board {
    final u = usb?.isVrx == true ? null : usb;
    final b = ble;
    if (u != null && u.link.open) return u;
    if (b != null && b.link.open) return b;
    return u ?? b ?? usb;
  }

  /// The MCP client of the board on the phone (a Recon's MCP server, over its console).
  McpClient? get mcp => board?.mcp;

  bool _syncing = false, _again = false;
  StreamSubscription<bool>? _usbUp, _bleUp;

  /// The USB serial number of the board on USB (the MCP relay names it to the bridge).
  String usbSerial = '';
  Backend? _wiredLink, _wiredBoard, _wiredFpv;

  /// Board on USB switched off: its port is closed now, not after a pick in flight (on the
  /// Mac, flashing and the MCP bridge can open it again at once).
  Future<void> releaseUsb() async {
    await MacUsb.I?.enable(false);
    await _stopUsb();
    await pick();
  }

  // (a computer's board on USB, from Settings > Connections: the search ([MacUsb]) says when
  // its board comes or goes, and that event links it ([pick]); what is let go of is closed here,
  // at once)

  /// The board on USB let go of now: its port is free for a flash or the MCP bridge, and no port
  /// is opened until it is taken back. Board on USB stays on.
  Future<void> letGoUsb() async {
    await MacUsb.I?.letGo();
    await _stopUsb();
  }

  /// The board let go of, taken back: linked again as soon as the search has it.
  Future<void> takeBackUsb() async {
    await MacUsb.I?.takeBack();
  }

  /// The board on USB to use from now on (its key, '' automatic): the one in use let go of at
  /// once when it is another, the one picked linked as soon as the search has it.
  Future<void> pickUsb(String key) async {
    final f = MacUsb.I;
    if (f == null) return;
    final was = usb;
    await f.choose(key);
    final l = was?.link;
    if (key.isNotEmpty && l is UsbLink && l.key != key) await _stopUsb(only: was);
  }

  /// [b] is still the board to use: on a computer the search may have let go of it, or moved to
  /// another board, while a pick waited.
  static bool _current(UsbBoard b) => b is! MacBoard || identical(MacUsb.I?.board, b);

  /// The connection to the board on USB closed now (only while it is still [only], when given),
  /// and what followed it let go.
  Future<void> _stopUsb({LocalMesh? only}) async {
    final u = usb;
    if (u == null || (only != null && !identical(u, only))) return;
    usb = null;
    await _usbUp?.cancel();
    _usbUp = null;
    await McpRelay.I.follow(null, mcpOn: false);
    await u.stop();
    Wardrive.I.sourceGone();
    rewire();
    m.changed();
  }

  /// The dashboard started or stopped, to match its switch: one at a time.
  Future<void> _pickDash() => _dashBusy ??= () async {
    try {
      if (s.useDash && !dash.running) {
        await dash.start();
      } else if (!s.useDash && dash.running) {
        await dash.stop();
      }
    } finally {
      _dashBusy = null;
    }
  }();
  Future<void>? _dashBusy;

  /// Starts and stops each connection to match the settings and what is plugged in.
  Future<void> pick() async {
    if (_syncing) {
      _again = true;
      return;
    }
    _syncing = true;
    try {
      do {
        _again = false;
        // the dashboard; in a car after the board, and not waited for: it is at home, and looking for it
        // takes seconds
        final car = CarScreen.I.on;
        if (!car) await _pickDash();
        // a board on USB
        final boards = await UsbLink.boards(on: s.useUsb);
        // plugged out and back in faster than the events came: the old device is gone
        // even though a board is there, so start over on the new one (on a computer: another
        // board picked, or the same one found anew, back from a restart or a replug, perhaps
        // at another path: Linux numbers its ttyACM ports afresh)
        final was = usb, wl = was?.link;
        bool same(UsbBoard d) => wl is UsbLink && (d is MacBoard ? identical(d, wl.board) : d.key == wl.key);
        if (was != null && wl is UsbLink && boards.isNotEmpty && !boards.any(same)) {
          if (identical(usb, was)) usb = null;
          await _usbUp?.cancel();
          _usbUp = null;
          await McpRelay.I.follow(null, mcpOn: false);
          await was.stop();
        }
        // (a computer: the search may have let go of the board, or moved to another one, while
        // this waited; the next pick follows it)
        if (boards.isNotEmpty && usb == null && _current(boards.first)) {
          final u = LocalMesh(m, UsbLink(boards.first));
          usb = u;
          await _usbUp?.cancel();
          _usbUp = u.link.state.where((up) => up).listen((_) {
            if (!identical(usb, u)) return;
            rewire();
            Future.delayed(const Duration(milliseconds: 300), () async {
              if (!identical(usb, u) || !u.link.open) return;
              await Board.I.probe();
              if (s.quickSilence && Board.I.attached && Board.I.buzzerOn != false) {
                unawaited(Board.I.setAudio(buzzer: false, led: Board.I.ledOn ?? true));
              }
              if (identical(usb, u)) unawaited(ReconSync.I.linked(u));
            });
          });
          await u.start();
          // AI clients on this computer reach the Recon's MCP through the app while it holds the
          // port (data/mcp_relay.dart): only while MCP is on
          usbSerial = boards.first.key;
          unawaited(McpRelay.I.follow(u.link, serial: usbSerial, mcpOn: McpAccess.I.on));
        } else if (boards.isEmpty && usb != null) {
          final u = usb!;
          usb = null;
          await _usbUp?.cancel();
          _usbUp = null;
          await McpRelay.I.follow(null, mcpOn: false);
          await u.stop();
          Wardrive.I.sourceGone(); // unplugged: the wardrive it was feeding ends and is saved
        }
        // a board over Bluetooth
        final want = bleHere && s.useBle && s.bleId.isNotEmpty;
        if (want) watchBle();
        final cur = ble;
        if (want && (cur == null || (cur.link as BleLink).id != s.bleId)) {
          await cur?.stop();
          final link = BleLink(s.bleId, s.bleName.isEmpty ? 'OUI-SPY' : s.bleName);
          final b = LocalMesh(m, link);
          // the Mac: a link it loses, or an ask that failed, is not taken again by itself
          link.onLost = () => unawaited(_bleLost(b, link));
          ble = b;
          _bleSince = timeNow();
          // ask the board what it is the moment the link is up, and again after every
          // reconnect: status, version and config come straight back instead of after a
          // fixed wait (the Recon holds its own scans while a phone connects, so it answers
          // at once)
          await _bleUp?.cancel();
          _bleUp = b.link.state.where((up) => up).listen((_) {
            if (usb?.link.open != true && identical(ble, b)) {
              rewire();
              Future.delayed(const Duration(milliseconds: 150), () async {
                if (usb?.link.open == true || !identical(ble, b)) return;
                await Board.I.probe();
                if (s.quickSilence && Board.I.attached && Board.I.buzzerOn != false) {
                  unawaited(Board.I.setAudio(buzzer: false, led: Board.I.ledOn ?? true));
                }
                // MCP's switches, asked after every reconnect: they may have changed on the
                // Recon's own screen meanwhile (a Recon first heard asks in Board.onRecon); and
                // whether it has `mcp json` asked afresh (a reconnect can be new firmware); the
                // OUI SPY build of the Recon's firmware has the same MCP server
                if (Board.I.unified) {
                  Board.I.ctl.mcpJson = null;
                  await Board.I.mcpStatus();
                }
                // a board picked while its name was hidden: its own name, from the board
                if (s.bleName == hiddenBoardName && usb?.link.open != true && identical(ble, b)) unawaited(_bleOwnName(b));
                // everything else it holds, and the catches it made while nothing was linked
                if (usb?.link.open != true && identical(ble, b)) unawaited(ReconSync.I.linked(b));
              });
            }
          });
          await b.start();
        } else if (!want && cur != null) {
          await _bleUp?.cancel();
          _bleUp = null;
          await cur.stop();
          ble = null;
        }
        rewire();
        if (car) {
          final busy = _dashBusy; // (switched while it was being looked for: after that)
          unawaited((busy == null ? _pickDash() : busy.then((_) => _pickDash())).catchError((_) {}));
        }
      } while (_again);
    } finally {
      _syncing = false;
    }
    m.changed();
  }

  /// On a car's screen the Recon on its USB is looked for as well as waited for: some radios send the
  /// word of a board plugged in without the board in it, or none after they slept. [now]: one that would not open
  /// is tried at once (the app is back in front: what held it may be gone).
  Future<void> lookUsb({bool now = false}) async {
    if (!CarScreen.I.on || !s.useUsb || _syncing) return;
    final there = await usbBoardsNow();
    if (there == null) return;
    final l = usb?.link;
    if (UsbLink.astray(there, l is UsbLink ? l : null)) return pick();
    if (l is UsbLink) l.again(now: now);
  }

  /// The name of the board linked over Bluetooth ([b]) when it was picked with its name hidden
  /// ([hiddenBoardName]), asked of the board (`blename`): its name from then on.
  Future<void> _bleOwnName(LocalMesh b) async {
    final ctl = Board.I.ctl;
    ctl.bleAirName = null;
    if (!await Board.I.send(ReconCmd.blename)) return;
    for (var i = 0; i < 30 && ctl.bleAirName == null; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 100));
    }
    final n = ctl.bleAirName;
    if (n == null || n.trim().isEmpty || !identical(ble, b) || s.bleName != hiddenBoardName) return;
    s.bleName = n.trim();
    await s.save();
    m.changed();
  }

  /// The Mac's link to its board is gone and does not come back by itself ([bleByPick]):
  /// Board over Bluetooth goes off, so its switch says so and the next launch leaves the
  /// board alone too. Switching it on, or picking the board, links again.
  Future<void> _bleLost(LocalMesh b, BleLink l) async {
    if (!identical(ble, b)) return; // switched off, or another board picked, meanwhile
    s.useBle = false;
    await s.save();
    m.toast(
      l.lastUp.millisecondsSinceEpoch > 0
          ? '${l.label} dropped: switch Board over Bluetooth on in Settings to link again'
          : '${l.label} did not link (out of range, or the phone holds it)',
    );
    await pick();
  }

  /// Points the parts that follow one connection at the right one, when that changes.
  void rewire() {
    final l = link;
    final Backend? bo = board ?? (s.useDash ? dash : null);
    final fp = local ?? dash;
    if (!identical(l, _wiredLink)) {
      _wiredLink = l;
      Wardrive.I.attach(l);
    }
    // the Recon's all-radio capture follows the board on the phone
    final bc = board;
    Capture.I.attach(bc is LocalMesh ? bc.console : null);
    Probes.I.attach(bc is LocalMesh ? bc.console : null); // probe requests into the probe database
    NetFinder.I.attach(bc is LocalMesh ? bc.console : null); // FREEDRIVER: open networks that reach the internet
    // the board on the phone feeds the lists too while the dashboard is the main source
    final side = local;
    Wardrive.I.attachSide(side != null && !identical(side, l) ? side.console : null);
    if (bo == null) {
      if (_wiredBoard != null || Board.I.hasBackend) {
        _wiredBoard = null;
        Board.I.detach();
      }
    } else if (!identical(bo, _wiredBoard)) {
      final moved = _wiredBoard != null;
      _wiredBoard = bo;
      Board.I.attach(bo);
      // moved past a receiver to the node over Bluetooth: ask the new one what it is
      if (moved && bo is LocalMesh && bo.link.open) Future.delayed(const Duration(milliseconds: 500), Board.I.probe);
    }
    if (!identical(fp, _wiredFpv)) {
      _wiredFpv = fp;
      Fpv.I.attach(fp);
    }
    C5Gate.I.check(); // a receiver on USB came or went, or the board moved
  }
}

// ---- names and the FAA switch, shared with a Recon on this phone

final _aliasSent = <String, (String, int)>{};

/// Names a device here, and on the connected Recon too (its `alias` verb), so a name set on
/// either side shows on both. [name] '' clears it.
Future<void> renameDevice(String mac, String name) async {
  mac = mac.toUpperCase();
  name = name.trim();
  await App.I.link.setAlias(mac, name);
  if (Board.I.unified) {
    _aliasSent[mac] = (name, timeNow().millisecondsSinceEpoch);
    await Board.I.send(ReconCmd.alias(mac, name));
  }
}

/// A name set on the Recon's screen (its `ALIAS` line).
void _aliasFromRecon(String mac, String name) {
  final s = _aliasSent[mac];
  if (s != null && s.$1 == name && timeNow().millisecondsSinceEpoch - s.$2 < 10000) return; // ours, echoed
  if (App.I.m.aliasOf(mac) == name) return;
  App.I.link.setAlias(mac, name);
}

/// The app's data for MCP (the MCP tab's tools, its reports and intel), within the grants.
McpData mcpData() => McpData(
  App.I.m,
  access: McpAccess.I,
  rename: renameDevice,
  mute: (mac, muted) async {
    final m = App.I.m;
    if (m.muted.contains(mac.toUpperCase()) != muted) m.toggleMute(mac);
    App.I.s.muted = m.muted;
    await App.I.s.save();
  },
  me: () {
    final f = Wardrive.I.fix;
    if (f != null) return (f.lat, f.lon);
    final p = ReconGps.I.last;
    return p == null ? null : (p.latitude, p.longitude);
  },
);

/// A board with the Recon's MCP server is on this phone (Bluetooth or USB) with its link up: a
/// Recon, or an OUI SPY on the OUI SPY build of its firmware. What MCP needs.
bool reconLinked() {
  final b = App.I.board;
  return b != null && b.link.open && Board.I.local && Board.I.unified;
}

/// The FAA lookup switch, here and on the connected Recon.
Future<void> setFaaLookupEverywhere(bool on) async {
  await RidLookup.I.setFaaLookup(on);
  if (Board.I.unified) await Board.I.send(ReconCmd.faaAuto(on));
}

AppLifecycleListener? appResume; // kept: it listens for as long as the app runs
AppLifecycleListener? linuxExit; // the same

/// Linux, quitting (the window closed, SIGTERM at logout, Ctrl+C in a terminal): the links BlueZ
/// holds for the app let go first. BlueZ keeps a link up after the app that made it has gone
/// (the Mac and the phones let go with the app), and a Recon takes one link at a time.
void _linuxLetGoAtExit() {
  linuxExit = AppLifecycleListener(
    onExitRequested: () async {
      await BleIo.letGoAll();
      return AppExitResponse.exit;
    },
  );
  for (final sig in [ProcessSignal.sigterm, ProcessSignal.sigint]) {
    sig.watch().listen((_) async {
      await BleIo.letGoAll();
      await McpRelay.I.stop();
      exit(0);
    });
  }
}

/// Quick Silence toggle: persists across restarts, mutes all phone notifications/sounds,
/// and silences (or restores) the connected board's hardware buzzer.
Future<void> setQuickSilence(bool silent) async {
  final s = App.I.s;
  final m = App.I.m;
  final b = Board.I;
  if (silent) {
    if (!s.quickSilence && b.attached && b.buzzerOn != null) {
      s.preSilenceBoardBuzzer = b.buzzerOn;
    }
    s.quickSilence = true;
    m.setMuteAll(true);
    await s.save();
    if (b.attached) {
      final res = await b.setAudio(buzzer: false, led: b.ledOn ?? true);
      m.toast(
        res.ok
            ? 'Phone & board silenced (confirmed)'
            : 'Phone silenced; board did not confirm: ${res.error}',
      );
    } else {
      m.toast('Phone silenced (board offline)');
    }
  } else {
    final restoreBuz = s.preSilenceBoardBuzzer ?? true;
    s.quickSilence = false;
    s.preSilenceBoardBuzzer = null;
    m.setMuteAll(false);
    await s.save();
    if (b.attached) {
      final res = await b.setAudio(buzzer: restoreBuz, led: b.ledOn ?? true);
      m.toast(
        res.ok
            ? 'Unmuted (board buzzer ${restoreBuz ? 'on' : 'off'}, confirmed)'
            : 'Phone unmuted; board did not confirm: ${res.error}',
      );
    } else {
      m.toast('Phone unmuted');
    }
  }
}

Future<void> main() async {
  // (Android: a car's radio is asked for as many pictures as its chip can do; a phone as ever)
  defaultTargetPlatform == TargetPlatform.android ? CarBinding.start() : WidgetsFlutterBinding.ensureInitialized();
  // Linux (and Windows): the database through package:sqlite3, sqflite having no plugin there
  // (macdb.dart); the phones and the Mac keep sqflite's own
  if (defaultTargetPlatform == TargetPlatform.linux || defaultTargetPlatform == TargetPlatform.windows) {
    sqfliteFfiInit();
    MacDb.factory = databaseFactoryFfi;
  }
  await LinuxLocation.install(); // Linux: GeoClue told the app's own id (linux_location.dart)
  SystemChrome.setSystemUIOverlayStyle(const SystemUiOverlayStyle(statusBarColor: Colors.transparent, systemNavigationBarColor: C.bg));
  final s = Settings();
  await s.load();
  C.me = Color(s.meColor); // your color, as you picked it
  applyReconTheme(reconThemeIndex(s.theme)); // the theme picked in Settings, before anything is drawn
  tempFahrenheit.value = s.tempF; // temperatures in F or C, as last picked here or on the Recon
  await CarScreen.I.load(s.carMode); // car mode: its layout from the first frame (car_view.dart)
  // ... which opens on the wardrive map: how that is held is known before it is built (flutter_map takes no
  // other gestures between a map's first build and its first layout)
  await WdMapPrefs.I.load();
  await AirFeed.I.load();
  await AirFeed.sea.load();
  final m = Model()..muted.addAll(s.muted);
  m.setMuteAll(s.quickSilence);
  m.droneWindow = s.droneHours == 0 ? const DroneWindow.all() : DroneWindow.hours(s.droneHours);
  final dash = Dashboard(m, s);
  App.I = App._(m, s, dash);
  await Lookup.I.load();
  await Watch.I.load();
  await HuntDeletes.I.load(); // what was deleted from the hunt's lists (hunt_delete.dart)
  // Updater disabled in OUI-SPY Lite so upstream Recon APKs never overwrite this app.
  await RidLookup.I.load();
  App.I.m.onDrone = RidLookup.I.ensure;
  // a Recon on this phone shares the device names and the FAA lookup switch
  Board.onAlias = _aliasFromRecon;
  // the Recon's FAA switch is the same switch: asked on connect, followed when it changes;
  // its MCP switches too (Settings > MCP shows them, and the MCP tab needs MCP on)
  Board.onRecon = () async {
    await Board.I.send(ReconCmd.faa);
    await Board.I.mcpStatus();
    await Board.I.send(ReconCmd.ride); // the nodes riding with it (the Fleet's node pages)
    // its screen theme, which the app wears while it follows the Recon (Settings > Theme)
    if (App.I.s.themeFollow) await askReconTheme();
    // the unit its screen shows temperatures in, which the Grove views show too
    await askReconTempUnit();
  };
  Board.onFaaAuto = (on) {
    if (RidLookup.I.faaLookup != on) RidLookup.I.setFaaLookup(on);
  };
  // the Recon's theme, asked on connect and said whenever it changes on the Recon
  Board.onTheme = (n, name) {
    if (Board.I.family == BoardFamily.recon) followReconTheme(App.I.s, name);
  };
  // F or C, asked on connect and said whenever it changes on the Recon (its thermal screen's options)
  Board.onTempUnit = (f) {
    if (Board.I.family == BoardFamily.recon) followReconTempUnit(App.I.s, f);
  };
  // car mode, the same here and on the Recon on a car's radio: asked at every link (recon_sync.dart), said
  // when it is switched on the Recon
  Board.onCarMode = (on) async {
    final id = Board.I.nodeId;
    if (Board.I.family != BoardFamily.recon) return;
    if (App.I.onCable) await CarScreen.I.learn(); // (a tablet on its own battery is no radio)
    if (Board.I.nodeId == id) followReconCarMode(App.I.s, on, id: id, cable: App.I.onCable);
  };
  // FAA records shared both ways: what the Recon has lands here, what the phone gets goes
  // to the Recon (its card keeps it), so either one online is enough
  Board.onFaaRecord = (serial, found, make, model, status) => RidLookup.I.fromRecon(serial, found, make: make, model: model, status: status);
  RidLookup.onAnswer = (serial, e) {
    if (!Board.I.unified) return;
    final i = e.items.firstOrNull;
    Board.I.send(ReconCmd.faaPut(serial, i != null, make: '${i?['makeName'] ?? ''}', model: '${i?['modelName'] ?? ''}', status: '${i?['status'] ?? ''}'));
  };
  App.I.m.onDroneReport = DroneLog.I.add;
  ReconSync.onPastDrone = DroneLog.I.addPast; // a Recon's kept drone reports, at their own time
  // MCP: its switches and grants (the Recon's while one is linked), the provider set up in
  // Settings > MCP, the MCP tab while MCP is on and a provider is set up, the conversation over
  // the app's data and the Recon's console, the reports and the intel
  unawaited(McpSettings.I.load()); // (its keys come out of secure storage: not held up for)
  await McpAccess.I.load();
  McpAccess.I
    ..reconHere = reconLinked
    ..watch(Board.I)
    // MCP switched on or off: the relay for AI clients on this computer follows it
    ..addListener(() {
      try {
        unawaited(McpRelay.I.follow(App.I.usb?.link, serial: App.I.usbSerial, mcpOn: McpAccess.I.on));
      } on StateError {
        // the app is not up yet: the board's own start follows MCP then
      }
    });
  McpGate.I.watch(McpAccess.I, McpSettings.I);
  McpChat.I
    ..client = (() => App.I.mcp)
    ..provider = (() => providerFor(McpSettings.I))
    ..linked = reconLinked
    ..data = mcpData
    ..onMcpOff = Board.I.mcpStatus; // the Recon said MCP is off: its switches, asked afresh
  McpReports.I
    ..provider = (() => providerFor(McpSettings.I))
    ..data = mcpData
    ..notify = (title, body) {
      if (!App.I.m.muteAll) unawaited(Sounds.I.out(title: title, body: body, notify: App.I.s.notify));
    };
  unawaited(McpReports.I.load().then((_) => McpReports.I.start()));
  McpIntel.I
    ..provider = (() => providerFor(McpSettings.I))
    ..data = mcpData
    ..watch(m);
  unawaited(McpIntel.I.load());
  // the phone and the dashboard in sync, the phone the higher truth (sync.dart)
  App.I.m.onDashFleet = Sync.I.dashNodes;
  App.I.m.onDashAliases = Sync.I.dashAliases;
  await loadTriModel();
  await MeshLink.I.init(App.I.m); // the phone's own Meshtastic radio, when one is set up
  TriTrails.I.attach(m);
  m.watcher = (d) => Watch.I.match(d, m.targets[d.mac]);
  AlertOut(m, s).start();
  Geofence.I.start(m);
  await Atak.I.load(m);
  // Home Assistant (Settings > Home Assistant): off until switched on; the detection side of
  // the boards here as its entities, over MQTT (home_assistant.dart). FPV counts as on the air
  // while the receiver's last find or lock is fresh, beside its events.
  HomeAssistant.I
    ..fpvLastHeard = () {
      var t = Fpv.I.dets.firstOrNull?.ts ?? 0.0;
      for (final c in Fpv.I.contacts) {
        if (c.video && c.last > t) t = c.last;
      }
      return t;
    }
    ..attach(m);
  unawaited(HomeAssistant.I.load()); // (its login comes out of secure storage: not held up for)
  // the rotor module (Drones > Rotor mic): the rotors this phone heard, and a word when one is
  await RotorMic.I.load();
  RotorMic.I.onNew = (d) {
    m.toast('ROTOR? ${d.hz.round()} Hz: heard by the Recon');
    HomeAssistant.I.rotor(d);
  };
  // the Recon's live ROTOR MIC rows and waveform, binary, off whichever link it is on
  ConsoleDemux.onMic = (p) => Board.I.ctl.micLive.packet(p);
  // TALK (Fleet > Talk): the walkie's kept overs and switches, and its voice off whichever link
  // the board is on
  await Talk.I.load();
  ConsoleDemux.onVoice = Talk.I.packet;
  ConsoleDemux.onScreen = RemotePlay.I.packet; // GAMES: the Recon's screen, off whichever link it is on
  await TalkChat.I.load(); // Talk > Chat: its messages kept, the board's CHAT lines
  ReconGps.I.start(); // the phone's GPS to a Recon that is set to use it
  // the C5's screens (FPV, the SDR, the Grove sensors) only while the board here can have them:
  // an OUI SPY has no C5 (a bare FPV receiver on USB keeps FPV whatever else is linked)
  C5Gate.I.watch(Board.I, receiver: () => App.I.usb?.isVrx == true);
  // the Mac and Linux: a board's S3 on the computer's USB, found among the serial ports
  // (mac_serial.dart; the ports listed from IOKit on the Mac, from sysfs on Linux)
  if (defaultTargetPlatform == TargetPlatform.macOS) MacUsb.I = MacUsb(MacSerialBackend())..onStatus = m.changed;
  if (defaultTargetPlatform == TargetPlatform.linux) MacUsb.I = MacUsb(LinuxSerialBackend())..onStatus = m.changed;
  // Linux: Bluetooth through BlueZ (bluez.dart), whose links outlive the app. Its links let go at
  // the exit; and the board's link an earlier run left up (killed before it could let go: the
  // phone kept off the Recon since) let go now. Nothing is taken: off at launch, as on the Mac.
  if (defaultTargetPlatform == TargetPlatform.linux) {
    _linuxLetGoAtExit();
    final io = BleIo.I;
    if (io is BluezIo) unawaited(io.releaseHeld(s.bleId));
  }
  // a board plugged in or pulled out starts or stops its connection
  UsbLink.events?.listen((_) => Future.delayed(const Duration(milliseconds: 600), App.I.pick));
  // the primary connection changes as connections come and go: follow it
  m.addListener(App.I.rewire);
  // a desktop: not napped while a board is linked (a phone's LinkService keeps the app running)
  if (desktopApp) m.addListener(() => DeskKeep.I.linked((App.I.usb?.link.open ?? false) || (App.I.ble?.link.open ?? false)));
  UsbLink.onLinkPacket = (p) => Fpv.I.feedBytes(p, from: 'usb'); // the C5 VRX's video over USB
  Fpv.onFound = (d) => App.I.m.fpvFound(d.name, d.mhz, (d.level * 100).round(), lat: d.lat, lon: d.lon);
  // the SDR's FPV flags (once a channel a minute): the alert, with WATCH on it
  SdrState.onFpvAlert = (f) => App.I.m.sdrFpvFound(f.label, f.mhz.round(), f.db, () => sdrWatch(Board.I, f));
  // the C5 runs the SDR or FPV, one at a time: which went off, a short toast (once, when a switch
  // here and the Recon's C5USE line both say it)
  SdrSession.onToast = (t) {
    if (!App.I.m.toastedLately(t, withinS: 3)) App.I.m.toast(t);
  };
  Fpv.I.load(); // the finds (and their map pins) from before
  // a DroneScout bridge listened for as it was left (off unless switched on: no Bluetooth asked
  // for at launch otherwise)
  if (bleHere) unawaited(DroneScout.I.open());
  // the stored devices and detections now, not when a board or the dashboard first needs
  // them: the Feed's counts include them, and an older version's file moves in at once
  unawaited(MeshStore.I.load());
  Fpv.placeAt = (t) {
    final f = Wardrive.I.whereAt(t);
    if (f != null) return (f.lat, f.lon);
    final h = App.I.m.nodes.values.where((n) => n.isHome && n.hasPos).firstOrNull;
    return h == null ? null : (h.lat!, h.lon!);
  };
  // The feed's health, every 10 s, to a board on Bluetooth: it prints it on its USB
  // console only (phonestat), so a freeze shows where it stopped, the link, the
  // wardrive intake or the clock that decides what counts as live; and a firmware run's
  // step (fw=sending:712B3C:47, fw=failed:712B3C:<why>, fw=idle).
  // the app's last crash, if it had one: its line goes to the board's USB console with the
  // first health report, so it can be read there (phonestat crash ...)
  final crash = await lastCrash();
  String? crashNote = crash == null ? null : crashSummary(crash);
  if (crashNote != null) debugPrint('last crash: $crashNote');
  CarScreen.I.keepClock();
  Timer.periodic(const Duration(minutes: 1), (_) => CarScreen.I.keepClock());
  Timer.periodic(const Duration(seconds: 10), (_) {
    final l = App.I.ble?.link;
    if (l is! BleLink || !l.open) return;
    if (crashNote != null) {
      final n = crashNote!;
      crashNote = null;
      unawaited(l.send('phonestat crash $n').catchError((_) {}));
    }
    final w = Wardrive.I, mm = App.I.m;
    final live = w.devices.values.where((d) => mm.now - d.last < 600).length;
    final db = MacDb.I;
    final primary = switch (App.I.link) { Dashboard _ => 'dash', LocalMesh x when identical(x, App.I.ble) => 'ble', _ => 'usb' };
    l.send('phonestat v=$appVersion primary=$primary rx=${l.linesIn} quiet=${l.silentFor.inSeconds}s '
        'wd_in=${w.ingested} wd_age=${(mm.now - w.lastLine).round()}s devs=${w.total} mem=${w.devices.length} live=$live '
        '${db == null ? 'db=off ' : 'macs=${db.macTotal} dbfail=${db.failed} '}'
        '${w.replay.summary} clk=${mm.clockOffset.toStringAsFixed(1)} ${FwRun.I.stat}');
  });
  BleLink.onPairingReset = (note) {
    App.I.m.toast(note);
    App.I.m.changed();
  };
  BleLink.onPairing = (h) {
    App.I.m.pairingHint = h;
    if (h.isNotEmpty) App.I.m.toast(h);
    App.I.m.changed();
  };
  UsbLink.onRoleChange = () {
    App.I.rewire();
    App.I.m.changed();
  };
  // the Recon on the link, each time it comes: its S3's and its C5's builds against the app's
  LocalMesh.onSelf = (mesh) => unawaited(ReconFw.I.check(mesh));
  Board.I.onLiteFwReady = () {
    unawaited(Board.I.syncBuzzCatsMask(Board.catMaskFromSettings(App.I.s)));
    if (App.I.s.quickSilence && Board.I.buzzerOn != false) {
      unawaited(Board.I.setAudio(buzzer: false, led: Board.I.ledOn ?? true));
    }
    unawaited(Board.I.send('blescan'));
    unawaited(Board.I.send('det'));
  };
  Wardrive.I.onSaved = (w) => m.toast('${w.label} saved');
  // a desktop swapping itself for a new version: what waits is written before it quits (and on
  // Linux its Bluetooth links let go: BlueZ would hold them past it)
  Updater.beforeRestart = () async {
    await Wardrive.I.flush();
    await MeshStore.I.flush();
    await FollowLog.I.flush();
    await BleIo.letGoAll();
  };
  WdDevice.aliasOf = m.aliasOf; // wardrive shows the user's names first
  // the database's side of the wardrive: which devices the watch rules flag (kept with each
  // device, worked out again when the rules change), and what a search matches by name
  Wardrive.ruleOf = (d) => matchWdRules(Watch.I.rules, mac: d.mac, name: d.name, maker: d.maker, mfr: d.mfr, svc: d.svc, wifi: d.isWifi);
  Wardrive.rulesKey = () => _fnv(jsonEncode([for (final r in Watch.I.rules) r.toJson()]));
  Watch.I.addListener(Wardrive.I.rulesChanged);
  Wardrive.nodeNameOf = m.nodeName;
  // a flagged device a wardriver hears alerts; a remote wardriver's finds go where it is
  wireWardrive(m);
  // following us, or staying around: each sighting of a detected device, where we were then
  wireFollow(m, s);
  Wardrive.macsNamed = (w) => [
    for (final e in m.aliases.entries)
      if ('${e.value['alias'] ?? ''}'.toLowerCase().contains(w)) e.key,
  ];
  runApp(const OnceSeen(child: OuiSpyApp()));
  unawaited(DeskLinux.integrate()); // Linux: the app in the desktop's app list, with its icon
  // the connections come up after the first frame: finding the dashboard on the network
  // (4 s of discovery, then its timeouts when away from home) and reaching a board over
  // Bluetooth held the app on its splash until they were done
  unawaited(App.I.pick());
  App.I.startBleLook(); // Bluetooth: the board picked, looked for while its link is down (never another)
  if (defaultTargetPlatform == TargetPlatform.android) Timer.periodic(const Duration(seconds: 3), (_) => unawaited(App.I.lookUsb())); // (a car's alone)
  if (defaultTargetPlatform == TargetPlatform.android) AutoDesk.I.start(); // a car's own screen, through Android Auto
  // the Bluetooth adapter, live ([App.watchBle]); the Mac app waits until Bluetooth is switched on
  if (!desktopApp || App.I.s.useBle) App.I.watchBle();
  // the app in front or not: FPV and the SDR hold the Recon's C5 only while it is (app_front.dart)
  AppFront.I.follow();
  // back to the front: a Bluetooth link that dropped while away reconnects now
  appResume = AppLifecycleListener(
    onResume: () {
      App.I.ble?.resumed();
      App.I.usb?.resumed();
      final l = App.I.ble?.link;
      if (l is BleLink) unawaited(l.resume());
      unawaited(App.I.lookBle());
      unawaited(App.I.lookUsb(now: true)); // (Android asked whether to open the app for the Recon: a yes brings it back)
    },
    // going to the background (it may be killed there): what waits is written now
    onHide: () {
      unawaited(Wardrive.I.flush());
      unawaited(MeshStore.I.flush());
      unawaited(FollowLog.I.flush());
    },
  );
  // Updater disabled in OUI-SPY Lite.
}

/// Nothing until there is a screen to draw on, and [child] from then on.
class OnceSeen extends StatefulWidget {
  const OnceSeen({super.key, required this.child});
  final Widget child;
  @override
  State<OnceSeen> createState() => _OnceSeenState();
}

class _OnceSeenState extends State<OnceSeen> {
  bool _seen = false;
  @override
  Widget build(BuildContext context) => (_seen = _seen || MediaQuery.maybeSizeOf(context)?.isEmpty != true) ? widget.child : const SizedBox.shrink();
}

class OuiSpyApp extends StatelessWidget {
  const OuiSpyApp({super.key, @visibleForTesting this.home});
  final Widget? home;
  @override
  Widget build(BuildContext context) => ValueListenableBuilder<int>(
    valueListenable: reconTheme,
    builder: (context, _, _) => MaterialApp(
      title: 'OUI-SPY Lite',
      debugShowCheckedModeBanner: false,
      theme: buildTheme(),
      themeAnimationStyle: AnimationStyle.noAnimation,
      builder: (context, child) => AutoKeys(child: CarScale(child: desktopApp ? FocusOutline(child: child!) : child!)),
      home: home ?? const Shell(),
    ),
  );
}

class _Tab {
  const _Tab(this.label, this.icon, this.on);
  final String label;
  final IconData icon, on;
}

const _tabs = [
  _Tab('Track', Ph.broadcast, PhF.broadcast),
  _Tab('Map', Ph.mapTrifold, PhF.mapTrifold),
  _Tab('Settings', Ph.sliders, PhF.sliders),
];

class Shell extends StatefulWidget {
  const Shell({super.key, @visibleForTesting this.pages, @visibleForTesting this.mcpPage});
  final List<Widget>? pages;
  final Widget? mcpPage;
  @override
  State<Shell> createState() => _ShellState();
}

class _ShellState extends State<Shell> with SingleTickerProviderStateMixin {
  int tab = 0;
  late final AnimationController pulse = AnimationController(vsync: this, duration: const Duration(milliseconds: 1400));
  StreamSubscription<String>? _toasts;
  StreamSubscription<(String, String, void Function())>? _actionToasts;
  late final List<Widget> _pages = widget.pages == null ? const [TrackView(), MapView(), LiteSettingsView()] : _standIns(widget.pages!);

  static List<Widget> _standIns(List<Widget> p) {
    if (p.length >= _tabs.length) return p.take(_tabs.length).toList();
    return [...p, for (var i = p.length; i < _tabs.length; i++) const SizedBox.shrink()];
  }

  void _onLiteTab() {
    final target = liteTab.value.clamp(0, _tabs.length - 1);
    if (target != tab && mounted) setState(() => tab = target);
  }

  @override
  void initState() {
    super.initState();
    tab = liteTab.value.clamp(0, _tabs.length - 1);
    liteTab.addListener(_onLiteTab);
    _toasts = App.I.m.toasts.listen((t) {
      if (!mounted) return;
      showToast(context, SnackBar(content: Text(t), duration: const Duration(seconds: 2)));
    });
    _actionToasts = App.I.m.actionToasts.listen((t) {
      if (!mounted) return;
      showToast(
        context,
        SnackBar(
          content: Text(t.$1),
          duration: const Duration(seconds: 8),
          action: SnackBarAction(label: t.$2, onPressed: t.$3),
        ),
      );
    });
    showDrone.addListener(_toMap);
    followDrone.addListener(_toMap);
    showArea.addListener(_toSavedMap);
    if (desktopApp) HardwareKeyboard.instance.addHandler(_key);
    MacDb.mended.addListener(_mended);
    AppFront.I.addListener(_mended);
    WidgetsBinding.instance.addPostFrameCallback((_) => _mended());
    if (defaultTargetPlatform == TargetPlatform.linux) _pins = PinBoxes(context, onRefused: _pinRefused);
  }

  void _mended() {
    final at = MacDb.mended.value;
    if (at == null || !mounted || !AppFront.I.value) return;
    MacDb.mended.value = null;
    final age = clockNow() - at;
    final text = at == 0
        ? 'Saved data was damaged and could not be read: starting fresh'
        : 'Saved data was damaged: restored${age > 0 && age < 30 * 86400 ? ' from ${agoText(at)}' : ''}';
    showToast(context, SnackBar(content: Text(text), duration: const Duration(seconds: 6)));
  }

  PinBoxes? _pins;

  void _pinRefused(BlePinAsk ask) {
    final s = App.I.s;
    if (s.useBle && s.bleId.toUpperCase() == ask.id) {
      s.useBle = false;
      unawaited(s.save().then((_) => App.I.pick()));
      App.I.m.toast('Pairing cancelled: Bluetooth is off');
    }
  }

  void _toMap() {
    if ((showDrone.value ?? followDrone.value) == null || !mounted) return;
    _go(1);
    App.I.link.fetchDroneWindow();
  }

  void _toSavedMap() {
    if (showArea.value == null || !mounted) return;
    _go(1);
  }

  @override
  void dispose() {
    liteTab.removeListener(_onLiteTab);
    pulse.dispose();
    _toasts?.cancel();
    _actionToasts?.cancel();
    MacDb.mended.removeListener(_mended);
    AppFront.I.removeListener(_mended);
    showDrone.removeListener(_toMap);
    followDrone.removeListener(_toMap);
    showArea.removeListener(_toSavedMap);
    if (desktopApp) HardwareKeyboard.instance.removeHandler(_key);
    _pins?.dispose();
    super.dispose();
  }

  static const _tabKeys = [LogicalKeyboardKey.digit1, LogicalKeyboardKey.digit2, LogicalKeyboardKey.digit3];

  bool _key(KeyEvent e) {
    if (e is! KeyDownEvent || !mounted) return false;
    final k = HardwareKeyboard.instance;
    if (!deskModifierHeld() || k.isAltPressed || k.isShiftPressed) return false;
    void home() => Navigator.of(context).popUntil((r) => r.isFirst);
    final i = _tabKeys.indexOf(e.logicalKey);
    if (i >= 0 && i < _tabs.length) {
      home();
      _go(i);
      return true;
    }
    if (e.logicalKey == LogicalKeyboardKey.comma) {
      home();
      _go(2);
      return true;
    }
    return false;
  }

  void _go(int i) {
    final target = i.clamp(0, _tabs.length - 1);
    liteTab.value = target;
    if (tab != target) setState(() => tab = target);
    if (target == 1) App.I.link.fetchDroneWindow();
  }

  @override
  Widget build(BuildContext context) {
    final frame = ReconFrame(
      pulse: pulse,
      banner: true,
      body: IndexedStack(
        key: const ValueKey('tab-pages'),
        index: tab,
        children: [
          for (final (i, p) in _pages.indexed) TickerMode(enabled: i == tab, child: p),
        ],
      ),
    );
    final mq = MediaQuery.of(context);
    final wide = mq.size.width >= railFrom;
    return Scaffold(
      body: wide
          ? Row(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _SideRail(tabs: _tabs, tab: tab, onTap: _go),
                Expanded(
                  child: MediaQuery(
                    data: mq.copyWith(size: Size(mq.size.width - _SideRail.width, mq.size.height)),
                    child: SafeArea(top: false, left: false, right: false, child: frame),
                  ),
                ),
              ],
            )
          : frame,
      bottomNavigationBar: wide ? null : _BottomNav(tabs: _tabs, tab: tab, onTap: _go),
    );
  }
}

/// Clean understated top bar shared across tabs and pushed pages, with live board RX freshness and tail strip.
class ReconFrame extends StatefulWidget {
  const ReconFrame({super.key, required this.pulse, required this.body, this.leading, this.trailing, this.banner = false});
  final Animation<double> pulse;
  final Widget body;
  final Widget? leading, trailing;
  final bool banner;

  @override
  State<ReconFrame> createState() => _ReconFrameState();
}

class _ReconFrameState extends State<ReconFrame> {
  Timer? _rxTimer;

  @override
  void initState() {
    super.initState();
    Board.I.addListener(_syncRxTimer);
    _syncRxTimer();
  }

  @override
  void dispose() {
    Board.I.removeListener(_syncRxTimer);
    _rxTimer?.cancel();
    _rxTimer = null;
    super.dispose();
  }

  void _syncRxTimer() {
    if (Board.I.attached) {
      _rxTimer ??= Timer.periodic(const Duration(seconds: 1), (_) {
        if (!mounted || !Board.I.attached) {
          _rxTimer?.cancel();
          _rxTimer = null;
          return;
        }
        setState(() {});
      });
    } else if (_rxTimer != null) {
      _rxTimer!.cancel();
      _rxTimer = null;
    }
  }

  void _openLiveTail(BuildContext context) {
    showSheet<void>(
      context: context,
      builder: (ctx) => ListenableBuilder(
        listenable: Board.I,
        builder: (ctx, _) {
          final b = Board.I;
          final items = b.lines.items.take(30).toList();
          final age = b.rxAgeSeconds;
          final fresh = !b.attached
              ? 'Offline'
              : age == null
              ? 'Waiting for data'
              : age <= 2
              ? 'Updated just now'
              : 'Last line ${age}s ago';
          return SafeArea(
            child: Padding(
              padding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Row(
                    children: [
                      Text('Live Board Feed', style: T.h2),
                      if (b.viaLabel.isNotEmpty) ...[
                        const SizedBox(width: 8),
                        Tag(b.viaLabel, color: C.soft),
                      ],
                      const Spacer(),
                      Text('${b.lineCount} lines · $fresh', style: T.meta),
                    ],
                  ),
                  const SizedBox(height: 10),
                  Container(
                    constraints: const BoxConstraints(maxHeight: 280),
                    decoration: BoxDecoration(
                      color: C.bg,
                      borderRadius: BorderRadius.circular(3),
                      border: Border.all(color: C.line),
                    ),
                    child: items.isEmpty
                        ? const Padding(
                            padding: EdgeInsets.all(20),
                            child: Text('No board output received yet.', style: T.meta, textAlign: TextAlign.center),
                          )
                        : ListView.builder(
                            padding: const EdgeInsets.all(10),
                            shrinkWrap: true,
                            itemCount: items.length,
                            itemBuilder: (_, i) {
                              final line = items[i];
                              return Padding(
                                padding: const EdgeInsets.symmetric(vertical: 1.5),
                                child: Text(
                                  line.line,
                                  style: T.code.copyWith(fontSize: 11, color: consoleColor(line)),
                                ),
                              );
                            },
                          ),
                  ),
                  const SizedBox(height: 12),
                  Row(
                    children: [
                      Expanded(
                        child: Btn(
                          'OUI-SPY Doctor',
                          icon: Ph.firstAid,
                          expand: true,
                          onTap: () {
                            Navigator.of(ctx).pop();
                            Navigator.of(context).push(MaterialPageRoute(builder: (_) => const DoctorView()));
                          },
                        ),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        child: Btn(
                          'Full Console',
                          icon: Ph.terminalWindow,
                          kind: BtnKind.ghost,
                          expand: true,
                          onTap: () {
                            Navigator.of(ctx).pop();
                            Navigator.of(context).push(MaterialPageRoute(builder: (_) => const ConsoleView()));
                          },
                        ),
                      ),
                    ],
                  ),
                ],
              ),
            ),
          );
        },
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final s = App.I.s;
    return ListenableBuilder(
      listenable: Listenable.merge([m, Board.I, s]),
      builder: (context, _) {
        final b = Board.I;
        final connected = b.attached;
        final tracking = b.isTracking;
        final silenced = s.quickSilence || m.muteAll;
        final age = connected ? b.rxAgeSeconds : null;
        final quiet = age != null && age > 12;
        final ageTag = age == null ? 'no rx' : (age <= 2 ? 'live' : '${age}s');
        final baseLabel = tracking ? 'Tracking' : 'Connected';
        final dotColor = !connected
            ? C.muted
            : quiet
            ? C.amber
            : (tracking || age != null ? C.green : C.amber);
        final statusText = !connected
            ? 'Offline'
            : quiet
            ? 'Quiet ${age}s'
            : '$baseLabel · $ageTag';

        final tailSummary = b.lastRxSummary;
        final tailColor = tailSummary.isEmpty
            ? C.muted
            : tailSummary.startsWith('OK ')
            ? C.green
            : tailSummary.startsWith('ERR ')
            ? C.red
            : C.soft;
        final tailDotColor = age != null && age <= 3
            ? C.green
            : quiet
            ? C.amber
            : (age != null ? C.accent : C.muted);

        return SafeArea(
          bottom: false,
          child: Column(
            children: [
              Container(
                height: 52,
                padding: const EdgeInsets.symmetric(horizontal: 10),
                decoration: const BoxDecoration(
                  color: C.bg,
                  border: Border(bottom: BorderSide(color: C.line)),
                ),
                child: Row(
                  children: [
                    if (widget.leading != null) ...[
                      widget.leading!,
                      const SizedBox(width: 4),
                    ] else ...[
                      const SizedBox(width: 6),
                      const Text(
                        'OUI-SPY',
                        style: TextStyle(fontFamily: sans, color: C.text, fontSize: 17, fontWeight: FontWeight.w600, letterSpacing: -0.2),
                      ),
                      const SizedBox(width: 10),
                      InkWell(
                        borderRadius: BorderRadius.circular(3),
                        onTap: connected ? () => _openLiveTail(context) : () => liteTab.value = 2,
                        child: Container(
                          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
                          decoration: BoxDecoration(
                            color: C.panel,
                            borderRadius: BorderRadius.circular(3),
                            border: Border.all(color: C.line),
                          ),
                          child: Row(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              Container(width: 6, height: 6, decoration: BoxDecoration(color: dotColor, shape: BoxShape.circle)),
                              const SizedBox(width: 6),
                              Text(statusText, style: const TextStyle(fontFamily: sans, color: C.soft, fontSize: 12, fontWeight: FontWeight.w500)),
                            ],
                          ),
                        ),
                      ),
                    ],
                    const Spacer(),
                    if (widget.trailing != null)
                      widget.trailing!
                    else if (widget.leading == null) ...[
                      if (silenced)
                        Padding(
                          padding: const EdgeInsets.only(right: 4),
                          child: InkWell(
                            borderRadius: BorderRadius.circular(3),
                            onTap: () => unawaited(setQuickSilence(false)),
                            child: Container(
                              padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 5),
                              decoration: BoxDecoration(
                                color: C.red.withValues(alpha: 0.14),
                                borderRadius: BorderRadius.circular(3),
                                border: Border.all(color: C.red.withValues(alpha: 0.65)),
                              ),
                              child: const Row(
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  Icon(Ph.speakerSlash, size: 15, color: C.red),
                                  SizedBox(width: 5),
                                  Text(
                                    'Silenced',
                                    style: TextStyle(fontFamily: sans, color: C.red, fontSize: 12, fontWeight: FontWeight.w600),
                                  ),
                                ],
                              ),
                            ),
                          ),
                        )
                      else
                        IconButton(
                          tooltip: 'Silence phone & board',
                          icon: const Icon(Ph.speakerHigh, size: 20, color: C.soft),
                          onPressed: () => unawaited(setQuickSilence(true)),
                        ),
                      Stack(
                        clipBehavior: Clip.none,
                        children: [
                          IconButton(
                            tooltip: 'Alerts',
                            icon: Icon(m.alertsUnacked > 0 ? PhF.bellRinging : Ph.bell, size: 20, color: m.alertsUnacked > 0 ? C.amber : C.soft),
                            onPressed: () => openAlerts(context),
                          ),
                          if (m.alertsUnacked > 0)
                            Positioned(
                              right: 6,
                              top: 6,
                              child: IgnorePointer(
                                child: Container(
                                  padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 1),
                                  decoration: BoxDecoration(color: C.red, borderRadius: BorderRadius.circular(3)),
                                  child: Text(
                                    m.alertsUnacked > 99 ? '99+' : '${m.alertsUnacked}',
                                    style: const TextStyle(fontFamily: mono, color: C.bg, fontSize: 9.5, fontWeight: FontWeight.w700),
                                  ),
                                ),
                              ),
                            ),
                        ],
                      ),
                    ],
                  ],
                ),
              ),
              if (widget.leading == null && connected)
                InkWell(
                  onTap: () => _openLiveTail(context),
                  child: Container(
                    height: 26,
                    padding: const EdgeInsets.symmetric(horizontal: 12),
                    decoration: const BoxDecoration(
                      color: C.panel,
                      border: Border(bottom: BorderSide(color: C.line)),
                    ),
                    child: Row(
                      children: [
                        Container(width: 5, height: 5, decoration: BoxDecoration(color: tailDotColor, shape: BoxShape.circle)),
                        const SizedBox(width: 7),
                        Text(
                          'RX #${b.lineCount} · ${age == null ? 'waiting' : (age <= 2 ? 'live' : '${age}s')}',
                          style: T.code.copyWith(fontSize: 10.5, color: C.muted),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: Text(
                            tailSummary.isEmpty ? 'Waiting for board traffic...' : tailSummary,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: T.code.copyWith(fontSize: 10.5, color: tailColor),
                          ),
                        ),
                        const SizedBox(width: 4),
                        const Icon(Ph.caretRight, size: 12, color: C.muted),
                      ],
                    ),
                  ),
                ),
              if (widget.banner && m.alertsUnacked > 0 && m.alerts.isNotEmpty)
                Padding(padding: const EdgeInsets.only(top: 8), child: _AlertBanner(pulse: widget.pulse)),
              Expanded(child: widget.body),
            ],
          ),
        );
      },
    );
  }
}

/// A pushed sub-page under the same understated top bar.
class ReconPage extends StatefulWidget {
  const ReconPage({super.key, required this.title, required this.body, this.actions = const [], this.maxWidth, this.mark, this.caption});
  final String title;
  final String? caption;
  final String? mark;
  final Widget body;
  final List<Widget> actions;
  final double? maxWidth;
  @override
  State<ReconPage> createState() => _ReconPageState();
}

class _ReconPageState extends State<ReconPage> with SingleTickerProviderStateMixin {
  late final AnimationController pulse = AnimationController(vsync: this, duration: const Duration(milliseconds: 1400));

  @override
  void dispose() {
    pulse.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Scaffold(
    body: SafeArea(
      bottom: false,
      child: Column(
        children: [
          Container(
            height: 52,
            padding: const EdgeInsets.symmetric(horizontal: 6),
            decoration: const BoxDecoration(
              color: C.bg,
              border: Border(bottom: BorderSide(color: C.line)),
            ),
            child: Row(
              children: [
                IconButton(
                  tooltip: 'Back',
                  icon: const Icon(Ph.arrowLeft, size: 20, color: C.text),
                  onPressed: () => Navigator.of(context).maybePop(),
                ),
                const SizedBox(width: 4),
                Expanded(
                  child: Column(
                    mainAxisAlignment: MainAxisAlignment.center,
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(widget.title, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.h2),
                      if (widget.caption != null && widget.caption!.isNotEmpty)
                        Text(widget.caption!, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: 11.5)),
                    ],
                  ),
                ),
                ...widget.actions,
              ],
            ),
          ),
          Expanded(
            child: _deskCap(
              widget.maxWidth,
              SafeArea(top: false, left: false, right: false, child: widget.body),
            ),
          ),
        ],
      ),
    ),
  );
}

/// A page under the phone's own title bar ([title] and [actions]); on a car's screen one of the app's
/// pages like any other ([ReconPage]), its keys at the side.
class BarPage extends StatelessWidget {
  const BarPage({super.key, required this.title, this.style, this.actions = const [], required this.body});
  final String title;
  final TextStyle? style;
  final List<Widget> actions;
  final Widget body;

  @override
  Widget build(BuildContext context) => CarScreen.I.on
      ? ReconPage(title: title, actions: actions, body: body)
      : Scaffold(appBar: AppBar(title: Text(title, style: style), actions: actions), body: body);
}

/// The width a desktop gives a page of rows ([ReconPage.maxWidth]).
const deskPageW = 980.0;

Widget _deskCap(double? maxWidth, Widget child) => desktopApp && maxWidth != null
    ? Align(alignment: Alignment.topCenter, child: ConstrainedBox(constraints: BoxConstraints(maxWidth: maxWidth), child: child))
    : child;

/// The header's status: what it reads, and its colour (red is down: its dot pulses).
(String, Color) _status(Model m) {
  // the phone's Bluetooth off, and Bluetooth is the way in: say so, not "Connecting"
  // nothing else up (no board on USB, no dashboard answering): Bluetooth is the way in
  final noOther = App.I.usb == null && !(App.I.s.useDash && App.I.dash.c.up);
  final phoneBtOff = bleAdapter.value == BleStatus.poweredOff || bleAdapter.value == BleStatus.unauthorized;
  final bleOff = noOther && App.I.s.bleId.isNotEmpty && m.link != Link.up && (!App.I.s.useBle || phoneBtOff);
  return bleOff
      ? ('Bluetooth off', C.red)
      : switch (m.link) {
          Link.off => (m.lastError.startsWith('looking') ? 'Searching' : 'Offline', C.red),
          Link.refused => ('Refused', C.red),
          Link.connecting => ('Connecting', C.amber),
          Link.up =>
            m.mode == 'demo'
                ? ('Demo', C.amber)
                : m.mode == 'replay'
                ? ('Replay', C.violet)
                : !isLive(m)
                ? ('Home down', C.amber)
                : ('Live', C.green),
        };
}

/// The header's status for the car's lamps (car_view.dart).
(String, Color) linkStatus(Model m) => _status(m);

/// The link is up and the mesh is live (the status reads LIVE).
/// Live when at least one connection is up with real data from a home that is talking.
bool isLive(Model m) => m.conns.values.any((c) => c.live);
/// The number on the moon: the alerts not yet seen ([ReconFrame]).
const moonCountKey = ValueKey('moon count');

class _Badge extends StatelessWidget {
  const _Badge(this.n, this.c);
  final int n;
  final Color c;
  @override
  Widget build(BuildContext context) => Container(
    constraints: const BoxConstraints(minWidth: 17),
    padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 1.5),
    decoration: BoxDecoration(
      color: c,
      borderRadius: BorderRadius.circular(9),
      border: Border.all(color: C.bg, width: 1.5),
    ),
    child: Text(
      n > 99 ? '99+' : '$n',
      textAlign: TextAlign.center,
      style: const TextStyle(fontFamily: sans, color: Colors.white, fontSize: 10, fontWeight: FontWeight.w700),
    ),
  );
}

/// A count on a key or a button of a car's screen.
Widget countBadge(int n, Color c, {Color ink = Colors.white}) => Container(
  constraints: const BoxConstraints(minWidth: 24),
  padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
  decoration: BoxDecoration(
    color: c,
    borderRadius: BorderRadius.circular(12),
    border: Border.all(color: C.bg, width: 2),
  ),
  child: Text(
    '$n',
    textAlign: TextAlign.center,
    style: TextStyle(fontFamily: sans, color: ink, fontSize: 14, fontWeight: FontWeight.w700, height: 1.15),
  ),
);

/// The route name of the Settings page ([openSettings]): the header leaves its gear off there.
const settingsRoute = 'settings';

/// Settings and Alerts each open once. Opening one that is open already closes the pages above
/// it and shows it again, never a second copy on top (public issue 5, "Infinite settings menus":
/// every tap of the gear on Settings opened Settings again, and back had to undo each one).
final _openOnce = <String, Route<void>>{};

void _openOnly(BuildContext context, String name, Widget page) {
  final nav = Navigator.of(context);
  final open = _openOnce[name];
  if (open != null && open.isActive && open.navigator == nav) {
    nav.popUntil((r) => r == open || r.isFirst);
    return;
  }
  final route = MaterialPageRoute<void>(settings: RouteSettings(name: name), builder: (_) => page);
  _openOnce[name] = route;
  nav.push(route);
}

void openSettings(BuildContext context) {
  Navigator.of(context).popUntil((r) => r.isFirst);
  liteTab.value = 2;
}
void openAlerts(BuildContext context) => _openOnly(context, 'alerts', const AlertsView());

class _AlertBanner extends StatelessWidget {
  const _AlertBanner({required this.pulse});
  final Animation<double> pulse;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final first = m.alerts.first;
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      // its own layer: each step of its border's pulse draws the banner again, not the whole screen
      // under the header (for as long as an alert is up, a phone at 120 Hz drew that 120 times a
      // second). Flat: the border pulses, nothing glows round it (the user: no glow, ever).
      child: RepaintBoundary(
        child: AnimatedBuilder(
        animation: pulse,
        builder: (_, child) {
          final a = 0.5 + 0.5 * math.sin(pulse.value * 2 * math.pi).abs();
          return Container(
            decoration: BoxDecoration(
              color: C.hot.withValues(alpha: 0.10),
              borderRadius: BorderRadius.circular(4),
              border: Border.all(color: C.hot.withValues(alpha: 0.35 + 0.35 * a)),
            ),
            child: child,
          );
        },
        child: Material(
          type: MaterialType.transparency,
          child: InkWell(
            borderRadius: BorderRadius.circular(4),
            onTap: () => openAlerts(context),
            child: Padding(
              padding: const EdgeInsets.fromLTRB(12, 10, 8, 10),
              child: Row(
                children: [
                  const Icon(PhF.warning, color: C.hot, size: 20),
                  const SizedBox(width: 10),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          alertsHead(m.alerts, m.alertsUnacked),
                          style: const TextStyle(fontFamily: sans, color: C.hot, fontSize: 13.5, fontWeight: FontWeight.w600),
                        ),
                        const SizedBox(height: 1),
                        Text(
                          alertLine(first, m),
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: T.meta.copyWith(color: C.soft),
                        ),
                      ],
                    ),
                  ),
                  TextButton(
                    onPressed: m.ackAlerts,
                    child: const Text(
                      'Dismiss',
                      style: TextStyle(fontFamily: sans, color: C.text, fontWeight: FontWeight.w600),
                    ),
                  ),
                ],
              ),
            ),
          ),
        ),
        ),
      ),
    );
  }
}

/// A GPS fix now: the Recon's own receiver, or the phone's (as the wardriver and the Recon
/// feed take it), within the last 20 s.
bool gpsFixNow() {
  final w = Wardrive.I;
  if (w.onBoardGps) return true;
  final now = clockNow();
  if (w.fix != null && (now - w.fixTs).abs() < 20) return true;
  final p = ReconGps.I.last;
  return p != null && timeNow().difference(p.timestamp).inSeconds.abs() < 20;
}

/// From this window width the tabs go down the side (a rail) instead of along the bottom.
const railFrom = 1000.0;

/// A desktop build (the Mac app, the Linux app): one compact header band, a window that opens
/// wide enough for the rail, and keys for the tabs (⌘1 to ⌘6), the search bar (⌘F) and Settings
/// (⌘,), Ctrl in place of ⌘ on Linux. Phones and tablets keep their own layout. Tests run as a
/// phone unless they override the platform.
bool get desktopApp => switch (defaultTargetPlatform) {
  TargetPlatform.macOS || TargetPlatform.windows || TargetPlatform.linux => true,
  _ => false,
};

/// A desktop window too short for the phone's header and tab bar (the CardputerZero's 320x170
/// screen, which shows a small window scaled down): one thin status bar in place of the header,
/// the search bar only when asked for, a slim tab bar of names.
bool pocketScreen(BuildContext context) => desktopApp && MediaQuery.sizeOf(context).height < 400;
const _pocketNavH = 26.0;

/// A pocket window's search bar is shown while this is on (its magnifier, Ctrl+F) or while
/// there is a query.
final pocketSearch = ValueNotifier<bool>(false);

/// Ctrl+F: the search bar, typed into at once (a pocket window shows it first).
void showSearch() {
  pocketSearch.value = true;
  WidgetsBinding.instance.addPostFrameCallback((_) => searchFocus.requestFocus());
  searchFocus.requestFocus();
}

/// Keyboard use on a desktop (the CardputerZero's keys, Tab and the arrows): a flat outline round
/// the focused control, so it is plain what Enter presses. Drawn over everything, never in the
/// way of a tap; only while the keyboard is in use (a click hides it again: Flutter's highlight
/// mode), and not round a whole page.
class FocusOutline extends StatefulWidget {
  const FocusOutline({super.key, required this.child});
  final Widget child;
  @override
  State<FocusOutline> createState() => _FocusOutlineState();
}

class _FocusOutlineState extends State<FocusOutline> {
  final _key = GlobalKey();
  Rect? _rect;

  @override
  void initState() {
    super.initState();
    FocusManager.instance.addListener(_check);
    FocusManager.instance.addHighlightModeListener(_mode);
    // the focused control moves with a scroll or a page's layout: look again after each frame
    // (only a change redraws the outline)
    SchedulerBinding.instance.addPersistentFrameCallback((_) => _check());
  }

  @override
  void dispose() {
    FocusManager.instance.removeListener(_check);
    FocusManager.instance.removeHighlightModeListener(_mode);
    super.dispose();
  }

  void _mode(FocusHighlightMode _) => _check();

  Rect? _target() {
    if (FocusManager.instance.highlightMode != FocusHighlightMode.traditional) return null;
    final n = FocusManager.instance.primaryFocus;
    final ctx = n?.context;
    if (n == null || n is FocusScopeNode || ctx == null || !ctx.mounted) return null;
    // a text field shows its own focus (its border lit, the caret): a second box drawn inside it
    // read as a stray box (the user, of Chat's line on the Mac: "tf is this extra box in chat")
    if (ctx.widget is EditableText || ctx.findAncestorWidgetOfExactType<EditableText>() != null) return null;
    final box = ctx.findRenderObject();
    final root = _key.currentContext?.findRenderObject();
    if (box is! RenderBox || !box.attached || !box.hasSize || root is! RenderBox || !root.hasSize) return null;
    final tl = root.globalToLocal(box.localToGlobal(Offset.zero));
    final r = tl & box.size;
    final screen = Offset.zero & root.size;
    final seen = r.intersect(screen);
    // off the screen, or most of it (a page, a list holding focus): no outline
    if (seen.width < 4 || seen.height < 4) return null;
    if (seen.width * seen.height > 0.5 * screen.width * screen.height) return null;
    return r;
  }

  void _check() {
    if (!mounted) return;
    final r = _target();
    if (r == _rect) return;
    final phase = SchedulerBinding.instance.schedulerPhase;
    if (phase == SchedulerPhase.idle || phase == SchedulerPhase.postFrameCallbacks) {
      setState(() => _rect = r);
    } else {
      SchedulerBinding.instance.addPostFrameCallback((_) {
        if (mounted && _rect != r) setState(() => _rect = r);
      });
    }
  }

  @override
  Widget build(BuildContext context) => Stack(
    key: _key,
    textDirection: TextDirection.ltr,
    children: [
      widget.child,
      if (_rect != null)
        Positioned.fill(
          child: IgnorePointer(child: CustomPaint(painter: _OutlinePainter(_rect!))),
        ),
    ],
  );
}

class _OutlinePainter extends CustomPainter {
  _OutlinePainter(this.r);
  final Rect r;
  @override
  void paint(Canvas canvas, Size size) {
    // bright and flat: a solid line, no glow
    final p = Paint()
      ..color = C.hot
      ..style = PaintingStyle.stroke
      ..strokeWidth = 2;
    canvas.drawRRect(RRect.fromRectAndRadius(r.inflate(1.5), const Radius.circular(5)), p);
  }

  @override
  bool shouldRepaint(_OutlinePainter o) => o.r != r;
}

/// One tab: its icon (or art) with the live drones' badge, its name under it, lit when chosen
/// by a rule along the edge it sits on (the top of the bottom bar, the inner side of the rail).
/// On a desktop's rail a cell names its key when the pointer rests on it (⌘1 to ⌘6; Ctrl+1 to
/// Ctrl+6 on Linux).
Widget _railTip(bool rail, String label, int i, Widget cell) =>
    rail && desktopApp ? Tooltip(message: '$label   ${deskKey('${i + 1}')}', waitDuration: const Duration(milliseconds: 500), child: cell) : cell;

Widget _navCell(List<_Tab> tabs, int i, int tab, Model m, ValueChanged<int> onTap, {required bool rail, bool off = false}) {
  final active = tab == i;
  final fg = off ? C.off : (active ? C.accent : C.muted);
  return _railTip(
    rail,
    tabs[i].label,
    i,
    InkWell(
      onTap: off ? null : () => onTap(i),
      child: Stack(
        children: [
          Positioned(
            top: rail ? 10 : 0,
            bottom: rail ? 10 : null,
            left: rail ? null : 24,
            right: rail ? 0 : 24,
            child: AnimatedContainer(
              duration: const Duration(milliseconds: 140),
              width: rail ? 2 : null,
              height: rail ? null : 2,
              decoration: BoxDecoration(color: active ? C.accent : Colors.transparent),
            ),
          ),
          Center(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(active ? tabs[i].on : tabs[i].icon, size: 21, color: fg),
                const SizedBox(height: 3),
                FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(
                    tabs[i].label,
                    maxLines: 1,
                    softWrap: false,
                    style: TextStyle(
                      fontFamily: sans,
                      fontSize: 11.5,
                      fontWeight: active ? FontWeight.w600 : FontWeight.w500,
                      letterSpacing: 0,
                      color: off ? C.off : (active ? C.text : C.muted),
                    ),
                  ),
                ),
              ],
            ),
          ),
        ],
      ),
    ),
  );
}

/// Flat navigation bar ground with a crisp 1px edge border.
BoxDecoration _navGround({bool rail = false}) => BoxDecoration(
  color: C.panel,
  border: Border(
    top: rail ? BorderSide.none : const BorderSide(color: C.line),
    right: rail ? const BorderSide(color: C.line) : BorderSide.none,
  ),
);

/// The same ground under a car's keys (car_view.dart).
BoxDecoration railGround({bool rail = false}) => _navGround(rail: rail);

/// The tabs down the left side of a wide window: the bottom bar's cells, stacked.
class _SideRail extends StatelessWidget {
  const _SideRail({required this.tabs, required this.tab, required this.onTap});
  static const width = 84.0;
  final List<_Tab> tabs;
  final int tab;
  final ValueChanged<int> onTap;
  @override
  Widget build(BuildContext context) => SelectBuilder<(int, int)>(
    listenable: Listenable.merge([App.I.m, reconTheme]),
    select: () => (App.I.m.alertsUnacked, reconTheme.value),
    builder: (context) {
      final m = App.I.m;
      return Container(
        width: width,
        decoration: _navGround(rail: true),
        child: SafeArea(
          right: false,
          child: Column(
            children: [
              Expanded(
                child: SingleChildScrollView(
                  child: Column(
                    children: [
                      const SizedBox(height: 8),
                      for (var i = 0; i < tabs.length; i++)
                        _railCell(
                          label: tabs[i].label,
                          lit: tab == i,
                          tip: '${tabs[i].label}   ${deskKey('${i + 1}')}',
                          onTap: () => onTap(i),
                          icon: (c) => Icon(tab == i ? tabs[i].on : tabs[i].icon, size: _railIcon, color: c),
                        ),
                    ],
                  ),
                ),
              ),
              Container(height: 1, margin: const EdgeInsets.symmetric(horizontal: 14), color: C.line),
              _railCell(
                label: 'Alerts',
                lit: false,
                tip: 'Alerts',
                onTap: () => openAlerts(context),
                badge: m.alertsUnacked > 0 ? _Badge(m.alertsUnacked, C.hot) : null,
                icon: (c) => Icon(m.alertsUnacked > 0 ? PhF.bellRinging : Ph.bell, size: _railIcon, color: m.alertsUnacked > 0 ? C.hot : c),
              ),
              const SizedBox(height: 6),
            ],
          ),
        ),
      );
    },
  );
}

const _railIcon = 22.0, _railCellH = 54.0;

Widget _railCell({
  required String label,
  required bool lit,
  required VoidCallback onTap,
  required Widget Function(Color c) icon,
  String? tip,
  Widget? badge,
  bool off = false,
}) {
  final cell = InkWell(
    onTap: off ? null : onTap,
    child: SizedBox(
      height: _railCellH,
      child: Stack(
        children: [
          Positioned(
            top: 10,
            bottom: 10,
            right: 0,
            child: AnimatedContainer(
              duration: const Duration(milliseconds: 140),
              width: 2,
              decoration: BoxDecoration(color: lit ? C.accent : Colors.transparent),
            ),
          ),
          Center(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Stack(
                  clipBehavior: Clip.none,
                  children: [
                    SizedBox(width: _railIcon, height: _railIcon, child: Center(child: icon(off ? C.off : (lit ? C.accent : C.muted)))),
                    if (badge != null) Positioned(right: -12, top: -6, child: badge),
                  ],
                ),
                const SizedBox(height: 3),
                SizedBox(
                  width: _SideRail.width - 10,
                  child: FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text(
                      label,
                      maxLines: 1,
                      softWrap: false,
                      style: TextStyle(
                        fontFamily: sans,
                        fontSize: 11,
                        fontWeight: lit ? FontWeight.w600 : FontWeight.w500,
                        letterSpacing: 0,
                        color: off ? C.off : (lit ? C.text : C.muted),
                      ),
                    ),
                  ),
                ),
              ],
            ),
          ),
        ],
      ),
    ),
  );
  return tip == null ? cell : Tooltip(message: tip, waitDuration: const Duration(milliseconds: 500), child: cell);
}

class _BottomNav extends StatelessWidget {
  const _BottomNav({required this.tabs, required this.tab, required this.onTap});
  final List<_Tab> tabs;
  final int tab;
  final ValueChanged<int> onTap;
  @override
  Widget build(BuildContext context) => SelectBuilder<int>(
    listenable: reconTheme,
    select: () => reconTheme.value,
    builder: _bar,
  );

  Widget _bar(BuildContext context) {
    final m = App.I.m;
    if (pocketScreen(context)) {
      return Container(
        decoration: _navGround(),
        child: SafeArea(
          top: false,
          child: SizedBox(
            height: _pocketNavH,
            child: Row(children: [for (var i = 0; i < tabs.length; i++) Expanded(child: _pocketCell(i))]),
          ),
        ),
      );
    }
    return Container(
      decoration: _navGround(),
      child: SafeArea(
        top: false,
        child: SizedBox(
          height: 54,
          child: Row(
            children: [for (var i = 0; i < tabs.length; i++) Expanded(child: _navCell(tabs, i, tab, m, onTap, rail: false))],
          ),
        ),
      ),
    );
  }

  Widget _pocketCell(int i) {
    final on = tab == i;
    return InkWell(
      onTap: () => onTap(i),
      child: Stack(
        children: [
          Positioned(top: 0, left: 10, right: 10, height: 2, child: ColoredBox(color: on ? C.accent : Colors.transparent)),
          Center(
            child: FittedBox(
              fit: BoxFit.scaleDown,
              child: Text(
                tabs[i].label,
                maxLines: 1,
                softWrap: false,
                style: TextStyle(
                  fontFamily: sans,
                  fontSize: 11.5,
                  fontWeight: on ? FontWeight.w600 : FontWeight.w500,
                  letterSpacing: 0,
                  color: on ? C.accent : C.muted,
                ),
              ),
            ),
          ),
        ],
      ),
    );
  }
}

/// A short fingerprint of [s] (FNV-1a, 32 bits): the same text gives the same one on every run.
String _fnv(String s) {
  var h = 0x811c9dc5;
  for (final c in utf8.encode(s)) {
    h = ((h ^ c) * 0x01000193) & 0xffffffff;
  }
  return h.toRadixString(16);
}
