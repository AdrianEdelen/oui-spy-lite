import 'dart:convert';

// What the app keeps on the phone. The dashboard's access token is in the Keystore-wrapped
// store, out of the backups (secrets.dart), and is only ever sent to the dashboard it was typed
// for.
import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'secrets.dart';
import 'usb_link.dart' show usbHere;

import 'model.dart' show droneLiveS;
import 'tiles.dart' show currentLayerId;

/// The kinds told from the first run when they stay around: body cams, 15 s (the user,
/// 2026-12-06: "if we detect a bodycam, and it stays around we should def know").
const followTellFirst = {'Axon body cam': 15, 'I-PRO body cam': 15};

/// The reminders a device still near can have (minutes, Settings > Following): 0 none.
const nearRemindChoices = [0, 1, 2, 5];

/// A saved map of times (s), or null with none saved (or a torn one).
Map<String, int>? _times(String? j) {
  if (j == null) return null;
  try {
    final m = jsonDecode(j);
    if (m is! Map) return null;
    return {
      for (final e in m.entries)
        if (e.value is num) '${e.key}': (e.value as num).round(),
    };
  } catch (_) {
    return null;
  }
}

class Settings extends ChangeNotifier {
  late SharedPreferences _p;

  String host = ''; // blank = find the dashboard on the LAN (mDNS _ouispy._tcp)
  int port = 5077;
  String token = '';
  String _tokenKept = ''; // as the store has it: written again only when it changes
  String tileLayer = 'esri-sat';
  bool tilesOnline = true; // false: cached tiles only, nothing is fetched
  String nodeIcon = 'skull'; // how the mesh's other nodes show (map_layers.dart meIcons)
  Map<String, String> nodeIcons = {}; // a node's own icon, by node id (else [nodeIcon])
  Map<String, int> droneHues = {}; // a drone's (and its pilot's) own color, by MAC
  int droneStaleS = 60; // the stale-out (model.dart droneLiveS)
  int feedZoom = 1; // the Feed's device rows: 0 compact, 1 as they were, 2 large (two fingers on the list)
  String fdSort = 'best'; // what FREEDRIVER's list goes by (net_rate.dart NetSort)
  String meIcon = 'hawk'; // how you show on the maps (map_layers.dart meIcons)
  int meColor = 0xFF4DA3FF; // and in what color (theme.dart C.me)
  /// The app's colour theme, by the Recon's name for it (theme.dart reconThemes): RECON, the
  /// app's own look, until another is picked in Settings > Theme.
  String theme = 'SLATE';
  /// Follow the board's theme (disabled in OUI-SPY Lite).
  bool themeFollow = false;

  /// Car mode (car_mode.dart): off until it is switched on, here or on the Recon.
  bool carMode = false;

  /// The windows on the drive's map in a car, by their names, in the order they were picked (views/car_windows.dart).
  List<String> carWindows = const [];

  /// Each Recon's CAR MODE when it and the app last agreed, by its id.
  Map<String, bool> carRecons = {};

  /// Temperatures in the Grove views in Fahrenheit (else Celsius), the same as the linked Recon's
  /// screen (data/temp_unit.dart): taken from the Recon when it links, and a pick goes to it too.
  bool tempF = true;
  bool tilesFromDash = false; // the dashboard as the offline map supply: tiles through it (else straight from the provider)
  bool vibrate = true;
  bool notify = true;
  bool alertSound = true; // the Sound page's ALL SOUNDS
  // Per-category alert sound switches
  bool sndHit = true, sndFlock = true, sndPolice = true, sndGlasses = true, sndTracker = true, sndFollow = true, sndMesh = false, sndWatch = true, sndDrone = true, sndNodeDown = false, sndNodeUp = false, proxBeep = true;
  // the Grove radar's motion tracker: its pulse and pings while it is on view (tracker_sound.dart)
  bool sndMotion = false;
  // the alert tones at the alarm's volume, so a phone on silent or vibrate still sounds them
  // (Android; sounds.dart). Off until switched on (Sound, Sound on silent).
  bool alarmSound = false;
  // the mesh radars' cone shown as their motion tracker: the tab over the cone, one for them all
  // (mesh_sensors_view.dart SenseConeView)
  bool senseTracker = false;
  int volume = 80; // 20..100, steps of 20
  Set<String> muted = {};
  /// Our own DroneScout bridges, by address: called ours from a bridge's page (ds_ours.dart); the
  /// Drones tab's top line says whether each is on.
  Set<String> dsOurs = {};

  /// Quick Silence: mutes all phone notifications/sounds and silences the board's hardware buzzer.
  bool quickSilence = false;
  bool? preSilenceBoardBuzzer;
  /// Desired board buzzer state queued while offline (true = silence, false = restore).
  bool? pendingBoardSilence;

  /// Following us, or staying around (follow.dart, Settings > Following): how sure the app must
  /// be (0 Low, 1 Medium, 2 High); which fixed nodes can say a device stays around (0 none, 1
  /// every node, 2 the ones picked, [followPicked]); the user's own gear, by address ("This is
  /// mine" on its page), never judged; and known devices, silenced and
  /// excluded from Following without marking them yours.
  int followLevel = 1, followNodes = 1;
  Set<String> followPicked = {}, followMine = {}, knownDevices = {};

  /// Staying around, with a time of its own (s; -1 never): by kind, as the board names its catch
  /// ("Axon body cam"), and by device address; [followTellAny] any other detection (0 none: How
  /// sure's time, and no alert). Told the moment it stays that long (views/follow_view.dart
  /// followTellOf).
  Map<String, int> followTell = {...followTellFirst}, followTellDev = {};
  int followTellAny = 0;

  /// While a device that stays around or follows us is still near (near_you.dart): the watched
  /// device's knock again every this many minutes (1, 2 or 5), 0 never (the default).
  int nearRemindMin = 0;

  /// Wardrive detections deleted from a long press (views/wd_flag.dart wdForget): the device's
  /// key -> when it was last heard then. No detection until it is heard again after that.
  Map<String, double> wdGone = {};

  /// The names given capture files on a board's card (views/cap_files.dart): the file's name
  /// and size, 'cap-0003.pcapng|18874368' -> the name the app lists, saves and shares it by.
  Map<String, String> capNames = {};
  int droneHours = 24;
  // where the Recon's position comes from (recon_gps.dart): 'phone' (this phone's GPS, sent
  // to it), 'onboard' (its own receiver only), 'auto' (its own while it has a fix, else the
  // phone's; the default, so a Recon with no GPS module fitted uses the phone's)
  String reconGps = 'auto';
  String source = 'auto';
  String bleId = '', bleName = '';
  // Bluetooth links only to the board picked here (bleId), never one the app finds by itself:
  // no automatic, no closest (the user's call, 2026-12-08). A phone that was on the automatic of
  // older builds keeps the board it had found, as its pick. A desktop links only when asked
  // (ble_link.dart bleByPick).
  // which connections run (any mix at once): the dashboard, a board on USB, one over Bluetooth
  // (an iPhone has no board on USB: Bluetooth is on from the start in its place)
  bool useDash = true,
      useUsb = !_desktop && usbHere,
      useBle = !_desktop && !usbHere; // the board paired over Bluetooth (source 'ble') // auto: a node on USB when one is plugged in, else the dashboard; usb; dashboard

  Future<void> load() async {
    _p = await SharedPreferences.getInstance();
    host = _p.getString('host') ?? '';
    port = _p.getInt('port') ?? 5077;
    token = _tokenKept = await Secrets.read(_p, 'dash_token', old: 'token');
    // a layer that was retired (one that came to want a key) becomes the one that took its place
    tileLayer = currentLayerId(_p.getString('tileLayer') ?? 'esri-sat');
    tilesOnline = _p.getBool('tilesOnline') ?? true;
    tilesFromDash = _p.getBool('tilesFromDash') ?? false;
    meIcon = _p.getString('meIcon') ?? 'hawk';
    droneStaleS = (_p.getInt('droneStaleS') ?? 60).clamp(15, 3600);
    feedZoom = (_p.getInt('feedZoom') ?? 1).clamp(0, 2);
    fdSort = _p.getString('fdSort') ?? 'best';
    droneLiveS = droneStaleS.toDouble();
    nodeIcon = _p.getString('nodeIcon') ?? 'skull';
    try {
      final j = jsonDecode(_p.getString('nodeIcons') ?? '{}');
      nodeIcons = j is Map ? {for (final e in j.entries) '${e.key}': '${e.value}'} : {};
    } catch (_) {
      nodeIcons = {};
    }
    try {
      final j = jsonDecode(_p.getString('droneHues') ?? '{}');
      droneHues = j is Map ? {for (final e in j.entries) if (e.value is num) '${e.key}': (e.value as num).toInt()} : {};
    } catch (_) {
      droneHues = {};
    }
    meColor = _p.getInt('meColor') ?? 0xFF4DA3FF;
    theme = _p.getString('theme') ?? 'SLATE';
    themeFollow = _p.getBool('themeFollow') ?? false;
    carMode = _p.getBool('carMode') ?? false;
    carWindows = _p.getStringList('carWindows') ?? const [];
    try {
      final j = jsonDecode(_p.getString('carRecons') ?? '{}');
      carRecons = j is Map ? {for (final e in j.entries) '${e.key}': e.value == true} : {};
    } catch (_) {
      carRecons = {};
    }
    tempF = _p.getBool('tempF') ?? true;
    vibrate = _p.getBool('vibrate') ?? true;
    notify = _p.getBool('notify') ?? true;
    alertSound = _p.getBool('alertSound') ?? true;
    sndHit = _p.getBool('sndHit') ?? true;
    sndFlock = _p.getBool('sndFlock') ?? true;
    sndPolice = _p.getBool('sndPolice') ?? true;
    sndGlasses = _p.getBool('sndGlasses') ?? true;
    sndTracker = _p.getBool('sndTracker') ?? true;
    sndFollow = _p.getBool('sndFollow') ?? true;
    sndMesh = _p.getBool('sndMesh') ?? false;
    sndWatch = _p.getBool('sndWatch') ?? true;
    sndDrone = _p.getBool('sndDrone') ?? true;
    sndNodeDown = _p.getBool('sndNodeDown') ?? false;
    sndNodeUp = _p.getBool('sndNodeUp') ?? false;
    proxBeep = _p.getBool('proxBeep') ?? true;
    sndMotion = _p.getBool('sndMotion') ?? false;
    alarmSound = _p.getBool('alarmSound') ?? false;
    senseTracker = _p.getBool('senseTracker') ?? false;
    volume = (_p.getInt('volume') ?? 80).clamp(20, 100);
    muted = (_p.getStringList('muted') ?? const []).toSet();
    dsOurs = (_p.getStringList('dsOurs') ?? const []).toSet();
    followLevel = (_p.getInt('followLevel') ?? 1).clamp(0, 2);
    followNodes = (_p.getInt('followNodes') ?? 1).clamp(0, 2);
    followPicked = (_p.getStringList('followPicked') ?? const []).toSet();
    followMine = (_p.getStringList('followMine') ?? const []).toSet();
    knownDevices = (_p.getStringList('knownDevices') ?? const []).toSet();
    quickSilence = _p.getBool('quickSilence') ?? false;
    preSilenceBoardBuzzer = _p.getBool('preSilenceBoardBuzzer');
    pendingBoardSilence = _p.getBool('pending_board_silence');
    followTell = _times(_p.getString('followTell')) ?? {...followTellFirst};
    followTellDev = _times(_p.getString('followTellDev')) ?? {};
    followTellAny = _p.getInt('followTellAny') ?? 0;
    nearRemindMin = switch (_p.getInt('nearRemindMin')) { final v? when nearRemindChoices.contains(v) => v, _ => 0 };
    try {
      final g = jsonDecode(_p.getString('wdGone') ?? '{}');
      wdGone = {if (g is Map) for (final e in g.entries) if (e.value is num) '${e.key}': (e.value as num).toDouble()};
    } catch (_) {
      wdGone = {};
    }
    try {
      final g = jsonDecode(_p.getString('capNames') ?? '{}');
      capNames = {if (g is Map) for (final e in g.entries) if (e.value is String) '${e.key}': e.value as String};
    } catch (_) {
      capNames = {};
    }
    droneHours = _p.getInt('droneHours') ?? 24;
    reconGps = const {'auto', 'phone', 'onboard'}.contains(_p.getString('reconGps')) ? _p.getString('reconGps')! : 'auto';
    source = _p.getString('source') ?? 'auto';
    bleId = _p.getString('bleId') ?? '';
    bleName = _p.getString('bleName') ?? '';
    // OUI-SPY Lite: no dashboard by default; enable USB and BLE directly on Android.
    useDash = false;
    useUsb = !usbHere ? false : (_desktop ? (_p.getBool(_usbKey) ?? false) : (_p.getBool('useUsb') ?? true));
    useBle = !_desktop && (_p.getBool('useBle') ?? true);
  }

  Future<void> save() async {
    await _p.setString('host', host.trim());
    await _p.setInt('port', port);
    if (token.trim() != _tokenKept) {
      _tokenKept = token.trim();
      await Secrets.write(_p, 'dash_token', _tokenKept, old: 'token');
    }
    await _p.setString('tileLayer', tileLayer);
    await _p.setBool('tilesOnline', tilesOnline);
    await _p.setBool('tilesFromDash', tilesFromDash);
    await _p.setString('meIcon', meIcon);
    await _p.setInt('droneStaleS', droneStaleS);
    await _p.setInt('feedZoom', feedZoom);
    await _p.setString('fdSort', fdSort);
    droneLiveS = droneStaleS.toDouble();
    await _p.setString('nodeIcon', nodeIcon);
    await _p.setString('nodeIcons', jsonEncode(nodeIcons));
    await _p.setString('droneHues', jsonEncode(droneHues));
    await _p.setInt('meColor', meColor);
    await _p.setString('theme', theme);
    await _p.setBool('themeFollow', themeFollow);
    await _p.setBool('carMode', carMode);
    await _p.setStringList('carWindows', carWindows);
    await _p.setString('carRecons', jsonEncode(carRecons));
    await _p.setBool('tempF', tempF);
    await _p.setBool('vibrate', vibrate);
    await _p.setBool('notify', notify);
    await _p.setBool('alertSound', alertSound);
    await _p.setBool('sndHit', sndHit);
    await _p.setBool('sndFlock', sndFlock);
    await _p.setBool('sndPolice', sndPolice);
    await _p.setBool('sndGlasses', sndGlasses);
    await _p.setBool('sndTracker', sndTracker);
    await _p.setBool('sndFollow', sndFollow);
    await _p.setBool('sndMesh', sndMesh);
    await _p.setBool('sndWatch', sndWatch);
    await _p.setBool('sndDrone', sndDrone);
    await _p.setBool('sndNodeDown', sndNodeDown);
    await _p.setBool('sndNodeUp', sndNodeUp);
    await _p.setBool('proxBeep', proxBeep);
    await _p.setBool('sndMotion', sndMotion);
    await _p.setBool('alarmSound', alarmSound);
    await _p.setBool('senseTracker', senseTracker);
    await _p.setInt('volume', volume);
    await _p.setStringList('muted', muted.toList());
    await _p.setStringList('dsOurs', dsOurs.toList());
    await _p.setInt('followLevel', followLevel);
    await _p.setInt('followNodes', followNodes);
    await _p.setStringList('followPicked', followPicked.toList());
    await _p.setStringList('followMine', followMine.toList());
    await _p.setStringList('knownDevices', knownDevices.toList());
    await _p.setBool('quickSilence', quickSilence);
    if (preSilenceBoardBuzzer == null) {
      await _p.remove('preSilenceBoardBuzzer');
    } else {
      await _p.setBool('preSilenceBoardBuzzer', preSilenceBoardBuzzer!);
    }
    if (pendingBoardSilence == null) {
      await _p.remove('pending_board_silence');
    } else {
      await _p.setBool('pending_board_silence', pendingBoardSilence!);
    }
    await _p.setString('followTell', jsonEncode(followTell));
    await _p.setString('followTellDev', jsonEncode(followTellDev));
    await _p.setInt('followTellAny', followTellAny);
    await _p.setInt('nearRemindMin', nearRemindMin);
    await _p.setString('wdGone', jsonEncode(wdGone));
    await _p.setString('capNames', jsonEncode(capNames));
    await _p.setInt('droneHours', droneHours);
    await _p.setString('reconGps', reconGps);
    await _p.setString('source', source);
    await _p.setString('bleId', bleId);
    await _p.setString('bleName', bleName);
    await _p.remove('bleAuto'); // the automatic of older builds: gone
    await _p.setBool('useDash', useDash);
    await _p.setBool(_usbKey, useUsb);
    await _p.setBool('useBle', useBle);
    notifyListeners();
  }
}

String get _usbKey => _desktop ? 'useUsbDesk' : 'useUsb';

/// A desktop build (the Mac app): Bluetooth to a board off at launch, linking only when asked
/// ([Settings.useBle]).
bool get _desktop => switch (defaultTargetPlatform) {
  TargetPlatform.macOS || TargetPlatform.windows || TargetPlatform.linux => true,
  _ => false,
};
