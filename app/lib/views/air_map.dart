import 'dart:ui' as ui;
import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'package:shared_preferences/shared_preferences.dart';
import '../main.dart' show App;
import 'adsb_module.dart';
import '../theme.dart';
import 'aircraft_page.dart';
import 'car_lines.dart' show lineLayer;
import '../data/model.dart' show Det;
import '../data/wardrive.dart';
import '../data/air_log.dart';
import '../data/pluto_air.dart';

class AirFeed extends ChangeNotifier {
  AirFeed({this.marine = false});
  static final I = AirFeed(), sea = AirFeed(marine: true);
  final bool marine;
  bool online = false;
  bool trails = true;
  bool autoLookup = true;
  // Use the reporting clock of the active feed. Online batches replace
  // contact objects, so keep recent positions by address outside them.
  final _paths = <String, List<(int, LatLng)>>{};
  void _recordPositions() {
    _paths.removeWhere(
      (id, path) =>
          (marine && !traffic.contacts.containsKey(id)) ||
          now - path.last.$1 >= lifetime,
    );
    for (final p in traffic.contacts.values) {
      if (!hasPosition(p)) continue;
      final path = _paths.putIfAbsent(p.icao, () => []);
      final point = LatLng(p.latitude!, p.longitude!), ms = p.positionAt;
      if (path.isNotEmpty) {
        final (previous, at) = path.last;
        if (ms <= previous) continue;
        if ((at.longitude - point.longitude).abs() > 180 ||
            ms - previous >= lifetime ||
            (!marine &&
                const Distance().as(LengthUnit.Meter, at, point) >
                    5000 + (ms - previous) * .6)) {
          path.clear();
        } else if (at == point) {
          path.removeLast();
        } else if (path.length > 1 &&
            ms - path[path.length - 2].$1 < (marine ? 30000 : 2000)) {
          path.removeLast();
        }
      }
      path.add((ms, point));
      path.removeWhere((item) => ms - item.$1 > (marine ? 1800000 : 300000));
      if (path.length > (marine ? 96 : 180)) path.removeAt(0);
    }
  }

  List<Polyline> get lines {
    if (!connected || !show || !trails) return const [];
    return [
      for (final p in traffic.contacts.values)
        if (visible(p) && (_paths[p.icao]?.length ?? 0) > 1)
          Polyline(
            points: [for (final sample in _paths[p.icao]!) sample.$2],
            strokeWidth: 2.4,
            color:
                (watched.contains(p.icao)
                        ? C.hot
                        : marine
                        ? C.cyan
                        : C.accent)
                    .withValues(alpha: .85),
          ),
    ];
  }

  String get service => marine ? 'AIS' : 'ADS-B';
  String _key(String name) => marine ? 'ais_$name' : name;
  int get lifetime => marine ? 300000 : 30000;
  bool connected = false, show = false;
  // Drive keys only depend on preferences, never on the live message rate.
  final settings = ValueNotifier<int>(0);
  bool labels = true, flaggedOnly = false, emergencyAlerts = false;
  final hidden = <String>{};
  String operatorOf(AirContact p) => tags[p.icao] ?? 'Untagged';
  bool visible(AirContact p) => show && hasPosition(p) && allowed(p);
  bool hasPosition(AirContact p) =>
      p.latitude != null &&
      p.longitude != null &&
      now - p.positionAt < lifetime;
  bool allowed(AirContact p) =>
      (!flaggedOnly || watched.contains(p.icao)) &&
      !hidden.contains(p.category) &&
      !hidden.contains(operatorOf(p));
  void toggleMap() {
    show = !show;
    save();
  }

  int now = 0, last = -1000;
  AirTraffic traffic = AirTraffic();
  final watched = <String>{}, tags = <String, String>{};
  final _seen = <String, int>{}, _logged = <String, int>{};
  String? _session;
  SharedPreferences? prefs;
  Future<void> load() async {
    if (prefs != null) return;
    final p = await SharedPreferences.getInstance();
    if (prefs != null) return;
    prefs = p;
    show = p.getBool(_key('airMap')) ?? false;
    autoLookup = p.getBool(_key('airAutoLookup')) ?? true;
    trails = p.getBool(_key('airTrails')) ?? true;
    labels = p.getBool(_key('airLabels')) ?? true;
    emergencyAlerts = p.getBool(_key('airEmergency')) ?? false;
    flaggedOnly = p.getBool(_key('airFlaggedOnly')) ?? false;
    hidden.addAll(p.getStringList(_key('airHidden')) ?? []);
    watched.addAll(p.getStringList(_key('airWatch')) ?? []);
    for (final t in p.getStringList(_key('airTags')) ?? []) {
      final parts = t.split('/');
      if (parts.length == 2) tags[parts.first] = parts.last;
    }
    settings.value++;
    notifyListeners();
  }

  void save() {
    prefs?.setBool(_key('airAutoLookup'), autoLookup);
    prefs?.setBool(_key('airMap'), show);
    prefs?.setBool(_key('airTrails'), trails);
    prefs?.setBool(_key('airLabels'), labels);
    prefs?.setBool(_key('airFlaggedOnly'), flaggedOnly);
    prefs?.setBool(_key('airEmergency'), emergencyAlerts);
    prefs?.setStringList(_key('airHidden'), hidden.toList());
    settings.value++;
    prefs?.setStringList(_key('airWatch'), watched.toList());
    prefs?.setStringList(_key('airTags'), [
      for (final e in tags.entries) '${e.key}/${e.value}',
    ]);
    notifyListeners();
  }

  void advance(int ms) {
    if (!online) return;
    now = ms;
    traffic.contacts.removeWhere((_, v) => now - v.positionAt >= lifetime);
    if (now - last >= lifetime) {
      end();
      return;
    }
    notifyListeners();
  }

  void end() {
    connected = false;
    online = false;
    _seen.clear();
    _paths.clear();
    settings.value++;
    last = -1000;
    traffic = AirTraffic();
    _logged.clear();
    notifyListeners();
  }

  void publish(AirTraffic air, int ms, {bool network = false}) {
    if (online != network) {
      end();
      online = network;
    }
    if (ms - last < 500) return;
    if (!connected) {
      connected = true;
      settings.value++;
    }
    final previous = traffic;
    traffic = air;
    last = now = ms;
    _recordPositions();
    final w = Wardrive.I;
    final session = w.paused ? null : w.current?.id;
    if (session != _session) {
      _logged.clear();
      _session = session;
    }
    final rows = StringBuffer();
    _seen.removeWhere((_, t) => ms - t >= 60000);
    _logged.removeWhere((id, _) => !air.contacts.containsKey(id));
    for (final p in air.contacts.values) {
      if (ms - p.seen > (network ? lifetime : 1000)) continue;
      final id = p.icao, op = tags[id] ?? 'Unknown';
      final emergency = ms - p.emergencyAt < 30000 ? p.emergency : '';
      final reason = emergencyAlerts && emergency.isNotEmpty
          ? emergency
          : watched.contains(id)
          ? (marine ? 'Flagged vessel' : 'Flagged aircraft')
          : watched.contains(p.category)
          ? p.category
          : op != 'Unknown' && watched.contains(op)
          ? op
          : '';
      final k = '$id/$reason';
      if (reason.isNotEmpty && !_seen.containsKey(k)) {
        _seen[k] = ms;
        App.I.m.sightedFlagged(
          Det.fromJson({
            'ts': DateTime.now().millisecondsSinceEpoch / 1000,
            'mac': marine ? 'AIS-$id' : 'ADSB-$id',
            'type': service,
            'dom': marine ? 'ais' : 'adsb',
            'name': p.label,
            'descr': '${p.label} $id $reason',
            'source': network ? (marine ? 'AIS Friends' : 'adsb.lol') : 'pluto',
          }),
          watch: network ? '$service · Online · $reason' : '$service · $reason',
        );
      }
      if ((!network || marine) &&
          session != null &&
          ms - (_logged[id] ?? -5000) >= 5000) {
        _logged[id] = ms;
        final fresh = ms - p.positionAt < lifetime;
        rows.writeln(
          [
            (network
                    ? DateTime.fromMillisecondsSinceEpoch(p.seen)
                    : DateTime.now())
                .toUtc()
                .toIso8601String(),
            id,
            p.callsign
                .replaceAll(RegExp(r'[,"]'), ' ')
                .replaceFirstMapped(RegExp(r'^[=+@-]'), (m) => "'${m[0]!}"),
            p.category,
            op,
            if (fresh) p.latitude else null,
            if (fresh) p.longitude else null,
            p.altitude,
            p.speed,
            p.track,
            emergency,
          ].map((v) => v ?? '').join(','),
        );
      }
    }
    // A missing network batch should not blink a track or replay its alerts.
    if (network && !marine && !identical(previous, air)) {
      for (final p in previous.contacts.values) {
        if (hasPosition(p)) air.contacts.putIfAbsent(p.icao, () => p);
      }
    }
    if (session != null && rows.isNotEmpty) {
      AirLog.append(session, rows.toString(), marine: marine);
    }
    notifyListeners();
  }
}

class AirControls extends StatelessWidget {
  const AirControls({super.key});

  @override
  Widget build(BuildContext context) {
    final f = AirFeed.I;
    return ListenableBuilder(
      listenable: f.settings,
      builder: (_, _) {
        Widget toggle(String title, bool value, ValueChanged<bool> set) =>
            SwitchListTile.adaptive(
              dense: true,
              contentPadding: EdgeInsets.zero,
              title: Text(title, style: T.row),
              value: value,
              onChanged: (v) {
                set(v);
                f.save();
              },
            );
        Widget chips(Iterable<String> names, {bool alert = false}) => Wrap(
          spacing: 6,
          runSpacing: 2,
          children: [
            for (final name in names)
              FilterChip(
                selected: alert
                    ? f.watched.contains(name)
                    : !f.hidden.contains(name),
                label: Text(name),
                onSelected: (v) {
                  final set = alert ? f.watched : f.hidden;
                  if (v == alert) {
                    set.add(name);
                  } else {
                    set.remove(name);
                  }
                  f.save();
                },
              ),
          ],
        );
        final flags =
            f.watched
                .where((id) => RegExp(r'^[0-9A-F]{6}$').hasMatch(id))
                .toList()
              ..sort();
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            toggle('Aircraft on maps', f.show, (v) => f.show = v),
            toggle('Aircraft tracks', f.trails, (v) => f.trails = v),
            toggle(
              'Look up aircraft and photos on open',
              f.autoLookup,
              (v) => f.autoLookup = v,
            ),
            const Text(
              'Opening details sends the ICAO address to adsbdb. Photos load from Airport-Data.',
              style: T.meta,
            ),
            Text(
              AirLog.error != null
                  ? 'Aircraft log unavailable'
                  : f.online
                  ? 'adsb.lol · Online positions'
                  : f.connected
                  ? 'ADS-B live · Positions expire after 30 s'
                  : 'Start ADS-B in SDR → Pluto → RX to receive aircraft.',
              style: T.meta,
            ),
            ExpansionTile(
              key: const PageStorageKey('air-filters'),
              tilePadding: EdgeInsets.zero,

              title: Text('Map filters', style: T.row),
              leading: const Icon(Ph.funnel),
              children: [
                toggle('Show callsigns', f.labels, (v) => f.labels = v),
                toggle(
                  'Flagged aircraft only',
                  f.flaggedOnly,
                  (v) => f.flaggedOnly = v,
                ),
                Align(
                  alignment: Alignment.centerLeft,
                  child: Text('AIRCRAFT TYPES', style: T.silk),
                ),
                chips(AirContact.types),
                const SizedBox(height: 10),
                Align(
                  alignment: Alignment.centerLeft,
                  child: Text('OPERATOR TAGS', style: T.silk),
                ),
                chips(['Government', 'Police', 'Untagged']),
                Text(
                  'Selected groups appear on maps. Filters leave alerts and wardrive logs unchanged.',
                  style: T.meta,
                ),
                const SizedBox(height: 10),
              ],
            ),
            ExpansionTile(
              key: const PageStorageKey('air-alerts'),
              tilePadding: EdgeInsets.zero,
              title: Text('Aircraft alerts', style: T.row),
              leading: const Icon(Ph.bell),
              children: [
                toggle(
                  'Emergency reports',
                  f.emergencyAlerts,
                  (v) => f.emergencyAlerts = v,
                ),
                Text(
                  'Alert on these aircraft types or saved operator tags.',
                  style: T.meta,
                ),
                chips([
                  ...AirContact.types,
                  'Government',
                  'Police',
                ], alert: true),
                if (flags.isNotEmpty) ...[
                  Align(
                    alignment: Alignment.centerLeft,
                    child: Text('FLAGGED ICAO', style: T.silk),
                  ),
                  Wrap(
                    spacing: 6,
                    children: [
                      for (final id in flags)
                        InputChip(
                          label: Text(id),
                          onDeleted: () {
                            f.watched.remove(id);
                            f.save();
                          },
                        ),
                    ],
                  ),
                ],
                Text(
                  'Flag or tag individual aircraft in Pluto’s ADS-B list. Emergency reports are unverified.',
                  style: T.meta,
                ),
                const SizedBox(height: 10),
              ],
            ),
          ],
        );
      },
    );
  }
}

class AirIcon extends StatelessWidget {
  const AirIcon(this.p, {super.key, this.rotation = 0});
  final AirContact p;
  final double rotation;
  @override
  Widget build(BuildContext context) {
    final color = AirFeed.I.watched.contains(p.icao) ? C.hot : C.accent;
    return Transform.rotate(
      angle: (p.track ?? 0) * math.pi / 180 + rotation,
      child: CustomPaint(
        size: const Size.square(26),
        painter: _Airframe(color, p.category == 'Helicopter'),
      ),
    );
  }
}

class _Airframe extends CustomPainter {
  const _Airframe(this.color, this.rotor);
  final Color color;
  final bool rotor;
  @override
  void paint(Canvas c, Size size) {
    final shape = ui.Path();
    if (rotor) {
      shape.addRRect(
        RRect.fromRectAndRadius(
          const Rect.fromLTWH(8.5, 2, 9, 15),
          const Radius.circular(5),
        ),
      );
      shape.addRect(const Rect.fromLTWH(12, 15, 2, 10));
      shape.addRect(const Rect.fromLTWH(8, 22, 10, 2));
    } else {
      shape.moveTo(13, 1);
      shape.quadraticBezierTo(15, 1, 15, 9);
      for (final (x, y) in [
        (25, 15),
        (25, 18),
        (15, 14),
        (14, 21),
        (18, 24),
        (18, 25),
        (13, 24),
        (8, 25),
        (8, 24),
        (12, 21),
        (11, 14),
        (1, 18),
        (1, 15),
        (11, 9),
      ]) {
        shape.lineTo(x.toDouble(), y.toDouble());
      }
      shape.quadraticBezierTo(11, 1, 13, 1);
      shape.close();
    }
    final ink = Paint()
      ..strokeJoin = StrokeJoin.round
      ..strokeCap = StrokeCap.round;
    c.drawPath(
      shape,
      ink
        ..color = C.bg
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2.6,
    );
    c.drawPath(
      shape,
      ink
        ..color = color
        ..style = PaintingStyle.fill,
    );
    if (rotor) {
      for (final (col, w) in [(C.bg, 4.0), (color, 1.8)]) {
        ink
          ..color = col
          ..strokeWidth = w;
        c.drawLine(const Offset(3, 4), const Offset(23, 16), ink);
        c.drawLine(const Offset(3, 16), const Offset(23, 4), ink);
      }
      c.drawCircle(const Offset(13, 10), 2, ink..color = C.bg);
    }
  }

  @override
  bool shouldRepaint(_Airframe old) => old.color != color || old.rotor != rotor;
}

// Anchor the fuselage at the reported fix. Labels are placed separately so
// hiding one never displaces its aircraft or steals another aircraft's tap.
class _FlightMarkers extends StatelessWidget {
  const _FlightMarkers(this.feed);
  final AirFeed feed;
  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    final bounds = Offset.zero & cam.nonRotatedSize;
    final aircraft = feed.traffic.contacts.values.where(feed.visible).toList()
      ..sort((a, b) {
        final aw = feed.watched.contains(a.icao),
            bw = feed.watched.contains(b.icao);
        return aw == bw
            ? a.icao.compareTo(b.icao)
            : aw
            ? -1
            : 1;
      });
    final points = <AirContact, Offset>{};
    for (final p in aircraft) {
      final position = cam.latLngToScreenOffset(
        LatLng(p.latitude!, p.longitude!),
      );
      if (bounds.inflate(18).contains(position)) points[p] = position;
    }
    final occupied = [
      for (final at in points.values)
        Rect.fromCenter(center: at, width: 30, height: 30),
    ];
    final items = <Widget>[];
    if (feed.labels) {
      for (final entry in points.entries) {
        final p = entry.key, at = entry.value;
        for (final o in const [
          Offset(19, -17),
          Offset(-119, -17),
          Offset(-50, 18),
          Offset(-50, -53),
        ]) {
          final rect = (at + o) & const Size(100, 35);
          if (!bounds.contains(rect.topLeft) ||
              !bounds.contains(rect.bottomRight) ||
              occupied.any(rect.overlaps))
            continue;
          occupied.add(rect.inflate(1));
          items.add(
            Positioned.fromRect(
              rect: rect,
              child: GestureDetector(
                onTap: () => aircraftPage(context, p, feed: feed),
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    color: C.bg.withValues(alpha: .92),
                    borderRadius: BorderRadius.circular(5),
                    border: Border.all(
                      color: feed.watched.contains(p.icao) ? C.hot : C.silkLine,
                    ),
                  ),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(
                      horizontal: 5,
                      vertical: 2,
                    ),
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            p.label,
                            style: T.code.copyWith(
                              color: C.text,
                              fontWeight: FontWeight.bold,
                              fontSize: 13,
                              height: 1.1,
                            ),
                          ),
                          Text(
                            [
                              if (p.altitude != null) '${p.altitude} FT',
                              if (p.speed != null) '${p.speed} kt',
                              if (p.speed == null && p.altitude == null)
                                '${(feed.now - p.positionAt) ~/ 1000}s ago',
                            ].join('  '),
                            style: T.code.copyWith(
                              fontSize: 11,
                              color: C.soft,
                              height: 1.15,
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
          break;
        }
      }
    }
    for (final entry in points.entries.toList().reversed) {
      final p = entry.key, at = entry.value;
      items.add(
        Positioned(
          left: at.dx - 17,
          top: at.dy - 17,
          width: 34,
          height: 34,
          key: ValueKey('traffic-ADS-B-${p.icao}'),
          child: GestureDetector(
            behavior: HitTestBehavior.opaque,
            onTap: () => aircraftPage(context, p, feed: feed),
            child: Center(child: AirIcon(p, rotation: cam.rotationRad)),
          ),
        ),
      );
    }
    return Stack(fit: StackFit.expand, children: items);
  }
}

class AircraftLayer extends StatelessWidget {
  const AircraftLayer({super.key, this.mapButton = true, this.only});
  final bool mapButton;
  final AirFeed? only;
  @override
  Widget build(BuildContext context) => Stack(
    fit: StackFit.expand,
    children: [
      for (final f in only == null ? [AirFeed.I, AirFeed.sea] : [only!])
        ListenableBuilder(
          listenable: f,
          builder: (_, _) {
            if (!f.connected || !f.show) return const SizedBox.shrink();
            final lines = f.lines;
            return Stack(
              fit: StackFit.expand,
              children: [
                if (lines.isNotEmpty) IgnorePointer(child: lineLayer(lines)),
                if (!f.marine)
                  _FlightMarkers(f)
                else
                  MarkerLayer(
                    rotate: true,
                    markers: [
                      for (final p in f.traffic.contacts.values)
                        if (f.visible(p))
                          Marker(
                            point: LatLng(p.latitude!, p.longitude!),
                            width: f.labels ? 100 : 48,
                            height: 50,
                            child: GestureDetector(
                              behavior: f.marine
                                  ? HitTestBehavior.deferToChild
                                  : HitTestBehavior.opaque,
                              onTap: f.marine
                                  ? null
                                  : () => aircraftPage(context, p, feed: f),
                              child: Column(
                                key: ValueKey('traffic-${f.service}-${p.icao}'),
                                children: [
                                  if (f.marine)
                                    Icon(
                                      PhF.boat,
                                      color: f.watched.contains(p.icao)
                                          ? C.hot
                                          : C.cyan,
                                      size: 23,
                                    )
                                  else
                                    AirIcon(p),
                                  if (f.labels)
                                    Container(
                                      color: C.bg,
                                      padding: const EdgeInsets.symmetric(
                                        horizontal: 3,
                                      ),
                                      child: Text(
                                        p.label,
                                        style: T.meta,
                                        maxLines: 1,
                                        overflow: TextOverflow.ellipsis,
                                      ),
                                    ),
                                ],
                              ),
                            ),
                          ),
                    ],
                  ),
              ],
            );
          },
        ),
      if (mapButton)
        const Align(
          alignment: Alignment.centerRight,
          child: Padding(
            padding: EdgeInsets.only(right: 8),
            child: TrafficKeys(vertical: true),
          ),
        ),
    ],
  );
}
