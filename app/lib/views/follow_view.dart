// Following us, or staying around (data/follow.dart), in the app: its hooks (each sighting of a
// detected device, each wardrive line of a flagged one, where we were, the alerts, Settings), the
// times a kind or a device has of its own, the device page's part, Settings > Following, and the
// MAP tab's lines.
import 'dart:async';

import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:intl/intl.dart';
import 'package:latlong2/latlong.dart';

import '../data/blue_modes.dart' show Board;
import '../data/det_kinds.dart' show isSensed;
import '../data/follow.dart';
import '../data/model.dart' show Model;
import '../data/near_you.dart';
import '../data/recon_gps.dart';
import '../data/settings.dart';
import '../data/steady.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart' show PickChip;
import 'map_layers.dart' show MapLabel;
import 'map_view.dart' show MiniMap, nodeMarkers;
import 'wd_flag.dart' show wdFlag;

/// Whether [node] is the board on this phone: the Recon we carry, so its sightings are where we
/// are. A line with no node named ('LOCAL'), or 'HOME' before the board said its id, is its too.
bool isOurNode(String node) {
  final n = node.toUpperCase();
  if (n.isEmpty || n == 'LOCAL') return true;
  final b = Board.I.nodeId;
  if (b.isNotEmpty && n == b.toUpperCase()) return true;
  final a = App.I;
  for (final l in [a.usb, a.ble]) {
    if (l != null && l.selfId.isNotEmpty && n == l.selfId.toUpperCase()) return true;
  }
  if (n == 'HOME' && (a.local?.selfId ?? '').isEmpty) return true;
  return n == Wardrive.I.selfNode;
}

/// Where we were at [ts]: the track the wardrive keeps (the Recon's GPS, the phone's), else the
/// phone's fix the Recon is sent (Settings > Recon GPS) when it is that close in time.
({double lat, double lon, double? acc})? whereWeWere(double ts) {
  final f = Wardrive.I.whereAt(ts);
  if (f != null) return (lat: f.lat, lon: f.lon, acc: f.acc);
  final p = ReconGps.I.last;
  if (p == null) return null;
  if ((p.timestamp.millisecondsSinceEpoch / 1000 - ts).abs() > 20) return null;
  return (lat: p.latitude, lon: p.longitude, acc: p.accuracy);
}

/// The alert's words for a trip it came with us on: "came 2.4 km with you, 3 places, 12 min".
String followAlertWords(FollowEpisode e) => 'came ${followDist(e.pathM)} with you, ${e.places} places, ${followMins(e.to - e.left)}';

/// What the Recon calls its presets' catches (firmware det_presets.h: a detection's description
/// begins with one), as Settings > Following lists them first.
const followPresetKinds = ['Axon body cam', 'I-PRO body cam', 'Police gear', 'Tracker', 'Meshtastic', 'Meta glasses', 'Wearable cam', 'Flipper', 'Drone', 'Vehicle'];

/// The times a kind or a device can have of its own (s). The Recon reports a device it still
/// hears every 10 s, so 5 s tells at its first report.
const followTellTimes = [(5, '5 s'), (10, '10 s'), (15, '15 s'), (30, '30 s'), (60, '1 min'), (300, '5 min'), (900, '15 min'), (1800, '30 min'), (3600, '1 h')];

/// A detection's kind, as a time is given to it: the words the board puts before ": " in its
/// description ("Axon body cam: TASER International CID (Axon body cams)" is an Axon body cam),
/// or the whole of one with none (a filter of the user's own). Null with no description.
String? followKind(String descr) {
  final d = descr.replaceFirst(RegExp(r'\s*\[mesh [0-9A-Fa-f]{6}\]$'), '').trim();
  final i = d.indexOf(': ');
  final k = (i > 0 ? d.substring(0, i) : d).trim();
  return k.isEmpty ? null : k;
}

/// A flagged wardrive device's kind, by address, as its flag said it (Wardrive.onPlaced).
final _wdKinds = <String, String>{};

/// [mac]'s kind: its detection's, else its wardrive flag's (asked first: a flagged device's every
/// line asks, and the feed is long), else the feed's.
String? followKindOfMac(String mac) {
  final m = App.I.m;
  final k = mac.toUpperCase();
  final t = m.targets[k];
  if (t != null && t.descr.trim().isNotEmpty) return followKind(t.descr);
  if (_wdKinds[k] case final w?) return w;
  final d = m.dets.where((x) => x.mac == k && x.descr.trim().isNotEmpty).firstOrNull;
  return d == null ? null : followKind(d.descr);
}

/// [kind]'s own time (s; -1 never), or null with none.
int? followKindTime(String kind) {
  final l = kind.toLowerCase();
  for (final e in App.I.s.followTell.entries) {
    if (e.key.toLowerCase() == l) return e.value;
  }
  return null;
}

/// Whose time a device goes by: its own, its kind's, any detection's, or none (How sure's).
enum FollowTellFrom { none, device, kind, any }

/// How long [mac] must stay around for the user to be told (s; -1 never, 0 none), whose time that
/// is, and its kind.
({int s, FollowTellFrom from, String? kind}) followTell(String mac) {
  final st = App.I.s;
  final kind = followKindOfMac(mac);
  final own = st.followTellDev[mac.toUpperCase()] ?? 0;
  if (own != 0) return (s: own, from: FollowTellFrom.device, kind: kind);
  final kt = kind == null ? null : followKindTime(kind);
  if (kt != null && kt != 0) return (s: kt, from: FollowTellFrom.kind, kind: kind);
  if (st.followTellAny > 0) return (s: st.followTellAny, from: FollowTellFrom.any, kind: kind);
  return (s: 0, from: FollowTellFrom.none, kind: kind);
}

/// The follow log's [FollowLog.tellAfter]: [mac]'s time (s), 0 with none or never.
double followTellOf(String mac) {
  final t = followTell(mac).s;
  return t > 0 ? t.toDouble() : 0;
}

/// Gives [mac] a time of its own (s; 0 as its kind, -1 never).
void setFollowTellDev(String mac, int s) {
  final st = App.I.s;
  final k = mac.toUpperCase();
  if ((st.followTellDev[k] ?? 0) == s) return;
  s == 0 ? st.followTellDev.remove(k) : st.followTellDev[k] = s;
  unawaited(st.save());
}

/// Gives [kind] a time of its own (s; 0 as any detection, -1 never).
void setFollowTellKind(String kind, int s) {
  final st = App.I.s;
  if ((followKindTime(kind) ?? 0) == s) return;
  final l = kind.toLowerCase();
  st.followTell.removeWhere((k, _) => k.toLowerCase() == l);
  if (s != 0) st.followTell[kind] = s;
  unawaited(st.save());
}

/// The kinds Settings > Following lists: the Recon's presets', then every other kind a detection
/// here has or a time was given, A to Z.
List<String> followKinds() {
  final seen = {for (final k in followPresetKinds) k.toLowerCase()};
  final more = <String>[];
  void add(String? k) {
    if (k != null && seen.add(k.toLowerCase())) more.add(k);
  }

  for (final t in App.I.m.targets.values) {
    if (isSensed(t.type) || t.type.toUpperCase() == 'RID' || t.descr.startsWith('DRONE')) continue;
    add(followKind(t.descr));
  }
  _wdKinds.values.forEach(add);
  App.I.s.followTell.keys.forEach(add);
  return [...followPresetKinds, ...(more..sort((a, b) => a.toLowerCase().compareTo(b.toLowerCase())))];
}

/// A kind's chip ([kind]'s own time): "OFF" while any detection has none, else "AS ANY"; never
/// offered only where it says something (any detection has a time, or it is never already).
PickChip<int> _kindChip(String kind, {Key? key}) {
  final any = App.I.s.followTellAny;
  final v = followKindTime(kind) ?? 0;
  return PickChip<int>(
    key: key,
    label: kind,
    value: v,
    items: [(0, any > 0 ? 'As any detection, ${followSpan(any.toDouble())}' : 'Off'), if (any > 0 || v < 0) (-1, 'Never'), ...followTellTimes],
    text: (x) => x == 0 ? (any > 0 ? 'As any' : 'Off') : (x < 0 ? 'Never' : followSpan(x.toDouble())),
    onChanged: (x) => setFollowTellKind(kind, x),
  );
}

/// A chip shrunk to fit [w] rather than running past the edge (a long kind of the user's own).
Widget _fits(double w, Widget chip) => ConstrainedBox(
  constraints: BoxConstraints(maxWidth: w),
  child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: chip),
);

/// The follow log's hooks into the app (main.dart, once): every live sighting of a device a node
/// caught (Model.onSighted) and every wardrive line of a flagged device, placed where we were when
/// the board on this phone heard it; the alerts when one begins following us or stays around as
/// long as its time says; Settings > Following (and the DroneScout bridges called ours, never
/// judged) kept in step; a device's detections cleared, its log too. A device told is kept in view
/// while it is near (near_you.dart): each sighting of it tells that too.
void wireFollow(Model m, Settings s) {
  final f = FollowLog.I;
  f.ours = isOurNode;
  f.where = whereWeWere;
  f.tellAfter = followTellOf;
  f.onFollowing = (r, e) {
    if (m.followAlert(r.mac, followAlertWords(e), ts: e.to)) NearYou.I?.toldNow(r.mac);
  };
  f.onStaying = (r, at, ts) {
    if (m.followAlert(r.mac, followStayWords(at, m.nodeName), ts: ts, staying: true)) NearYou.I?.toldNow(r.mac);
  };
  m.onSighted = (mac, ts, node) {
    f.heard(mac, ts, node: node);
    NearYou.I?.heard(mac, ts: ts, node: node);
  };
  m.onCleared = (node, mac) {
    if (node.isNotEmpty) return;
    mac.isEmpty ? f.clear() : f.forget(mac);
    mac.isEmpty ? NearYou.I?.clear() : NearYou.I?.forget(mac);
  };
  Wardrive.onPlaced = (d, node, ts, at, {required own, required live}) {
    final why = wdFlag(d);
    if (why == null) return;
    if (followKind(why) case final k?) {
      if (_wdKinds.length > 5000) _wdKinds.clear();
      _wdKinds[d.mac.toUpperCase()] = k;
    }
    f.heard(d.mac, ts, node: node, own: own, lat: at?.lat, lon: at?.lon, acc: at?.acc, live: live);
    if (live) NearYou.I?.heard(d.mac, node: own ? Board.I.nodeId : node, rssi: d.rssiNow);
  };
  String times(Map<String, int> t) => ([for (final e in t.entries) '${e.key.toLowerCase()}=${e.value}']..sort()).join(',');
  String? key;
  void sync() {
    final mine = {...s.followMine, ...s.knownDevices, ...s.dsOurs};
    final k = [
      s.followLevel,
      s.followNodes,
      (s.followPicked.toList()..sort()).join(','),
      (mine.toList()..sort()).join(','),
      s.followTellAny,
      times(s.followTell),
      times(s.followTellDev),
    ].join('|');
    if (k == key) return;
    key = k;
    f.configure(rules: FollowRules.of(s.followLevel), nodes: FollowNodes.of(s.followNodes), picked: s.followPicked, mine: mine);
    // the user's own or known gear: never near us as a stranger
    for (final mac in mine) {
      NearYou.I?.forget(mac);
    }
  }

  sync();
  s.addListener(sync);
  unawaited(f.load());
}

/// Calls [mac] the user's own ("This is mine"), or not any more: kept, and removes it from Known.
void setFollowMine(String mac, bool mine) {
  final s = App.I.s;
  final k = mac.toUpperCase();
  var changed = mine ? s.followMine.add(k) : s.followMine.remove(k);
  if (mine && s.knownDevices.remove(k)) changed = true;
  if (!changed) return;
  unawaited(s.save());
}

/// Marks [mac] as a known device (e.g., a friend's AirTag): alerts silenced and excluded from
/// Following-you without labeling it yours.
void setKnownDevice(String mac, bool known) {
  final s = App.I.s;
  final m = App.I.m;
  final k = mac.toUpperCase();
  var changed = known ? s.knownDevices.add(k) : s.knownDevices.remove(k);
  if (known && s.followMine.remove(k)) changed = true;
  if (known) {
    if (m.muted.add(k)) {
      s.muted = Set<String>.from(m.muted);
      m.changed();
      changed = true;
    }
  } else {
    if (m.muted.remove(k)) {
      s.muted = Set<String>.from(m.muted);
      m.changed();
      changed = true;
    }
  }
  if (!changed) return;
  unawaited(s.save());
}

/// A verdict's colour: following red, staying around amber; the rest plain.
Color followColor(FollowKind k) => switch (k) {
  FollowKind.following => C.red,
  FollowKind.staying => C.amber,
  FollowKind.passing => C.silk,
  FollowKind.unplaced => C.muted,
};

/// "14:05" today, else "Dec 5 14:05".
String _when(double ts) {
  final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
  final now = timeNow();
  final today = t.year == now.year && t.month == now.month && t.day == now.day;
  return DateFormat(today ? 'HH:mm' : 'MMM d HH:mm').format(t);
}

/// "14:05", "14:05, 25 s" or "14:05 to 14:40".
String _span(double a, double b) => b - a < 1 ? _when(a) : (b - a < 60 ? '${_when(a)}, ${followSpan(b - a)}' : '${_when(a)} to ${_when(b)}');

/// A visit near us while we moved (the Recon we carry, from place to place): where we were through
/// it; null for one at one place, a fixed node's, or none.
List<FollowStay>? _moved(FollowVisit? x) {
  if (x == null || x.node.isNotEmpty) return null;
  final p = x.placed;
  if (p.length < 2) return null;
  return p.any((s) => followDistM(p.first.lat!, p.first.lon!, s.lat!, s.lon!) > followPlaceM) ? p : null;
}

/// The device page's part (device_detail.dart): whether it follows us, stays around or passed by,
/// why, where and when it was heard (a following one's last trip on a small map too, and the way
/// a visit near us went while we moved), the time it is told by, and "This is mine". Nothing for a
/// device never logged, unless it is the user's own.
class FollowPanel extends StatelessWidget {
  const FollowPanel({super.key, required this.mac});
  final String mac;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([FollowLog.I, App.I.s]),
    builder: (context, _) {
      final m = App.I.m;
      final k = mac.toUpperCase();
      final mine = App.I.s.followMine.contains(k) || App.I.s.dsOurs.contains(k);
      final known = !mine && App.I.s.knownDevices.contains(k);
      final v = (mine || known) ? null : FollowLog.I.verdictOf(k);
      if (!mine && !known && v == null) return const SizedBox.shrink();
      final c = mine ? C.green : (known ? C.teal : followColor(v!.kind));
      final head = mine ? 'Mine' : (known ? 'Known' : followHead(v!.kind));
      final body = mine
          ? 'Yours: never logged, never judged as following you or staying around.'
          : (known ? 'Known device: alerts silenced and excluded from Following you without marking it yours.' : followWhy(v!, m.nodeName));
      final e = v != null && v.kind == FollowKind.following ? v.episodes.last : null;
      final way = v != null && e == null && v.kind == FollowKind.staying ? _moved(v.visit) : null;
      return Group(
        key: const ValueKey('followPanel'),
        title: 'Around you',
        trailing: Text(head.toUpperCase(), style: T.silk.copyWith(color: c)),
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 8),
            child: SizedBox(
              width: double.infinity,
              child: Text(
                body,
                style: T.meta.copyWith(fontSize: 13, color: C.soft),
              ),
            ),
          ),
          if (e != null) ...[
            Panel(
              padding: EdgeInsets.zero,
              margin: const EdgeInsets.fromLTRB(16, 4, 16, 4),
              child: SizedBox(height: 200, child: _TripMap(e.stays, [for (final p in e.marks) p.at])),
            ),
            ..._marks(e),
          ] else if (v != null) ...[
            if (way != null)
              Panel(
                padding: EdgeInsets.zero,
                margin: const EdgeInsets.fromLTRB(16, 4, 16, 4),
                child: SizedBox(height: 200, child: _TripMap(way, [way.first, way.last], color: C.amber)),
              ),
            ..._places(v, m.nodeName),
          ],
          if (v != null) _Tell(k),
          if (App.I.s.dsOurs.contains(k))
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
              child: SizedBox(width: double.infinity, child: Text('A DroneScout bridge called ours above.', style: T.meta.copyWith(fontSize: 12.5))),
            )
          else
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
              child: Row(
                children: [
                  Expanded(
                    child: Btn(
                      mine ? 'Mine' : 'This is mine',
                      key: const ValueKey('followMine'),
                      icon: mine ? PhF.checkCircle : Ph.checkCircle,
                      color: mine ? C.green : C.accent,
                      onTap: () => setFollowMine(k, !mine),
                    ),
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: Btn(
                      known ? 'Known' : 'Mark known',
                      key: const ValueKey('knownDevice'),
                      icon: known ? PhF.checkCircle : Ph.shieldCheck,
                      color: known ? C.teal : C.soft,
                      onTap: () => setKnownDevice(k, !known),
                    ),
                  ),
                ],
              ),
            ),
        ],
      );
    },
  );

  /// A following one's places on its last trip, in turn: the first, how far along each next one
  /// was; a long trip's first three and last three.
  static List<Widget> _marks(FollowEpisode e) {
    final rows = [
      for (final (i, p) in e.marks.indexed) _row(i == 0 ? 'First heard with you' : '${followDist(p.alongM)} on', _when(p.at.first), i == 0 ? C.red.withValues(alpha: 0.6) : C.red),
    ];
    if (rows.length <= 7) return rows;
    return [...rows.take(3), _row('${rows.length - 6} more places', '', C.silkLine), ...rows.skip(rows.length - 3)];
  }

  /// Where it was heard and when, the longest first: its longest visit near us when that says
  /// more than any place (we moved, or no position placed it), with you (each place apart), a
  /// fixed node by its name; five at most.
  static List<Widget> _places(FollowVerdict v, String Function(String) nodeName) {
    final c = followColor(v.kind);
    final x = v.visit;
    final lead = x != null && x.spanS >= 1 && x.spanS > (v.place?.spanS ?? 0);
    final rows = [
      if (lead) _row(x.node.isEmpty ? 'Near you' : nodeName(x.node), _span(x.first, x.last), c),
      for (final p in v.places)
        // (with a visit that moved first: the places passed on the way say no more)
        if (!lead || p.node.isNotEmpty || p.visits > 1 || p.spanS >= 60)
        _row(
          '${p.node.isEmpty ? 'With you' : nodeName(p.node)}${p.visits > 1 ? ', ${p.visits} visits' : ''}',
          _span(p.first, p.last),
          identical(p, v.place) && !lead ? c : C.silk,
        ),
    ];
    if (rows.length <= 5) return rows;
    return [...rows.take(4), _row('${rows.length - 4} more places', '', C.silkLine)];
  }

  static Widget _row(String what, String when, Color dot) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 9),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Padding(padding: const EdgeInsets.only(top: 5), child: Dot(dot, size: 7)),
        const SizedBox(width: 10),
        Expanded(child: Text(what, style: T.row.copyWith(fontSize: 14))),
        if (when.isNotEmpty) ...[const SizedBox(width: 10), Text(when, style: T.code.copyWith(fontSize: 12))],
      ],
    ),
  );
}

/// A trip it came with us on, or a visit near us while we moved, on a small map: our way while it
/// was heard ([stays]), its places on it ([marks]).
class _TripMap extends StatelessWidget {
  const _TripMap(this.stays, this.marks, {this.color = C.red});
  final List<FollowStay> stays, marks;
  final Color color;

  @override
  Widget build(BuildContext context) {
    final pts = [for (final s in stays) LatLng(s.lat!, s.lon!)];
    return MiniMap(
      center: pts.last,
      fit: LatLngBounds.fromPoints(pts),
      layers: [
        lineLayer([Polyline(points: pts, color: color.withValues(alpha: 0.7), strokeWidth: 2.5)]),
        CircleLayer(
          circles: [
            for (final p in marks) CircleMarker(point: LatLng(p.lat!, p.lon!), radius: 4.5, color: color, borderColor: C.bg, borderStrokeWidth: 1.5),
          ],
        ),
        nodeMarkers(),
      ],
    );
  }
}

/// "TELL ME AFTER  [THIS ONE  AS ITS KIND]  [AXON BODY CAM  15 S]": the device's own time, its
/// kind's, and what they come to.
class _Tell extends StatelessWidget {
  const _Tell(this.mac);
  final String mac;

  @override
  Widget build(BuildContext context) {
    final t = followTell(mac);
    final kind = t.kind;
    final own = App.I.s.followTellDev[mac.toUpperCase()] ?? 0;
    final at = followSpan(t.s.toDouble());
    final says = switch (t.from) {
      FollowTellFrom.device => t.s < 0 ? 'Never tells you it stays around.' : 'Tells you when it stays around $at.',
      FollowTellFrom.kind => t.s < 0 ? 'Never tells you it stays around, like every $kind.' : 'Tells you when it stays around $at, like every $kind.',
      FollowTellFrom.any => 'Tells you when it stays around $at, like any detection.',
      FollowTellFrom.none => 'Stays around after ${followMins(FollowRules.of(App.I.s.followLevel).stayS)} (How sure), with no alert.',
    };
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 8, 16, 6),
      child: LayoutBuilder(
        builder: (context, c) => Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Wrap(
              spacing: 6,
              runSpacing: 6,
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                Text('TELL ME AFTER', style: T.silk.copyWith(fontSize: 9.5)),
                _fits(
                  c.maxWidth,
                  PickChip<int>(
                    key: const ValueKey('followTellDev'),
                    label: 'This one',
                    value: own,
                    // (with no kind: any detection's time, or none)
                    items: [(0, kind != null ? 'As its kind' : (App.I.s.followTellAny > 0 ? 'As any detection' : 'Off')), (-1, 'Never'), ...followTellTimes],
                    text: (x) => x == 0
                        ? (kind != null ? 'As its kind' : (App.I.s.followTellAny > 0 ? 'As any' : 'Off'))
                        : (x < 0 ? 'Never' : followSpan(x.toDouble())),
                    onChanged: (v) => setFollowTellDev(mac, v),
                  ),
                ),
                if (kind != null) _fits(c.maxWidth, _kindChip(kind, key: const ValueKey('followTellKind'))),
              ],
            ),
            const SizedBox(height: 6),
            SizedBox(width: double.infinity, child: Text(says, style: T.meta.copyWith(fontSize: 12.5))),
          ],
        ),
      ),
    );
  }
}

/// The MAP tab's part (map_view.dart, under its Dets button): each device that came with us since
/// [since], the places it was heard at with us joined in time order, red, its name at the last;
/// and each one the user was told stays around, on the visit it was told on (since [since]),
/// amber: our way through it, its name where it was heard last (a fixed node's: at that node).
({List<Polyline> lines, List<CircleMarker> dots, List<MapLabel> labels}) followOnMap(double since, Model m, {required void Function(String mac) onTap}) {
  final lines = <Polyline>[], dots = <CircleMarker>[], labels = <MapLabel>[];
  final shown = <String>{};
  for (final (r, e) in FollowLog.I.followingSince(since)) {
    shown.add(r.mac);
    final pts = [for (final s in e.stays) LatLng(s.lat!, s.lon!)];
    if (pts.isEmpty) continue;
    lines.add(Polyline(points: pts, color: C.red.withValues(alpha: 0.75), strokeWidth: 2.5));
    for (final p in e.marks) {
      dots.add(CircleMarker(point: LatLng(p.at.lat!, p.at.lon!), radius: 4, color: C.red, borderColor: C.bg, borderStrokeWidth: 1.5));
    }
    final t = m.targets[r.mac];
    labels.add(
      MapLabel(
        point: pts.last,
        text: '${m.labelOf(r.mac, t?.descr ?? '')}  FOLLOWING',
        color: C.text,
        edge: C.red,
        dot: const Rect.fromLTRB(-6, -6, 6, 6),
        onTap: () => onTap(r.mac),
      ),
    );
  }
  for (final (r, v) in FollowLog.I.stayingSince(since)) {
    if (shown.contains(r.mac)) continue;
    final pts = [for (final s in v.placed) LatLng(s.lat!, s.lon!)];
    var at = pts.lastOrNull;
    if (at == null) {
      // heard by fixed nodes alone: at the last one that is on the map
      for (final s in v.stays.reversed) {
        final n = m.nodes[s.node];
        if (!s.ours && n != null && n.hasPos) {
          at = LatLng(n.lat!, n.lon!);
          break;
        }
      }
    }
    if (at == null) continue;
    if (pts.length > 1) lines.add(Polyline(points: pts, color: C.amber.withValues(alpha: 0.75), strokeWidth: 2.5));
    dots.add(CircleMarker(point: at, radius: 4, color: C.amber, borderColor: C.bg, borderStrokeWidth: 1.5));
    final t = m.targets[r.mac];
    labels.add(
      MapLabel(
        point: at,
        text: '${m.labelOf(r.mac, t?.descr ?? '')}  STAYING',
        color: C.text,
        edge: C.amber,
        dot: const Rect.fromLTRB(-6, -6, 6, 6),
        onTap: () => onTap(r.mac),
      ),
    );
  }
  return (lines: lines, dots: dots, labels: labels);
}

/// Settings > Following (settings_view.dart): how sure the app must be, the times kinds and
/// devices have of their own (told when one stays around that long), which fixed nodes can say a
/// device stays around (none, every one, the ones picked), and the devices called mine.
class FollowSettings extends StatelessWidget {
  const FollowSettings({super.key});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: App.I.s,
    builder: (context, _) {
      final s = App.I.s, m = App.I.m;
      final rules = FollowRules.of(s.followLevel);
      void set(VoidCallback f) {
        f();
        unawaited(s.save());
      }

      final nodes = [
        for (final n in m.nodes.values)
          if (!isOurNode(n.id)) n,
      ]..sort((a, b) => m.nodeName(a.id).toLowerCase().compareTo(m.nodeName(b.id).toLowerCase()));
      return Group(
        key: const ValueKey('followSettings'),
        title: 'Following',
        children: [
          Tile(
            icon: Ph.footprints,
            color: C.red,
            title: 'How sure',
            subtitle: Text('${rules.words} High says it soonest, Low needs the most.', style: T.meta),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(12, 0, 12, 10),
            child: Seg<int>(
              key: const ValueKey('followLevel'),
              items: const [(0, 'Low'), (1, 'Medium'), (2, 'High')],
              value: s.followLevel,
              color: C.red,
              onChanged: (v) => set(() => s.followLevel = v),
            ),
          ),
          Tile(
            icon: Ph.timer,
            color: C.amber,
            title: 'Tell me when it stays',
            subtitle: Text(
              'A detection heard this long, near you or by a fixed node that counts, stays around: you are told, once a visit, '
              'and it is on the map while it stays. The Recon reports a device it still hears every 10 s. '
              'With no time here: ${followMins(rules.stayS)} (How sure), and no alert.',
              style: T.meta,
            ),
          ),
          Container(
            width: double.infinity,
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
            child: LayoutBuilder(
              builder: (context, c) => Wrap(
                spacing: 6,
                runSpacing: 6,
                children: [
                  _fits(
                    c.maxWidth,
                    PickChip<int>(
                      key: const ValueKey('followTellAny'),
                      label: 'Any detection',
                      value: s.followTellAny,
                      items: const [(0, 'Off'), ...followTellTimes],
                      onChanged: (v) => set(() => s.followTellAny = v),
                    ),
                  ),
                  for (final k in followKinds()) _fits(c.maxWidth, _kindChip(k, key: ValueKey('followTell-$k'))),
                ],
              ),
            ),
          ),
          for (final e in s.followTellDev.entries)
            Tile(
              icon: Ph.timer,
              color: C.amber,
              title: m.labelOf(e.key, m.targets[e.key]?.descr ?? ''),
              subtitle: Text('${e.value < 0 ? 'Never tells you it stays around' : 'Tells you when it stays around ${followSpan(e.value.toDouble())}'}. ${e.key}', style: T.meta),
              trailing: TextButton(
                onPressed: () => setFollowTellDev(e.key, 0),
                child: Text('As its kind', style: TextStyle(color: C.accent, fontWeight: FontWeight.w600)),
              ),
            ),
          // while it is still near (near_you.dart): its notification, and the reminder
          Tile(
            icon: Ph.bellRinging,
            color: C.amber,
            title: 'While it is still near',
            subtitle: Text(
              '${NearYou.I?.keepsUp ?? (defaultTargetPlatform == TargetPlatform.android) ? 'A device that stays around or follows you keeps a notification up, silent, with how long it has been near, its signal and the node hearing it. ' : ''}'
              'When it has been unheard for ${nearGoneS.round()} s, a note says it went and after how long. '
              'A reminder plays the watched device\'s knock again while it is near.',
              style: T.meta,
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(12, 0, 12, 10),
            child: Seg<int>(
              key: const ValueKey('nearRemind'),
              items: [for (final v in nearRemindChoices) (v, v == 0 ? 'Off' : 'Every $v min')],
              value: s.nearRemindMin,
              color: C.amber,
              onChanged: (v) => set(() => s.nearRemindMin = v),
            ),
          ),
          Tile(
            icon: Ph.broadcast,
            color: C.amber,
            title: 'Fixed nodes',
            subtitle: Text(
              switch (FollowNodes.of(s.followNodes)) {
                FollowNodes.none => 'Only the Recon you carry says a device stays around.',
                FollowNodes.every => 'A device a node hears long enough stays around there too ("Staying around: Back porch").',
                FollowNodes.picked => 'A device one of the nodes picked here hears long enough stays around there too.',
              },
              style: T.meta,
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(12, 0, 12, 10),
            child: Seg<int>(
              key: const ValueKey('followNodes'),
              items: const [(0, 'Recon only'), (1, 'Every node'), (2, 'Picked')],
              value: s.followNodes,
              color: C.amber,
              onChanged: (v) => set(() => s.followNodes = v),
            ),
          ),
          if (FollowNodes.of(s.followNodes) == FollowNodes.picked)
            Container(
              width: double.infinity,
              padding: const EdgeInsets.fromLTRB(16, 10, 16, 12),
              child: nodes.isEmpty
                  ? Text('No other node heard yet.', style: T.meta)
                  : Wrap(
                      spacing: 6,
                      runSpacing: 6,
                      children: [
                        for (final n in nodes)
                          Chip2(
                            m.nodeName(n.id),
                            key: ValueKey('followNode-${n.id}'),
                            on: s.followPicked.contains(n.id.toUpperCase()),
                            color: C.amber,
                            onTap: () => set(() {
                              final id = n.id.toUpperCase();
                              if (!s.followPicked.remove(id)) s.followPicked.add(id);
                            }),
                          ),
                      ],
                    ),
            ),
          for (final mac in s.followMine)
            Tile(
              icon: PhF.checkCircle,
              color: C.green,
              title: m.labelOf(mac, m.targets[mac]?.descr ?? ''),
              subtitle: Text('Mine: never judged. $mac', style: T.meta),
              trailing: TextButton(
                onPressed: () => setFollowMine(mac, false),
                child: Text('Not mine', style: TextStyle(color: C.accent, fontWeight: FontWeight.w600)),
              ),
            ),
        ],
      );
    },
  );
}
