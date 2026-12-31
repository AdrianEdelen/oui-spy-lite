// Live copy of the dashboard's state, mirroring tab5-dashboard/src/model.*. Every source
// (the dashboard today; a USB or BLE node later, see docs/PHASE2.md) feeds it through the
// same ingest_* calls, and the views only ever read it.
import 'mesh_pluto.dart';
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'det_kinds.dart';
import 'hunt_echo.dart';
import 'mesh_sensors.dart';
import 'steady.dart';

export 'mesh_sensors.dart' show MeshSensor, SensePerson;
export 'steady.dart' show clockNow, timeNow, toCome, past;

const targetLiveS = 60.0; // server SEEN_WINDOW: "heard lately"
const targetKeepS = 600.0; // drop a target this long after it was last heard
/// The stale-out: a drone heard within this long is live (on the maps, its track drawn);
/// longer, it leaves (History shows it). Settings > Map > Drone stale-out (settings.dart).
double droneLiveS = 60.0;

/// A drone flew a stretch unseen when no fix of it came for this long (s): the maps dot the
/// stretch (the straight line there is a guess), as the Recon's own map does (dash_track.h).
const droneUnseenS = 10.0;
const maxDets = 2000;
const nodeSilentS = 90.0;
/// A device alerts again (a filter hit or a watched one) once it has gone this long unheard: the
/// board reports a device it has not seen for 5 minutes as a new detection (rb_mesh.cpp
/// seenClass), and keeps one in view to signal updates every 10 s, so each time the board calls
/// it new it alerts, and a second node reporting the same device a moment later does not.
const watchGapS = 60.0;
const nodeEventGapS = 30.0; // a node flapping on the mesh: one down / back event per 30 s (the Tab5's rule)

double _d(Object? v, [double def = 0]) => v is num ? v.toDouble() : def;
double? _dn(Object? v) => v is num ? v.toDouble() : null;
int? _in(Object? v) => v is num ? v.round() : null;
String _s(Object? v) => v is String ? v : (v == null ? '' : '$v');

class Seen {
  Seen(this.node, this.rssi, this.age);
  final String node;
  final int rssi;
  final double age;
  static List<Seen> list(Object? o) {
    if (o is! List) return [];
    return [
      for (final e in o)
        if (e is List && e.length > 1 && _in(e[1]) != null) Seen(_s(e[0]), _in(e[1])!, _d(e.length > 2 ? e[2] : 0)), // no RSSI: not a reading
    ];
  }
}

class Det {
  Det.fromJson(Map<String, dynamic> o)
    : id = _in(o['id']) ?? 0,
      ts = _d(o['ts']),
      node = _s(o['node']),
      mac = _s(o['mac']).toUpperCase(),
      descr = _s(o['descr']),
      alias = _s(o['alias']),
      type = _s(o['type']),
      // someone a mesh sensor caught is the sensor's, whatever radio a line or a stored row says
      // (the boards print them as Bluetooth; an app before mesh sensors stored them so)
      dom = isSensed(_s(o['type'])) ? 'sense' : _s(o['dom']),
      closest = _s(o['closest']),
      name = _s(o['name']),
      group = _s(o['group']),
      source = _s(o['source']),
      match = _s(o['match']),
      rssi = _in(o['rssi']),
      isNew = o['is_new'] == true || o['is_new'] == 1,
      seen = Seen.list(o['seen_by']);
  final int id;
  final double ts;
  final String node, mac, descr, alias, type, dom, closest, name, group, source;

  /// What matched, as the board reports it: the OUI, company ID or service UUID, company data
  /// ("004C:121910/FFFF3", cut to the mesh's 17 characters), a 128-bit UUID's first 17 digits.
  final String match;
  final int? rssi;
  final bool isNew;
  final List<Seen> seen;
}

class Target {
  Target(this.mac);
  final String mac;
  String name = '', descr = '', type = '', dom = '';

  /// What its filter matched (Det.match): what says a tracker or a Meshtastic node (det_kinds.dart).
  String match = '';
  double first = 0, last = 0;
  int hits = 0;
  List<Seen> seen = [];
  Map<String, dynamic>? info;
  // Triangulated fix from the dashboard (tri.py).
  bool triOk = false, triRough = false;
  double triLat = 0, triLon = 0, triErr = 0, triTs = 0;

  /// The placed nodes the phone's last try at a fix had readings from (in the window), and
  /// when it tried, fix or not: the device page says why there is none.
  List<String> triHeard = const [];
  double triHeardTs = 0;
  /// The strongest reading heard in the last 5 s (seen_by keeps each node's latest for 60 s,
  /// so its first entry can be a node that lost the device long ago); else the freshest.
  int? get best {
    if (seen.isEmpty) return null;
    final fresh = seen.where((s) => s.age < 5).toList();
    if (fresh.isNotEmpty) return fresh.map((s) => s.rssi).reduce(math.max);
    return (seen.toList()..sort((a, b) => a.age.compareTo(b.age))).first.rssi;
  }
}

class FleetNode {
  FleetNode(this.raw);
  final Map<String, dynamic> raw;
  String get id => _s(raw['id']);
  String get alias => _s(raw['alias']);
  String get label => alias.isNotEmpty ? alias : id;
  String get role => _s(raw['role']);
  // The dashboard can keep a node "online" after its link to the fleet went quiet (the
  // home's serial gone): a node unheard for longer than the relay timeout is silent.
  bool get flagOnline => raw['online'] == true;
  /// Heard by the connection that reported it (its own truth, whatever the phone's link).
  bool get heard => flagOnline && age < nodeSilentS;
  /// False when the connection that reported it is down: with nothing connected, no node
  /// is online, whatever the last fleet said.
  bool linked = true;
  bool get online => linked && heard;
  bool get silent => flagOnline && age >= nodeSilentS;
  bool get isHome => raw['is_home'] == true;
  int? get rssi => _in(raw['rssi']);
  double get age => _d(raw['age']);
  double get since => _d(raw['since']);
  int? get hue => _in(raw['color']);
  Object? get filtersFresh => raw['filters_fresh'];
  Map<String, dynamic> get cfg => (raw['cfg'] as Map?)?.cast<String, dynamic>() ?? const {};
  Map<String, dynamic> get ota => (raw['ota'] as Map?)?.cast<String, dynamic>() ?? const {};
  Map<String, dynamic> get tlm => (raw['tlm'] as Map?)?.cast<String, dynamic>() ?? const {};
  double? get lat => _dn(raw['lat']);
  double? get lon => _dn(raw['lon']);
  bool get hasPos => lat != null && lon != null;
  String get fw => _s(cfg['fw']);
  int? get lrssi => _in(cfg['lrssi']);
  int? get filters => _in(cfg['filters']);
  int? get peers => _in(cfg['peers']);
  int? get ch => _in(cfg['ch']);
  int? get up => _in(cfg['up']);
  int? get heap => _in(cfg['heap']);
  int? get buzzer => _in(cfg['buzzer']);
  int? get led => _in(cfg['led']);

  /// The power-on fanfare and ready jingle (RST "boot"; null from firmware that has none).
  int? get boot => _in(cfg['boot']);
  List<Seen> get nbr => Seen.list(cfg['nbr']);

  /// Its mesh sensor's frames (SENSE) were heard: a sensor node, before any status of its own
  /// says so (a sensor node sends its status to a home only).
  bool sensed = false;

  /// What it runs, from the build stamp's last letter (as the dashboard and the Tab5 do).
  String get kind {
    final f = fw;
    if (f.isEmpty) return sensed ? 'sensor' : 'detector';
    return switch (f[f.length - 1]) {
      'W' => 'wardriver',
      'Y' => 'wardriver gps',
      'S' => 'sky-spy',
      'G' => 'gps',
      'R' => 'recon',
      'U' => 'OUI SPY', // the OUI SPY board on the Recon's firmware (every Unified Blue mode)
      'M' => 'mesh detect', // the same with a Meshtastic link (its LoRa bridge)
      'L' => 'mesh link',
      'N' => 'sensor', // a mesh sensor node (firmware sensor-node/: the mmWave radar kit)
      _ => 'detector',
    };
  }

  /// A mesh sensor node (its build stamp ends in N).
  bool get isSensor => kind == 'sensor';

  /// Which way it faces, degrees from true north (a sensor aimed from its card), null unset.
  double? get aim {
    final a = _dn(raw['aim']);
    return a == null || !a.isFinite ? null : a % 360;
  }
}

/// Conn.device for a board's firmware kind.
String deviceOfKind(String k) => switch (k) {
  'reconblue' => 'recon',
  'meshlink' => 'meshlink',
  _ => 'ouispy',
};

class Drone {
  Drone(this.raw);
  Map<String, dynamic> raw;
  String get mac => _s(raw['mac']).toUpperCase();
  String get alias => _s(raw['alias']);
  String get serial => _s(raw['id']);
  String get op => _s(raw['op']);
  String get desc => _s(raw['desc']);
  String get ua => _s(raw['ua_type']);
  String get status => _s(raw['status']);
  String get tag => _s(raw['tag']).isEmpty ? 'unknown' : _s(raw['tag']);
  String get src => _s(raw['src']);
  String get closest => _s(raw['closest'] ?? raw['node']);
  String get vendor => _s(raw['vendor']);
  String get notes => _s(raw['notes']);

  /// Its other addresses, the same drone heard on other radios with the same ID (its Bluetooth
  /// Remote ID, its Wi-Fi beacon, a network named `RID-<serial>`; drone_links.dart): (MAC, the
  /// radio as the boards say it: 'ble', 'wifi', 'nan', 'skyspy'...).
  List<(String, String)> get links => [
    for (final l in (raw['links'] is List ? raw['links'] as List : const []))
      if (l is Map) (_s(l['mac']).toUpperCase(), _s(l['src'])),
  ];

  /// [mac] is this drone: its own address or one of its links.
  bool isAt(String mac) {
    final k = mac.toUpperCase();
    return k == this.mac || links.any((l) => l.$1 == k);
  }

  /// Your name for it, else its make and model (FAA), else its serial, else its MAC.
  String get label => alias.isNotEmpty ? alias : (maker.isNotEmpty ? maker : (serial.isNotEmpty ? serial : mac));
  double? get lat => _dn(raw['lat']);
  double? get lon => _dn(raw['lon']);
  double? get plat => _dn(raw['plat']);
  double? get plon => _dn(raw['plon']);
  double? get alt => _dn(raw['alt']);
  double? get hagl => _dn(raw['hagl']);
  double? get spd => _dn(raw['spd']);
  double? get vspd => _dn(raw['vspd']);
  double? get hdg => _dn(raw['hdg']);
  int? get rssi => _in(raw['rssi']);
  int? get pilotDist => _in(raw['pilot_dist_m']);
  double get first => _d(raw['first']);
  double get last => _d(raw['last']);
  int get reports => _in(raw['reports'] ?? raw['n']) ?? 0;
  bool get hasPos => lat != null && lon != null && !(lat == 0 && lon == 0);
  bool get hasPilot => plat != null && plon != null && !(plat == 0 && plon == 0);

  /// [[ts, lat, lon], ...] or [[lat, lon], ...]: points only.
  List<List<double>> _pts(Object? o) {
    if (o is! List) return [];
    final out = <List<double>>[];
    for (final p in o) {
      if (p is! List || p.length < 2) continue;
      final n = p.map((e) => _d(e)).toList();
      out.add(n.length >= 3 ? [n[1], n[2]] : [n[0], n[1]]);
    }
    return out;
  }

  List<List<double>> get track => _pts(raw['track'] ?? raw['rtrack']);
  List<List<double>> get ptrack => _pts(raw['ptrack']);

  /// Where the phone's own board first heard this flight from (the car, on a drive) and where
  /// the drone was then (local_mesh.dart _rid): the maps mark that spot as heard from, never
  /// with the drone's picture (the drone was not there).
  ({double ts, double lat, double lon, double? dlat, double? dlon})? get heard {
    final h = raw['heard'];
    if (h is! List || h.length < 3) return null;
    double? at(int i) => i < h.length && h[i] is num ? (h[i] as num).toDouble() : null;
    final ts = at(0), lat = at(1), lon = at(2);
    if (ts == null || lat == null || lon == null || (lat == 0 && lon == 0)) return null;
    return (ts: ts, lat: lat, lon: lon, dlat: at(3), dlon: at(4));
  }

  /// FAA registry make + model for its serial, when the dashboard looked it up.
  String get maker {
    final items = (((raw['faa'] as Map?)?['data'] as Map?)?['items'] as List?);
    if (items == null || items.isEmpty) return '';
    final i = items.first as Map;
    return '${_s(i['makeName'])} ${_s(i['modelName'])}'.trim();
  }
}

class Flight {
  Flight(Map<String, dynamic> o)
    : start = _d(o['start']),
      end = _d(o['end']),
      reports = _in(o['reports']) ?? 0,
      maxH = _dn(o['max_hagl']),
      agl = o['agl'] == true,
      maxSpd = _dn(o['max_spd']),
      dist = _in(o['dist_m']),
      pilotMax = _in(o['pilot_max_m']),
      pilot = (o['pilot'] is List) ? (o['pilot'] as List).map((e) => _d(e)).toList() : null,
      track = [
        for (final p in (o['track'] as List? ?? const []))
          if (p is List) p.map((e) => _d(e)).toList(),
      ],
      ptrack = [
        for (final p in (o['ptrack'] as List? ?? const []))
          if (p is List) p.map((e) => _d(e)).toList(),
      ];
  final double start, end;
  final int reports;
  final double? maxH, maxSpd;
  final bool agl;
  final int? dist, pilotMax;
  final List<double>? pilot;
  final List<List<double>> track, ptrack;
}

class Mark {
  Mark(this.raw);
  final Map<String, dynamic> raw;
  String get id => _s(raw['id']);
  String get kind => _s(raw['kind']);
  String get name => _s(raw['name']);
  String get icon => _s(raw['icon']);
  int? get hue => _in(raw['hue']);
  double? get lat => _dn(raw['lat']);
  double? get lon => _dn(raw['lon']);
  List<List<double>> get pts => [
    for (final p in (raw['pts'] as List? ?? const []))
      if (p is List && p.length >= 2) [_d(p[0]), _d(p[1])],
  ];
}

/// A filter hit the board reported as a new detection (or a device on the phone's watch list).
class Alert {
  Alert(this.det, {this.watch, KindOf? kind, this.follow, this.stay}) : kind = kind ?? detKind(det);
  final Det det;

  /// The watch-list rule it matched (watch.dart), or null.
  final String? watch;

  /// A tracker or a Meshtastic node (det_kinds.dart), or null for any other filter hit.
  final KindOf? kind;

  /// It began following us (follow.dart): how far and how long it came with us, in a few words;
  /// null for any other alert.
  final String? follow;

  /// It stayed around as long as its time says (follow.dart): how long and where, in a few words;
  /// null for any other alert.
  final String? stay;

  /// Why it alerted, in a few words.
  String get why => follow != null
      ? 'following you: $follow'
      : stay != null
      ? 'staying around: $stay'
      : watch != null
      ? 'watch list: $watch'
      : switch (kind?.kind) {
          DetKind.flock || DetKind.police || DetKind.glasses || DetKind.drone => kind!.what,
          DetKind.tracker => 'tracker: ${kind!.what}',
          DetKind.meshtastic => kind!.what,
          DetKind.person => 'presence, by radar',
          DetKind.sensor => kind!.what,
          null => 'signature hit',
        };
}

enum MeshEventKind { drone, nodeDown, nodeUp, lostNode, geofence }

/// Something about the fleet the phone tells you about (alerts.dart: a sound, a notification).
class MeshEvent {
  MeshEvent(this.kind, this.id, this.title, this.body, {this.data = const {}});
  final MeshEventKind kind;
  final String id; // a drone's MAC or a node's ID
  final String title, body;

  /// What it was, for a connector (home_assistant.dart): an FPV find's channel, frequency and
  /// signal, a node's ID, a geofence crossing's area and direction. Kept in memory only.
  final Map<String, Object?> data;
}

/// The drones window: hours back (1/4/8/24), all time (-1), or a span (0).
class DroneWindow {
  const DroneWindow.hours(this.hours) : since = 0, until = 0;
  const DroneWindow.all() : hours = -1, since = 0, until = 0;
  const DroneWindow.span(this.since, this.until) : hours = 0;
  final int hours;
  final double since, until;
  String get query => hours < 0
      ? 'since=0'
      : hours > 0
      ? 'hours=$hours'
      : until > 0
      ? 'since=${since.round()}&until=${until.round()}'
      : 'since=${since.round()}';
  bool contains(double t, double now) {
    if (hours < 0) return true;
    if (hours > 0) return t >= now - hours * 3600;
    return t >= since && (until <= 0 || t <= until);
  }
}

enum Link { off, connecting, up, refused }

/// One connection's own state: the dashboard ('dash'), a board on USB ('usb') or one over
/// Bluetooth ('ble'). Several can run at once; the model's link fields sum them up.
class Conn {
  Conn(this.m, this.key);
  final Model m;
  final String key;
  Link _link = Link.off;
  String _error = '', _target = '', _mode = '';
  bool homeAlive = true;
  Link get link => _link;
  set link(Link v) {
    final was = up;
    _link = v;
    // its nodes count as online only while it is up
    if (was != up) m._mergeFleets(true);
    // a board's link (USB or Bluetooth) come up: a new session for the map's Detections
    if (!was && up && (key == 'usb' || key == 'ble')) m.boardSince = clockNow();
    m._sumConns();
  }

  String get lastError => _error;
  set lastError(String v) {
    _error = v;
    m._sumConns();
  }

  String get target => _target;
  set target(String v) {
    _target = v;
    m._sumConns();
  }

  String get mode => _mode;
  set mode(String v) {
    _mode = v;
    m._sumConns();
  }

  /// What is on the far end of a board connection: 'ouispy' (an OUI-SPY mesh board),
  /// 'meshlink' (an OUI-SPY mesh link: the phone's own node, Bluetooth + mesh, no scanning)
  /// or 'recon' (an OUI-SPY Recon); '' until the board says.
  String _device = '';
  String get device => _device;
  set device(String v) {
    if (_device == v) return;
    _device = v;
    m._sumConns();
  }

  /// How it reads under the header and in Settings: DASHBOARD, OUI-SPY · USB, RECON · BLUETOOTH.
  String get title {
    final via = switch (key) {
      'usb' => 'USB',
      'ble' => 'Bluetooth',
      _ => '',
    };
    final what = switch (key) {
      'dash' => 'Dashboard',
      'mtastic' => 'Meshtastic',
      _ => switch (_device) {
        'recon' => 'OUI-SPY Recon',
        'meshlink' => 'OUI-SPY Mesh Link',
        'ouispy' => 'OUI-SPY',
        _ => 'Board',
      },
    };
    return via.isEmpty ? what : '$what · $via';
  }

  bool get up => _link == Link.up;

  /// Up, with real data from a home that is talking (what LIVE means for it).
  bool get live => up && _mode != 'demo' && _mode != 'replay' && homeAlive;
}

class Model extends ChangeNotifier {
  // ---- link: the sum of every connection (conns); the views read these
  final conns = <String, Conn>{};
  Conn conn(String key) => conns.putIfAbsent(key, () => Conn(this, key));
  Link link = Link.off;

  /// When a board's link last came up (wall clock, s): the map's Detections SESSION, every
  /// detection since (the user, 2026-11-25: "Since the board connected"). It stays after the
  /// link goes, until the next one comes up; before any, when the app started.
  double boardSince = clockNow();

  String lastError = '';
  String target = ''; // host:port as resolved
  String mode = ''; // live / demo / replay
  double clockOffset = 0; // server time - local time

  // ---- data
  final List<Det> dets = []; // newest first
  final Map<String, Target> targets = {};
  final Map<String, FleetNode> nodes = {};
  Map<String, dynamic> home = {};
  String pairingHint = ''; // a Bluetooth board waiting on its PIN: where to find it
  final Map<String, Drone> drones = {};

  /// The fleet's mesh sensors by node id (mesh_sensors.dart): what each reads now and lately.
  final Map<String, MeshSensor> sensors = {};

  /// A SENSE line a board printed (local_mesh.dart): its sensor brought up to date.
  void ingestSense(Map<String, dynamic> o, double now) {
    final r = senseIngest(sensors, o, now);
    if (r == null) return;
    if (o['cfg'] != 1 && o['kind'] == 'cardputer') {
      MeshPluto.report(r.s.node, o['pluto'], o['air']);
    }
    nodes[r.s.node]?.sensed = true;
    changed();
  }

  /// A TRACK line a board printed (local_mesh.dart): a radar's people where they are now, up to ten
  /// times a second. The motion trackers read their radar each frame and the cones hear of it by
  /// [senseMoved]; the rest of the app only when someone comes or goes (its SENSE lines bring the
  /// rest every second while someone is there), so the whole app is not rebuilt ten times a second.
  void ingestTrack(Map<String, dynamic> o, double now) {
    final was = sensors['${o['node'] ?? ''}'.toUpperCase()];
    final had = was == null ? -1 : _count(was);
    final r = trackIngest(sensors, o, now);
    if (r == null) return;
    _moved();
    // someone came or went, or one more or fewer: the pages' lines and tiles come along at once
    if (r.came || r.went || had != _count(r.s)) {
      nodes[r.s.node]?.sensed = true;
      changed();
    }
  }

  static int _count(MeshSensor s) => s.people * 8 + s.persons.length;

  /// Goes up as a radar's TRACK lines move its people, at most five times a second (as the Recon's
  /// PRESENCE redraws its cones): the cones listen to it.
  final senseMoved = ValueNotifier<int>(0);
  Timer? _movedTick;
  int _movedMs = 0;

  void _moved() {
    if (_movedTick != null) return;
    final ms = timeNow().millisecondsSinceEpoch, wait = _movedMs + senseMovedMs - ms;
    if (wait <= 0) {
      _movedMs = ms;
      senseMoved.value++;
      return;
    }
    _movedTick = Timer(Duration(milliseconds: wait), () {
      _movedTick = null;
      _movedMs = timeNow().millisecondsSinceEpoch;
      senseMoved.value++;
    });
  }

  /// A drone's other addresses -> the address it is kept under (drone_links.dart; the phone's
  /// store holds them, local_mesh.dart keeps this copy).
  final Map<String, String> droneLinks = {};

  /// The drone [mac] is: kept under it, or under the drone's own address when [mac] is one of
  /// its other radios. Null when [mac] is no drone's.
  Drone? droneOf(String mac) {
    final k = mac.toUpperCase();
    return drones[k] ?? drones[droneLinks[k] ?? ''];
  }

  /// The drone kept under [gone] turned out to be [home] on another radio: one entry, [home]'s.
  void droneGone(String gone, String home) {
    gone = gone.toUpperCase();
    home = home.toUpperCase();
    if (gone == home) return;
    droneLinks[gone] = home;
    droneLinks.updateAll((k, v) => v == gone ? home : v);
    final g = drones.remove(gone);
    if (g != null && !drones.containsKey(home)) drones[home] = Drone({...g.raw, 'mac': home}..remove('src')); // its radio was the other address's
    if (_dronesSeen.remove(gone)) _dronesSeen.add(home);
    changed();
  }

  /// The drone at [macs] (its own address and its other radios') deleted from a long press
  /// (export.dart deleteDetection): out of the window, the Drones tab and the map; heard again,
  /// it is a new drone again.
  void forgetDrone(Set<String> macs) {
    final ks = {for (final x in macs) x.toUpperCase()};
    drones.removeWhere((k, _) => ks.contains(k));
    _dronesSeen.removeWhere(ks.contains);
    changed();
  }

  final Map<String, Map<String, dynamic>> aliases = {};
  final Map<String, String> deviceNames = {};
  final Map<String, String> groupOf = {};
  List<Mark> marks = [];
  Map<String, dynamic> stats = {};
  List<Map<String, dynamic>> hourly = [];
  List<String> droneTags = const ['unknown', 'friendly', 'neutral', 'suspicious', 'hostile'];
  int events = 0;
  double lastEvent = 0;

  // ---- alerts (a live detection of a MAC heard first, or again after [watchGapS] unheard, not muted)
  final List<Alert> alerts = [];
  int alertsUnacked = 0;
  bool muteAll = false;
  final Set<String> muted = {};

  /// The watch list: the label of the rule a detection matches, or null.
  String? Function(Det d)? watcher;

  /// Each live sighting of a device a node caught (a new detection, or a board's update of one in
  /// view), by the node that heard it ([node]) at [ts]: the follow log takes it (follow.dart, set
  /// by follow_view.dart wireFollow). Never a Remote ID drone (its own alert), a mesh sensor's
  /// catch (no radio of its own) or a hunt's echo.
  void Function(String mac, double ts, String node)? onSighted;

  /// Detections cleared: all ([node] and [mac] empty), one node's or one device's (the follow log
  /// forgets a device whose detections went).
  void Function(String node, String mac)? onCleared;
  final _alertCtl = StreamController<Alert>.broadcast();
  Stream<Alert> get alertStream => _alertCtl.stream;
  final _allAlertCtl = StreamController<Alert>.broadcast();
  final _ackCtl = StreamController<void>.broadcast();

  /// The alerts marked seen in the app ([ackAlerts]): their notifications go from the phone's
  /// shade (alerts.dart).
  Stream<void> get acked => _ackCtl.stream;

  /// Every alert, Silence everything or not: that switch is for this phone's banner, sound and
  /// notification, not for a connector with its own switch (home_assistant.dart).
  Stream<Alert> get allAlerts => _allAlertCtl.stream;
  final _droneReportCtl = StreamController<Drone>.broadcast();

  /// Every live drone report (not a bulk load, not an edit), as [onDroneReport] has it.
  Stream<Drone> get droneReports => _droneReportCtl.stream;
  final _toastCtl = StreamController<String>.broadcast();
  Stream<String> get toasts => _toastCtl.stream;
  final _actionToastCtl = StreamController<(String, String, void Function())>.broadcast();

  /// Toasts with a button on them: (text, button label, what it does).
  Stream<(String, String, void Function())> get actionToasts => _actionToastCtl.stream;
  final _eventCtl = StreamController<MeshEvent>.broadcast();

  /// Drones turning up, nodes dropping off or coming back, lost nodes seen.
  Stream<MeshEvent> get meshEvents => _eventCtl.stream;

  /// A geofence crossing (geofence.dart): a toast here, a sound and notification in alerts.dart.
  void fenceEvent(MeshEvent e) {
    _eventCtl.add(e);
    toast(e.body);
  }
  final List<(double, String)> _recentToasts = [];
  final Map<String, double> _nodeEvtAt = {};
  final Set<String> _dronesSeen = {}; // live this session: the first sighting is the one announced

  /// The dashboard's feeds (serial, MQTT, demo...): {kind, connected, detail, ...} each.
  Map<String, Map<String, dynamic>> sources = {};

  DroneWindow droneWindow = const DroneWindow.hours(24);

  double get now => clockNow() + clockOffset;

  void _clock(double serverTs) {
    if (serverTs <= 0) return;
    final local = clockNow();
    // Event times trail the server clock a little; only ever move forward. Phones and the
    // dashboard keep network time, so a real offset is seconds: a time minutes off is a
    // node's clock (or a stored time) and is not the server's, and once taken it would
    // push "now" ahead for good (nothing would read as heard lately again).
    final off = serverTs - local;
    if (off.abs() > 120) return;
    if (clockOffset == 0 || off > clockOffset) clockOffset = off;
  }

  // Coalesce bursts (one socket event per serial line) into one rebuild a frame.
  Timer? _tick;
  void changed() {
    _tick ??= Timer(const Duration(milliseconds: 120), () {
      _tick = null;
      notifyListeners();
    });
  }

  static double get _wall => clockNow();

  void toast(String s) {
    _recentToasts.add((_wall, s));
    if (_recentToasts.length > 20) _recentToasts.removeAt(0);
    _toastCtl.add(s);
  }

  void toastAction(String s, String action, void Function() onTap) {
    _recentToasts.add((_wall, s));
    if (_recentToasts.length > 20) _recentToasts.removeAt(0);
    _actionToastCtl.add((s, action, onTap));
  }

  /// Whether a toast mentioning [needle] went up in the last [withinS] seconds: the same news
  /// arrives more than one way (the dashboard's node_event and its fleet; the USB node's own toasts).
  bool toastedLately(String needle, {double withinS = 10}) {
    final t = _wall;
    return _recentToasts.any((e) => t - e.$1 <= withinS && e.$2.contains(needle));
  }

  /// A toast a moment from now, unless another source has said it by then.
  /// An FPV transmitter found by the phone's receiver: a toast, and the drone sound and
  /// notification.
  /// [lat], [lon]: where the phone was when it was found (Fpv.placeAt), when known.
  void fpvFound(String ch, int mhz, int pct, {double? lat, double? lon}) {
    toastUnlessSaid('FPV video on $ch ($mhz MHz)', 'FPV');
    _eventCtl.add(
      MeshEvent(
        MeshEventKind.drone,
        'fpv-$ch',
        'FPV  $ch  $mhz MHz',
        'analog video, signal $pct%',
        data: {'fpv': 'video', 'channel': ch, 'mhz': mhz, 'signal': pct, 'lat': ?lat, 'lon': ?lon},
      ),
    );
  }

  /// A possible FPV video transmitter flagged by the SDR on channel [ch] (sdr.dart raises it
  /// once a channel a minute at most): the drone sound and notification. No toast with WATCH at
  /// the bottom of the screen: each FPV flag on the SDR has its own WATCH ([onWatch] is that one's,
  /// left unused here).
  void sdrFpvFound(String ch, int mhz, int db, void Function() onWatch) {
    _eventCtl.add(
      MeshEvent(
        MeshEventKind.drone,
        'sdr-fpv-$ch',
        'FPV  $ch  $mhz MHz',
        'SDR: a steady wideband signal${db > 0 ? ', $db dB over the noise' : ''}',
        data: {'fpv': 'sdr', 'channel': ch, 'mhz': mhz, 'db': db},
      ),
    );
  }

  void toastUnlessSaid(String text, String needle) => Timer(const Duration(milliseconds: 400), () {
    if (!_toastCtl.isClosed && !toastedLately(needle)) toast(text);
  });

  String nodeName(String id) {
    final n = nodes[id];
    return n == null || n.alias.isEmpty ? id : n.alias;
  }

  String aliasOf(String mac) => _s(aliases[mac.toUpperCase()]?['alias']);
  String nameOf(String mac) => deviceNames[mac.toUpperCase()] ?? targets[mac.toUpperCase()]?.name ?? '';
  String labelOf(String mac, [String fallback = '']) {
    final a = aliasOf(mac);
    if (a.isNotEmpty) return a;
    final n = nameOf(mac);
    if (n.isNotEmpty) return n;
    return fallback.isNotEmpty ? fallback : mac;
  }

  int get liveDrones => drones.values.where((d) => now - d.last < droneLiveS).length;
  int get nodesOnline => nodes.values.where((n) => n.online).length;

  List<Target> get liveTargets {
    final l = targets.values.where((t) => now - t.last < targetKeepS).toList();
    l.sort((a, b) => b.last.compareTo(a.last));
    return l;
  }

  List<Drone> get windowDrones {
    final t = now;
    final l = drones.values.where((d) => droneWindow.contains(d.last, t)).toList();
    l.sort((a, b) => b.last.compareTo(a.last));
    return l;
  }

  // ------------------------------------------------------------ ingest

  void ingestState(Map<String, dynamic> s) {
    mode = _s(s['mode']);
    if (s['fleet'] is Map) ingestFleet((s['fleet'] as Map).cast<String, dynamic>(), notify: false);
    if (s['stats'] is Map) stats = (s['stats'] as Map).cast<String, dynamic>();
    if (s['hourly'] is List) hourly = [for (final h in s['hourly']) (h as Map).cast<String, dynamic>()];
    if (s['mac_aliases'] is Map) {
      _aliases(s['mac_aliases']);
      onDashAliases?.call(aliases);
    }
    if (s['device_names'] is Map) {
      deviceNames
        ..clear()
        ..addAll((s['device_names'] as Map).map((k, v) => MapEntry(_s(k).toUpperCase(), _s(v))));
    }
    if (s['group_of'] is Map) _groups(s['group_of']);
    if (s['sources'] is Map) {
      sources = {
        for (final e in (s['sources'] as Map).entries)
          if (e.value is Map) '${e.key}': (e.value as Map).cast<String, dynamic>(),
      };
    }
    if (s['marks'] is List) marks = [for (final m in s['marks']) Mark((m as Map).cast<String, dynamic>())];
    if (s['drones'] is List) {
      for (final d in s['drones']) {
        ingestDrone((d as Map).cast<String, dynamic>(), notify: false);
      }
    }
    if (s['recent'] is List) {
      final rec = [for (final d in (s['recent'] as List).reversed) Det.fromJson((d as Map).cast<String, dynamic>())];
      for (final d in rec) {
        _addDet(d, live: false);
      }
    }
    if (s['tri'] is List) {
      for (final f in s['tri']) {
        ingestTri((f as Map).cast<String, dynamic>(), notify: false);
      }
    }
    changed();
  }

  /// The connections summed: up if any is, its target and mode; the first problem otherwise.
  static const _order = ['usb', 'ble', 'dash'];
  void _sumConns() {
    final cs = [
      for (final k in _order) ?conns[k],
      for (final c in conns.values)
        if (!_order.contains(c.key)) c,
    ];
    final up = cs.where((c) => c.up).toList();
    if (up.isNotEmpty) {
      link = Link.up;
      final best = up.firstWhere((c) => c.live, orElse: () => up.first);
      mode = best.mode;
      target = up.map((c) => c.target).where((t) => t.isNotEmpty).join('  +  ');
      lastError = '';
    } else {
      link = cs.any((c) => c.link == Link.connecting) ? Link.connecting : (cs.any((c) => c.link == Link.refused) ? Link.refused : Link.off);
      final bad = cs.where((c) => c.lastError.isNotEmpty).firstOrNull;
      lastError = bad?.lastError ?? '';
      target = cs.map((c) => c.target).where((t) => t.isNotEmpty).firstOrNull ?? '';
      mode = '';
    }
  }

  /// The live connections, in the order they are listed under the header and in Settings (the
  /// user, 2026-12-07: "board over bluetooth is first listed in connections, then board on usb,
  /// then dasboard link"). Only the lists: which link's fleet and mode win stays [_order]'s.
  static const listOrder = ['ble', 'usb', 'dash'];
  List<Conn> get liveConns => [
    for (final k in listOrder)
      if (conns[k]?.up == true) conns[k]!,
  ];

  // Each connection's own fleet; the views see them merged.
  final _fleets = <String, Map<String, dynamic>>{};

  /// A connection went away: its nodes go with it (unless another connection has them).
  void dropFleet(String src) {
    if (_fleets.remove(src) != null) _mergeFleets(true);
  }

  /// The dashboard's fleet arrived (main.dart keeps its node positions on the phone, so
  /// the map still places the nodes on a board link with no dashboard around).
  void Function(Map<String, dynamic> fleet)? onDashFleet;

  /// Detections and drone reports per node, newest last: node id -> (wall time, kind
  /// 'ble' | 'wifi' | 'drone'). The map radiates rings from the node for a few seconds.
  final nodePings = <String, (double, String)>{};

  /// A report older than this (s, mesh time) is history: it never rings.
  static const pingFreshS = 15.0;
  static double get _wallNow => clockNow();
  void _ping(String node, String kind) {
    if (node.isEmpty) return;
    nodePings[node.toUpperCase()] = (_wallNow, kind);
  }

  void ingestFleet(Map<String, dynamic> f, {bool notify = true, String src = 'dash'}) {
    _fleets[src] = f;
    if (src == 'dash') onDashFleet?.call(f);
    if (src == 'dash') _clock(_d(f['ts']));
    conns[src]?.homeAlive = !(f['home'] is Map && (f['home'] as Map)['alive'] == false);
    _mergeFleets(notify);
  }

  /// One fleet out of every connection's: the home from the most direct one (a board on the
  /// phone, then the dashboard), each node from whichever heard it most recently.
  void _mergeFleets(bool notify) {
    home = {};
    for (final k in [..._order, ..._fleets.keys]) {
      final h = _fleets[k]?['home'];
      if (h is Map && h.isNotEmpty) {
        home = h.cast<String, dynamic>();
        break;
      }
    }
    final merged = <String, FleetNode>{};
    final placed = <String, (Object?, Object?)>{};
    for (final e in _fleets.entries) {
      final linked = conns[e.key]?.up ?? true;
      for (final n in (e.value['nodes'] as List? ?? const [])) {
        final node = FleetNode((n as Map).cast<String, dynamic>())..linked = linked;
        if (node.id.isEmpty) continue;
        node.sensed = sensors.containsKey(node.id);
        if (node.hasPos) placed[node.id] = (node.raw['lat'], node.raw['lon']);
        final have = merged[node.id];
        // a connection that is up over one that is not, then the freshest
        if (have == null || (linked && !have.linked) || (linked == have.linked && node.age < have.age)) merged[node.id] = node;
      }
    }
    // the freshest record wins, but a connection that knows where a node is lends it the
    // place (a board link hears the node; the dashboard knows where it stands)
    for (final e in merged.entries) {
      final p = placed[e.key];
      if (!e.value.hasPos && p != null) {
        e.value.raw['lat'] = p.$1;
        e.value.raw['lon'] = p.$2;
      }
    }
    final flipped = <FleetNode>[];
    for (final node in merged.values) {
      final prev = nodes[node.id];
      // the phone's link going down is not the node dropping off: only what the
      // connection heard counts here
      if (prev != null && prev.heard != node.heard) flipped.add(node);
    }
    nodes
      ..clear()
      ..addAll(merged);
    for (final n in flipped) {
      _nodeFlip(n);
    }
    _sumConns();
    if (notify) changed();
  }

  /// A node down this long (s) is said to be down; a shorter drop (a weak link blinking,
  /// a Sky-Spy away on its own channel) is not news, and neither is its return.
  static double nodeDownSayS = 45.0; // tests shorten it
  final _downTimers = <String, Timer>{};
  final _saidDown = <String>{};

  /// A node's online state flipped (any connection): "dropped off" once it has stayed down
  /// [nodeDownSayS]; "back" only for a node said to be down. Not while the connection that
  /// reports it is down itself (the phone away from its Recon): the phone hears no node then,
  /// and cannot say one dropped off.
  void _nodeFlip(FleetNode n) {
    if (!n.heard) {
      _downTimers[n.id]?.cancel();
      _downTimers[n.id] = Timer(Duration(milliseconds: (nodeDownSayS * 1000).round()), () {
        _downTimers.remove(n.id);
        final cur = nodes[n.id];
        if (cur == null || cur.heard || !cur.linked) return;
        _saidDown.add(n.id);
        _nodeSay(n.id, false);
      });
      return;
    }
    _downTimers.remove(n.id)?.cancel();
    if (_saidDown.remove(n.id)) _nodeSay(n.id, true);
  }

  void _nodeSay(String id, bool up) {
    final t = _wall;
    if (t - (_nodeEvtAt['$id$up'] ?? -1e9) < nodeEventGapS) return;
    _nodeEvtAt['$id$up'] = t;
    final name = nodeName(id);
    toastUnlessSaid(up ? '$name back on the mesh' : '$name dropped off the mesh', name);
    _eventCtl.add(
      MeshEvent(
        up ? MeshEventKind.nodeUp : MeshEventKind.nodeDown,
        id,
        up ? 'Node back: $name' : 'Node down: $name',
        up ? '$name is back on the mesh' : '$name dropped off the mesh',
        data: {'node': id, 'name': name},
      ),
    );
  }

  /// The dashboard's lost_node: a node reported lost has been seen.
  void lostNode(Map<String, dynamic> e) {
    final id = _s(e['node']);
    final name = nodeName(id);
    final how = [_s(e['how']), _s(e['note'])].where((x) => x.isNotEmpty).join(', ');
    toast('Lost node $name seen${how.isEmpty ? '' : ': $how'}');
    _eventCtl.add(MeshEvent(MeshEventKind.lostNode, id, 'LOST NODE $name SEEN', '$id ${how.isEmpty ? 'seen' : how}. The fleet drops it.', data: {'node': id, 'name': name, 'how': how}));
  }

  void ingestSources(Map<String, dynamic> o) {
    sources = {
      for (final e in o.entries)
        if (e.value is Map) e.key: (e.value as Map).cast<String, dynamic>(),
    };
    changed();
  }

  void _aliases(Object o) {
    aliases
      ..clear()
      ..addAll((o as Map).map((k, v) => MapEntry(_s(k).toUpperCase(), v is Map ? v.cast<String, dynamic>() : {'alias': _s(v)})));
  }

  void _groups(Object o) {
    groupOf
      ..clear()
      ..addAll((o as Map).map((k, v) => MapEntry(_s(k).toUpperCase(), v is Map ? _s(v['name'] ?? v['alias']) : _s(v))));
  }

  /// The dashboard's device names arrived (main.dart keeps them on the phone too).
  void Function(Map<String, Map<String, dynamic>> aliases)? onDashAliases;

  /// Device names: from the dashboard ([fromDash]), or the phone's own (a board link).
  void ingestAliases(Map<String, dynamic> o, {bool fromDash = true}) {
    _aliases(o);
    if (fromDash) onDashAliases?.call(aliases);
    changed();
  }

  void ingestGroups(Map<String, dynamic> o) {
    if (o['group_of'] is Map) _groups(o['group_of']);
    changed();
  }

  void ingestMarks(Map<String, dynamic> o) {
    if (o['marks'] is List) marks = [for (final m in o['marks']) Mark((m as Map).cast<String, dynamic>())];
    changed();
  }

  int _maxDetId = 0;
  void _addDet(Det d, {required bool live}) {
    if (d.mac.isEmpty) return;
    // FOXHUNTER's echo of the device it hunts (hunt_echo.dart): a hunt, never a detection; a
    // live one's signal kept apart as a reading of the hunt
    if (isHuntEcho(d.descr)) {
      if (live) _echo(d.mac, d.node, d.rssi, d.ts);
      return;
    }
    if (d.source != 'usb' && d.source != 'ble' && d.id != 0 && d.id <= _maxDetId && dets.any((x) => x.id == d.id && x.source == d.source)) return;
    if (d.source != 'usb' && d.source != 'ble' && d.id > _maxDetId) _maxDetId = d.id;
    // the same sighting through two connections (the dashboard and a board on the phone, on one mesh)
    if (live && dets.take(80).any((x) => x.mac == d.mac && x.node == d.node && x.type == d.type && x.source != d.source && (x.ts - d.ts).abs() < 6)) return;
    final prev = targets[d.mac];
    if (live && d.node.isNotEmpty && !isSensed(d.type) && d.type.toUpperCase() != 'RID' && !d.descr.startsWith('DRONE')) onSighted?.call(d.mac, d.ts, d.node);
    // heard first, or again after [watchGapS] unheard (a board's updates of a device in view, every
    // 10 s, keep it from alerting again); a wardriver's sighting of it counts too (sightedFlagged):
    // one alert a gap, however it was heard
    final due = live ? _due(d.mac, d.ts) : prev == null || d.ts - prev.last > watchGapS;
    dets.insert(0, d);
    if (dets.length > maxDets) dets.removeLast();
    if (live) _ping(d.node, d.dom == 'wifi' ? 'wifi' : 'ble');
    _target(d.mac, d.descr, d.type, d.dom, d.ts, d.seen, hit: true, name: d.name, match: d.match);
    // only a live one sets the clock: the stored ones loaded at launch would set it back to
    // the last sighting, and that sighting (its drone) would read as just heard
    if (live) _clock(d.ts);
    // Every filter hit alerts each time the board calls it new: a detection is what a node's
    // filters caught (the Detector's, Flock-You's, AXEOFF's), so this is every catch, Axon or
    // anything else; a watched device alerts muted or not, anything else unless muted. A Remote ID drone has its own alert (the drone event, its sound): not a device alert
    // too, whose banner would sit over every screen (the FPV one included). (FOXHUNTER's report
    // of the device it hunts never gets here: a hunt, not a catch.)
    final rid = d.type.toUpperCase() == 'RID' || d.descr.startsWith('DRONE');
    final w = live && !rid ? watcher?.call(d) : null;
    if (live && !rid && due && (w != null || !muted.contains(d.mac))) {
      final a = Alert(d, watch: w);
      alerts.insert(0, a);
      if (alerts.length > 200) alerts.removeLast();
      alertsUnacked++;
      if (!muteAll) _alertCtl.add(a);
      _allAlertCtl.add(a);
    }
    events++;
    lastEvent = d.ts;
  }

  void ingestDet(Map<String, dynamic> o) {
    _addDet(Det.fromJson(o), live: true);
    changed();
  }

  // the hunt's echo of each device a Foxhunter hunts (hunt_echo.dart), the newest of each: its
  // signal, when, and which node heard it; never a detection, only a reading of the hunt (FIND IT's
  // from a Foxhunter elsewhere on the mesh). A few hundred devices at most.
  final _echoes = <String, ({int? rssi, double ts, String node})>{};

  /// The newest echo of [mac]'s hunt, null with none.
  ({int? rssi, double ts, String node})? echoOf(String mac) => _echoes[mac.toUpperCase()];

  void _echo(String mac, String node, int? rssi, double ts) {
    final k = mac.toUpperCase();
    final was = _echoes.remove(k);
    if (was != null && was.ts > ts) {
      _echoes[k] = was;
      return;
    }
    _echoes[k] = (rssi: rssi, ts: ts, node: node);
    if (_echoes.length > 300) _echoes.remove(_echoes.keys.first);
  }

  /// A Foxhunter's echo of the device it hunts, as a board link hears it (local_mesh.dart): kept
  /// as a reading of the hunt alone, never a detection.
  void huntEcho(String mac, String node, int? rssi, double ts) {
    if (mac.isEmpty) return;
    _echo(mac, node, rssi, ts);
    changed();
  }

  // when each device was last heard live, by a board's detection or a wardriver's sighting of
  // it: a device alerts once each time it is heard after a gap ([watchGapS]), whichever way
  final _heardAt = <String, double>{};

  /// Whether [mac] heard at [ts] alerts (heard first, or again after the gap, by a detection or
  /// a wardriver), noting it heard.
  bool _due(String mac, double ts) {
    // (one yet to come was heard before the clock was set back)
    final at = math.max(ts, _wall);
    double known(double? l) => l == null || toCome(l, at) ? -1e18 : l;
    final was = known(_heardAt[mac]), last = math.max(was, known(targets[mac]?.last));
    if (_heardAt.length > 20000) _heardAt.clear();
    if (ts > was) _heardAt[mac] = ts;
    return ts - last > watchGapS;
  }

  /// A device the watch list flags, or one a node caught, heard live by a wardriver: it alerts
  /// (banner, sound, notification) as a board's detection of it does, with the same gap and the
  /// same rules (a watched one muted or not, a Remote ID drone by its own drone alert), so a
  /// flagged device alerts however it was heard. It gets no Feed row of its own: the wardrive
  /// keeps it and the detections list it. [watch]: the rule's words when a watch rule flags it.
  void sightedFlagged(Det d, {String? watch}) {
    if (d.mac.isEmpty) return;
    final due = _due(d.mac, d.ts);
    final rid = d.type.toUpperCase() == 'RID' || d.descr.startsWith('DRONE');
    if (rid || !due) return;
    final w = watch ?? watcher?.call(d);
    if (w == null && muted.contains(d.mac)) return;
    final a = Alert(d, watch: w);
    alerts.insert(0, a);
    if (alerts.length > 200) alerts.removeLast();
    alertsUnacked++;
    if (!muteAll) _alertCtl.add(a);
    _allAlertCtl.add(a);
    changed();
  }

  /// Detections from before now that the app did not have (a Recon's card): each in its
  /// place by time among the ones kept, with no alert and the clock left alone; one older
  /// than every one kept is not listed (its record and the database have it).
  void ingestPast(Iterable<Map<String, dynamic>> rows) {
    var n = 0;
    for (final o in rows) {
      final d = Det.fromJson(o);
      if (d.mac.isEmpty || isHuntEcho(d.descr)) continue; // (a hunt's echo is no detection)
      n++;
      _target(d.mac, d.descr, d.type, d.dom, d.ts, d.seen, hit: true, name: d.name, match: d.match);
      var i = dets.indexWhere((x) => x.ts < d.ts); // newest first
      if (i < 0) i = dets.length;
      if (i >= maxDets) continue;
      dets.insert(i, d);
      if (dets.length > maxDets) dets.removeLast();
    }
    if (n > 0) changed();
  }

  void _target(String mac, String descr, String type, String dom, double ts, List<Seen> seen, {required bool hit, String name = '', String match = ''}) {
    final t = targets.putIfAbsent(mac, () => Target(mac)..first = ts);
    if (descr.isNotEmpty) t.descr = descr;
    if (type.isNotEmpty) t.type = type;
    if (match.isNotEmpty) t.match = match;
    if (dom.isNotEmpty) t.dom = isSensed(t.type) ? 'sense' : dom; // (a mesh sensor's catch is its sensor's)
    if (name.isNotEmpty) t.name = name;
    if (ts > t.last || toCome(t.last, math.max(ts, _wall))) t.last = ts;
    if (t.first == 0 || ts < t.first) t.first = ts;
    if (seen.isNotEmpty) t.seen = seen;
    if (hit) t.hits++;
  }

  void ingestSighting(Map<String, dynamic> s) {
    final mac = _s(s['mac']).toUpperCase();
    if (mac.isEmpty) return;
    final ts = _d(s['ts']);
    // a Foxhunter's echo of its target: its signal alone, never the device's record
    if (isHuntEcho(s['descr'])) {
      final seen = Seen.list(s['seen_by']);
      _echo(mac, seen.isEmpty ? '' : seen.first.node, seen.isEmpty ? null : seen.first.rssi, ts);
      changed();
      return;
    }
    _target(mac, _s(s['descr']), _s(s['type']), _s(s['dom']), ts, Seen.list(s['seen_by']), hit: false, name: _s(s['name']), match: _s(s['match']));
    if (s['info'] is Map) targets[mac]!.info = (s['info'] as Map).cast<String, dynamic>();
    // the node that heard it now (a board's update names it): the follow log's
    final node = _s(s['node']), type = _s(s['type']);
    if (node.isNotEmpty && !isSensed(type) && type.toUpperCase() != 'RID' && !_s(s['descr']).startsWith('DRONE')) onSighted?.call(mac, ts, node);
    _clock(ts);
    changed();
  }

  /// A device the follow log (follow.dart) says began following us, or ([staying]) stayed around as
  /// long as its time says: an alert (the banner, its sound, a notification), once a trip or a
  /// visit; a watched one muted or not, any other unless muted. [why]: how far and how long it came
  /// with us, or how long it stayed and where; [ts]: when it was last heard. True when it alerted
  /// (the phone then keeps it in view while it is near, near_you.dart); false for a muted one.
  bool followAlert(String mac, String why, {required double ts, bool staying = false}) {
    final k = mac.toUpperCase();
    if (k.isEmpty) return false;
    final t = targets[k];
    final last = dets.where((x) => x.mac == k).firstOrNull;
    final d = Det.fromJson({
      'ts': ts,
      'mac': k,
      'descr': (t?.descr.isNotEmpty ?? false) ? t!.descr : (last?.descr ?? ''),
      'name': (t?.name.isNotEmpty ?? false) ? t!.name : (last?.name ?? ''),
      'type': (t?.type.isNotEmpty ?? false) ? t!.type : (last?.type ?? ''),
      'dom': (t?.dom.isNotEmpty ?? false) ? t!.dom : (last?.dom ?? ''),
      'match': (t?.match.isNotEmpty ?? false) ? t!.match : (last?.match ?? ''),
      'node': last?.node ?? '',
      'rssi': ?last?.rssi,
      'source': 'follow',
    });
    final w = watcher?.call(d);
    if (w == null && muted.contains(k)) return false;
    final a = Alert(d, watch: w, follow: staying ? null : why, stay: staying ? why : null);
    alerts.insert(0, a);
    if (alerts.length > 200) alerts.removeLast();
    alertsUnacked++;
    if (!muteAll) _alertCtl.add(a);
    _allAlertCtl.add(a);
    changed();
    return true;
  }

  /// Detections cleared (all, one node's or one device's): they go from the feed, the
  /// alerts and the map. A device stays on the map only while detections of it are left.
  void ingestCleared(Map<String, dynamic> e) {
    final node = _s(e['node']), mac = _s(e['mac']).toUpperCase();
    onCleared?.call(node, mac);
    bool hit(String n, String mc) => (node.isEmpty || n == node) && (mac.isEmpty || mc == mac);
    dets.removeWhere((d) => hit(d.node, d.mac));
    alerts.removeWhere((a) => hit(a.det.node, a.det.mac));
    if (alertsUnacked > alerts.length) alertsUnacked = alerts.length;
    if (node.isEmpty && mac.isEmpty) {
      targets.clear();
    } else {
      final left = {for (final d in dets) d.mac};
      targets.removeWhere((k, _) => (mac.isEmpty || k == mac) && !left.contains(k));
    }
    changed();
  }

  /// Clears the map's devices (their markers and fixes) without deleting any detection:
  /// a device comes back when it is heard again.
  void clearMapTargets() {
    targets.clear();
    changed();
  }

  /// What a try at a fix for [mac] had to go on (its placed nodes in the window), fix or not.
  void noteTriHeard(String mac, List<String> nodes, double ts) {
    final t = targets[mac.toUpperCase()];
    if (t == null) return;
    t.triHeard = nodes;
    t.triHeardTs = ts;
  }

  void ingestTri(Map<String, dynamic> f, {bool notify = true}) {
    final mac = _s(f['mac']).toUpperCase();
    if (mac.isEmpty) return;
    final ok = f['ok'] == true;
    if (!ok && !targets.containsKey(mac)) return;
    final t = targets.putIfAbsent(
      mac,
      () => Target(mac)
        ..first = _d(f['ts'])
        ..last = _d(f['ts']),
    );
    t.triOk = ok;
    t.triRough = f['rough'] == true;
    t.triLat = _d(f['lat']);
    t.triLon = _d(f['lon']);
    t.triErr = _d(f['err']);
    t.triTs = _d(f['ts']);
    if (notify) changed();
  }

  /// Called for every drone report (the Remote ID lookup hooks in here, main.dart), so
  /// a drone's make and model are fetched whichever screen is up.
  void Function(Drone d)? onDrone;

  /// Every live drone report (not a bulk load, not an edit): the phone's drone log.
  void Function(Drone d)? onDroneReport;

  void ingestDrone(Map<String, dynamic> o, {bool notify = true}) {
    var mac = _s(o['mac']).toUpperCase();
    if (mac.isEmpty) return;
    // one of a drone's other radios (drone_links.dart): the drone's own entry, never one of its own
    final home = droneLinks[mac];
    if (home != null && home != mac) {
      drones.remove(mac);
      o = {...o, 'mac': home}..remove('src');
      mac = home;
    }
    final cur = drones[mac];
    final prevLast = cur?.last ?? 0;
    if (cur == null) {
      drones[mac] = Drone(Map.of(o));
    } else {
      // An edit ("meta") carries the name/tag/notes; a report carries the rest. Merge, and
      // keep the longer track (a live report carries only its recent tail).
      final keepTrack = cur.raw['track'];
      cur.raw.addAll(o);
      final nt = o['track'];
      if (keepTrack is List && (nt is! List || nt.length < keepTrack.length)) {
        // the live tail goes on the end of the longer track, no point twice
        final lastTs = keepTrack.isEmpty || keepTrack.last is! List || (keepTrack.last as List).isEmpty ? -1.0 : ((keepTrack.last as List)[0] as num? ?? -1).toDouble();
        cur.raw['track'] = [
          ...keepTrack,
          if (nt is List)
            for (final p in nt)
              if (p is List && p.isNotEmpty && p[0] is num && (p[0] as num) > lastTs) p,
        ];
      }
    }
    if (notify && o['meta'] != true) _clock(_d(o['last']));
    // A drone in the air for the first time this session: news. Bulk loads (the state, the
    // drones window) only note what is already flying, as the dashboard does at boot.
    final d = drones[mac]!;
    if (o['faa'] == null) onDrone?.call(d);
    if (notify && o['faa'] == null && o['meta'] != true) {
      onDroneReport?.call(d);
      _droneReportCtl.add(d);
    }
    // rings only for a report just heard: not a bulk load (the drones window, reloaded on
    // opening the map), not an edit, not a report the drone list already had
    if (notify && o['meta'] != true && o['faa'] == null && (o['lat'] != null || o['id'] != null) && d.last > prevLast && now - d.last < pingFreshS) {
      _ping(_s(o['node'] ?? o['closest']), 'drone');
    }
    if (o['meta'] != true && now - d.last < droneLiveS && _dronesSeen.add(mac) && notify) {
      final via = d.closest.isEmpty ? '' : ' via ${nodeName(d.closest)}';
      toastUnlessSaid('Drone detected: ${d.label}$via', 'Drone');
      _eventCtl.add(MeshEvent(MeshEventKind.drone, mac, 'DRONE  ${d.label}', [if (d.ua.isNotEmpty) d.ua, if (via.isNotEmpty) via.trim()].join('  ')));
    }
    if (notify) changed();
  }

  void pruneTargets() {
    final t = now;
    final before = targets.length;
    targets.removeWhere((_, v) => t - v.last > targetKeepS && (!v.triOk || t - v.triTs > targetKeepS));
    if (targets.length != before) changed();
  }

  // ------------------------------------------------------------ alerts

  void ackAlerts() {
    alertsUnacked = 0;
    _ackCtl.add(null);
    changed();
  }

  /// [n] alerts' notifications cleared on the phone (swiped away, tapped open, the shade's Clear
  /// all; alerts.dart): so many fewer not yet seen. The user: "will clear as we clear
  /// notifications".
  void alertsDismissed(int n) {
    if (n <= 0 || alertsUnacked == 0) return;
    alertsUnacked = math.max(0, alertsUnacked - n);
    changed();
  }

  void setMuteAll(bool v) {
    muteAll = v;
    changed();
  }

  void toggleMute(String mac) {
    mac = mac.toUpperCase();
    if (!muted.remove(mac)) muted.add(mac);
    changed();
  }

  void clearData() {
    dets.clear();
    targets.clear();
    drones.clear();
    nodes.clear();
    home = {};
    _maxDetId = 0;
    changed();
  }

  @override
  void dispose() {
    _alertCtl.close();
    _allAlertCtl.close();
    _ackCtl.close();
    _droneReportCtl.close();
    _toastCtl.close();
    _actionToastCtl.close();
    _eventCtl.close();
    super.dispose();
  }
}

/// Great-circle distance in metres.
double distM(double la1, double lo1, double la2, double lo2) {
  const r = 6371000.0;
  final p1 = la1 * math.pi / 180, p2 = la2 * math.pi / 180;
  final dp = (la2 - la1) * math.pi / 180, dl = (lo2 - lo1) * math.pi / 180;
  final a = math.sin(dp / 2) * math.sin(dp / 2) + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) * math.sin(dl / 2);
  return 2 * r * math.asin(math.sqrt(a));
}

/// A board's reset reason (TLM `rr`) in plain words; null when it doesn't say.
String? resetReasonText(Object? rr) => switch ('$rr') {
  'POWERON' => 'lost power (USB power cut or a loose cable)',
  'BROWNOUT' => 'power dipped too low (the USB port could not hold it up)',
  'USB_HOST' || 'USB_JTAG' => 'reset by the USB host',
  'PANIC' => 'crashed (PANIC)',
  'TASK_WDT' || 'INT_WDT' || 'WDT' => 'froze and was reset by its watchdog ($rr)',
  'SW' => 'restarted itself (a command, setting or update)',
  'EXT' => 'reset button',
  'DEEPSLEEP' => 'woke from sleep',
  'UNKNOWN' => 'unknown reason',
  _ => null,
};

