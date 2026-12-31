// The fleet's mesh sensors (firmware sensor-node/, lib/oui_mesh/src/sense_core.h): each SENSE line a
// board prints for one, kept as that sensor node's latest readings and a few minutes of them for the
// graphs. A sensor says what it is ("kind") and names its own readings, so a new kind of sensor shows
// here with no new app: its numbers as labelled tiles ([senseLabels], else the key itself).
//
// The first is the radar, Seeed's MR60BHA2 kit (sensor-node/src/mr60_core.h):
//   pres   someone there (0/1)
//   hr     heart rate, beats a minute         br   breathing rate, breaths a minute
//   dist   metres to the person               n    people it tracks
//   tg     each person [x, y, v]: metres across its face (+ to its right, as it faces), metres out
//          from it, metres a second (Doppler)
//   lux    the room's light
//   fov, rng, vr  its cone: degrees across, presence range, heart and breathing range (metres)
//
// Where a sensor is and which way it faces is the phone's to know: placed on the map as any node
// (lat, lon), aimed from its card (aim: degrees from true north it faces). The radar's people are
// put on the map from there ([senseSpot]).
//
// A radar also sends its people fast, as the radar sees them: a TRACK line up to ten times a second
// while someone moves (firmware sense_core.h sense_track_line), its newest taken ([trackIngest]):
//   {"node":"5E2A01","seq":812,"pres":1,"n":1,"dist":0.84,"tg":[[0.12,0.80,0.17]]}
// ("dist" only when known, "tg" only with people). While they keep coming, who is there and where is
// theirs; heart rate, breathing and the light stay the SENSE lines'.
import 'dart:math' as math;

/// A sensor heard within this long is live; a radar sends every 15 s with nobody there.
const senseLiveS = 45.0;

/// While someone is there a radar reports every second (sensor-node SENSE_LIVE_MS), and a frame a
/// second for 5 s after anyone comes or goes: someone there holds only while those reports keep
/// coming, this long at most since the last (the user: "We want more realtime, instant"). A report
/// lost on the way is no "someone there" lingering for the 45 s it stays live.
const senseFreshS = 6.0;

/// Its numbers kept this long for the graphs.
const senseHistS = 600.0;

/// While a radar's TRACK lines keep coming (one within this long), its SENSE lines leave who is there
/// and where to them: a SENSE line is up to a second behind (firmware sense_store.h
/// SENSE_TRACK_HOLD_MS). With none for this long, a TRACK line of any number is taken: a radar started
/// again counts from 0.
const senseTrackHoldS = 1.5;

/// The cones move with a radar's TRACK lines this often at most (ms; Model.senseMoved).
const senseMovedMs = 200;

/// A radar's people (who is there, where, how far) are drawn and pinged only this long after a line last
/// said them: four of its TRACK keepalives (0.5 s apart), or a SENSE line (a second apart, its copies up
/// to 0.7 s late) and a little. Past it the radar is silent: its people are gone from the cones, the map
/// and the trackers, never shown old (the user: "i walked away and the alien one kept on beeping";
/// firmware sense_store.h SENSE_PEOPLE_MS).
const sensePeopleS = 2.0;

/// A SENSE line no newer than the last taken (its number) is let go this long after it: a relay's copy
/// overtaken, the LoRa bridge's seconds late, the same frame from two boards. It says what was, never
/// someone shown again after they went (firmware sense_store.h SENSE_SEQ_HOLD_MS). With none taken for
/// this long, any: a radar started again counts from 1.
const senseSeqHoldS = 60.0;

/// A SENSE line this many or more behind the last taken: its radar started again, taken at once
/// (firmware sense_store.h SENSE_SEQ_BACK).
const senseSeqBack = 64;

/// Whether TRACK number [a] comes after [b]: 16 bits, going round (firmware sense_seq_newer).
bool senseSeqNewer(int a, int b) {
  final d = (a - b) & 0xffff;
  return d != 0 && d < 0x8000;
}

/// One person in a radar's cone.
class SensePerson {
  const SensePerson(this.x, this.y, this.v);

  /// Metres across its face (+ to its right as it faces) and out from it; metres a second.
  final double x, y, v;

  /// Metres from the radar.
  double get range => math.sqrt(x * x + y * y);

  /// Degrees off its facing, + to its right.
  double get bearing => math.atan2(x, y) * 180 / math.pi;
}

class MeshSensor {
  MeshSensor(this.node);

  /// Its node's id (six hex digits).
  final String node;

  /// What it is: "radar", or whatever a sensor says it is.
  String kind = '';

  /// The newest readings as the sensor sent them (node, seq and ev taken out).
  Map<String, Object?> v = const {};

  /// Its newest cfg frame ("cfg":1, firmware sense_core.h sense_cfg_text): its place ("at"), its
  /// facing ("aim") and its cone as it keeps them. The readings ([v]) are left as they were.
  Map<String, Object?> cfg = const {};

  /// When it was first and last heard (seconds since the epoch); its last frame's number.
  double first = 0, last = 0;
  int seq = -1;

  /// Frames heard, and frames its numbers say went missing on the way.
  int frames = 0, missed = 0;

  /// When its newest SENSE line was taken (0 never), and those let go as late ([senseSeqHoldS]).
  double senseAt = 0;
  int senseLate = 0;

  /// Its newest TRACK line's number and when it came (0 never); TRACK lines taken, and those let go
  /// (a copy, or late).
  int trackSeq = -1, trackFrames = 0, trackOld = 0;
  double trackLast = 0;

  /// When who is there and where was last said (a TRACK line, or a SENSE line not held back): the
  /// motion tracker follows its people from each.
  double readAt = 0;

  /// Its TRACK lines are coming ([senseTrackHoldS]): who is there and where is theirs.
  bool trackHolds(double now) => trackLast > 0 && now - trackLast >= 0 && now - trackLast < senseTrackHoldS;

  /// When a line last said who is there: [readAt]'s, or a SENSE line its TRACK lines held back that
  /// agrees (still so). Its people hold [peopleS] from it.
  double saidAt = 0;

  /// How long its people hold after a line said them (s).
  double get peopleS => sensePeopleS;

  /// Its people now: someone there as its lines say, said within [peopleS] of [now]. Only then are they
  /// drawn, their distance shown, the motion tracker pinged.
  bool peopleAt(double now) {
    final at = saidAt > 0 ? saidAt : readAt;
    return present && at > 0 && now - at >= 0 && now - at <= peopleS;
  }

  /// Gone silent at [now]: said someone was there but no line has said so within [peopleS], or not
  /// heard within [senseLiveS]. The motion tracker says the radar is silent then, never shows its old
  /// people.
  bool silentAt(double now) => (last > 0 && !live(now)) || (present && !peopleAt(now));

  /// Its people as shown now: [persons] while [peopleAt], none after.
  List<SensePerson> personsAt(double now) => peopleAt(now) ? persons : const [];

  /// Its distance as shown now: while [peopleAt], null after.
  double? distanceAt(double now) => peopleAt(now) ? distance : null;

  /// When someone was last seen to come (a radar's presence going 0 to 1), 0 never.
  double presentSince = 0, goneSince = 0;

  /// Its numbers over the last [senseHistS] seconds, oldest first.
  final hist = <(double, Map<String, num>)>[];

  bool get radar => kind == 'radar';
  bool live(double now) => last > 0 && now - last < senseLiveS;

  num? n(String k) {
    final x = v[k] ?? (k == 'fov' || k == 'rng' || k == 'vr' ? cfg[k] : null);
    return x is num && x.isFinite ? x : null;
  }

  /// Its newest report says someone is there (however old: [presentAt] for now).
  bool get present => n('pres') == 1;

  /// Someone there now: its newest report says so and is fresh ([senseFreshS]).
  bool presentAt(double now) => present && last > 0 && now - last <= senseFreshS;

  /// Its newest report said someone was there, but no report has come for [senseFreshS]: unknown,
  /// shown as no report, never as someone there.
  bool staleAt(double now) => present && !presentAt(now);

  /// A report came within [senseFreshS] of [now]: what it says is now (the motion tracker lights and
  /// pings its people only then).
  bool freshAt(double now) => last > 0 && now - last <= senseFreshS;
  double? get heartRate => _pos(n('hr'));
  double? get breathRate => _pos(n('br'));
  double? get distance => _pos(n('dist'));
  int get people => present ? math.max(1, n('n')?.round() ?? 1) : 0;
  int? get lux => n('lux')?.round();

  /// Its gate on someone there, as its cfg frame says it (sensor-node mr60_core.h): counted once said
  /// for [gateSecs] seconds and placed within [gateRange] metres (6: anywhere it sees). Null: firmware
  /// from before it.
  double? get gateRange => _cfgNum('gm');
  double? get gateSecs => _cfgNum('gs');
  double? _cfgNum(String k) {
    final x = cfg[k];
    return x is num && x.isFinite ? x.toDouble() : null;
  }

  /// Its cone: degrees across, presence range and vitals range in metres.
  double get fov => (n('fov') ?? 120).toDouble().clamp(10, 360).toDouble();
  double get range => (n('rng') ?? 6).toDouble().clamp(0.5, 100).toDouble();
  double? get vitalsRange => _pos(n('vr'));

  /// The people it tracks now, where it says each is.
  List<SensePerson> get persons {
    final t = v['tg'];
    if (t is! List || !present) return const [];
    return [
      for (final p in t)
        if (p is List && p.length >= 2 && p[0] is num && p[1] is num && (p[0] as num).isFinite && (p[1] as num).isFinite)
          SensePerson((p[0] as num).toDouble(), (p[1] as num).toDouble(), p.length > 2 && p[2] is num ? (p[2] as num).toDouble() : 0),
    ];
  }

  /// Its people as the motion tracker places them (views/motion_tracker.dart): each it tracks; with
  /// none placed but someone there at a distance, one straight ahead at that distance. None once its
  /// people are past [peopleAt] (gone silent, or gone): only what it reports now, nothing made up.
  List<SensePerson> contacts(double now) {
    if (!peopleAt(now)) return const [];
    final p = persons;
    if (p.isNotEmpty) return p;
    final d = distance;
    return d == null ? const [] : [SensePerson(0, d, 0)];
  }

  /// How far the nearest of [contacts] is (m); null with none.
  double? nearest(double now) {
    final c = contacts(now);
    return c.isEmpty ? null : c.map((p) => p.range).reduce(math.min);
  }

  /// One number's history, oldest first: (time, value).
  List<(double, double)> series(String k) => [
    for (final (t, m) in hist)
      if (m[k] != null) (t, m[k]!.toDouble()),
  ];

  static double? _pos(num? x) => x == null || x <= 0 ? null : x.toDouble();
}

/// Readings the tiles name: key -> (label, unit, decimals). A key not here shows as itself.
const senseLabels = <String, (String, String, int)>{
  'hr': ('Heart rate', 'bpm', 0),
  'br': ('Breathing', '/min', 0),
  'dist': ('Distance', 'm', 2),
  'n': ('People', '', 0),
  'lux': ('Light', 'lx', 0),
  // for the sensors to come: the Grove port's names (sensors_view.dart)
  't': ('Temperature', '°C', 1),
  'h': ('Humidity', '%', 0),
  'p': ('Pressure', 'hPa', 1),
  'co2': ('CO2', 'ppm', 0),
  'tvoc': ('TVOC', 'ppb', 0),
  'db': ('Sound', 'dB', 0),
  'pm1': ('PM1.0', 'µg/m³', 0),
  'pm25': ('PM2.5', 'µg/m³', 0),
  'pm10': ('PM10', 'µg/m³', 0),
  'v': ('Voltage', 'V', 3),
  'i': ('Current', 'A', 3),
};

/// Keys that are no reading of their own (the line's, the sensor's cone, the people's places).
const senseNotTiles = {'node', 'seq', 'ev', 'kind', 'pres', 'tg', 'fov', 'rng', 'vr'};

/// A SENSE line (its JSON) into [sensors]: the sensor it names made or brought up to date. Null
/// when the line names no node, or is let go as late (no newer than the last taken, [senseSeqHoldS]);
/// else the sensor, with [came] true when someone just came.
({MeshSensor s, bool came, bool went})? senseIngest(Map<String, MeshSensor> sensors, Map<String, dynamic> o, double now) {
  final id = '${o['node'] ?? ''}'.toUpperCase();
  if (!RegExp(r'^[0-9A-F]{6}$').hasMatch(id)) return null;
  final s = sensors.putIfAbsent(id, () => MeshSensor(id)..first = now);
  final seq = o['seq'] is num ? (o['seq'] as num).toInt() : -1;
  if (seq >= 0 &&
      s.seq >= 0 &&
      s.senseAt > 0 &&
      now - s.senseAt >= 0 &&
      now - s.senseAt < senseSeqHoldS &&
      !senseSeqNewer(seq, s.seq) &&
      ((s.seq - seq) & 0xffff) < senseSeqBack) {
    s.senseLate++;
    return null;
  }
  if (s.seq >= 0 && seq > s.seq && seq - s.seq < 1000) s.missed += seq - s.seq - 1;
  final wasPresent = s.present;
  s.seq = seq;
  s.senseAt = now;
  s.frames++;
  s.last = now;
  s.kind = '${o['kind'] ?? s.kind}';
  // its place, facing and cone (local_mesh.dart takes the place and facing for the map): the
  // readings stay as they were, nothing comes or goes
  if (o['cfg'] == 1) {
    s.cfg = {
      for (final e in o.entries)
        if (e.key != 'node' && e.key != 'seq' && e.key != 'ev') e.key: e.value,
    };
    return (s: s, came: false, went: false);
  }
  final v = <String, Object?>{
    for (final e in o.entries)
      if (e.key != 'node' && e.key != 'seq' && e.key != 'ev') e.key: e.value,
  };
  if (s.trackHolds(now)) {
    // its TRACK lines are newer: who is there and where stay theirs; agreeing, it says they still are
    final p = o['pres'];
    if (p is num && (p != 0) == s.present) s.saidAt = now;
    for (final k in _trackKeys) {
      if (s.v.containsKey(k)) {
        v[k] = s.v[k];
      } else {
        v.remove(k);
      }
    }
  } else {
    s.readAt = s.saidAt = now;
  }
  s.v = v;
  final nums = <String, num>{
    for (final e in s.v.entries)
      if (e.value is num && (e.value as num).isFinite && e.key != 'fov' && e.key != 'rng' && e.key != 'vr') e.key: e.value as num,
  };
  s.hist.add((now, nums));
  while (s.hist.isNotEmpty && now - s.hist.first.$1 > senseHistS) {
    s.hist.removeAt(0);
  }
  final came = s.present && !wasPresent, went = !s.present && wasPresent;
  if (came) s.presentSince = now;
  if (went) s.goneSince = now;
  return (s: s, came: came, went: went);
}

/// What a TRACK line says: who is there and where.
const _trackKeys = ['pres', 'n', 'dist', 'tg'];

/// A TRACK line (its JSON) into [sensors]: a radar's people as it sees them now. Its newest is taken: a
/// copy or a late one is let go (counted in [MeshSensor.trackOld]); with none for [senseTrackHoldS],
/// any. Who is there and where are taken, the rest of its readings left as its SENSE lines said them.
/// Null when the line names no node or is let go; else the sensor, [came] and [went] as [senseIngest]'s.
({MeshSensor s, bool came, bool went})? trackIngest(Map<String, MeshSensor> sensors, Map<String, dynamic> o, double now) {
  final id = '${o['node'] ?? ''}'.toUpperCase();
  final q = o['seq'], p = o['pres'];
  if (!RegExp(r'^[0-9A-F]{6}$').hasMatch(id) || q is! num || p is! num) return null;
  final seq = q.toInt() & 0xffff;
  final s = sensors.putIfAbsent(id, () => MeshSensor(id)..first = now);
  if (s.trackHolds(now) && !senseSeqNewer(seq, s.trackSeq)) {
    s.trackOld++;
    return null;
  }
  final wasPresent = s.present, there = p.toInt() == 1;
  s.trackSeq = seq;
  s.trackFrames++;
  s.trackLast = s.last = s.readAt = s.saidAt = now;
  if (s.kind.isEmpty) s.kind = 'radar';
  final n = o['n'], d = o['dist'], tg = o['tg'];
  s.v = {
    for (final e in s.v.entries)
      if (!_trackKeys.contains(e.key)) e.key: e.value,
    'pres': there ? 1 : 0,
    'n': there && n is num ? n : 0,
    if (there && d is num && d.isFinite) 'dist': d,
    if (there && tg is List) 'tg': tg,
  };
  final came = s.present && !wasPresent, went = !s.present && wasPresent;
  if (came) s.presentSince = now;
  if (went) s.goneSince = now;
  return (s: s, came: came, went: went);
}

/// The sensor node a sensed detection's MAC names (firmware sense_mac: 02:53:4E, then the node's
/// id), null for any other MAC.
String? senseNodeOf(String mac) {
  final u = mac.toUpperCase();
  if (u.length != 17 || !u.startsWith('02:53:4E:')) return null;
  final id = u.substring(9).replaceAll(':', '');
  return RegExp(r'^[0-9A-F]{6}$').hasMatch(id) ? id : null;
}

/// What a sensed detection's description says ("PRESENCE 0.8m HR72 BR14 x2", firmware
/// presenceDesc; "PERSON ..." from radars before 2026-12-01, with the light as "38lx" from
/// 2026-11-30's first kits till then: read, never shown in a detection).
({double? dist, int? hr, int? br, int? people, int? lux}) senseDesc(String descr) {
  final d = RegExp(r'\b(\d+(?:\.\d+)?)m\b').firstMatch(descr);
  final h = RegExp(r'\bHR(\d{2,3})\b').firstMatch(descr);
  final b = RegExp(r'\bBR(\d{1,2})\b').firstMatch(descr);
  final n = RegExp(r'\bx(\d{1,3})\b').firstMatch(descr);
  final l = RegExp(r'\b(\d{1,6})lx\b').firstMatch(descr);
  return (
    dist: d == null ? null : double.tryParse(d[1]!),
    hr: h == null ? null : int.tryParse(h[1]!),
    br: b == null ? null : int.tryParse(b[1]!),
    people: n == null ? null : int.tryParse(n[1]!),
    lux: l == null ? null : int.tryParse(l[1]!),
  );
}

/// What a sensed catch read, in the words every list uses in place of a radio device's MAC and
/// maker (the user: "it shouldn't show a human as a random mac, should show the heart rate,
/// breath rate ... and all the stuff"): heart rate, breathing, how far, how many. Never the
/// room's light, which an older radar still puts in its description (the user: "no lx in the
/// pink notification the recon puts out, but heartrate and breathing rate are fine"): the light
/// stays on the radar's own page, in its readings.
List<String> senseFacts(String descr, {bool dist = true}) {
  final r = senseDesc(descr);
  return [
    if (r.hr != null) '${r.hr} bpm',
    if (r.br != null) '${r.br} breaths/min',
    if (dist && r.dist != null) '${r.dist!.toStringAsFixed(1)} m away',
    if ((r.people ?? 1) > 1) '${r.people} people',
  ];
}

/// Where [p] is on the map: from the radar at ([lat], [lon]) facing [aim] (degrees from true
/// north). (lat, lon).
(double, double) senseSpot(double lat, double lon, double aim, SensePerson p) => metresFrom(lat, lon, aim + p.bearing, p.range);

/// [m] metres from ([lat], [lon]) toward [deg] (degrees from true north), on the WGS84 ellipsoid
/// by its curvature where it starts: over a room's few metres, true to millionths of a metre, so
/// a radar's 6 m on the map is 6 m on the ground (the user: "the cone has to be perfectly accurate
/// and represent the actual range"). (lat, lon).
(double, double) metresFrom(double lat, double lon, double deg, double m) {
  final (mr, nr) = _radii(lat);
  final b = deg * math.pi / 180;
  return (lat + m * math.cos(b) / mr * 180 / math.pi, lon + m * math.sin(b) / (nr * math.cos(lat * math.pi / 180)) * 180 / math.pi);
}

/// [metresFrom] the other way: how far ([lat2], [lon2]) is from ([lat], [lon]) in metres, and
/// which way, degrees from true north (0 to 360). For a room's few metres, as it is.
(double, double) metresTo(double lat, double lon, double lat2, double lon2) {
  final (mr, nr) = _radii(lat);
  final dn = (lat2 - lat) * math.pi / 180 * mr, de = (lon2 - lon) * math.pi / 180 * nr * math.cos(lat * math.pi / 180);
  return (math.sqrt(dn * dn + de * de), (math.atan2(de, dn) * 180 / math.pi + 360) % 360);
}

/// The WGS84 ellipsoid's radii of curvature at [lat]: along the meridian, and across it (metres).
(double, double) _radii(double lat) {
  const a = 6378137.0, f = 1 / 298.257223563, e2 = f * (2 - f);
  final s = math.sin(lat * math.pi / 180), w = 1 - e2 * s * s;
  return (a * (1 - e2) / (w * math.sqrt(w)), a / math.sqrt(w));
}

/// A mesh sensor's place and facing as it keeps them, from its cfg frame [o] (firmware sense_core.h
/// sense_cfg_text: "at":[lat,lon] placed, "at":[] taken off the map, no "at" never placed), against
/// what this app holds for it ([lat], [lon], [aim]): what this app does (the user: "a radar's place
/// and aim belong to the fleet. Set them once, from any phone or computer, and every app shows the
/// same cone").
///   - placed: take its place and facing (null when the frame and this app already agree)
///   - taken off the map: take it off here too
///   - never placed, this app has a place for it: give it this app's (an app that placed it before
///     the sensors kept their own: once a run, local_mesh.dart)
sealed class SenseCfgStep {
  const SenseCfgStep();
}

class SenseCfgTake extends SenseCfgStep {
  const SenseCfgTake(this.lat, this.lon, this.aim);
  final double lat, lon;
  final double? aim;
}

class SenseCfgClear extends SenseCfgStep {
  const SenseCfgClear();
}

class SenseCfgGive extends SenseCfgStep {
  const SenseCfgGive(this.lat, this.lon, this.aim);
  final double lat, lon;
  final double? aim;
}

SenseCfgStep? senseCfgStep(Map<String, dynamic> o, {double? lat, double? lon, double? aim}) {
  double? fin(Object? x, double lo, double hi) => x is num && x.isFinite && x >= lo && x <= hi ? x.toDouble() : null;
  final at = o['at'];
  final mine = lat != null && lon != null;
  if (at is List && at.length == 2) {
    final la = fin(at[0], -90, 90), lo = fin(at[1], -180, 180);
    if (la == null || lo == null || (la == 0 && lo == 0)) return null;
    final a = fin(o['aim'], 0, 360);
    final same = mine && (lat - la).abs() < 1e-7 && (lon - lo).abs() < 1e-7 && (aim == null) == (a == null) && (a == null || (aim! - a).abs() < 0.05);
    return same ? null : SenseCfgTake(la, lo, a);
  }
  if (at is List && at.isEmpty) return mine || aim != null ? const SenseCfgClear() : null;
  if (at == null && mine) return SenseCfgGive(lat, lon, aim);
  return null;
}

/// The place line a sensor takes (firmware sense_core.h sense_place_verb): `place LAT LON AIM`, `-`
/// for no facing, the facing left out to keep its own; `place -` off the map.
String sensePlaceLine(double? lat, double? lon, {double? aim, bool withAim = true}) {
  if (lat == null || lon == null) return 'place -';
  final a = withAim ? ' ${aim == null ? '-' : aim.toStringAsFixed(1)}' : '';
  return 'place ${lat.toStringAsFixed(7)} ${lon.toStringAsFixed(7)}$a';
}
