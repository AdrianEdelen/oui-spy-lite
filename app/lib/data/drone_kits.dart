// Drone kits: a drone and the gear that flies with it (its controller, goggles, dock, a Remote ID
// module, the pilot's phone), each a device the boards hear on its own address. The drone's own
// radios (its Bluetooth Remote ID, its Wi-Fi beacon) are not parts: they are the drone, linked to
// it by the ID they send (drone_links.dart).
//
// A part is added by a person, from the drone's page or the device's, with its role. The app
// suggests parts but never adds one: a suggestion says why, in words, and a person takes it
// (with the role they choose) or says it is not part of it (never suggested again for that drone).
// What a suggestion rests on, all of it from what the phone already keeps:
//  - time: the device heard during the drone's flights (and the ten minutes before take-off,
//    when a controller and goggles are switched on), in how many of them, and how much of all its
//    sightings fall there: a device heard all day is not the drone's;
//  - place: heard by the node that heard the drone, from near where its pilot was (its Remote
//    ID's operator position) or where the flight began; a wardriven device's own position;
//  - maker: a device of the drone's maker (its address's IEEE block, its Bluetooth company ID);
//  - what it is: a signature that names a role (kitSignature), only one documented and checked.
// A device that only turns up at the same time, from nowhere near and of another maker, is not
// suggested: time alone is how a busy street looks.
import 'dart:math' as math;

import 'lookup.dart';
import 'model.dart';
import 'rid_lookup.dart';
import 'store.dart';
import 'wardrive.dart';

/// What a part of a drone's kit is.
class KitRole {
  const KitRole(this.id, this.label);
  final String id, label;
  static const controller = KitRole('controller', 'Controller');
  static const goggles = KitRole('goggles', 'Goggles');
  static const dock = KitRole('dock', 'Dock');
  static const ridModule = KitRole('rid', 'Remote ID module');
  static const droneWifi = KitRole('dronewifi', "Drone's own Wi-Fi");
  static const phone = KitRole('phone', 'Pilot phone or tablet');
  static const other = KitRole('other', 'Other part');
  static const all = [controller, goggles, dock, ridModule, droneWifi, phone, other];
  static KitRole of(String id) => all.firstWhere((r) => r.id == id, orElse: () => other);
}

/// The drone makers a device's maker name is read as (its IEEE registration, its Bluetooth
/// company name, its advertised name): the name the app shows, and what finds it. Only the
/// drone companies (docs/SIGNATURE-CANDIDATES-OUI.md, -BLE.md): "Autel Intelligent" (car
/// diagnostics), "Beijing Autelan" (Wi-Fi APs) and "Parrot Automotive" (car kits, Bluetooth
/// company 0x0043) are not drone makers. DJI's own cameras and gimbals (DJI Osmo, SZ DJI Ronin)
/// are DJI devices all the same: the reason says "a DJI device", never what it is.
const _makers = <(String, String)>[
  ('DJI', r'\bDJI\b'),
  ('Autel', r'\bAUTEL ROBOTICS\b'),
  ('Skydio', r'\bSKYDIO\b'),
  ('Parrot', r'\bPARROT\b(?!\s+AUTOMOTIVE)'),
  ('Teal Drones', r'\bTEAL DRONES\b'),
  ('BRINC', r'\bBRINC\b'),
  ('Yuneec', r'\bYUNEEC\b'),
];

/// The drone maker [text] names ('' none).
String makerIn(String text) {
  final t = text.toUpperCase();
  for (final (name, re) in _makers) {
    if (RegExp(re).hasMatch(t)) return name;
  }
  return '';
}

/// What the phone knows of a device that might be a part.
class KitDevice {
  KitDevice(
    this.mac, {
    this.hits = 0,
    this.first = 0,
    this.last = 0,
    this.vendor = '',
    this.names = const [],
    this.ssids = const [],
    this.cids = const [],
    this.label = '',
    this.dom = '',
    this.lat,
    this.lon,
    this.wardriven = false,
  });
  final String mac;

  /// Every sighting of it the phone has, first and last heard.
  final int hits;
  final double first, last;

  /// Its address's registered maker; its advertised names, network names, Bluetooth company IDs.
  final String vendor;
  final List<String> names, ssids;
  final List<int> cids;

  /// What to call it; 'wifi' or 'ble'.
  final String label, dom;

  /// Where the wardrive placed it (null: not placed).
  final double? lat, lon;

  /// It comes from the wardrive (its sightings are its first and last heard, not each one).
  final bool wardriven;

  /// Its maker, when it is a drone maker ('' otherwise): by its address, its company IDs, its names.
  String get maker {
    final v = makerIn(vendor);
    if (v.isNotEmpty) return v;
    for (final c in cids) {
      final n = makerIn(Lookup.I.companyName(c) ?? '');
      if (n.isNotEmpty) return n;
    }
    for (final n in [...names, ...ssids]) {
      final k = makerIn(n);
      if (k.isNotEmpty) return k;
    }
    return '';
  }
}

/// A role a device's own broadcast names, and why (kitSignature).
class KitSign {
  const KitSign(this.role, this.why, {this.notPart = false});

  /// Null for a device that is no part of a kit ([notPart]).
  final KitRole? role;
  final String why;

  /// The device is something else (a DJI camera): never suggested.
  final bool notPart;
}

/// The role [d]'s own broadcast names, when a documented signature says it; null otherwise
/// (most of a kit names nothing: a controller on DJI's own radio link is not heard on Wi-Fi or
/// Bluetooth at all).
KitSign? kitSignature(KitDevice d) {
  for (final s in kitSigns) {
    final hit = s.test(d);
    if (hit != null) return KitSign(s.role, hit, notPart: s.role == null);
  }
  return null;
}

/// One documented signature of a kit part ([kitSigns]).
class KitSignRule {
  const KitSignRule(this.role, this.what, {this.name, this.ssid, this.source = ''});

  /// What it is in a kit; null: no part of one (it is [what]).
  final KitRole? role;

  /// What the device is, with its article, as the reason says it ("a Parrot SkyController").
  final String what;

  /// Its advertised name, its Wi-Fi network's name (regular expressions, any case).
  final String? name, ssid;

  /// Where the signature is documented.
  final String source;

  String? test(KitDevice d) {
    if (name != null) {
      final re = RegExp(name!, caseSensitive: false);
      for (final n in d.names) {
        if (re.hasMatch(n)) return 'its Bluetooth name "$n" is $what';
      }
    }
    if (ssid != null) {
      final re = RegExp(ssid!, caseSensitive: false);
      for (final n in d.ssids) {
        if (re.hasMatch(n)) return 'its network "$n" is $what';
      }
    }
    return null;
  }
}

/// The documented signatures, each from two independent sources or the maker's own document or
/// firmware (2026-11-22 research), the most specific first; a wrong role is worse than none.
///
/// What no signature can name, so a person picks it: DJI's OcuSync and O4 controllers (RC-N
/// series, FPV RC 3, RC Motion 3), Goggles N3 and Docks 2 and 3 have no Wi-Fi or Bluetooth at
/// all (DJI's spec pages); DJI's drones, RC 2, RC Pro and Goggles 3 do, but what they advertise
/// is published nowhere, so they stay "a DJI device". A dock shows only as the same take-off
/// point flight after flight. Bluetooth company 0x08AA and DJI's address blocks name the maker,
/// never the role (DJI's Osmo cameras and power stations use them too).
const kitSigns = <KitSignRule>[
  // controllers that run a Wi-Fi network of their own
  KitSignRule(
    KitRole.controller,
    "a DJI Spark's remote controller (it runs the phone's Wi-Fi)",
    ssid: r'^Spark-RC-',
    source: 'Kismet conf/kismet_uav.conf.yaml; DJI Spark remote controller guide (techsolutions.support.com)',
  ),
  KitSignRule(
    KitRole.controller,
    "a DJI Phantom 3 Standard's remote controller (the Wi-Fi is the controller's)",
    ssid: r'^PHANTOM3_',
    source: 'DJI Phantom 3 Standard quick start guide; Kismet conf/kismet_uav.conf.yaml',
  ),
  KitSignRule(
    KitRole.controller,
    'a Parrot SkyController',
    ssid: r'^SkyController',
    source: 'Parrot SkyController manual; Kismet conf/kismet_uav.conf.yaml',
  ),
  // Remote ID add-on modules
  KitSignRule(
    KitRole.ridModule,
    'a BlueMark DroneBeacon Remote ID module',
    name: r'^DroneBeacon_[A-Z0-9]{4}$',
    ssid: r'^DroneBeacon_[A-Z0-9]{4}$',
    source: 'BlueMark dronebeacon_transponder_history.txt',
  ),
  KitSignRule(
    KitRole.ridModule,
    "an ArduRemoteID Remote ID module's setup network",
    ssid: r'^RID_[0-9a-f]{12}$',
    source: 'ArduPilot/ArduRemoteID RemoteIDModule/parameters.cpp, WiFi_TX.cpp, README.md',
  ),
  KitSignRule(KitRole.ridModule, 'an ArduRemoteID Remote ID module', name: r'^ArduRemoteID_', source: 'ArduPilot/ArduRemoteID RemoteIDModule/BLE_TX.cpp'),
  // a drone's own Wi-Fi network (its link to the phone), not its Remote ID
  KitSignRule(
    KitRole.droneWifi,
    "a Parrot ANAFI drone's own Wi-Fi",
    ssid: r'^anafi',
    source: 'Parrot ANAFI USA user manual; Parrot developer forum (ANAFI serial number and P7ID)',
  ),
  KitSignRule(
    KitRole.droneWifi,
    "a Parrot Bebop or AR.Drone's own Wi-Fi",
    ssid: r'^(BebopDrone|Bebop2|ardrone2?)',
    source: 'Kismet conf/kismet_uav.conf.yaml; Parrot manuals',
  ),
  // DJI devices that are no part of a drone kit
  KitSignRule(
    null,
    'a DJI Osmo camera, no part of a drone kit',
    name: r'^Osmo',
    ssid: r'^OSMO_',
    source: 'lib-osmo-ble PROTOCOL.md (Osmo Pocket 3 by name); Kismet conf/kismet_uav.conf.yaml (OSMO_)',
  ),
];

/// One sighting of a device: when, by which node, and where it was heard from (null: unknown).
class KitSighting {
  const KitSighting(this.mac, this.ts, {this.node = '', this.lat, this.lon});
  final String mac;
  final double ts;
  final String node;
  final double? lat, lon;
}

/// A device suggested for a drone's kit, its guessed role (null: none named) and the reasons.
class KitSuggestion {
  KitSuggestion(this.mac, this.score, this.why, {this.role, this.label = '', this.maker = ''});
  final String mac;
  final double score;
  final List<String> why;
  final KitRole? role;
  final String label, maker;
}

double _hav(double a1, double o1, double a2, double o2) {
  const r = 6371000.0;
  final p1 = a1 * math.pi / 180, p2 = a2 * math.pi / 180, dp = (a2 - a1) * math.pi / 180, dl = (o2 - o1) * math.pi / 180;
  final h = math.sin(dp / 2) * math.sin(dp / 2) + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) * math.sin(dl / 2);
  return 2 * r * math.asin(math.sqrt(h));
}

/// Minutes or seconds, as a reason says them.
String _span(double s) => s >= 90 ? '${(s / 60).round()} min' : '${s.round()} s';

/// The suggestions for a drone's kit, best first, at most [max]. [sessions]: the drone's flights
/// ([start, end], oldest first); [sightings]: every sighting of other devices in or near them (the
/// drone's own addresses, its parts and the devices said not to be parts left out by the caller);
/// [devices]: what is known of each; [maker]: the drone's ('' unknown); [droneNodes]: the nodes
/// that heard it; [pilot]: its pilot's positions ([ts, lat, lon]); [starts]: where each flight
/// began ([ts, lat, lon]). A device switched on up to [pre] s before a flight and heard up to
/// [post] s after it counts as heard with it.
List<KitSuggestion> kitSuggest({
  required List<(double, double)> sessions,
  required List<KitSighting> sightings,
  required Map<String, KitDevice> devices,
  String maker = '',
  Set<String> droneNodes = const {},
  List<(double, double, double)> pilot = const [],
  List<(double, double, double)> starts = const [],
  double pre = 600,
  double post = 300,
  double near = 300,
  int max = 6,
}) {
  if (sessions.isEmpty) return const [];
  int? sessionOf(double ts) {
    for (var i = 0; i < sessions.length; i++) {
      if (ts >= sessions[i].$1 - pre && ts <= sessions[i].$2 + post) return i;
    }
    return null;
  }

  // the pilot's position nearest in time to ts (within 10 min), else where that flight began
  (double, double, String)? anchor(double ts, int s) {
    (double, double, double)? best;
    for (final p in pilot) {
      if ((p.$1 - ts).abs() > 600) continue;
      if (best == null || (p.$1 - ts).abs() < (best.$1 - ts).abs()) best = p;
    }
    if (best != null) return (best.$2, best.$3, 'its pilot');
    for (final st in starts) {
      if (st.$1 >= sessions[s].$1 - 60 && st.$1 <= sessions[s].$2) return (st.$2, st.$3, 'where it took off');
    }
    return null;
  }

  final by = <String, List<(KitSighting, int)>>{};
  for (final g in sightings) {
    final s = sessionOf(g.ts);
    if (s != null) (by[g.mac] ??= []).add((g, s));
  }
  final out = <KitSuggestion>[];
  by.forEach((mac, hits) {
    final d = devices[mac] ?? KitDevice(mac);
    final hitSessions = {for (final h in hits) h.$2};
    final coverage = hitSessions.length / sessions.length;
    // how much of all its sightings fall around the drone's flights
    double lift;
    if (d.wardriven) {
      final inside = sessions.any((s) => d.first >= s.$1 - pre && d.last <= s.$2 + post);
      lift = inside ? 1.0 : 0.3;
    } else {
      lift = d.hits <= 0 ? 1.0 : math.min(1.0, hits.length / math.max(d.hits, hits.length));
    }
    final mk = d.maker;
    final sameMaker = maker.isNotEmpty && mk == maker;
    final sign = kitSignature(d);
    if (sign != null && sign.notPart) return; // a DJI camera, whatever else it shares with the drone
    // switched on before take-off: its first sighting of a flight, up to [pre] s before it began
    double? lead;
    for (final s in hitSessions) {
      final firstIn = hits.where((h) => h.$2 == s).map((h) => h.$1.ts).reduce(math.min);
      final before = sessions[s].$1 - firstIn;
      if (before >= -60 && (lead == null || before > lead)) lead = before;
    }
    final sameNode = hits.any((h) => h.$1.node.isNotEmpty && droneNodes.contains(h.$1.node));
    // the nearest it was heard from (or placed) to where its pilot was or the flight began
    (double, String)? close;
    for (final (g, s) in hits) {
      final a = anchor(g.ts, s);
      final la = g.lat ?? d.lat, lo = g.lon ?? d.lon;
      if (a == null || la == null || lo == null) continue;
      final m = _hav(la, lo, a.$1, a.$2);
      if (close == null || m < close.$1) close = (m, a.$3);
    }
    final isNear = close != null && close.$1 <= near;

    final strong = sameMaker || sign != null;
    final repeated = hitSessions.length >= 2 && lift >= 0.5;
    final placedNear = isNear && lift >= 0.5;
    if (!strong && !repeated && !placedNear) return;

    final score = math.min(
      1.0,
      0.3 * coverage + 0.25 * lift + (sameMaker ? 0.2 : 0) + (sign != null ? 0.15 : 0) + (lead != null ? 0.05 : 0) + (sameNode ? 0.05 : 0) + (isNear ? 0.1 : 0),
    );
    final why = <String>[
      if (sign != null) sign.why,
      if (sameMaker) 'a $mk device, like the drone',
      sessions.length == 1 ? 'heard during its flight' : 'heard in ${hitSessions.length} of its ${sessions.length} flights',
      if (lift >= 0.8 && !d.wardriven)
        'heard almost only around its flights'
      else if (lift >= 0.5 && !d.wardriven)
        'most of its sightings were around its flights'
      else if (lift >= 0.8)
        'the wardrive heard it only around its flights',
      if (lead != null) lead >= 30 ? 'first heard ${_span(lead)} before take-off' : 'first heard as it took off',
      if (sameNode) 'heard by the node that heard the drone',
      if (isNear) 'heard within ${close.$1.round()} m of ${close.$2}',
    ];
    out.add(KitSuggestion(mac, score, why, role: sign?.role, label: d.label, maker: mk));
  });
  out.sort((a, b) => b.score.compareTo(a.score));
  return out.take(max).toList();
}

/// The drone's flights from its reports ([ts, ...] in time order): a pause of [gap] s or more
/// starts the next one.
List<(double, double)> droneSessions(List<Map<String, dynamic>> reports, {double gap = 300}) {
  final out = <(double, double)>[];
  double? a, b;
  for (final r in reports) {
    final t = ((r['ts'] as num?) ?? 0).toDouble();
    if (b != null && t - b > gap) {
      out.add((a!, b));
      a = null;
    }
    a ??= t;
    b = t;
  }
  if (a != null && b != null) out.add((a, b));
  return out;
}

/// The phone's own gathering for [kitSuggest]: [d]'s flights from its kept reports, the
/// detections around them, the wardrive's devices of the drone's maker heard then, and what the
/// store and the lookup tables know of each.
class KitSuggest {
  static Future<List<KitSuggestion>> forDrone(Drone d, Model m, {MeshStore? store, Wardrive? wardrive, int max = 6}) async {
    final st = store ?? MeshStore.I;
    final home = st.droneHome(d.mac);
    final reports = st.droneReports[home] ?? const <Map<String, dynamic>>[];
    var sessions = droneSessions(reports);
    if (sessions.isEmpty && d.last > 0) sessions = [(d.first > 0 ? d.first : d.last, d.last)];
    if (sessions.isEmpty) return const [];
    sessions = sessions.length > 12 ? sessions.sublist(sessions.length - 12) : sessions;
    // what is not a part: the drone on every radio, its parts already, the ones said not to be,
    // and any other drone
    final skip = <String>{home, for (final (l, _) in st.droneLinksOf(home)) l, for (final p in st.kitParts(home)) '${p['mac']}', ...st.kitNos(home)};
    bool skipped(String mac) => skip.contains(mac) || m.droneOf(mac) != null || st.droneHome(mac) != mac;
    final droneNodes = <String>{for (final r in reports) '${r['node'] ?? ''}'.toUpperCase()}..remove('');
    if (d.closest.isNotEmpty) droneNodes.add(d.closest.toUpperCase());
    final pilot = [
      for (final r in reports)
        if (r['plat'] is num && r['plon'] is num) (((r['ts'] as num?) ?? 0).toDouble(), (r['plat'] as num).toDouble(), (r['plon'] as num).toDouble()),
    ];
    final starts = <(double, double, double)>[];
    for (final s in sessions) {
      final f = reports.where((r) => ((r['ts'] as num?) ?? 0) >= s.$1 && r['lat'] is num && r['lon'] is num).firstOrNull;
      if (f != null) starts.add((((f['ts'] as num?) ?? 0).toDouble(), (f['lat'] as num).toDouble(), (f['lon'] as num).toDouble()));
    }
    // where each node was: a placed node's place (the phone's own board moves: its catches carry it)
    (double, double)? nodeAt(String id) {
      final n = st.nodes[id];
      final la = n?['lat'], lo = n?['lon'];
      return la is num && lo is num ? (la.toDouble(), lo.toDouble()) : null;
    }

    const pre = 600.0, post = 300.0;
    final sightings = <KitSighting>[];
    for (final s in sessions) {
      for (final r in await st.detsBetween(s.$1 - pre, s.$2 + post)) {
        final mac = '${r['mac'] ?? ''}'.toUpperCase();
        if (mac.isEmpty || skipped(mac) || '${r['type'] ?? ''}'.toUpperCase() == 'RID') continue;
        final node = '${r['node'] ?? ''}'.toUpperCase();
        final at = r['lat'] is num && r['lon'] is num ? ((r['lat'] as num).toDouble(), (r['lon'] as num).toDouble()) : nodeAt(node);
        sightings.add(KitSighting(mac, ((r['ts'] as num?) ?? 0).toDouble(), node: node, lat: at?.$1, lon: at?.$2));
      }
    }
    final devices = <String, KitDevice>{};
    for (final mac in {for (final g in sightings) g.mac}) {
      final r = await st.deviceOf(mac);
      final it = ((r?['intel'] as Map?) ?? const {}).cast<String, dynamic>();
      List<String> strs(Object? o) => [for (final x in (o as List? ?? const [])) '$x'];
      final name = '${r?['name'] ?? ''}';
      devices[mac] = KitDevice(
        mac,
        hits: ((r?['hits'] as num?) ?? 0).toInt(),
        first: ((r?['first'] as num?) ?? 0).toDouble(),
        last: ((r?['last'] as num?) ?? 0).toDouble(),
        vendor: Lookup.I.vendor(mac) ?? '',
        names: [if (name.isNotEmpty) name, ...strs(it['names'])],
        ssids: strs(it['ssids']),
        cids: [
          for (final c in (it['cids'] as List? ?? const []))
            if ((c is num ? c.toInt() : int.tryParse('$c'.replaceFirst('0x', ''), radix: 16)) case final int v) v,
        ],
        label: st.aliases[mac] ?? (name.isNotEmpty ? name : '${r?['descr'] ?? ''}'),
        dom: '${r?['dom'] ?? ''}',
      );
    }
    // the wardrive's devices of the drone's maker, heard around its flights, with where it placed them
    final maker = _droneMaker(d, st);
    final wd = wardrive ?? Wardrive.I;
    if (maker.isNotEmpty) {
      try {
        final since = sessions.first.$1 - pre, until = sessions.last.$2 + post;
        for (final w in await wd.query(WdQuery(text: maker, since: since, pick: false, limit: 500))) {
          final mac = w.mac.toUpperCase();
          if (skipped(mac) || w.first > until || devices.containsKey(mac)) continue;
          for (final t in {w.first, w.last}) {
            sightings.add(KitSighting(mac, t, node: w.node.toUpperCase(), lat: w.lat, lon: w.lon));
          }
          devices[mac] = KitDevice(
            mac,
            hits: w.seen,
            first: w.first,
            last: w.last,
            vendor: w.maker.isNotEmpty ? w.maker : (Lookup.I.vendor(mac) ?? ''),
            names: [if (!w.isWifi && w.name.isNotEmpty) w.name],
            ssids: [if (w.isWifi && w.name.isNotEmpty) w.name],
            cids: [if (w.mfr != null) w.mfr!],
            label: st.aliases[mac] ?? w.name,
            dom: w.kind,
            lat: w.lat,
            lon: w.lon,
            wardriven: true,
          );
        }
      } catch (_) {} // no wardrive here (a test, a phone without its database)
    }
    return kitSuggest(sessions: sessions, sightings: sightings, devices: devices, maker: maker, droneNodes: droneNodes, pilot: pilot, starts: starts, pre: pre, post: post, max: max);
  }

  /// The drone's maker: its FAA record or serial code, else its radios' registered maker.
  static String _droneMaker(Drone d, MeshStore st) {
    try {
      final who = RidLookup.I.describe(d);
      final m = makerIn(who.maker);
      if (m.isNotEmpty) return m;
    } catch (_) {}
    for (final mac in [d.mac, for (final (l, _) in st.droneLinksOf(d.mac)) l]) {
      final m = makerIn(Lookup.I.vendor(mac) ?? '');
      if (m.isNotEmpty) return m;
    }
    return '';
  }
}
