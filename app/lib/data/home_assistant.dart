// Home Assistant: the detection side of the boards on this app, as entities Home Assistant's
// automations can act on (Settings > Home Assistant). Off until switched on. It goes over MQTT
// to the broker Home Assistant uses, with Home Assistant's MQTT discovery, so the entities set
// themselves up under one device ("OUI SPY Recon Mac"): an event entity per kind of detection,
// fired on each new one; binary sensors (drone nearby, FPV video on the air, alert active);
// counts and the last detection, its details as attributes. The discovery configs, the states and
// the availability are retained; the will says "offline" when the link dies.
//
// What goes: alerts (filter hits, watched devices, trackers, Meshtastic nodes), Remote ID drones
// as they turn up, rotors the Recon's microphone marks, FPV video, geofence crossings and, when
// switched on, the mesh's nodes. Never the wardrive (its sightings, networks, counts or tracks)
// and never a sighting on its own: a device goes only as an alert, once in [haRepeatS] at most,
// and every event passes a rate limit ([haBurst], then one each [haRefillS]); the states go when
// they change, [haStateGapS] apart at most.
//
// Positions only with Positions on (its own switch, off by default and asked for, as MCP's
// LOCATION is): off, no latitude or longitude of anything is in a payload, every payload passes
// hidePositions (mcp_grants.dart) on the way out, and geofence crossings, which say where
// something is, do not go at all.
//
// The broker's user name and password live in secure storage only (Android's Keystore, Apple's
// Keychain, the desktop's secret service: never the preferences, so never a settings backup or
// an export), go into the MQTT connect alone (mqtt_lite.dart) and are never logged.
import 'dart:async';
import 'dart:convert';
import 'dart:io' show SocketException, TlsException;
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'desk.dart';
import 'det_kinds.dart';
import 'mesh_sensors.dart' show senseLabels, senseNotTiles;
import 'mcp_grants.dart' show hidePositions;
import 'model.dart';
import 'mqtt_lite.dart';
import 'rotor_mic.dart' show RotorDet;
import 'secrets.dart';
import 'updater.dart' show appVersion;

/// The topic prefix and Home Assistant's discovery prefix until set otherwise.
const haPrefix = 'ouispy', haDiscoveryPrefix = 'homeassistant';

/// A device, drone, FPV channel or the like goes as an event once in this long at most (s).
const haRepeatS = 300.0;

/// The events' rate limit: this many at once, then one each [haRefillS] seconds.
const haBurst = 10;
const haRefillS = 3.0;

/// The states (counts, binary sensors) go when they change, this far apart at most (s); the
/// drones' details this far apart.
const haStateGapS = 2.0, haDronesGapS = 10.0;

/// An alert is active while its device is heard within this long, or this long after it (s).
const haAlertHoldS = 60.0;

/// FPV video counts as on the air this long after a find (s): the receiver tells a channel's
/// find again only after a minute quiet, the SDR once a minute while it lasts.
const haFpvHoldS = 90.0;

/// Events made while the link was down go once it is up, if they are this young (s).
const haQueueS = 60.0;

/// One kind of what goes to Home Assistant, each with its own switch.
class HaKind {
  const HaKind(this.key, this.label, this.what);
  final String key, label, what;
}

const haKinds = [
  HaKind('alerts', 'Detections and alerts', 'Signature hits, watched devices, trackers and Meshtastic nodes: an event for each, a device once in 5 minutes at most; alert active, tracker nearby, how many are heard now'),
  HaKind('drones', 'Drones', 'Remote ID drones as they turn up, and rotors the Recon\'s microphone marks; drone nearby and how many are in the air'),
  HaKind('fpv', 'FPV video', '5.8 GHz video the receiver locks onto, and FPV signals the SDR flags; FPV video on the air'),
  HaKind('geofence', 'Geofence crossings', 'Something entering or leaving one of your map areas. A crossing says where something is, so it needs Positions'),
  HaKind('mesh', 'Mesh nodes', 'Nodes dropping off the mesh or coming back, lost nodes seen, how many are online'),
  HaKind('sensors', 'Mesh sensors', 'Each mesh sensor node as a device of its own with its readings: the mmWave radar\'s someone there, heart rate, breathing rate, distance, people and light; any other sensor\'s numbers'),
];

/// Switched on until switched off (the mesh's nodes are not a detection: off until asked for).
const haKindsDefault = ['alerts', 'drones', 'fpv', 'geofence', 'sensors'];

/// One reading of a mesh sensor in Home Assistant. Each sensor node is a device of its own, "OUI
/// SPY" and its name, so its entities read sensor.oui_spy_presence_1_heart_rate and the like.
class HaSenseEntity {
  const HaSenseEntity(this.component, this.object, this.name, {this.unit = '', this.deviceClass = '', this.icon = '', this.key = ''});
  final String component, object, name, unit, deviceClass, icon;

  /// The reading it shows from the sensor's SENSE line ('' for the radar's own, haSenseState).
  final String key;
}

/// The radar's (Seeed's MR60BHA2 kit): its readings under names Home Assistant knows.
const haRadarEntities = [
  HaSenseEntity('binary_sensor', 'presence', 'Presence', deviceClass: 'occupancy'),
  HaSenseEntity('sensor', 'heart_rate', 'Heart rate', unit: 'bpm', icon: 'mdi:heart-pulse'),
  HaSenseEntity('sensor', 'breath_rate', 'Breathing rate', unit: 'br/min', icon: 'mdi:lungs'),
  HaSenseEntity('sensor', 'distance', 'Distance', unit: 'm', deviceClass: 'distance'),
  HaSenseEntity('sensor', 'people', 'People', icon: 'mdi:account-group'),
  HaSenseEntity('sensor', 'illuminance', 'Light', unit: 'lx', deviceClass: 'illuminance'),
];

/// Home Assistant's device classes for the readings any sensor may send (mesh_sensors.dart's keys).
const _haSenseClass = {
  't': 'temperature', 'h': 'humidity', 'p': 'atmospheric_pressure', 'co2': 'carbon_dioxide', 'lux': 'illuminance', 'db': 'sound_pressure',
  'pm1': 'pm1', 'pm25': 'pm25', 'pm10': 'pm10', 'v': 'voltage', 'i': 'current',
};

/// A sensor's entities: the radar's set, or one for each number another kind of sensor sends
/// (named and with its unit as the app shows it, senseLabels), and its presence when it says one.
List<HaSenseEntity> haSenseEntitiesOf(MeshSensor s) {
  if (s.radar) return haRadarEntities;
  return [
    if (s.v.containsKey('pres')) const HaSenseEntity('binary_sensor', 'presence', 'Presence', deviceClass: 'occupancy', key: 'pres'),
    for (final e in s.v.entries)
      if (!senseNotTiles.contains(e.key) && e.value is num && RegExp(r'^[a-z0-9_]{1,24}$').hasMatch(e.key))
        HaSenseEntity('sensor', 'r_${e.key}', senseLabels[e.key]?.$1 ?? e.key, unit: senseLabels[e.key]?.$2 ?? '', deviceClass: _haSenseClass[e.key] ?? '', key: e.key),
  ];
}

/// A mesh sensor's device in Home Assistant: its node's name, else its ID.
String haSenseDevice(String alias, String node) => 'OUI SPY ${alias.trim().isNotEmpty ? alias.trim() : 'sensor $node'}';

/// [e]'s discovery config for the sensor node [node] of [kind]: its states on [base]/sensor/NODE,
/// there while both the app's link and the sensor are (on [base]/sensor/NODE/avail).
Map<String, Object?> haSenseConfig(HaSenseEntity e, {required String base, required String id, required String node, required String device, String kind = 'radar'}) {
  final n = node.toLowerCase();
  return {
    'name': e.name,
    'unique_id': 'ouispy_${id}_${n}_${e.object}',
    'has_entity_name': true,
    'state_topic': '$base/sensor/$node',
    'value_template': '{{ value_json.${e.object} }}',
    'availability': [
      {'topic': '$base/status'},
      {'topic': '$base/sensor/$node/avail'},
    ],
    'availability_mode': 'all',
    'device': {
      'identifiers': ['ouispy_${id}_$n'],
      'name': device,
      'manufacturer': 'OUI SPY',
      'model': kind == 'radar' ? 'Mesh sensor (mmWave radar)' : 'Mesh sensor ($kind)',
      'via_device': 'ouispy_$id',
    },
    'origin': {'name': 'OUI SPY Recon app', 'sw_version': appVersion},
    if (e.icon.isNotEmpty) 'icon': e.icon,
    if (e.deviceClass.isNotEmpty) 'device_class': e.deviceClass,
    if (e.component == 'binary_sensor') ...{'payload_on': 'ON', 'payload_off': 'OFF'},
    if (e.component == 'sensor') 'state_class': 'measurement',
    if (e.unit.isNotEmpty) 'unit_of_measurement': e.unit,
  };
}

/// A sensor's readings as its entities take them: one it has not now is null (unknown).
Map<String, Object?> haSenseState(MeshSensor s, double now) {
  final live = s.live(now);
  if (!s.radar) {
    return {
      for (final e in haSenseEntitiesOf(s))
        e.object: e.component == 'binary_sensor' ? (live && s.n(e.key) == 1 ? 'ON' : 'OFF') : (live ? s.n(e.key) : null),
    };
  }
  return {
    'presence': s.presentAt(now) ? 'ON' : 'OFF',
    'heart_rate': live ? s.heartRate?.round() : null,
    'breath_rate': live ? s.breathRate?.round() : null,
    'distance': live && s.distance != null ? _r(s.distance!, 2) : null,
    'people': live ? s.people : 0,
    'illuminance': s.lux,
  };
}

/// One entity in Home Assistant.
class HaEntity {
  const HaEntity(this.kind, this.component, this.object, this.name, {this.icon = '', this.deviceClass = '', this.diagnostic = false, this.events = const []});

  /// Its kind's key ('' for the ones always there).
  final String kind;
  final String component; // event, binary_sensor, sensor
  final String object; // its object ID: the discovery topic's last level, its unique ID's end
  final String name, icon, deviceClass;
  final bool diagnostic;

  /// An event entity's event types.
  final List<String> events;
}

const haEntities = [
  HaEntity('alerts', 'event', 'detection', 'Detection', icon: 'mdi:radar', events: ['filter_hit', 'tracker', 'meshtastic', 'watched', 'following', 'staying']),
  HaEntity('alerts', 'binary_sensor', 'alert_active', 'Alert active', icon: 'mdi:alert-octagon'),
  HaEntity('alerts', 'binary_sensor', 'tracker_nearby', 'Tracker nearby', icon: 'mdi:tag-search'),
  HaEntity('alerts', 'sensor', 'detections', 'Devices detected', icon: 'mdi:radar'),
  HaEntity('alerts', 'sensor', 'alerts_hour', 'Alerts in the last hour', icon: 'mdi:bell-ring'),
  HaEntity('drones', 'event', 'drone', 'Drone', icon: 'mdi:quadcopter', events: ['remote_id', 'rotor']),
  HaEntity('drones', 'binary_sensor', 'drone_nearby', 'Drone nearby', icon: 'mdi:quadcopter'),
  HaEntity('drones', 'sensor', 'drones', 'Drones in the air', icon: 'mdi:quadcopter'),
  HaEntity('fpv', 'event', 'fpv', 'FPV video', icon: 'mdi:video-wireless', events: ['video', 'sdr']),
  HaEntity('fpv', 'binary_sensor', 'fpv_video', 'FPV video on the air', icon: 'mdi:video-wireless'),
  HaEntity('geofence', 'event', 'geofence', 'Geofence', icon: 'mdi:map-marker-radius', events: ['entered', 'left']),
  HaEntity('mesh', 'event', 'mesh', 'Mesh node', icon: 'mdi:lan', events: ['node_down', 'node_up', 'lost_node']),
  HaEntity('mesh', 'sensor', 'nodes_online', 'Nodes online', icon: 'mdi:access-point-network'),
  HaEntity('', 'sensor', 'last_detection', 'Last detection', icon: 'mdi:history'),
  HaEntity('', 'binary_sensor', 'linked', 'Board linked', deviceClass: 'connectivity', diagnostic: true),
];

/// The device the entities sit under, as Home Assistant names it.
String haDeviceName() => 'OUI SPY Recon ${deskMac ? 'Mac' : deskBuild ? (defaultTargetPlatform == TargetPlatform.linux ? 'Linux' : 'computer') : 'phone'}';

/// A topic prefix as typed, made one MQTT takes: no wildcards or spaces, no slash at either end.
String haTopicOf(String typed, String fallback) {
  final t = typed.trim().replaceAll(RegExp(r'[+#\s]'), '').replaceAll(RegExp(r'/+'), '/').replaceAll(RegExp(r'^/|/$'), '');
  return t.isEmpty ? fallback : t;
}

double _r(double v, int places) => double.parse(v.toStringAsFixed(places));

/// [ts] (s) as Home Assistant reads a time.
String haTime(double ts) => DateTime.fromMillisecondsSinceEpoch((ts * 1000).round(), isUtc: true).toIso8601String();

// ------------------------------------------------------------------ what Home Assistant is sent

/// [e]'s discovery config. [base] is where its states go (prefix/id).
Map<String, Object?> haConfig(HaEntity e, {required String base, required String id, required String device}) {
  final c = <String, Object?>{
    'name': e.name,
    'unique_id': 'ouispy_${id}_${e.object}',
    'has_entity_name': true,
    'availability_topic': '$base/status',
    'device': {
      'identifiers': ['ouispy_$id'],
      'name': device,
      'manufacturer': 'OUI SPY',
      'model': 'OUI SPY Recon app',
      'sw_version': appVersion,
    },
    'origin': {'name': 'OUI SPY Recon app', 'sw_version': appVersion},
    if (e.icon.isNotEmpty) 'icon': e.icon,
    if (e.deviceClass.isNotEmpty) 'device_class': e.deviceClass,
    if (e.diagnostic) 'entity_category': 'diagnostic',
  };
  switch (e.component) {
    case 'event':
      c['state_topic'] = '$base/event/${e.object}';
      c['event_types'] = e.events;
    case 'binary_sensor':
      c['state_topic'] = '$base/state';
      c['value_template'] = '{{ value_json.${e.object} }}';
      c['payload_on'] = 'ON';
      c['payload_off'] = 'OFF';
    default:
      if (e.object == 'last_detection') {
        c['state_topic'] = '$base/last';
        c['value_template'] = '{{ value_json.state }}';
        c['json_attributes_topic'] = '$base/last';
        c['json_attributes_template'] = '{{ value_json.attrs | tojson }}';
      } else {
        c['state_topic'] = '$base/state';
        c['value_template'] = '{{ value_json.${e.object} }}';
        c['state_class'] = 'measurement';
        if (e.object == 'drones') c['json_attributes_topic'] = '$base/drones';
      }
  }
  return c;
}

/// A position as Home Assistant's map reads one: [pre]latitude, [pre]longitude.
Map<String, Object?> _at(double? lat, double? lon, {String pre = ''}) =>
    lat == null || lon == null || (lat == 0 && lon == 0) ? const {} : {'${pre}latitude': _r(lat, 6), '${pre}longitude': _r(lon, 6)};

/// An alert's event type.
String haAlertType(Alert a) => a.follow != null
    ? 'following'
    : a.stay != null
    ? 'staying'
    : a.watch != null
    ? 'watched'
    : switch (a.kind?.kind) {
        DetKind.flock => 'flock',
        DetKind.police => 'police',
        DetKind.glasses => 'glasses',
        DetKind.drone => 'drone',
        DetKind.tracker => 'tracker',
        DetKind.meshtastic => 'meshtastic',
        DetKind.person => 'person',
        DetKind.sensor => 'sensor',
        null => 'filter_hit',
      };

/// An alert, as its event and the last detection carry it.
Map<String, Object?> haAlert(Alert a, Model m, {required bool positions}) {
  final d = a.det;
  final t = m.targets[d.mac];
  final n = m.nodes[d.node];
  final fix = t != null && t.triOk && m.now - t.triTs < 600 ? t : null; // its triangulated fix, fresh
  return {
    'event_type': haAlertType(a),
    'what': switch (a.kind?.kind) {
      _ when a.follow != null => 'Following you',
      _ when a.stay != null => 'Staying around',
      _ when a.watch != null => 'Watched device',
      DetKind.flock || DetKind.police || DetKind.glasses || DetKind.drone => a.kind!.what,
      DetKind.tracker => a.kind!.what,
      DetKind.meshtastic => 'Meshtastic node',
      DetKind.person => 'Presence (radar)',
      DetKind.sensor => a.kind!.what,
      null => 'Signature hit',
    },
    'label': m.labelOf(d.mac, d.descr),
    'mac': d.mac,
    if (d.name.isNotEmpty) 'name': d.name,
    if (d.descr.isNotEmpty) 'description': d.descr,
    'watch_rule': ?a.watch,
    'following': ?a.follow,
    'staying': ?a.stay,
    if (a.kind != null) 'kind': a.kind!.what,
    if (d.dom.isNotEmpty) 'radio': d.dom,
    if (d.type.isNotEmpty) 'filter': d.type,
    if (d.match.isNotEmpty) 'match': d.match,
    'rssi': ?d.rssi,
    if (d.node.isNotEmpty) 'node': m.nodeName(d.node),
    if (positions && fix != null) ...{..._at(fix.triLat, fix.triLon), 'accuracy_m': fix.triErr.round(), 'position': 'fix'},
    if (positions && fix == null && n != null && n.hasPos) ...{..._at(n.lat, n.lon), 'position': 'node'},
  };
}

/// A drone, as its event, the last detection and the drones' list carry it.
Map<String, Object?> haDrone(Drone d, Model m, {required bool positions}) => {
  'label': d.label,
  'mac': d.mac,
  if (d.serial.isNotEmpty) 'serial': d.serial,
  if (d.maker.isNotEmpty) 'maker': d.maker,
  if (d.ua.isNotEmpty) 'type': d.ua,
  if (d.op.isNotEmpty) 'operator': d.op,
  if (d.desc.isNotEmpty) 'description': d.desc,
  'tag': d.tag,
  'rssi': ?d.rssi,
  if (d.alt != null) 'altitude_m': _r(d.alt!, 1),
  if (d.hagl != null) 'height_m': _r(d.hagl!, 1),
  if (d.spd != null) 'speed_ms': _r(d.spd!, 1),
  if (d.vspd != null) 'vertical_speed_ms': _r(d.vspd!, 1),
  if (d.hdg != null) 'heading': d.hdg!.round(),
  'pilot_distance_m': ?d.pilotDist,
  if (d.closest.isNotEmpty) 'node': m.nodeName(d.closest),
  if (d.last > 0) 'heard': haTime(d.last),
  if (positions && d.hasPos) ..._at(d.lat, d.lon),
  if (positions && d.hasPilot) ..._at(d.plat, d.plon, pre: 'pilot_'),
};

/// The drones in the air now, newest first (10 at most): the drones sensor's attributes.
Map<String, Object?> haDrones(Model m, {required bool positions}) {
  final live = m.drones.values.where((d) => m.now - d.last < droneLiveS).toList()..sort((a, b) => b.last.compareTo(a.last));
  return {
    'drones': [for (final d in live.take(10)) haDrone(d, m, positions: positions)],
  };
}

/// What a geofence crossing's key says the thing is (geofence.dart _scan).
String _crossed(String key) => switch (key.split(':').first) {
  'd' => 'drone',
  'p' => 'pilot',
  't' => 'device',
  'n' => 'node',
  _ => 'you',
};

/// The device's states: the counts and binary sensors of the kinds switched on, and whether a
/// board is linked.
Map<String, Object?> haState(Model m, {required Set<String> kinds, required bool alertActive, required bool trackerNearby, required int alertsHour, required bool fpvOnAir}) {
  String on(bool v) => v ? 'ON' : 'OFF';
  final now = m.now;
  return {
    'linked': on(m.link == Link.up),
    if (kinds.contains('alerts')) ...{
      'alert_active': on(alertActive),
      'tracker_nearby': on(trackerNearby),
      'detections': m.targets.values.where((t) => t.hits > 0 && now - t.last < targetLiveS).length,
      'alerts_hour': alertsHour,
    },
    if (kinds.contains('drones')) ...{'drone_nearby': on(m.liveDrones > 0), 'drones': m.liveDrones},
    if (kinds.contains('fpv')) 'fpv_video': on(fpvOnAir),
    if (kinds.contains('mesh')) 'nodes_online': m.nodesOnline,
  };
}

// ------------------------------------------------------------------ the rate limit

/// The events' limit: a token bucket ([haBurst], one back each [haRefillS]) and each thing once
/// in its gap.
class HaLimit {
  HaLimit({this.burst = haBurst, this.refillS = haRefillS});
  final int burst;
  final double refillS;
  late double _tokens = burst.toDouble();
  double _at = 0;
  final _last = <String, double>{};

  /// Whether [key] has not gone within [gapS] of [now]; noted as gone if not.
  bool fresh(String key, double gapS, double now) {
    final was = _last[key];
    if (was != null && now - was < gapS) return false;
    if (_last.length > 5000) _last.removeWhere((_, t) => now - t > haRepeatS * 2);
    _last[key] = now;
    return true;
  }

  /// One from the bucket, if there is one.
  bool take(double now) {
    if (_at > 0) _tokens = math.min(burst.toDouble(), _tokens + (now - _at) / refillS);
    _at = now;
    if (_tokens < 1) return false;
    _tokens -= 1;
    return true;
  }
}

// ------------------------------------------------------------------ the connector

enum HaState { off, setup, connecting, connected, refused, untrusted, failed }

class HomeAssistant extends ChangeNotifier {
  HomeAssistant({
    FlutterSecureStorage? secrets,
    double Function()? clock,
    this.backoffS = const [2, 5, 15, 30, 60],
    this.keepAlive = 60,
    this.connectTimeout = const Duration(seconds: 10),
    this.birthDelay = const Duration(seconds: 2),
    this.stateGapS = haStateGapS,
    this.dronesGapS = haDronesGapS,
  }) : _secrets = secrets ?? const FlutterSecureStorage(mOptions: MacOsOptions(usesDataProtectionKeychain: false)),
       clock = clock ?? _wall;

  /// The app's (a test makes its own).
  static HomeAssistant I = HomeAssistant();

  static double _wall() => clockNow();

  final FlutterSecureStorage _secrets;

  /// Wall clock, s (a test sets its own).
  final double Function() clock;

  /// Seconds to wait before each try again after a failure; a refused login or an untrusted
  /// certificate waits 5 minutes (or a change here).
  final List<int> backoffS;
  final int keepAlive;
  final Duration connectTimeout;

  /// How long after Home Assistant says it is back (it started again) its device is sent again.
  final Duration birthDelay;

  /// The states' and the drones' gaps ([haStateGapS], [haDronesGapS]; a test sets its own).
  final double stateGapS, dronesGapS;

  /// When FPV video was last heard (wall clock, s): the receiver's finds and its lock, beside
  /// the events (main.dart reads Fpv; 0 when never).
  double Function() fpvLastHeard = () => 0;

  /// The device's name in Home Assistant.
  String Function() deviceName = haDeviceName;

  // ---- settings
  bool loaded = false;
  bool on = false;
  String host = '';
  int port = 1883;
  bool tls = false;

  /// The SHA-256 of the broker's certificate, trusted by hand ('' when none).
  String pin = '';
  String prefix = haPrefix;
  String discovery = haDiscoveryPrefix;
  Set<String> kinds = haKindsDefault.toSet();
  bool positions = false;

  /// This install's ID: the device's and every entity's in Home Assistant, and the topics'.
  String id = '';
  String _user = '', _pass = '';

  /// The login is what [_user] and [_pass] hold: read from the store, or set here. Not while
  /// the store could not be read (a locked keyring, or none): then an empty user field or no
  /// password typed on Save leaves the login kept there as it is, unread, not taken away.
  bool _loginKnown = true;
  SharedPreferences? _p;

  /// The broker's user name ('' when none); the password is never read back out.
  String get user => _user;
  bool get hasPassword => _pass.isNotEmpty;

  // ---- state
  HaState state = HaState.off;

  /// Why it is not connected (never a login).
  String error = '';

  /// A TLS broker's certificate that is not trusted: to look at, and trust by hand.
  MqttUntrusted? untrusted;

  /// When it connected, and when it tries again (wall clock, s; 0 when not).
  double since = 0, retryAt = 0;

  /// Events sent, and held back by the rate limit, since the app started.
  int events = 0, heldBack = 0;

  Model? _m;
  final _subs = <StreamSubscription<Object?>>[];
  StreamSubscription<MqttMessage>? _msgSub;
  MqttLite? _c;
  String _base = '', _disc = ''; // the link's: where its states and configs went
  int _gen = 0, _tries = 0;
  Timer? _retry, _tick, _stateT, _birthT;
  String? _lastState, _lastDrones;
  String _dronesWho = ''; // the drones in the air, by MAC, as last sent
  double _stateAt = 0, _dronesAt = 0, _lastAt = 0;
  Map<String, Object?>? _lastDetection; // the last detection: its words and details, retained
  // the mesh sensors on this link: each one's configs as they last went (its device name and
  // entities, to send again on a rename or a new reading), its last states, whether it was live
  final _senseCfg = <String, String>{}, _senseLast = <String, String>{};
  final _senseObjs = <String, Set<String>>{};
  final _senseLive = <String, bool>{};
  bool _lastDirty = false;
  final _limit = HaLimit();
  final _pending = <(String, String, double)>[]; // (topic, payload, when) made while down
  final _alertAt = <double>[];
  final _alerted = <String, (double, bool)>{}; // MAC -> (when it alerted, a tracker)
  final _droneHeard = <String, double>{};
  double _fpvAt = 0;

  String get base => '$prefix/$id';
  bool get connected => _c?.connected ?? false;

  /// [e] goes to Home Assistant: its kind is on (a geofence crossing needs Positions too).
  bool wants(HaEntity e) => e.kind.isEmpty || kindOn(e.kind);
  bool kindOn(String k) => kinds.contains(k) && (k != 'geofence' || positions);

  // ------------------------------------------------------------------ settings

  Future<void> load() async {
    final p = _p = await SharedPreferences.getInstance();
    on = p.getBool('ha.on') ?? false;
    host = p.getString('ha.host') ?? '';
    port = p.getInt('ha.port') ?? 1883;
    tls = p.getBool('ha.tls') ?? false;
    pin = p.getString('ha.pin') ?? '';
    prefix = p.getString('ha.prefix') ?? haPrefix;
    discovery = p.getString('ha.discovery') ?? haDiscoveryPrefix;
    final saved = p.getStringList('ha.kinds');
    kinds = (saved ?? haKindsDefault).where((k) => haKinds.any((x) => x.key == k)).toSet();
    // the mesh sensors came after these kinds were saved: on once, as on a new install (a later
    // switch off stays off)
    if (saved != null && !(p.getBool('ha.sensorsSeen') ?? false)) {
      kinds.add('sensors');
      await p.setStringList('ha.kinds', kinds.toList());
    }
    await p.setBool('ha.sensorsSeen', true);
    positions = p.getBool('ha.positions') ?? false;
    id = p.getString('ha.id') ?? '';
    if (id.isEmpty) {
      final r = math.Random.secure();
      id = [for (var i = 0; i < 4; i++) r.nextInt(256).toRadixString(16).padLeft(2, '0')].join();
      await p.setString('ha.id', id);
    }
    try {
      _user = await Secrets.get(_secrets, 'ha.user') ?? '';
      _pass = await Secrets.get(_secrets, 'ha.pass') ?? '';
      _loginKnown = true;
    } catch (_) {
      // the store could not be read (a restored backup on another phone, a Linux desktop with
      // no keyring or a locked one: Secrets.problem says so on the page): set it again
      _user = _pass = '';
      _loginKnown = false;
    }
    loaded = true;
    notifyListeners();
    await _apply();
  }

  Future<SharedPreferences> get _prefs async => _p ??= await SharedPreferences.getInstance();

  Future<void> setOn(bool v) async {
    if (on == v) return;
    on = v;
    await (await _prefs).setBool('ha.on', v);
    notifyListeners();
    await _apply();
  }

  /// The broker and the topics. [pass] null keeps the password saved; '' takes it away, as an
  /// empty [user] takes both away (both '': Forget the login). A login the store did not give up
  /// this run (a locked keyring) is not known to be empty: only what is typed now replaces it.
  Future<void> setBroker({required String host, required int port, required bool tls, required String user, String? pass, String? prefix, String? discovery}) async {
    final p = await _prefs;
    final moved = host.trim() != this.host || port != this.port || tls != this.tls;
    this.host = host.trim();
    this.port = port.clamp(1, 65535);
    if (moved) pin = ''; // a certificate trusted for one broker is not trusted for another
    this.tls = tls;
    this.prefix = haTopicOf(prefix ?? this.prefix, haPrefix);
    this.discovery = haTopicOf(discovery ?? this.discovery, haDiscoveryPrefix);
    await p.setString('ha.host', this.host);
    await p.setInt('ha.port', this.port);
    await p.setBool('ha.tls', tls);
    await p.setString('ha.pin', pin);
    await p.setString('ha.prefix', this.prefix);
    await p.setString('ha.discovery', this.discovery);
    final u = user.trim();
    final pw = u.isEmpty ? '' : (pass ?? _pass);
    // Forget the login: both go, read or not
    final forget = u.isEmpty && pass != null && pass.isEmpty;
    try {
      // a login not read this run: only what was typed now goes in, nothing is taken away
      if (_loginKnown || forget || u.isNotEmpty) await Secrets.put(_secrets, 'ha.user', u);
      if (_loginKnown || forget || (u.isNotEmpty && pass != null)) await Secrets.put(_secrets, 'ha.pass', pw);
      if (forget || (u.isNotEmpty && pass != null)) _loginKnown = true;
    } catch (_) {
      // kept for this run anyway, and the page says why it is not kept after (Secrets.problem)
    }
    _user = u;
    _pass = pw;
    untrusted = null;
    notifyListeners();
    await _restart();
  }

  Future<void> setKind(String k, bool v) async {
    if (v ? !kinds.add(k) : !kinds.remove(k)) return;
    await (await _prefs).setStringList('ha.kinds', [for (final x in haKinds) if (kinds.contains(x.key)) x.key]);
    notifyListeners();
    _configs();
  }

  Future<void> setPositions(bool v) async {
    if (positions == v) return;
    positions = v;
    final p = await _prefs;
    await p.setBool('ha.positions', v);
    // what the broker keeps that was sent with positions goes again without them (and the
    // other way round)
    _lastDirty = _lastDetection != null;
    notifyListeners();
    _configs(); // the geofence comes or goes with it, the states and the drones again
  }

  /// Trusts the certificate the broker showed ([untrusted]) and connects again.
  Future<void> trustCertificate() async {
    final u = untrusted;
    if (u == null) return;
    pin = u.sha256;
    untrusted = null;
    await (await _prefs).setString('ha.pin', pin);
    notifyListeners();
    await _restart();
  }

  /// Takes the device and its entities out of Home Assistant (their retained configs and states
  /// cleared on the broker), then switches off. Needs the link up; false when it is not.
  Future<bool> remove() async {
    final c = _c;
    if (c == null || !c.connected) return false;
    _retire(c, configs: true);
    c.publish('$_base/status', '', retain: true);
    _lastDetection = null;
    _lastDirty = false;
    _gen++;
    _c = null;
    await c.close();
    await setOn(false);
    return true;
  }

  // ------------------------------------------------------------------ the inputs

  /// Follows [m]: its alerts, drone reports, FPV finds, geofence crossings and mesh events.
  void attach(Model m) {
    for (final s in _subs) {
      unawaited(s.cancel());
    }
    _subs.clear();
    _m?.removeListener(_changed);
    _m = m;
    m.addListener(_changed);
    _subs
      ..add(m.allAlerts.listen(_alert))
      ..add(m.droneReports.listen(_droneReport))
      ..add(m.meshEvents.listen(_meshEvent));
    unawaited(_apply());
  }

  /// A rotor the Recon's microphone marked (main.dart, RotorMic.onNew).
  void rotor(RotorDet d) {
    if (!on) return;
    _event('drones', 'drone', 'rotor', 60, {
      'event_type': 'rotor',
      'hz': _r(d.hz, 1),
      'harmonics': d.harmonics,
      'rise_db': _r(d.rise, 1),
      if (positions) ..._at(d.lat, d.lon),
    }, last: 'Rotor ${d.hz.round()} Hz');
  }

  void _alert(Alert a) {
    final m = _m;
    if (!on || m == null || !kindOn('alerts')) return;
    final now = clock();
    _alertAt.add(now);
    _alertAt.removeWhere((t) => now - t > 3600);
    _alerted[a.det.mac] = (now, a.kind?.tracker ?? false);
    final p = haAlert(a, m, positions: positions);
    // (one following us or staying around has its own gap: a filter hit of it a moment ago holds
    // back nothing)
    final key = a.follow != null ? 'follow|${a.det.mac}' : (a.stay != null ? 'stay|${a.det.mac}' : a.det.mac);
    _event('alerts', 'detection', key, haRepeatS, p, last: '${p['what']}: ${p['label']}');
    _changed();
  }

  void _droneReport(Drone d) {
    final m = _m;
    if (!on || m == null || !kindOn('drones')) return;
    final now = clock();
    final prev = _droneHeard[d.mac];
    _droneHeard[d.mac] = now;
    if (_droneHeard.length > 2000) _droneHeard.removeWhere((_, t) => now - t > 3600);
    // news: a drone heard for the first time, or again after the stale-out; never a report of
    // the past (a Recon's catch-up)
    if (prev != null && now - prev < droneLiveS) return;
    if (m.now - d.last >= droneLiveS) return;
    _event('drones', 'drone', d.mac, haRepeatS, {'event_type': 'remote_id', ...haDrone(d, m, positions: positions)}, last: 'Drone: ${d.label}');
  }

  void _meshEvent(MeshEvent e) {
    if (!on) return;
    final x = e.data;
    switch (e.kind) {
      case MeshEventKind.drone:
        final fpv = x['fpv'];
        if (fpv == null) return; // a Remote ID drone: its reports say it (_droneReport)
        if (!kindOn('fpv')) return;
        _fpvAt = clock();
        final sdr = fpv == 'sdr';
        double? n(Object? v) => v is num ? v.toDouble() : null;
        _event('fpv', 'fpv', '$fpv:${x['channel']}', haRepeatS, {
          'event_type': sdr ? 'sdr' : 'video',
          'channel': '${x['channel'] ?? ''}',
          'mhz': x['mhz'],
          if (x['signal'] != null) 'signal_pct': x['signal'],
          if (x['db'] != null) 'over_noise_db': x['db'],
          if (positions) ..._at(n(x['lat']), n(x['lon'])),
        }, last: '${sdr ? 'FPV signal on the SDR' : 'FPV video'} ${x['channel']} ${x['mhz']} MHz');
        _changed();
      case MeshEventKind.geofence:
        final entered = x['entered'] == true;
        _event('geofence', 'geofence', '${x['key']}|${x['area']}|$entered', 60, {
          'event_type': entered ? 'entered' : 'left',
          'area': x['area'],
          'who': x['who'],
          'what': _crossed('${x['key'] ?? ''}'),
        }, last: '${x['who']} ${entered ? 'entered' : 'left'} ${x['area']}');
      case MeshEventKind.nodeDown || MeshEventKind.nodeUp || MeshEventKind.lostNode:
        final type = switch (e.kind) {
          MeshEventKind.nodeDown => 'node_down',
          MeshEventKind.nodeUp => 'node_up',
          _ => 'lost_node',
        };
        _event('mesh', 'mesh', '$type:${e.id}', 60, {
          'event_type': type,
          'node': x['name'] ?? e.id,
          'node_id': x['node'] ?? e.id,
          if ('${x['how'] ?? ''}'.isNotEmpty) 'how': x['how'],
        });
    }
  }

  /// An event for [entity] (of [kind]): [key] once in [gapS], then the rate limit. [last] is the
  /// last detection's words (none for the mesh's news, which is no detection).
  void _event(String kind, String entity, String key, double gapS, Map<String, Object?> p, {String? last}) {
    if (!on || !kindOn(kind)) return;
    final now = clock();
    if (!_limit.fresh('$entity|$key', gapS, now)) return;
    final body = {...p, 'time': haTime(now)};
    if (last != null) {
      // retained, and with the states' gap: a burst of detections is one update of it
      _lastDetection = {
        'state': last.length > 200 ? last.substring(0, 200) : last,
        'attrs': {'kind': entity, ...body},
      };
      _lastDirty = true;
      _changed();
    }
    if (!_limit.take(now)) {
      heldBack++;
      notifyListeners();
      return;
    }
    final js = _encode(body);
    final c = _c;
    if (c != null && c.connected) {
      c.publish('$_base/event/$entity', js);
      events++;
    } else {
      _pending.add((entity, js, now));
      if (_pending.length > 50) _pending.removeAt(0);
    }
    notifyListeners();
  }

  static const _placeKeys = {'latitude', 'longitude', 'pilot_latitude', 'pilot_longitude', 'accuracy_m', 'position'};

  /// The last detection without its place (Positions switched off since it was made).
  static Map<String, Object?> _unplaced(Map<String, Object?> l) => {
    'state': l['state'],
    'attrs': {
      for (final e in ((l['attrs'] as Map?) ?? const {}).entries)
        if (!_placeKeys.contains(e.key)) '${e.key}': e.value,
    },
  };

  /// [p] as sent: JSON, with every position taken out unless Positions is on.
  String _encode(Object p) {
    final s = jsonEncode(p);
    return positions ? s : hidePositions(s);
  }

  // ------------------------------------------------------------------ the states

  bool _active(double now, {required bool trackers}) {
    final m = _m;
    if (m == null) return false;
    _alerted.removeWhere((_, v) => now - v.$1 > 3600);
    for (final e in _alerted.entries) {
      if (trackers && !e.value.$2) continue;
      if (now - e.value.$1 < haAlertHoldS) return true;
      final t = m.targets[e.key];
      if (t != null && m.now - t.last < haAlertHoldS) return true;
    }
    return false;
  }

  Map<String, Object?> _stateNow() {
    final now = clock();
    _alertAt.removeWhere((t) => now - t > 3600);
    return haState(
      _m!,
      kinds: {for (final k in kinds) if (kindOn(k)) k},
      alertActive: _active(now, trackers: false),
      trackerNearby: _active(now, trackers: true),
      alertsHour: _alertAt.length,
      fpvOnAir: now - math.max(_fpvAt, fpvLastHeard()) < haFpvHoldS,
    );
  }

  /// The model changed: the states looked at again shortly.
  void _changed() {
    if (_c == null) return;
    _stateT ??= Timer(const Duration(milliseconds: 500), () {
      _stateT = null;
      _publishState();
    });
  }

  void _publishState({bool force = false}) {
    final c = _c, m = _m;
    if (c == null || !c.connected || m == null) return;
    final now = clock();
    final js = _encode(_stateNow());
    if (force || js != _lastState) {
      if (!force && now - _stateAt < stateGapS) {
        _stateT ??= Timer(Duration(milliseconds: ((stateGapS - (now - _stateAt)) * 1000).ceil()), () {
          _stateT = null;
          _publishState();
        });
      } else {
        c.publish('$_base/state', js, retain: true);
        _lastState = js;
        _stateAt = now;
      }
    }
    if (kindOn('drones')) {
      final live = haDrones(m, positions: positions);
      final dj = _encode(live);
      // a drone come or gone goes at once; one moving or its signal changing, [dronesGapS] apart
      final who = [for (final d in live['drones'] as List) (d as Map)['mac']].join(',');
      if (force || (dj != _lastDrones && (who != _dronesWho || now - _dronesAt >= dronesGapS))) {
        c.publish('$_base/drones', dj, retain: true);
        _lastDrones = dj;
        _dronesWho = who;
        _dronesAt = now;
      }
    }
    _publishSensors(force);
    final l = _lastDetection;
    if (l != null && _lastDirty) {
      if (force || now - _lastAt >= stateGapS) {
        c.publish('$_base/last', _encode(positions ? l : _unplaced(l)), retain: true);
        _lastDirty = false;
        _lastAt = now;
        unawaited(_prefs.then((p) => p.setBool('ha.lastPos', positions)));
      } else {
        _stateT ??= Timer(Duration(milliseconds: ((stateGapS - (now - _lastAt)) * 1000).ceil()), () {
          _stateT = null;
          _publishState();
        });
      }
    }
  }

  /// Each mesh sensor as a device of its own (haSenseEntitiesOf): its configs when it is new,
  /// renamed or sends a new reading, whether it is there, and its readings as they change. The
  /// kind switched off: every one of them leaves Home Assistant.
  void _publishSensors(bool force) {
    final c = _c, m = _m;
    if (c == null || !c.connected || m == null) return;
    final want = kindOn('sensors');
    final now = m.now;
    for (final s in m.sensors.values) {
      final node = s.node;
      if (!want) {
        if (_senseCfg.remove(node) != null) _senseGone(c, node);
        continue;
      }
      final ents = haSenseEntitiesOf(s);
      if (ents.isEmpty) continue;
      final dev = haSenseDevice(m.nodes[node]?.alias ?? '', node);
      final objs = {for (final e in ents) e.object};
      final had = _senseObjs[node] ?? const <String>{};
      if (force || _senseCfg[node] != dev || !had.containsAll(objs)) {
        for (final e in ents) {
          c.publish(_senseCfgTopic(e.component, e.object, node), jsonEncode(haSenseConfig(e, base: _base, id: id, node: node, device: dev, kind: s.kind)), retain: true);
        }
        _senseCfg[node] = dev;
        _senseObjs[node] = {...had, ...objs};
      }
      final live = s.live(now);
      if (force || _senseLive[node] != live) {
        c.publish('$_base/sensor/$node/avail', live ? 'online' : 'offline', retain: true);
        _senseLive[node] = live;
      }
      final js = _encode(haSenseState(s, now));
      if (force || _senseLast[node] != js) {
        c.publish('$_base/sensor/$node', js, retain: true);
        _senseLast[node] = js;
      }
    }
  }

  String _senseCfgTopic(String component, String object, String node) => '$_disc/$component/ouispy_${id}_${node.toLowerCase()}/$object/config';

  /// A mesh sensor's device out of Home Assistant: its configs and its retained states cleared.
  void _senseGone(MqttLite c, String node) {
    final objs = _senseObjs.remove(node) ?? const <String>{};
    final s = _m?.sensors[node];
    final ents = [...haRadarEntities, if (s != null) ...haSenseEntitiesOf(s)];
    for (final e in ents) {
      if (objs.contains(e.object) || s == null) c.publish(_senseCfgTopic(e.component, e.object, node), '', retain: true);
    }
    c.publish('$_base/sensor/$node', '', retain: true);
    c.publish('$_base/sensor/$node/avail', '', retain: true);
    _senseLast.remove(node);
    _senseLive.remove(node);
  }

  // ------------------------------------------------------------------ the link

  Future<void> _apply() async {
    final want = on && host.isNotEmpty && _m != null && loaded;
    if (want && (_c == null && _retry == null && state != HaState.connecting)) return _restart();
    if (!want) {
      await _stop();
      _set(on && loaded && host.isEmpty ? HaState.setup : HaState.off);
    }
  }

  Future<void> _restart() async {
    await _stop();
    if (!(on && host.isNotEmpty && _m != null && loaded)) {
      _set(on && host.isEmpty ? HaState.setup : HaState.off);
      return;
    }
    await _connect();
  }

  Future<void> _connect() async {
    final gen = ++_gen;
    _retry?.cancel();
    _retry = null;
    final b = base, d = discovery;
    _set(HaState.connecting);
    final c = MqttLite(
      host: host,
      port: port,
      clientId: 'ouispy-$id',
      tls: tls,
      pin: pin,
      user: _user,
      pass: _pass,
      keepAlive: keepAlive,
      willTopic: '$b/status',
      willPayload: 'offline',
    );
    try {
      await c.connect(timeout: connectTimeout);
    } catch (e) {
      if (gen == _gen) _failed(e);
      return;
    }
    if (gen != _gen || !on) {
      unawaited(c.close());
      return;
    }
    _c = c;
    _base = b;
    _disc = d;
    _tries = 0;
    since = clock();
    retryAt = 0;
    untrusted = null;
    error = '';
    unawaited(_msgSub?.cancel());
    _msgSub = c.messages.listen(_message);
    unawaited(
      c.done.then((why) {
        if (gen != _gen || !identical(_c, c)) return;
        _c = null;
        _tick?.cancel();
        _failed(why ?? const MqttTimeout('the link closed'));
      }),
    );
    c.subscribe('$d/status'); // Home Assistant's own birth and will: its device again when it is back
    _announce();
    final now = clock();
    for (final (entity, js, at) in _pending) {
      if (now - at < haQueueS) {
        c.publish('$b/event/$entity', js);
        events++;
      }
    }
    _pending.clear();
    _tick?.cancel();
    _tick = Timer.periodic(const Duration(seconds: 5), (_) => _publishState());
    _set(HaState.connected);
  }

  /// The device as it stands: online, every entity's config (empty for the ones not wanted, so
  /// they go from Home Assistant), the states and the last detection.
  void _announce() {
    final c = _c;
    if (c == null || !c.connected) return;
    c.publish('$_base/status', 'online', retain: true);
    if (_lastDetection != null) {
      _lastDirty = true;
    } else if (!positions && (_p?.getBool('ha.lastPos') ?? false)) {
      // the last detection the broker keeps went with positions (an earlier run), and positions
      // are off now: it goes, rather than stay there with them
      c.publish('$_base/last', '', retain: true);
      unawaited(_prefs.then((p) => p.setBool('ha.lastPos', false)));
    }
    _configs(); // and the states, forced
  }

  void _configs() {
    final c = _c;
    if (c == null || !c.connected) return;
    final dev = deviceName();
    for (final e in haEntities) {
      c.publish('$_disc/${e.component}/ouispy_$id/${e.object}/config', wants(e) ? jsonEncode(haConfig(e, base: _base, id: id, device: dev)) : '', retain: true);
    }
    _publishState(force: true);
  }

  /// This link's retained states cleared (and with [configs] its entities too).
  void _retire(MqttLite c, {bool configs = false}) {
    if (!c.connected) return;
    if (configs) {
      for (final e in haEntities) {
        c.publish('$_disc/${e.component}/ouispy_$id/${e.object}/config', '', retain: true);
      }
    }
    for (final node in _senseCfg.keys.toList()) {
      _senseGone(c, node);
    }
    _senseCfg.clear();
    for (final t in ['state', 'drones', 'last']) {
      c.publish('$_base/$t', '', retain: true);
    }
    _lastDirty = _lastDetection != null; // to go again, to the new place
  }

  void _message(MqttMessage msg) {
    if (msg.topic != '$_disc/status' || msg.payload.trim() != 'online') return;
    // Home Assistant started again: everything once more, after a moment (its MQTT is just up)
    _birthT?.cancel();
    _birthT = Timer(birthDelay, _announce);
  }

  Future<void> _stop() async {
    _gen++;
    _retry?.cancel();
    _retry = null;
    _tick?.cancel();
    _tick = null;
    _stateT?.cancel();
    _stateT = null;
    _birthT?.cancel();
    unawaited(_msgSub?.cancel());
    _msgSub = null;
    final c = _c;
    _c = null;
    _lastState = _lastDrones = null;
    _senseCfg.clear();
    _senseLast.clear();
    _senseObjs.clear();
    _senseLive.clear();
    if (c == null) return;
    // a new prefix or discovery prefix: the old place is left clean (entities, where they moved)
    if (c.connected && (_base != base || _disc != discovery)) _retire(c, configs: _disc != discovery);
    if (c.connected) c.publish('$_base/status', 'offline', retain: true);
    await c.close();
  }

  void _failed(Object e) {
    _retry?.cancel(); // one try again waiting, never two
    final long = (e is MqttRefused && e.auth) || e is MqttUntrusted;
    untrusted = e is MqttUntrusted ? e : null;
    error = _why(e);
    final wait = long ? 300 : backoffS[math.min(_tries, backoffS.length - 1)];
    _tries++;
    retryAt = clock() + wait;
    _retry = Timer(Duration(seconds: wait), () {
      _retry = null;
      if (on) unawaited(_connect());
    });
    _set(e is MqttRefused ? HaState.refused : (e is MqttUntrusted ? HaState.untrusted : HaState.failed));
  }

  /// [e] in a few words: what went wrong, never the login.
  String _why(Object e) {
    final w = switch (e) {
      MqttRefused r => r.reason,
      MqttUntrusted _ => 'the broker\'s certificate is not one $thisMachine trusts',
      MqttTimeout t => t.what,
      TimeoutException _ => 'no answer from $host:$port',
      TlsException t when '${t.osError?.message ?? ''} ${t.message}'.contains('WRONG_VERSION_NUMBER') => 'the broker does not answer in TLS here: its TLS port is often 8883',
      TlsException t => 'TLS failed: ${t.osError?.message.isNotEmpty == true ? t.osError!.message : t.message}',
      SocketException s => _sock(s),
      _ => '$e',
    };
    var out = w;
    for (final secret in [_pass, _user]) {
      if (secret.length >= 3) out = out.replaceAll(secret, '***');
    }
    return out;
  }

  String _sock(SocketException s) {
    final os = s.osError?.message ?? '';
    final m = '${s.message} $os'.toLowerCase();
    if (m.contains('host lookup') || m.contains('nodename') || m.contains('not known') || m.contains('no address')) return 'no host called $host was found';
    if (m.contains('refused')) return 'nothing answers on $host:$port: is the broker running there?';
    if (m.contains('timed out')) return 'no answer from $host:$port';
    if (m.contains('unreachable') || m.contains('no route')) return '$host cannot be reached from $thisMachine';
    if (m.contains('closed')) return 'the broker closed the connection';
    return os.isNotEmpty ? os : s.message;
  }

  void _set(HaState s) {
    final was = state;
    state = s;
    if (s != was) debugPrint('home assistant: ${s.name}${host.isEmpty ? '' : ' $host:$port'}${error.isEmpty || s == HaState.connected ? '' : ' ($error)'}');
    notifyListeners();
  }

  @override
  void dispose() {
    _retry?.cancel();
    unawaited(_stop());
    for (final s in _subs) {
      unawaited(s.cancel());
    }
    _m?.removeListener(_changed);
    super.dispose();
  }
}
