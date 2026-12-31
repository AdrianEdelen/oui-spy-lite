// A drone heard on a drive: the maps mark the spot it was detected from (the car, a node), never
// with the drone's own picture, which made it look as if the drone had been there ("rn it just
// looks like we detected a drone there"). It is drawn as any detection is, its ring with the
// spider inside, in the app's hot pink with its glow, not the detections' red ("actually hot pink
// would be better. it should show the spider like any other detection but show the icon as pink,
// with info and drone detection point, meausrement to actual drone"). Every kind of drone
// detection: a Remote ID report (a node's, the Recon's own Sky Spy) and the Detector's drone
// makers (its Remote ID broadcast, DJI's company ID and OUIs). A thin dashed line runs from that
// spot to where the drone was when it was heard (its Remote ID fix nearest that time), and the tag
// names the drone and says the range to it; with no position from the drone (a maker's OUI caught,
// no Remote ID) it says so, and there is no line. A tap on the mark opens its card: what the pink
// detection location is, and the drone with its facts of that moment.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/model.dart';
import '../data/odid.dart' show dsPing;
import '../data/rid_lookup.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show agoText, clock, whatOf;
import 'drones_view.dart' show DroneDetail;
import 'map_layers.dart' show NameRoom, fmtDist;
import 'map_view.dart' show ArtPin;
import 'ruler.dart' show bearingDeg, compass16, fmtImperial, fmtRange;
import 'wd_flag.dart' show RedLabel;

/// The detection location's colour: the app's neon hot pink (its drones'), never the detections'
/// red.
const detPink = C.hot;

/// How long a drone stays on the maps once it goes quiet. Past its stale-out ([droneLiveS]) its
/// live ring goes and it is drawn faded with how long ago it was heard, so a gap in its reports
/// does not take it off the map and put it back ("it kinda flaps on and off"); past this it is
/// gone, and its detection location's line ends at its last-seen spot. The phone's flight gap.
const droneHoldS = 300.0;

/// How long a drone is drawn after it was last heard: its hold, or its stale-out when that is set
/// longer.
double get droneShownS => math.max(droneHoldS, droneLiveS);

/// The drones a map draws (droneKey's): every one heard within [droneShownS] that has a place.
Set<String> drawnDrones(Model m, {double? now}) {
  final t = now ?? m.now;
  return {
    for (final d in m.drones.values)
      if (t - d.last < droneShownS && d.hasPos) d.mac.toUpperCase(),
  };
}

/// Where a detection location's dashed line ends, the range measured to it: the drone's last known
/// place. While the map draws the drone ([drawn]: droneKey's) that is its marker; else its
/// last-seen spot, which gets its end mark and its box (the drone's [name], the time [last]). Null
/// when the drone gave no position (a maker's OUI caught): no line, "drone position unknown".
({LatLng to, bool endMark, double last, String name})? detEnd(Model m, String mac, Set<String> drawn) {
  final d = m.droneOf(mac);
  if (d == null || !d.hasPos) return null;
  return (to: LatLng(d.lat!, d.lon!), endMark: !drawn.contains(d.mac.toUpperCase()), last: d.last, name: d.label);
}

/// Where a drone was last seen, at the end of its detection location's line once the map no
/// longer draws the drone: a small ring in hot pink, of the ring and line's weight. Its name and
/// time go in a box beside it ([detEndLabel]), placed as every name on the map is (never off the
/// map, over the line or over another name). A tap opens its card ([onTap]).
Marker detEndMark(LatLng at, {VoidCallback? onTap}) => Marker(
  point: at,
  width: 22,
  height: 22,
  child: IgnorePointer(
    ignoring: onTap == null,
    child: GestureDetector(
      onTap: onTap,
      child: const Center(child: DetEndRing()),
    ),
  ),
);

/// The ring of a drone's last-seen spot (detEndMark): small, hot pink, the line's colour and weight.
class DetEndRing extends StatelessWidget {
  const DetEndRing({super.key});
  @override
  Widget build(BuildContext context) => Container(
    width: 16,
    height: 16,
    decoration: BoxDecoration(
      shape: BoxShape.circle,
      color: detPink.withValues(alpha: 0.2),
      border: Border.all(color: detPink, width: 2.5),
    ),
  );
}

/// The box beside a drone's last-seen spot ([detEndMark]): the drone and when it was last seen
/// ("Mavic 3 · last seen 18:47:22"), in its detection location's hot pink frame; a tap opens the
/// same card.
RedLabel detEndLabel(LatLng at, String name, double last, VoidCallback? onTap) =>
    (point: at, text: '$name · last seen ${seenAt(last)}', onTap: onTap, color: detPink);

/// When [ts] was: its time today ("18:47:22"), with its date another day ("Nov 22 18:47").
String seenAt(double ts) {
  final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round()), n = timeNow();
  return clock(ts, date: t.year != n.year || t.month != n.month || t.day != n.day);
}

/// The drone [mac] is a radio of, by the address the phone keeps it under (drone_links): one key
/// for every radio of one drone, so its detection location is drawn once on a map.
String droneKey(Model m, String mac) => (m.droneOf(mac)?.mac ?? mac).toUpperCase();

/// What a drone's detection location is called: its drone's name when the phone knows the drone,
/// else what caught it ([why]: "Drone · DJI OUI"), the same on every map.
String detLocName(Model m, String mac, String why) {
  final d = m.droneOf(mac);
  if (d != null) return d.label;
  final w = whatOf(why);
  return w.isEmpty ? 'Drone' : w;
}

/// A drone's detection location's one box, the same on every map: its name, "detection
/// location" and the range to the drone (or that it gave no position), in a hot pink frame,
/// placed beside its mark never over another name; a tap opens its card.
RedLabel detLocLabel(LatLng at, String name, LatLng? drone, VoidCallback onTap) =>
    (point: at, text: detLocText(name, at, drone), onTap: onTap, color: detPink);

/// Whether [mac] is a Remote ID drone the map knows: in the drone table, or detected as one.
bool droneMac(Model m, String mac) {
  final k = mac.toUpperCase();
  if (m.droneOf(k) != null) return true;
  final t = m.targets[k];
  return t != null && (t.type.toUpperCase() == 'RID' || t.descr.toUpperCase().startsWith('DRONE')) && !dsPing(t.descr);
}

/// Whether a detection's or a flag's description is a drone's: a Remote ID report ("DRONE ..."),
/// the Detector's drone preset (det_presets.h RB_PRESET_DRONES: "Remote ID broadcast (Bluetooth)",
/// "DJI CID (drones, RCs, Osmo)", "DJI OUI"), or a filter or watch rule that says drone.
bool droneDescr(String descr) {
  // a DroneScout bridge is named for drones, not one (odid.dart dsPing)
  if (dsPing(descr)) return false;
  final u = descr.trim().toUpperCase();
  return u.contains('DRONE') || u.contains('REMOTE ID') || u == 'DJI' || u.startsWith('DJI ');
}

/// Where drone [mac] was at [ts]: its fix nearest that time within [within] seconds (its track
/// holds [ts, lat, lon, ...] oldest first), else its last place when that is as near; null when
/// the phone has no fix of it then.
LatLng? droneAt(Model m, String mac, double ts, {double within = 60}) {
  final d = m.droneOf(mac);
  if (d == null) return null;
  final best = fixAt(d.raw['track'] ?? d.raw['rtrack'], ts, within: within);
  if (best != null) return LatLng((best[1] as num).toDouble(), (best[2] as num).toDouble());
  if (d.hasPos && (d.last - ts).abs() <= within) return LatLng(d.lat!, d.lon!);
  return null;
}

/// The point of a track ([ts, lat, lon, ...] oldest first: a drone's or its pilot's) nearest [ts]
/// within [within] seconds, or null.
List? fixAt(Object? tr, double ts, {double within = 60}) {
  List? best;
  var bd = within;
  if (tr is List && tr.isNotEmpty) {
    double t0(int i) {
      final p = tr[i];
      return p is List && p.length >= 3 && p[0] is num && p[1] is num && p[2] is num ? (p[0] as num).toDouble() : double.nan;
    }

    // the first point at or after ts, and the one before it
    var lo = 0, hi = tr.length;
    while (lo < hi) {
      final mid = (lo + hi) >> 1;
      final v = t0(mid);
      if (v.isNaN || v < ts) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    for (final i in [lo - 1, lo]) {
      if (i < 0 || i >= tr.length) continue;
      final v = t0(i);
      if (v.isNaN) continue;
      final dt = (v - ts).abs();
      if (dt <= bd) {
        bd = dt;
        best = tr[i] as List;
      }
    }
  }
  return best;
}

/// Where the phone's own board first heard [d]'s flight from, when, and where the drone was then
/// (the fix it sent with that report, else its fix nearest that time).
({LatLng at, double ts, LatLng? drone})? heardOf(Model m, Drone d) {
  final h = d.heard;
  if (h == null) return null;
  final to = h.dlat != null && h.dlon != null && !(h.dlat == 0 && h.dlon == 0) ? LatLng(h.dlat!, h.dlon!) : droneAt(m, d.mac, h.ts);
  return (at: LatLng(h.lat, h.lon), ts: h.ts, drone: to);
}

/// The range from where a drone was detected ([at]) to the drone itself ([drone]): "640 m".
String detRange(LatLng at, LatLng drone) => fmtDist(const Distance()(at, drone));

/// A detection location's words, the same on every map, on two lines broken where they read (the
/// drone and what this spot is, then the range): "Mini 2 · detection location" over "640 m to
/// drone"; "Drone · DJI OUI · detection location" over "drone position unknown". On a car's own screen, read at a
/// glance, the pink says what the spot is: "Mini 2" over "640 m to drone".
String detLocText(String name, LatLng at, LatLng? drone) =>
    '$name${NameRoom.only == null ? ' · detection location' : ''}\n${drone == null ? 'drone position unknown' : '${detRange(at, drone)} to drone'}';

/// The mark where a drone was detected from: drawn as any detection is, its ring with the spider
/// inside, in hot pink with the app's glow.
class HeardHere extends StatelessWidget {
  const HeardHere({super.key, this.color = detPink, this.size = 32});
  final Color color;

  /// The ring's width through the middle of its frame: 32, a detection's red ring (wd_flag.dart
  /// wdFlagRings, a CircleMarker of radius 16 whose 2.5 frame is drawn half outside it).
  final double size;

  /// The ring's frame, the red rings' weight.
  static const frame = 2.5;

  /// How wide it is drawn, its frame's outer edge: [size] and half the frame each side.
  static double outer(double size) => size + frame;

  @override
  Widget build(BuildContext context) => Container(
    width: outer(size),
    height: outer(size),
    alignment: Alignment.center,
    decoration: BoxDecoration(
      shape: BoxShape.circle,
      color: color.withValues(alpha: 0.16),
      border: Border.all(color: color, width: frame),
    ),
    child: ArtPin(ArtPin.spider, color, size: size * 0.5625), // 18 in 32, as every detection's
  );
}

/// [HeardHere] on a map at [at]; a tap opens its card.
Marker heardMarker(LatLng at, {Color color = detPink, VoidCallback? onTap, double size = 32}) => Marker(
  point: at,
  width: size + 4,
  height: size + 4,
  child: GestureDetector(
    onTap: onTap,
    child: Center(child: HeardHere(color: color, size: size)),
  ),
);

/// The dashed line from where a drone was detected ([at]) to the drone ([drone]: its marker, or its
/// last-seen spot's end mark; detEnd): it always ends at something drawn, never at an empty spot.
Polyline heardLine(LatLng at, LatLng drone, {Color color = detPink}) => Polyline(
  points: [at, drone],
  color: color.withValues(alpha: 0.9),
  strokeWidth: 2,
  pattern: StrokePattern.dashed(segments: const [6, 5]),
);

/// The detection location's card: what the hot pink mark means (where the drone was detected from,
/// the drone was not there), the drone, when and where from it was detected, and the range,
/// bearing and place of the drone at the line's end (where it is now, or was last seen: the same
/// as the map and its box), its height, its pilot; Drone page opens the drone. [at]: where it was
/// detected from, [ts]: when, [drone]: where it was then when the report said (used only when the
/// phone has no place of it), [name]: what to call it when the phone has no drone of that MAC.
Future<void> showDetectionCard(BuildContext context, {required String mac, required LatLng at, required double ts, LatLng? drone, String name = ''}) {
  final m = App.I.m;
  final k = mac.toUpperCase();
  final d0 = m.droneOf(k);
  if (d0 != null) RidLookup.I.ensure(d0);
  String ll(LatLng p) => '${p.latitude.toStringAsFixed(6)}, ${p.longitude.toStringAsFixed(6)}';
  return showSheet<void>(
    context: context,
    isScrollControlled: true,
    builder: (c) => SafeArea(
      child: ConstrainedBox(
        constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.8)),
        child: ListenableBuilder(
          listenable: Listenable.merge([m, RidLookup.I]),
          builder: (c, _) {
            final d = m.droneOf(k) ?? d0;
            final who = d == null ? null : RidLookup.I.describe(d);
            // the line's end, as on the map and in the box: the drone where it is now (live) or was
            // last seen; with no position from it, where it was then when the report said
            final to = d != null && d.hasPos ? LatLng(d.lat!, d.lon!) : drone;
            final live = d != null && m.now - d.last < droneLiveS;
            final seenAt = d == null ? null : (live ? 'now' : 'last seen ${clock(d.last, date: true)}');
            final h = d?.hagl ?? d?.alt;
            final pilot = d != null && d.hasPilot ? LatLng(d.plat!, d.plon!) : null;
            final label = d?.label ?? (name.isNotEmpty ? name : k);
            final r = to == null ? null : const Distance().as(LengthUnit.Meter, at, to);
            final rows = <(String, String)>[
              ('Drone', label),
              if (d != null && d.serial.isNotEmpty) ('Remote ID', d.serial),
              if (who != null && who.known) ('Make/model', who.text),
              ('MAC', k),
              ('Detected', '${clock(ts, date: true)} · ${agoText(ts)}'),
              ('Detected from', ll(at)),
              ('Range', r == null ? 'drone position unknown' : '${fmtRange(r)} · ${fmtImperial(r)}${seenAt == null ? '' : ' · $seenAt'}'),
              if (to != null) ('Bearing', '${bearingDeg(at, to).round()}° ${compass16(bearingDeg(at, to))} from here to it'),
              if (to != null) (live ? 'Drone at' : 'Last seen at', ll(to)),
              if (h != null) (d!.hagl != null ? 'Height' : 'GPS alt', '${h.round()} m'),
              if (pilot != null) ('Pilot', '${fmtDist(const Distance()(at, pilot))} from here · ${ll(pilot)}'),
            ];
            return ListView(
              shrinkWrap: true,
              padding: const EdgeInsets.fromLTRB(0, 0, 0, 12),
              children: [
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16),
                  child: Row(
                    children: [
                      const HeardHere(size: 30),
                      const SizedBox(width: 10),
                      Expanded(child: Text('DETECTION LOCATION', style: T.title.copyWith(fontSize: 20, color: detPink))),
                    ],
                  ),
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
                  child: Text('Where you were when it was detected.', style: T.row.copyWith(color: C.text)),
                ),
                for (final (key, v) in rows)
                  Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 3),
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        SizedBox(width: 108, child: Text(key.toUpperCase(), style: T.silk)),
                        Expanded(
                          child: Text(v, style: const {'Remote ID', 'MAC', 'Drone was at', 'Detected from'}.contains(key) ? T.code : T.meta.copyWith(color: C.text)),
                        ),
                      ],
                    ),
                  ),
                const SizedBox(height: 10),
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16),
                  child: Btn(
                    'Drone page',
                    icon: Ph.drone,
                    color: C.hot,
                    expand: true,
                    onTap: d == null
                        ? null
                        : () {
                            Navigator.pop(c);
                            Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: k)));
                          },
                  ),
                ),
              ],
            );
          },
        ),
      ),
    ),
  );
}
