// The BlueMark DroneScout Bridge (the ds110 and its kin) over Bluetooth, heard by the phone or
// computer itself, with or without a board. In its default mode (wireless relay) the bridge hears
// drones' Remote ID (Wi-Fi beacon and NAN, on 5.8 GHz too on the ds110; Bluetooth legacy and 5
// long range) and says each drone again as Bluetooth legacy Remote ID, at -24 dBm unless set
// louder: a phone within about 25 m hears it. No pairing and no link: the app listens for those
// adverts while its listening is on (Sensors > BLUETOOTH, its row), decodes them (odid.dart), and
// the drones in them are the app's drones: on the maps, in the Drones tab and its alerts, kept
// with the rest. A drone a board hears too is one drone, by its ID (drone_links.dart).
//
// What the bridge adds when set to (its own page on its Wi-Fi, 192.168.50.1, from its button):
//  - "Insert self ID message": a Self ID of its own among each drone's, "DS WIFI B -67 dBm
//    drone": how it heard the drone and how loud, "drone" or "addon" ("grounded" with no fix);
//    "non-compl 2 DS WIB -67" when its basic checks of the drone's Remote ID found errors (a beta
//    of BlueMark's). Taken here as the bridge's note on the drone, never as its description.
//  - "Relay ping": the bridge itself as a drone, "DroneScout Bridge" or its own label, to show it
//    is on. Taken here as the bridge heard, never as a drone.
// Every Bluetooth Remote ID advert heard counts: a drone sending Bluetooth legacy Remote ID near
// enough is heard without the bridge too (its radio: Bluetooth, on this phone).
// BlueMark's manual (v1.7, October 2026): https://download.bluemark.io/ds_bridge.pdf
//
// The scan: flutter_reactive_ble runs one at a time, and a scan started elsewhere in the app (the
// board link looking for its board, a Radiacode being found) ends this one; it starts again
// [DroneScout.againAfter] later, when those are done.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../main.dart' show App;
import 'ble_io.dart';
import 'ble_link.dart' show bleHere, blePermission, bleStatus;
import 'drone_links.dart';
import 'local_mesh.dart' show LocalMesh;
import 'model.dart' show droneLiveS;
import 'odid.dart';
import 'steady.dart';
import 'store.dart';

/// Remote ID's service data UUID (0xFFFA), as every platform's scan may give it.
final odidUuid = Uuid.parse('fffa').expanded;

/// What the bridge says of a drone it relays, in the Self ID it puts among the drone's own ("Insert
/// self ID message"): "DS WIFI B -67 dBm drone", "DS BT5 -80 dBm addon", "DS WIFI B -67 grounded"
/// (no fix), "non-compl 2 DS WIB -67" (its checks found 2 errors).
class DsNote {
  const DsNote({required this.radio, this.rssi, this.kind = '', this.errors});

  /// How it heard the drone: 'wifi' (beacon), 'nan', 'ble5' (Bluetooth 5 long range), 'ble'
  /// (legacy), else as it wrote it.
  final String radio;

  /// How loud it heard the drone, dBm.
  final int? rssi;

  /// 'drone', 'addon' or 'grounded'; '' when not said.
  final String kind;

  /// Errors its basic checks found in the drone's Remote ID; null when it found none.
  final int? errors;

  static final _re = RegExp(r'^\s*(?:non-?compl\S*\s+(\d+)\s+)?DS\s+(.*?)\s*(-\d{1,3})\s*(?:dBm)?\s*([A-Za-z-]*)\s*$', caseSensitive: false);

  /// [text]'s note; null for any other text (the drone's own description).
  static DsNote? parse(String text) {
    final m = _re.firstMatch(text);
    if (m == null) return null;
    final k = (m[4] ?? '').toLowerCase();
    return DsNote(
      radio: radioOf(m[2] ?? ''),
      rssi: int.tryParse(m[3]!),
      // (the 23 characters may cut the last word short)
      kind: k.startsWith('dr') ? 'drone' : (k.startsWith('ad') ? 'addon' : (k.startsWith('gr') ? 'grounded' : '')),
      errors: m[1] == null ? null : int.tryParse(m[1]!),
    );
  }

  /// The radio as the note writes it ("WIFI B", "WIB", "BT5"), as the app names radios.
  static String radioOf(String r) {
    final k = r.toUpperCase().replaceAll(RegExp(r'[\s_-]'), '');
    return switch (k) {
      'WIFIB' || 'WIB' || 'WIFI' || 'WIFIBEACON' || 'BEACON' => 'wifi',
      'WIFIN' || 'WIN' || 'NAN' || 'WIFINAN' => 'nan',
      'BT5' || 'BT5LR' || 'BTLR' || 'BLELR' || 'LR' => 'ble5',
      'BT4' || 'BT' || 'BLE' || 'BTL' || 'BLUETOOTH' => 'ble',
      _ => r.trim(),
    };
  }
}

/// One address the phone hears Remote ID adverts from: a drone (the bridge's relay of it, or the
/// drone itself), or the bridge's ping.
class DsDrone {
  DsDrone(this.addr, this.firstAt) : lastAt = firstAt;
  final String addr;
  final DateTime firstAt;
  DateTime lastAt;
  final odid = OdidDrone();

  /// The bridge's note on it; null when none came (the bridge not set to, or the drone heard
  /// directly).
  DsNote? note;

  /// The bridge's own ping, not a drone.
  bool ping = false;

  /// How loud the phone hears its adverts, dBm.
  int rssi = -100;

  /// The app's drone it is (its address, or the drone a board heard first); '' until shown.
  String home = '';
  int _pubMs = 0;
  bool _news = false;

  /// What the app calls it: its ID, else its address.
  String get label => odid.id.isNotEmpty ? odid.id : addr;
}

class DroneScout extends ChangeNotifier {
  DroneScout._();
  static DroneScout? _i;
  static DroneScout get I => _i ??= DroneScout._();

  /// Tests: a fresh one (the scan of the old one let go).
  @visibleForTesting
  static void reset() {
    _i?._halt();
    _i = null;
  }

  /// A scan ended by another one starts again this much later (tests shorten it).
  static Duration againAfter = const Duration(seconds: 10);

  /// Listening is switched on (kept on this device).
  bool on = false;

  /// The scan runs now.
  bool listening = false;

  /// Why it can't listen now; '' when it can.
  String error = '';

  /// The bridge last heard: its ping, or a drone with its note.
  DateTime? bridgeAt;

  /// How loud the phone heard the bridge then, dBm.
  int? bridgeRssi;

  /// The bridge's own label, from its ping (Relay ping label); '' when none heard.
  String bridgeLabel = '';

  /// When each bridge's ping was last heard, by its address (ours: ds_ours.dart).
  final bridgeSeen = <String, DateTime>{};

  /// Every address heard, by address (a drone a bridge relays: by the address made from its ID,
  /// dsRelayAddr).
  final heard = <String, DsDrone>{};

  /// The bridges heard, by their address: whose their messages are now (their last Basic ID): the
  /// ping's (null) or a drone's (the address it is kept under). A bridge sends its ping and every
  /// drone it relays from its one address, each drone's messages after its Basic ID.
  final _relays = <String, String?>{};

  static const _key = 'dronescout_on';
  bool _loaded = false;
  StreamSubscription<DiscoveredDevice>? _sub;
  Timer? _again, _notify;
  int _gen = 0;

  /// The drones heard within [droneLiveS] of [t] (the bridge's ping aside), the latest first.
  List<DsDrone> dronesAt(DateTime t) => [
    for (final d in heard.values)
      if (!d.ping && d.home.isNotEmpty && t.difference(d.lastAt).inMilliseconds < droneLiveS * 1000) d,
  ]..sort((a, b) => b.lastAt.compareTo(a.lastAt));

  /// The bridge heard in the last 30 s before [t].
  bool bridgeOnAt(DateTime t) => bridgeAt != null && t.difference(bridgeAt!) < const Duration(seconds: 30);

  /// Listening as it was last left: at launch (main.dart), and as its row is shown.
  Future<void> open() async {
    if (_loaded) return;
    _loaded = true;
    try {
      on = (await SharedPreferences.getInstance()).getBool(_key) ?? false;
    } catch (_) {}
    if (on) await _listen();
    notifyListeners();
  }

  /// Listening switched on or off, kept.
  Future<void> setOn(bool v) async {
    _loaded = true;
    on = v;
    try {
      await (await SharedPreferences.getInstance()).setBool(_key, v);
    } catch (_) {}
    if (v) {
      error = '';
      await _listen();
    } else {
      _halt();
      error = '';
    }
    notifyListeners();
  }

  void _halt() {
    _gen++;
    _again?.cancel();
    _again = null;
    _notify?.cancel();
    _notify = null;
    final s = _sub;
    _sub = null;
    listening = false;
    if (s != null) unawaited(s.cancel().catchError((Object _) {}));
  }

  /// Why Bluetooth can't be used now; '' when it can (as the Radiacode asks).
  Future<String> _blocked() async {
    if (!bleHere) return 'This build has no Bluetooth';
    if (!await blePermission()) return 'Allow the app to use Bluetooth (Nearby devices)';
    final s = await bleStatus();
    if (s == BleStatus.poweredOff) return 'Bluetooth is off';
    if (s == BleStatus.unauthorized) return 'Allow the app to use Bluetooth';
    return '';
  }

  Future<void> _listen() async {
    if (!on || _sub != null) return;
    _again?.cancel();
    _again = null;
    final gen = ++_gen;
    final why = await _blocked();
    if (gen != _gen || !on || _sub != null) return;
    if (why.isNotEmpty) {
      error = why;
      listening = false;
      notifyListeners();
      return _later();
    }
    error = '';
    listening = true;
    notifyListeners();
    _sub = BleIo.I
        .scanForDevices(withServices: const [], scanMode: ScanMode.lowLatency, requireLocationServicesEnabled: false)
        .listen(
          (d) {
            if (gen == _gen) advert(d);
          },
          onError: (Object e) {
            if (gen != _gen) return;
            error = "Couldn't listen ($e)";
            _ended();
          },
          onDone: () {
            if (gen == _gen) _ended();
          },
          cancelOnError: true,
        );
  }

  /// The scan ended (another one started, Bluetooth went off): again later, while still on.
  void _ended() {
    _sub = null;
    listening = false;
    notifyListeners();
    _later();
  }

  void _later() {
    if (!on) return;
    _again?.cancel();
    _again = Timer(againAfter, () {
      _again = null;
      unawaited(_listen());
    });
  }

  /// The page and the row follow at most every 0.4 s, not every advert.
  void _soon() => _notify ??= Timer(const Duration(milliseconds: 400), () {
    _notify = null;
    notifyListeners();
  });

  /// An advert heard: a Remote ID one's message taken in.
  void advert(DiscoveredDevice d, [DateTime? at]) {
    for (final e in d.serviceData.entries) {
      if (e.key.expanded != odidUuid) continue;
      final msg = odidInServiceData(e.value);
      if (msg != null) hear(d.id, d.rssi, msg, at ?? timeNow());
      return;
    }
  }

  /// One Remote ID message ([msg]) from address [addr], heard at [rssi] at [t].
  void hear(String addr, int rssi, List<int> msg, DateTime t) {
    var a = addr.toUpperCase();
    // a bridge's ping (its Basic ID its name): the bridge, never a drone; its address a bridge's
    // from then on, the messages after each Basic ID from it that one's
    final id = odidBasicIdIn(msg);
    if (id != null && dsPing(id)) {
      if (!_relays.containsKey(a)) {
        // shown as a drone before (a drone it relays heard before its ping): a drone no more
        // here, that drone kept under its own address from its next Basic ID on
        final was = heard.remove(a);
        if (was != null && was.home.isNotEmpty) _unshow(was);
      }
      _relays[a] = null;
      bridgeSeen[a] = t;
      _bridge(t, rssi);
      return _soon();
    }
    if (_relays.containsKey(a)) {
      if (id != null) _relays[a] = dsRelayAddr(id);
      final cur = _relays[a];
      if (cur == null) {
        // the ping's: its label (Relay ping label), when it sends one
        final text = odidSelfIdText(msg);
        if (text != null && text.isNotEmpty && DsNote.parse(text) == null && !dsPing(text)) bridgeLabel = text;
        bridgeSeen[a] = t;
        _bridge(t, rssi);
        return _soon();
      }
      a = cur;
    }
    var s = heard[a];
    if (s == null) {
      _prune(t);
      s = heard[a] = DsDrone(a, t);
    }
    s.lastAt = t;
    s.rssi = rssi;
    final self = odidSelfIdText(msg);
    final note = self == null ? null : DsNote.parse(self);
    final text = self ?? odidBasicIdText(msg);
    if (note != null) {
      s.note = note;
      _bridge(t, rssi);
    } else if (text != null && dsPing(text)) {
      s.ping = true;
    }
    // the bridge's note is not the drone's description
    final news = note == null && s.odid.add(msg);
    if (s.ping) {
      // its label (Relay ping label): its own text beside the bridge's name, in whichever order
      // the two came
      final o = s.odid;
      if (o.hasSelf && o.desc.isNotEmpty && !dsPing(o.desc)) bridgeLabel = o.desc;
      _bridge(t, rssi);
      // (shown as a drone before its name came)
      if (s.home.isNotEmpty) _unshow(s);
      return _soon();
    }
    // shown once it has said who it is and something more (the ping names itself within that)
    final o = s.odid;
    if (o.hasBasic && (o.hasSelf || s.note != null || o.hasLoc && t.difference(s.firstAt) >= const Duration(seconds: 2))) {
      _show(s, news, t);
    }
    _soon();
  }

  void _bridge(DateTime t, int rssi) {
    bridgeAt = t;
    bridgeRssi = rssi;
  }

  /// Addresses not heard for 10 minutes forgotten (their drones stay in the app).
  void _prune(DateTime t) {
    if (heard.length < 32) return;
    heard.removeWhere((_, d) => t.difference(d.lastAt) > const Duration(minutes: 10));
  }

  /// [s] was shown as a drone before it said it is the bridge: a drone no more, nor kept as one.
  void _unshow(DsDrone s) {
    final m = App.I.m;
    if (s.home == s.addr) {
      LocalMesh.phoneOf(m).forgetDrone(s.home);
      m.drones.remove(s.home);
    }
    s.home = '';
    m.changed();
  }

  /// [s] into the app's drones as a board's RID line goes (local_mesh.dart phoneRid): what it
  /// said, its fixes on the drone's one track in their place by its own time beside the boards'
  /// reports of it, kept in the phone's drone log. News (a new fix, an ID or text it had not sent)
  /// goes at most every 0.4 s, the rest every 2 s.
  void _show(DsDrone s, bool news, DateTime t) {
    final ms = t.millisecondsSinceEpoch;
    s._news = s._news || news || s.home.isEmpty;
    if (!(s._news && ms - s._pubMs >= 400) && ms - s._pubMs < 2000) return;
    s._news = false;
    s._pubMs = ms;
    final m = App.I.m, mesh = LocalMesh.phoneOf(m), note = s.note;
    final r = <String, Object?>{
      ...s.odid.line(),
      // the drone's signal: as the bridge heard it when it says (the phone hears the bridge),
      // else as the phone hears its adverts
      'rssi': note?.rssi ?? s.rssi,
      // the bridge's note: how it heard the drone, how loud, what its checks found
      'via': note?.radio,
      'vrssi': note?.rssi,
      'vkind': note?.kind,
      'verr': note?.errors,
      // how loud the phone hears these adverts
      'prssi': s.rssi,
    }..removeWhere((_, v) => v == null || v == '');
    _homeFor(mesh.store, s.addr, '${r['id'] ?? ''}', r['idt'], m.now);
    mesh.phoneRid(s.addr, r);
    s.home = mesh.store.droneHome(s.addr);
  }

  /// The app's drone [addr] is: one it was linked to before, or once its ID ([id], type [idt])
  /// names an aircraft already known under another address (a board heard it on its own radio),
  /// that one, [addr] linked to it (drone_links.dart); else [addr].
  String _homeFor(MeshStore st, String addr, String id, Object? idt, double now) {
    final m = App.I.m;
    final home = st.droneHome(addr);
    if (home != addr) {
      m.droneLinks[addr] = home;
      return home;
    }
    if (!idNamesOne(id, idt)) return addr;
    for (final d in m.drones.values.toList()) {
      if (d.mac == addr || st.droneHome(d.mac) != d.mac || !sameAircraft(id, idt, d.serial, d.raw['idt'])) continue;
      st.droneLink(d.mac, addr, 'phone', now);
      m.droneLinks[addr] = d.mac;
      m.drones.remove(addr);
      return d.mac;
    }
    return addr;
  }
}
