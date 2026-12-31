// The pages about one thing on a car's own screen: a device, a drone, the hunt, an open network; and the lists they are in.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/widgets.dart' show Color;
import 'package:latlong2/latlong.dart';

import '../data/blue_modes.dart';
import '../data/fox_hunt.dart';
import '../data/fox_meter.dart';
import '../data/mesh_sensors.dart' show senseNodeOf;
import '../data/model.dart';
import '../data/net_finder.dart';
import '../data/wardrive.dart';
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';
import '../views/car_view.dart' show CarDet;
import '../views/common.dart';
import '../views/fox_app_hunt.dart' show FoxAppHunt;
import '../views/freedriver_view.dart';
import '../views/heard_here.dart' show detPink;
import '../views/hunt_stop.dart';
import '../views/map_layers.dart' show compassOf, fmtDist;
import '../views/mesh_sensors_view.dart' show meshSensorNow;
import '../views/ruler.dart' show bearingDeg;
import '../views/wd_flag.dart' show wdFlag;
import '../views/wd_map_about.dart';
import 'auto_desk.dart';
import 'auto_pages.dart';

/// How far [p] is and which way: as the car goes while it does ("640 m ahead right"), else by the compass. Null: not
/// known where you are.
String? fromYou(LatLng p) {
  final w = Wardrive.I, phone = Wardrive.phoneAllowed() ? w.phoneLive.value : null;
  final f = w.fix == null || (phone != null && w.phoneLiveTs > w.fixTs + 3) ? (phone == null ? null : w.inFrame(phone, board: false)) : w.fix!;
  if (f == null) return null;
  final me = LatLng(f.lat, f.lon), d = const Distance()(me, p), deg = bearingDeg(me, p);
  if (d < 20) return 'Right here';
  if ((f.mps ?? 0) < 2 || f.crs == null) return '${roughDist(d)} ${compassOf(deg)}';
  const way = ['ahead', 'ahead right', 'right', 'behind right', 'behind', 'behind left', 'left', 'ahead left'];
  return '${roughDist(d)} ${way[((deg - f.crs! + 22.5) % 360) ~/ 45]}';
}

/// [m] metres as a glance has them: to the next 10 near by, 50 farther off, so that the words stand still while you move.
String roughDist(double m) {
  final to = m < 300 ? 10 : 50;
  return m < 1000 ? fmtDist((m / to).round() * to * 1.0) : fmtDist(m);
}

Says _keyGo(LatLng? at, {bool main = false}) => keyOf('go', title: 'GO THERE', icon: glyph(PhF.navigationArrow, C.text), main: main, fill: main ? C.green : null, off: at == null);

/// What the app calls [mac]: as its detection has it, else what it was found by, else its own name.
String nameOf(Model m, String mac, [WdDevice? r]) {
  final x = m.dets.where((x) => x.mac == mac).firstOrNull;
  if (x != null) return CarDet.title(x);
  final why = m.targets[mac]?.descr ?? (r == null ? null : wdFlag(r));
  if (why != null) return deviceTitle(mac, why);
  return r?.label ?? m.droneOf(mac)?.label ?? deviceTitle(mac);
}

/// The hunt of [mac] begun, and its page opened.
void startHunt(AutoDesk d, String mac) {
  if (Board.I.unified) {
    unawaited(huntStart(Board.I, nameOf(App.I.m, mac), () => Board.I.foxHunt(mac)));
  } else {
    FoxAppHunt.I.start(mac);
  }
  d.swap(HuntPage(mac));
}

/// A device the Recon caught or heard: how strong, where, what it is, when.
class DevicePage extends AutoPage {
  DevicePage(String mac, {this.key}) : mac = mac.toUpperCase(), super('dev:${mac.toUpperCase()}');
  final String mac;

  /// Its record in the wardrive, when the map named it.
  final String? key;

  WdDevice? _read; // out of memory: from the database

  @override
  void seen(AutoDesk d) {
    if (key == null || _rec != null) return;
    final bar = key!.indexOf('|');
    unawaited(
      Wardrive.I.fullRecord(WdDevice(key!.substring(bar + 1), key!.substring(0, bar))).then((r) {
        _read = r;
        d.draw(now: true);
      }),
    );
  }

  WdDevice? get _rec {
    final w = Wardrive.I;
    for (final k in key != null ? [key!] : ['ble|$mac', 'wifi|$mac', 'zigbee|$mac']) {
      if (w.devices[k] ?? w.flagged[k] case final r?) return r;
    }
    return _read;
  }

  Det? _det(Model m) => m.dets.where((x) => x.mac == mac).firstOrNull;

  ({LatLng at, String how})? _place(Model m) {
    if (senseNodeOf(mac) case final node?) {
      final n = m.nodes[node];
      return n != null && n.hasPos ? (at: LatLng(n.lat!, n.lon!), how: 'where the sensor is') : null;
    }
    final t = m.targets[mac], r = _rec;
    if (t != null && t.triOk) return (at: LatLng(t.triLat, t.triLon), how: 'worked out, within ${t.triErr.round()} m');
    return r != null && r.placed ? (at: LatLng(r.lat!, r.lon!), how: 'where it was loudest') : null;
  }

  String? _name;

  @override
  WdMapAbout about(AutoDesk d) {
    final p = _place(d.m);
    return p == null ? WdMapAbout.nothing : WdMapAbout(at: p.at, name: _name ?? '', color: detPink);
  }

  @override
  Says says(AutoDesk d) {
    final m = d.m, x = _det(m), t = m.targets[mac], r = _rec, p = _place(m), person = senseNodeOf(mac);
    if (_name == null && (x != null || t != null || r != null)) _name = nameOf(m, mac, r);
    final hunted = reconHunts(mac) || (FoxAppHunt.I.running && FoxAppHunt.I.target == mac), quiet = m.muted.contains(mac);

    // the newest reading of any
    (double, int)? now;
    void read(double ts, int? v) {
      if (v != null && ts > 0 && (now == null || ts > now!.$1)) now = (ts, v);
    }

    read(x?.ts ?? 0, x?.rssi);
    read(t?.last ?? 0, t?.best);
    read(r?.rssiNowTs ?? 0, r?.rssiNow);
    final best = r?.rssi;
    final last = [x?.ts ?? 0.0, t?.last ?? 0.0, r?.last ?? 0.0].reduce(math.max);
    final first = [t?.first ?? 0.0, r?.first ?? 0.0].where((v) => v > 0).fold(last, math.min);
    final why = x?.descr ?? t?.descr ?? (r == null ? null : wdFlag(r)) ?? '', what = whatOf(why);
    final dom = r?.kind ?? x?.dom ?? t?.dom ?? '';
    final radio = [
      switch (dom) { 'wifi' => 'Wi-Fi', 'ble' => 'Bluetooth', 'zigbee' => 'Zigbee', _ => '' },
      if (r != null && r.isWifi) r.sec.isEmpty ? '' : r.sec,
      if (r?.ch != null && r!.ch! > 0) 'channel ${r.ch}',
    ].where((s) => s.isNotEmpty).join('  ·  ');
    final by = x?.node ?? r?.node ?? '';
    final sensor = person == null ? null : m.sensors[person];
    return {
      'kind': 'pane',
      'title': _name ?? deviceTitle(mac),
      'items': [
        if (person != null)
          itemOf('signal', 'NOW', lines: [(sensor == null ? 'No report' : meshSensorNow(sensor, m.now), C.person)], icon: art(senseArt, C.person))
        else
          itemOf(
            'signal',
            'SIGNAL',
            lines: [
              now == null ? ('-', null) : ('${now!.$2} dBm  ·  ${agoCar(now!.$1)}', C.rssi(now!.$2)),
              if (best != null) ('strongest $best dBm', null),
            ],
            icon: glyph(Ph.cellSignalHigh, C.accent),
          ),
        itemOf('where', 'WHERE', lines: p == null ? const [('No place known yet', null)] : [(fromYou(p.at) ?? 'Waiting for GPS', C.hot), (p.how, null)], icon: glyph(Ph.mapPin, C.hot)),
        itemOf(
          'what',
          'WHAT',
          lines: [
            (what.isNotEmpty ? what : (r?.maker.isNotEmpty ?? false ? r!.maker : 'Not on the watch list'), null),
            if (radio.isNotEmpty) (radio, null),
          ],
          icon: glyph(Ph.info, C.accent),
        ),
        itemOf(
          'heard',
          'HEARD',
          lines: [
            (last > 0 ? agoCar(last) : '-', null),
            ([if (first > 0 && last - first > 60) 'first ${agoCar(first)}', if (by.isNotEmpty) 'by ${m.nodeName(by)}'].join('  ·  '), null),
          ].where((l) => l.$1.isNotEmpty).toList(),
          icon: glyph(Ph.ear, C.accent),
        ),
      ].take(d.car!.pane).toList(),
      'end': [keyOf('mute', icon: glyph(quiet ? Ph.bellSlash : Ph.bell, quiet ? C.amber : C.text))],
      'keys': [
        if (person == null)
          hunted
              ? keyOf('stop', title: 'STOP HUNT', icon: glyph(PhF.stop, C.text), main: true, fill: C.red)
              : keyOf('hunt', title: 'HUNT IT', icon: art(huntArt, C.text), main: true, fill: C.hot),
        _keyGo(p?.at),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    switch (of) {
      case 'hunt':
        startHunt(d, mac);
      case 'stop':
        stopAnyHunt();
      case 'go':
        if (_place(d.m) case final p?) d.go(p.at);
      case 'mute':
        d.m.toggleMute(mac);
        d.toast(d.m.muted.contains(mac) ? 'Its alerts are silenced' : 'Its alerts are on');
      case _:
        super.tap(d, of, on);
    }
  }
}

/// The drones heard, the newest first.
class DronesPage extends AutoPage {
  DronesPage() : super('drones');

  @override
  Says says(AutoDesk d) {
    final m = d.m;
    return {
      'kind': 'list',
      'title': 'DRONES',
      'items': [
        for (final x in m.windowDrones.take(d.car!.list))
          itemOf(
            'drone:${x.mac}',
            x.label,
            lines: [
              ([agoCar(x.last), if (x.hasPos) ?fromYou(LatLng(x.lat!, x.lon!))].join('  ·  '), m.now - x.last < droneLiveS ? C.hot : null),
              if (_height(x) case final h?) (h, null),
            ],
            icon: art(droneArt, m.now - x.last < droneLiveS ? C.hot : C.soft),
            tap: true,
          ),
      ],
      'empty': 'No drones heard',
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) => of.startsWith('drone:') ? d.open(DronePage(of.substring(6))) : super.tap(d, of, on);
}

String? _height(Drone x) {
  final h = x.hagl ?? x.alt;
  final l = [if (h != null) x.hagl != null ? '${h.round()} m up' : '${h.round()} m GPS height', if (x.spd != null) '${x.spd!.toStringAsFixed(x.spd! < 10 ? 1 : 0)} m/s'];
  return l.isEmpty ? null : l.join('  ·  ');
}

/// A drone: its flight, where it is, its pilot, its signal.
class DronePage extends AutoPage {
  DronePage(String mac) : mac = mac.toUpperCase(), super('drone:${mac.toUpperCase()}');
  final String mac;
  String? _name;

  Drone? _of(Model m) => m.droneOf(mac) ?? loggedDrone(mac);

  static LatLng? _pilot(Drone? x) => x != null && x.hasPilot ? LatLng(x.plat!, x.plon!) : null;
  static LatLng? _at(Drone? x) => x != null && x.hasPos ? LatLng(x.lat!, x.lon!) : null;

  @override
  WdMapAbout about(AutoDesk d) {
    final p = _at(_of(d.m));
    // (the map names a live one itself)
    return p == null ? WdMapAbout.nothing : WdMapAbout(at: p);
  }

  @override
  Says says(AutoDesk d) {
    final m = d.m, x = _of(m), live = x != null && m.now - x.last < droneLiveS, at = _at(x), pilot = _pilot(x);
    final name = _name ??= x?.label ?? deviceTitle(mac);
    final go = pilot ?? at, hunted = reconHunts(mac);
    return {
      'kind': 'pane',
      'title': name,
      'items': [
        itemOf(
          'flight',
          'FLIGHT',
          lines: [((x == null ? null : _height(x)) ?? 'No height given', null), if (x?.hdg != null) ('heading ${compassOf(x!.hdg!)}', null)],
          icon: art(droneArt, live ? C.hot : C.soft),
        ),
        itemOf('where', 'WHERE', lines: [(at == null ? 'It gives no position' : (fromYou(at) ?? 'Waiting for GPS'), at == null ? null : C.hot), if (x != null) (agoCar(x.last), null)], icon: glyph(Ph.mapPin, C.hot)),
        itemOf(
          'pilot',
          'PILOT',
          lines: [
            (pilot == null ? 'Position not given' : (fromYou(pilot) ?? 'Waiting for GPS'), pilot == null ? null : C.orange),
            if (x?.pilotDist != null) ('${roughDist(x!.pilotDist!.toDouble())} from the drone', null),
          ],
          icon: glyph(Ph.user, C.orange),
        ),
        itemOf(
          'signal',
          'SIGNAL',
          lines: [
            (x?.rssi == null ? '-' : '${x!.rssi} dBm', x?.rssi == null ? null : C.rssi(x!.rssi)),
            if (x != null && x.closest.isNotEmpty) ('by ${m.nodeName(x.closest)}', null),
          ],
          icon: glyph(Ph.cellSignalHigh, C.accent),
        ),
      ].take(d.car!.pane).toList(),
      'keys': [
        hunted
            ? keyOf('stop', title: 'STOP HUNT', icon: glyph(PhF.stop, C.text), main: true, fill: C.red)
            : keyOf('hunt', title: 'HUNT IT', icon: art(huntArt, C.text), main: true, fill: C.hot),
        keyOf('go', title: pilot != null ? 'PILOT' : 'GO THERE', icon: glyph(PhF.navigationArrow, C.text), off: go == null),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    final x = _of(d.m);
    switch (of) {
      case 'hunt':
        startHunt(d, mac);
      case 'stop':
        stopAnyHunt();
      case 'go':
        if (_pilot(x) ?? _at(x) case final p?) d.go(p);
      case _:
        super.tap(d, of, on);
    }
  }
}

void stopAnyHunt() {
  final h = HuntPage.at;
  if (h is FoxAppHunt) return h.stop();
  unawaited(stopHunt(name: h.target.isEmpty ? null : nameOf(App.I.m, h.target)));
}

/// No hunt yet: which of the devices caught lately.
class PickPage extends AutoPage {
  PickPage() : super('pick');

  @override
  Says says(AutoDesk d) {
    final m = d.m, live = [for (final x in allDetections(m, since: m.now - 3600)) if (senseNodeOf(x.mac) == null) x];
    return {
      'kind': 'list',
      'title': 'HUNT WHICH?',
      'items': [for (final x in live.take(d.car!.list)) itemOf('it:${x.mac}', CarDet.title(x), lines: [detLine(x)], icon: detMark(x), tap: true)],
      'empty': 'Nothing caught in the last hour',
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) => of.startsWith('it:') ? startHunt(d, of.substring(3)) : super.tap(d, of, on);
}

/// The hunt: its signal and which way that goes, where it most likely is; its own map behind it.
class HuntPage extends AutoPage {
  HuntPage([this.mac = '']) : super('hunt');

  /// What was just picked, until the board has taken it.
  final String mac;

  /// Picked a moment ago, and not begun: the board takes a few seconds; after these it did not.
  final double _since = clockNow();
  bool _ran = false;
  bool _waits(FoxHunt h) {
    _ran |= h.running;
    return mac.isNotEmpty && !_ran && clockNow() - _since < 20;
  }

  /// The board's hunt, or the app's own where no board hunts.
  static FoxHunt get at => !Board.I.unified && FoxAppHunt.I.mac.isNotEmpty ? FoxAppHunt.I : FoxHunt.I;

  FoxHunt? _on;
  void Function()? _drawn;

  @override
  void seen(AutoDesk d) {
    unseen(d);
    _on = at
      ..watch(true)
      ..addListener(_drawn = d.draw);
  }

  @override
  void unseen(AutoDesk d) {
    _on
      ?..watch(false)
      ..removeListener(_drawn!);
    _on = null;
  }

  static ({LatLng at, double err})? _best(FoxScene s) {
    if (s.together case final b?) return (at: LatLng(b.lat, b.lon), err: b.err);
    final f = s.est.fix;
    return f == null ? null : (at: LatLng(f.lat, f.lon), err: f.err);
  }

  static LatLng? _goal(FoxScene s) {
    final p = s.est.peak;
    return _best(s)?.at ?? (p == null ? null : LatLng(p.lat, p.lon));
  }

  @override
  WdMapAbout about(AutoDesk d) => WdMapAbout(hunt: at.scene);

  @override
  Says says(AutoDesk d) {
    final h = at, s = h.scene, r = h.meter, run = h.running, best = _best(s), peak = s.est.peak;
    final of = h.target.isNotEmpty ? h.target : (mac.isNotEmpty ? mac : s.target);
    final who = of.isNotEmpty ? nameOf(d.m, of) : (h.probe.isNotEmpty ? h.probe : (s.probe.isNotEmpty ? s.probe : 'Nothing'));
    final (word, color, mark) = switch (r.trend) {
      _ when !run => (_waits(h) ? 'starting' : 'stopped', C.amber, Ph.minus),
      FoxTrend.rising => ('getting closer', C.green, Ph.trendUp),
      FoxTrend.falling => ('getting farther', C.red, Ph.trendDown),
      FoxTrend.steady => ('steady', C.soft, Ph.minus),
      FoxTrend.unknown => (r.dbm == null ? 'not heard now' : 'listening', C.amber, Ph.ear),
    };
    return {
      'kind': 'list',
      'title': 'HUNT',
      'items': [
        factOf(d, 'signal', 'SIGNAL', r.dbm == null ? '-' : '${r.dbm!.round()} dBm', word: word.toUpperCase(), color: color, more: r.best == null ? null : 'strongest ${r.best!.round()} dBm', icon: glyph(mark, color)),
        factOf(d, 'where', 'MOST LIKELY', best == null ? 'No guess yet' : (fromYou(best.at) ?? 'Waiting for GPS'), more: best == null ? 'drive on, round where it is strongest' : 'within ${best.err.round()} m', color: best == null ? null : C.hot, icon: art(huntArt, C.hot)),
        factOf(d, 'peak', 'LOUDEST', peak == null ? '-' : (fromYou(LatLng(peak.lat, peak.lon)) ?? '-'), more: peak == null ? null : '${peak.rssi.round()} dBm', color: C.green, icon: glyph(Ph.cellSignalFull, C.green)),
        factOf(d, 'who', 'TARGET', who, icon: glyph(Ph.crosshair, C.accent)),
      ],
      'strip': [
        if (run || _waits(h))
          keyOf('stop', title: 'STOP', icon: glyph(PhF.stop, C.text), main: true, fill: C.red)
        else
          keyOf('again', title: 'AGAIN', icon: art(huntArt, C.text), main: true, fill: C.hot, off: of.isEmpty),
        _keyGo(_goal(s)),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    switch (of) {
      case 'stop':
        stopAnyHunt();
        d.back();
      case 'again':
        final t = at.scene.target.isNotEmpty ? at.scene.target : mac;
        if (t.isNotEmpty) startHunt(d, t);
      case 'go':
        if (_goal(at.scene) case final p?) d.go(p);
      case _:
        super.tap(d, of, on);
    }
  }
}

/// FREEDRIVER's open networks, those with internet first; its check on or off, only ever by hand.
class NetsPage extends AutoPage {
  NetsPage() : super('nets');

  @override
  Says says(AutoDesk d) {
    final f = NetFinder.I, link = fdLink, here = fdHere;
    if (link == FdLink.recon) f.keepAsking(Board.I.send);
    final all = f.networks(lat: here?.lat, lon: here?.lon), can = link == FdLink.recon && f.canCheck, says = fdSays(f, link, all), live = f.live();
    return {
      'kind': 'list',
      'title': 'FREEDRIVER',
      'items': [
        for (final g in all.take(d.car!.list))
          itemOf(
            'net:${g.by.mac}',
            g.by.ssid.isEmpty ? 'No name' : g.by.ssid,
            lines: [
              (netWord(f, g, live), g.by.group == 0 ? C.lime : (g.by.group == 1 ? C.amber : null)),
              if (_far(g) case final w?) (w, null),
            ],
            icon: glyph(g.by.group == 0 ? PhF.checkCircle : Ph.wifiHigh, g.by.group == 0 ? C.lime : netColor(g.by.group)),
            tap: true,
          ),
      ],
      'empty': '${says.big}. ${says.line}'.trim(),
      'strip': [keyOf('check', title: f.on ? 'CHECK ON' : 'CHECK OFF', icon: art(artFor('freedriver')!, C.text), main: true, fill: f.on ? C.green : null, off: !can)],
      'map': AutoPage.mapKeys(d),
    };
  }

  static String? _far(NetGroup g) {
    final p = g.placed, at = p == null ? null : fromYou(LatLng(p.lat!, p.lon!)), near = NetFinder.I.loudest(g)?.rssi;
    final l = [?at, if (near != null) '$near dBm'];
    return l.isEmpty ? null : l.join('  ·  ');
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    if (of == 'check') {
      unawaited(NetFinder.I.setOn(!NetFinder.I.on, Board.I.send).then((_) => d.draw(now: true)));
    } else if (of.startsWith('net:')) {
      d.open(NetPage(of.substring(4)));
    } else {
      super.tap(d, of, on);
    }
  }
}

/// One of them: whether its internet works, where it is.
class NetPage extends AutoPage {
  NetPage(this.mac) : super('net:$mac');
  final String mac;
  String? _name;

  NetGroup? get _of => NetFinder.I.networks().where((g) => g.aps.any((a) => a.mac == mac)).firstOrNull;
  static LatLng? _at(NetGroup? g) => g?.placed == null ? null : LatLng(g!.placed!.lat!, g.placed!.lon!);

  @override
  WdMapAbout about(AutoDesk d) {
    final g = _of, p = _at(g);
    return p == null ? WdMapAbout.nothing : WdMapAbout(at: p, name: _name ?? '', color: g!.by.group == 0 ? C.lime : C.amber);
  }

  @override
  Says says(AutoDesk d) {
    final f = NetFinder.I, g = _of, n = g?.by, p = _at(g), near = g == null ? null : f.loudest(g)?.rssi;
    if (n != null) _name ??= n.ssid.isEmpty ? 'No name' : n.ssid;
    final Color? c = n == null ? null : (n.group == 0 ? C.lime : (n.group == 1 ? C.amber : null));
    return {
      'kind': 'pane',
      'title': _name ?? 'OPEN NETWORK',
      'items': [
        itemOf(
          'net',
          'INTERNET',
          lines: [
            (g == null ? '-' : netWord(f, g, f.live()), c),
            if (n != null && n.checked > 0) ('checked ${agoCar(n.checked)}', null),
          ],
          icon: glyph(Ph.globe, c ?? C.accent),
        ),
        itemOf('where', 'WHERE', lines: [(p == null ? 'No place known yet' : (fromYou(p) ?? 'Waiting for GPS'), p == null ? null : C.hot)], icon: glyph(Ph.mapPin, C.hot)),
        itemOf('signal', 'SIGNAL', lines: [(near == null ? 'Not heard now' : '$near dBm', near == null ? null : C.rssi(near))], icon: glyph(Ph.cellSignalHigh, C.accent)),
      ],
      'keys': [
        _keyGo(p, main: true),
        keyOf('one', title: 'CHECK NOW', icon: art(artFor('freedriver')!, C.text), off: n == null || fdLink != FdLink.recon || !f.canCheck),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    final g = _of;
    switch (of) {
      case 'go':
        if (_at(g) case final p?) d.go(p);
      case 'one':
        if (g != null) unawaited(NetFinder.I.checkNow((NetFinder.I.loudest(g) ?? g.by).mac, Board.I.send));
      case _:
        super.tap(d, of, on);
    }
  }
}
