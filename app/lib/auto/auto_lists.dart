// The app's other lists on a car's own screen: alerts, the fleet, the wardrives kept, sensors, the Recon.
import 'dart:async';

import 'package:latlong2/latlong.dart';

import '../data/alerts.dart' show alertHead;
import '../data/blue_modes.dart';
import '../data/model.dart';
import '../data/wardrive.dart';
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';
import '../views/car_view.dart' show CarDet, carCount;
import '../views/common.dart';
import '../views/mesh_sensors_view.dart' show meshSensorNow;
import '../views/sensors_view.dart' show sensorValues;
import '../views/wd_map_about.dart';
import 'auto_desk.dart';
import 'auto_pages.dart';
import 'auto_things.dart';

/// The alerts, the newest first, and the switch that silences them all.
class AlertsPage extends AutoPage {
  AlertsPage() : super('alerts');

  @override
  void seen(AutoDesk d) {
    if (d.m.alertsUnacked > 0) d.m.ackAlerts();
  }

  @override
  Says says(AutoDesk d) {
    final m = d.m, quiet = m.muteAll;
    return {
      'kind': 'list',
      'title': 'ALERTS',
      'items': [
        for (final (i, a) in m.alerts.take(d.car!.list).indexed)
          itemOf('a$i:${a.det.mac}', CarDet.title(a.det), lines: [(alertHead(a), typeColor(a.det)), (agoCar(a.det.ts), null)], icon: detMark(a.det), tap: true),
      ],
      'empty': 'No alerts yet',
      'strip': [keyOf('mute', title: quiet ? 'SILENCED' : 'SILENCE', icon: glyph(quiet ? PhF.bellSlash : Ph.bellSlash, C.text), main: true, fill: quiet ? C.amber : null)],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    if (of == 'mute') {
      d.m.setMuteAll(!d.m.muteAll);
    } else if (of.startsWith('a')) {
      d.touched('det', of.substring(of.indexOf(':') + 1));
    } else {
      super.tap(d, of, on);
    }
  }
}

/// The fleet: each node, whether it is heard.
class FleetPage extends AutoPage {
  FleetPage() : super('fleet');

  @override
  Says says(AutoDesk d) {
    final l = d.m.nodes.values.toList()
      ..sort((a, b) => a.online != b.online ? (a.online ? -1 : 1) : a.label.toLowerCase().compareTo(b.label.toLowerCase()));
    return {
      'kind': 'list',
      'title': 'FLEET',
      'items': [
        for (final n in l.take(d.car!.list))
          itemOf('node:${n.id}', n.label, lines: [_state(n)], icon: glyph(Ph.graph, n.online ? C.hue(n.hue) : C.silk), tap: true),
      ],
      'empty': 'No nodes heard',
      'map': AutoPage.mapKeys(d),
    };
  }

  static Line _state(FleetNode n) => n.online
      ? (['ONLINE', if (n.rssi != null && !n.isHome) '${n.rssi} dBm'].join('  ·  '), C.green)
      : (n.silent ? 'SILENT' : 'OFFLINE', n.silent ? C.amber : C.red);

  @override
  void tap(AutoDesk d, String of, bool? on) => of.startsWith('node:') ? d.open(NodePage(of.substring(5))) : super.tap(d, of, on);
}

/// One node.
class NodePage extends AutoPage {
  NodePage(this.node) : super('node:$node');
  final String node;
  String? _name;

  LatLng? _at(Model m) {
    final n = m.nodes[node];
    return n != null && n.hasPos ? LatLng(n.lat!, n.lon!) : null;
  }

  @override
  WdMapAbout about(AutoDesk d) {
    final p = _at(d.m);
    return p == null ? WdMapAbout.nothing : WdMapAbout(at: p, name: _name ?? '', color: C.accent);
  }

  @override
  Says says(AutoDesk d) {
    final n = d.m.nodes[node], p = _at(d.m);
    final name = _name ??= n?.label ?? node;
    return {
      'kind': 'pane',
      'title': name,
      'items': [
        itemOf('link', 'LINK', lines: [n == null ? ('Gone', C.red) : FleetPage._state(n), if (n != null) (n.isHome ? 'your home' : 'heard ${agoCar(d.m.now - n.age)}', null)], icon: glyph(Ph.broadcast, C.accent)),
        itemOf('where', 'WHERE', lines: [(p == null ? 'No place known yet' : (fromYou(p) ?? 'Waiting for GPS'), p == null ? null : C.hot)], icon: glyph(Ph.mapPin, C.hot)),
        itemOf('kind', 'KIND', lines: [(n?.kind ?? '-', null), if (n != null && n.fw.isNotEmpty) ('firmware ${n.fw}', null)], icon: glyph(Ph.cpu, C.accent)),
      ],
      'keys': [keyOf('go', title: 'GO THERE', icon: glyph(PhF.navigationArrow, C.text), main: true, fill: C.green, off: p == null)],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    if (of != 'go') return super.tap(d, of, on);
    if (_at(d.m) case final p?) d.go(p);
  }
}

/// The wardrives kept, the newest first.
class RecordsPage extends AutoPage {
  RecordsPage() : super('drives');

  @override
  Says says(AutoDesk d) => {
    'kind': 'list',
    'title': 'WARDRIVES',
    'items': [
      for (final s in Wardrive.I.past.take(d.car!.list))
        itemOf('run:${s.id}', s.label.replaceFirst('Wardrive ', ''), lines: [('${carCount(s.size)} found  ·  ${wdMilesText(s.metres)}', null)], icon: art(artFor('wardrive')!, C.accent), tap: true),
    ],
    'empty': 'No wardrives kept yet',
    'map': AutoPage.mapKeys(d),
  };

  @override
  void tap(AutoDesk d, String of, bool? on) => of.startsWith('run:') ? d.open(RecordPage(of.substring(4))) : super.tap(d, of, on);
}

/// One wardrive kept: its figures, and all of it on the map.
class RecordPage extends AutoPage {
  RecordPage(this.run) : super('run:$run');
  final String run;

  @override
  WdMapAbout about(AutoDesk d) => Wardrive.I.sessions.containsKey(run) ? WdMapAbout(run: run) : WdMapAbout.nothing;

  @override
  Says says(AutoDesk d) {
    final s = Wardrive.I.sessions[run];
    return {
      'kind': 'pane',
      'title': s?.label.replaceFirst('Wardrive ', '') ?? 'Deleted',
      'items': [
        itemOf('n', 'FOUND', lines: [(s == null ? '-' : carCount(s.size), C.accent), if (s != null) ('${carCount(s.count('wifi'))} Wi-Fi  ·  ${carCount(s.count('ble'))} Bluetooth', null)], icon: glyph(Ph.wifiHigh, C.accent)),
        itemOf('mi', 'DRIVEN', lines: [(wdMilesText(s?.metres), null)], icon: glyph(Ph.path, C.accent)),
        itemOf('t', 'TIME', lines: [(s == null ? '-' : dur(s.duration), null), if (s != null) ('begun ${agoCar(s.start)}', null)], icon: glyph(Ph.timer, C.accent)),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }
}

/// What the sensors read now: the Recon's own port, then those of the mesh.
List<({String id, String value, String label, Says icon})> sensorsNow(Model m) => [
  if (Board.I.unified)
    for (final v in sensorValues(Board.I.ctl.sensors)) (id: 'p:${v.key}', value: '${v.value} ${v.unit}'.trim(), label: v.label, icon: art(artFor('sensors')!, C.accent)),
  for (final s in m.sensors.values) (id: 'm:${s.node}', value: meshSensorNow(s, m.now), label: m.nodeName(s.node), icon: s.radar ? art(senseArt, s.presentAt(m.now) ? C.person : C.silk) : glyph(Ph.thermometer, C.accent)),
];

class SensorsPage extends AutoPage {
  SensorsPage() : super('sensors');

  @override
  Says says(AutoDesk d) => {
    'kind': 'list',
    'title': 'SENSORS',
    'items': [for (final v in sensorsNow(d.m).take(d.car!.list)) factOf(d, v.id, v.label, v.value, icon: v.icon)],
    'empty': 'No sensor reads anything now',
    'map': AutoPage.mapKeys(d),
  };
}

/// The Recon: its link, its wardriver, its GPS, its mode.
class ReconCarPage extends AutoPage {
  ReconCarPage() : super('recon');

  @override
  Says says(AutoDesk d) {
    final m = d.m, b = Board.I, live = isLive(m), wd = b.unified ? b.ctl.wdOn : null, fix = gpsFixNow();
    final how = m.conns['usb']?.up == true ? 'over USB' : (m.conns['ble']?.up == true ? 'over Bluetooth' : 'switch it on near the phone');
    return {
      'kind': 'list',
      'title': 'RECON',
      'items': [
        itemOf('link', 'Link', lines: [(live ? 'LINKED' : linkStatus(m).$1, live ? C.green : C.red), (how, null)], icon: glyph(Ph.deviceMobile, live ? C.green : C.red)),
        itemOf('wd', 'Wardriver', lines: [(wd == null ? 'not known' : (wd ? 'ON' : 'OFF'), wd == true ? C.green : null)], icon: glyph(wd == true ? PhF.carProfile : Ph.carProfile, wd == true ? C.green : C.silk), on: wd ?? false, off: wd == null),
        itemOf('gps', 'GPS', lines: [(fix ? 'FIX' : 'NO FIX', fix ? C.green : C.amber), (Wardrive.I.onBoardGps ? 'the Recon\'s own' : 'the phone\'s', null)], icon: glyph(fix ? PhF.gpsFix : Ph.gpsSlash, fix ? C.green : C.amber)),
        itemOf('mode', 'Mode', lines: [(b.unified && b.modeLabel.isNotEmpty ? b.modeLabel : '-', null)], icon: glyph(Ph.squaresFour, C.accent)),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    if (of != 'wd') return super.tap(d, of, on);
    if (Board.I.ctl.wdOn case final was?) unawaited(Board.I.wdSet(on ?? !was));
  }
}
