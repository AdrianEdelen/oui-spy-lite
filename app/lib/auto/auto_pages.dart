// The app's pages on a car's own screen, beside its map: lists, grids of big keys and pages about one thing, in
// Google's few shapes for what may stand before a driver (AutoPage.kt builds them). Words, marks and colours are the app's.
// Here: what they are made of, the drive, the menu and the map's own; the rest in auto_things.dart and auto_lists.dart.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/widgets.dart' show Color, IconData;

import '../data/det_kinds.dart';
import '../data/model.dart';
import '../data/net_finder.dart';
import '../data/tiles.dart';
import '../data/wardrive.dart';
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';
import '../views/car_view.dart' show CarDet, carCount;
import '../views/common.dart';
import '../views/hunt_stop.dart' show huntArt;
import '../views/wd_flag.dart' show WdMapPrefs;
import '../views/wd_map_about.dart';
import 'auto_desk.dart';
import 'auto_lists.dart';
import 'auto_things.dart';

typedef Says = Map<String, Object?>;

/// A mark of the app's, in [c].
Says glyph(IconData i, Color c) => {'g': i.codePoint, 'f': i.fontPackage == null ? i.fontFamily : 'packages/${i.fontPackage}/${i.fontFamily}', 'c': c.toARGB32()};

/// One of its creatures or pictures.
Says art(String asset, Color c) => {'a': asset, 'c': c.toARGB32()};
const droneArt = 'assets/art/marker-mavic.png';

/// A key: [main], the one that counts, may be filled with a colour.
Says keyOf(String id, {String? title, Says? icon, bool main = false, Color? fill, bool off = false}) => {
  'id': id,
  'title': ?title,
  'icon': ?icon,
  if (main) 'main': true,
  'fill': ?(fill == null ? null : _under(fill).toARGB32()),
  if (off) 'off': true,
};

/// [c] as dark as a car's white words on it need (4.5 to 1), still the same colour: one they could not be read on the car
/// would not take at all.
Color _under(Color c) {
  while (1.05 / (c.computeLuminance() + 0.05) < 4.5) {
    c = Color.lerp(c, const Color(0xFF000000), 0.05)!;
  }
  return c;
}

/// Words under a row's name, in a colour or the car's own.
typedef Line = (String, Color?);

/// A row or a grid's key: [lines] under its name; [on] a switch.
Says itemOf(String id, String title, {List<Line> lines = const [], Says? icon, bool tap = false, bool more = false, bool? on, bool off = false}) => {
  'id': id,
  'title': title,
  if (lines.isNotEmpty)
    'lines': [
      for (final (t, c) in lines) {'t': t, 'c': ?c?.toARGB32()},
    ],
  'icon': ?icon,
  if (tap) 'tap': true,
  if (more) 'more': true,
  'on': ?on,
  if (off) 'off': true,
};

/// A row of a list that says how something is: the [value] large, what it is under it. Where a list's rows keep their
/// names ([AutoCar.fresh]) its name is [label], and the value stands under it.
Says factOf(AutoDesk d, String id, String label, String value, {String? word, Color? color, String? more, Says? icon}) => d.car!.fresh
    ? itemOf(id, value, lines: [(word ?? label, color), if (more != null) (more, null)], icon: icon)
    : itemOf(id, label, lines: [([value, ?word].join('  ·  '), color), if (more != null) (more, null)], icon: icon);

/// A page on the car's screen beside the map: what stands on it now, and what its keys do.
abstract class AutoPage {
  AutoPage(this.id);
  final String id;
  Says says(AutoDesk d);

  /// What the map is about while the page is on view.
  WdMapAbout about(AutoDesk d) => WdMapAbout.nothing;

  /// On view, and no longer (another page over it, or another app of the car's).
  void seen(AutoDesk d) {}
  void unseen(AutoDesk d) {}

  void tap(AutoDesk d, String of, bool? on) {
    if (mapTap(d, of)) return;
  }

  /// The map's own keys, on every page: held on you (three steps, as the app's), closer, wider, moved about.
  static List<Says> mapKeys(AutoDesk d) {
    final s = d.stands, driving = s.lock && s.drive;
    return [
      keyOf('lock', icon: glyph(driving ? PhF.steeringWheel : (s.lock ? PhF.navigationArrow : Ph.navigationArrow), s.lock ? C.me : C.text)),
      keyOf('in', icon: glyph(Ph.plus, C.text)),
      keyOf('out', icon: glyph(Ph.minus, C.text)),
      keyOf('pan'),
    ];
  }

  static bool mapTap(AutoDesk d, String of) {
    if (!const {'lock', 'in', 'out'}.contains(of)) return false;
    d.key(of);
    return true;
  }
}

/// How long a detection counts as live, and how long a fresh one stands out (as on the app's own car layout).
const liveS = 600.0, freshS = 12.0;

/// How long ago, without a word that changes every second beside the road.
String agoCar(double ts) {
  final s = App.I.m.now - ts;
  if (s < 15) return 'now';
  if (s < 60) return '${s ~/ 15 * 15} s ago';
  if (s < 3600) return '${s ~/ 60} min ago';
  if (s < 86400) return '${s ~/ 3600} h ago';
  return '${s ~/ 86400} d ago';
}

/// A detection's mark, as the app's lists have it.
Says detMark(Det d, {bool fresh = false}) {
  final drone = isDrone(d), kind = drone ? null : detKind(d), c = fresh ? C.hot : typeColor(d);
  if (drone) return art(droneArt, c);
  if (kind?.kind == DetKind.person) return art(senseArt, c);
  return glyph(kind != null ? kindIcon(kind) : domIcon(d.dom), c);
}

/// What is under a detection's name: how strong, how long ago; a fresh one in the colour it stands out in.
Line detLine(Det d, {bool fresh = false}) => ([if (d.rssi != null && !isSensed(d.type)) '${d.rssi} dBm', agoCar(d.ts)].join('  ·  '), fresh ? C.hot : null);

/// The page at the bottom: the live detections beside the map, newest first, and the drive's keys over it.
class DrivePage extends AutoPage {
  DrivePage() : super('drive');

  /// The most rows: nobody reads on beyond these at the wheel.
  static const _most = 8;

  @override
  Says says(AutoDesk d) {
    final m = d.m, live = allDetections(m, since: m.now - liveS), w = Wardrive.I, s = w.current;
    final n = math.min(live.length, math.min(d.car!.fresh ? _most : _places.length, d.car!.list));
    final linked = isLive(m);
    Says row(int i) {
      final x = live[i], fresh = m.now - x.ts < freshS;
      final name = CarDet.title(x), line = detLine(x, fresh: fresh);
      return d.car!.fresh
          ? itemOf('det:${x.mac}', name, lines: [line], icon: detMark(x, fresh: fresh), tap: true)
          // (a car that counts each new name as a step: the names under the places' own)
          : itemOf('det:${x.mac}', _places[i], lines: [(name, null), line], icon: detMark(x, fresh: fresh), tap: true);
    }

    return {
      'kind': 'list',
      'title': 'DETECTIONS',
      'items': [
        for (var i = 0; i < n; i++) row(i),
        if (!d.car!.fresh)
          for (var i = n; i < _places.length; i++) itemOf('none:$i', _places[i], lines: const [('-', null)]),
      ],
      'empty': linked ? 'Nothing caught in the last 10 minutes' : 'No Recon: switch it on near the phone',
      'strip': [
        if (s == null)
          keyOf('start', title: 'START', icon: glyph(PhF.record, C.text), main: true, fill: C.red, off: !w.read)
        else ...[
          keyOf('stop', title: 'STOP', icon: glyph(PhF.stop, C.text), main: true, fill: C.red, off: s.remote),
          keyOf('pause', icon: glyph(w.paused ? PhF.play : PhF.pause, w.paused ? C.green : C.amber), off: s.remote),
        ],
        keyOf('layers', icon: glyph(Ph.stack, C.text)),
        keyOf('menu', icon: glyph(Ph.squaresFour, C.text)),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  static const _places = ['NEWEST', '2', '3', '4', '5', '6'];

  @override
  void tap(AutoDesk d, String of, bool? on) {
    switch (of) {
      case 'start':
        d.drive.start();
      case 'stop':
        d.drive.stop();
        if (d.drive.said != null) d.toast(d.drive.last == null ? 'Nothing heard' : 'Wardrive saved');
      case 'pause':
        d.drive.pause();
      case 'layers':
        d.open(LayersPage());
      case 'menu':
        d.open(MenuPage());
      case _ when of.startsWith('det:'):
        d.touched('det', of.substring(4));
      case _:
        super.tap(d, of, on);
    }
  }
}

/// One of the menu's keys: its name, its mark, how it stands ([state]) and what it opens.
class _Way {
  const _Way(this.id, this.name, this.icon, this.state, this.open);
  final String id, name;
  final Says icon;
  final Line state;
  final AutoPage Function() open;
}

/// Every other page of the app's a driver may have: a key each. More than the car shows at a time: the rest behind MORE.
class MenuPage extends AutoPage {
  MenuPage({this.rest = false}) : super(rest ? more : 'menu');
  final bool rest;

  /// The second half.
  static const more = 'menu2';

  List<_Way> _ways(AutoDesk d) {
    final m = d.m, s = App.I.s;
    final hunt = HuntPage.at, drones = m.liveDrones;
    final f = NetFinder.I, nets = f.on ? NetFinder.tally(f.networks()).$2 : 0;
    final on = m.nodes.values.where((n) => n.online).length;
    final live = isLive(m), drives = Wardrive.I.past.length, sensors = sensorsNow(m).length;
    return [
      _Way('hunt', 'HUNT', art(huntArt, hunt.running ? C.green : C.accent), hunt.running ? ('ON', C.green) : ('OFF', null), () => hunt.running ? HuntPage() : PickPage()),
      _Way('drones', 'DRONES', art(droneArt, C.hot), drones > 0 ? ('$drones LIVE', C.hot) : ('NONE NOW', null), DronesPage.new),
      _Way('nets', 'FREEDRIVER', art(artFor('freedriver')!, f.on ? C.lime : C.accent), f.on ? (nets > 0 ? '$nets WITH INTERNET' : 'CHECKING', C.lime) : ('OFF', null), NetsPage.new),
      _Way(
        'alerts',
        'ALERTS',
        glyph(m.muteAll ? Ph.bellSlash : Ph.bell, m.muteAll ? C.amber : C.accent),
        m.muteAll ? ('SILENCED', C.amber) : (m.alertsUnacked > 0 ? ('${m.alertsUnacked} NEW', C.hot) : ('NONE NEW', null)),
        AlertsPage.new,
      ),
      _Way('recon', 'RECON', glyph(Ph.deviceMobile, live ? C.green : C.red), live ? ('LINKED', C.green) : ('NOT THERE', C.red), ReconCarPage.new),
      _Way('fleet', 'FLEET', glyph(Ph.graph, C.accent), ('$on ON', on > 0 ? C.green : null), FleetPage.new),
      _Way('sensors', 'SENSORS', art(artFor('sensors')!, C.accent), sensors > 0 ? ('$sensors READING${sensors == 1 ? '' : 'S'}', null) : ('NONE', null), SensorsPage.new),
      _Way('drives', 'WARDRIVES', art(artFor('wardrive')!, C.accent), ('${carCount(drives)} KEPT', null), RecordsPage.new),
      _Way('style', 'MAP STYLE', glyph(Ph.mapTrifold, C.accent), (layerById(s.tileLayer).name, null), StylePage.new),
    ];
  }

  @override
  Says says(AutoDesk d) {
    final all = _ways(d), n = d.car!.grid, fits = all.length <= n;
    final shown = rest ? all.skip(n - 1).take(n) : all.take(fits ? n : n - 1);
    return {
      'kind': 'grid',
      'title': rest ? 'MORE' : 'MENU',
      'items': [
        for (final w in shown) itemOf(w.id, w.name, lines: [w.state], icon: w.icon, tap: true),
        if (!rest && !fits) itemOf('more', 'MORE', lines: [(all.skip(n - 1).map((w) => w.name).take(2).join(', '), null)], icon: glyph(Ph.dotsThree, C.accent), tap: true),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    if (of == 'more') return d.open(MenuPage(rest: true));
    final w = _ways(d).where((w) => w.id == of).firstOrNull;
    w == null ? super.tap(d, of, on) : d.open(w.open());
  }
}

/// What the map shows: its switches.
class LayersPage extends AutoPage {
  LayersPage() : super('layers');

  @override
  Says says(AutoDesk d) {
    final p = WdMapPrefs.I;
    Says sw(String id, String word, IconData i, bool on, Color c) =>
        itemOf(id, word, lines: [(on ? 'ON' : 'OFF', on ? c : null)], icon: glyph(i, on ? c : C.silk), tap: true);
    final tracks = switch (p.track) {
      WdMapPrefs.trackAll => ('ALL', C.accent),
      WdMapPrefs.trackSession => ('THIS DRIVE', C.red),
      _ => ('OFF', null),
    };
    return {
      'kind': 'grid',
      'title': 'MAP LAYERS',
      'items': [
        itemOf('runs', 'DRIVES', lines: [(p.allWd ? 'ALL' : 'THIS ONE', p.allWd ? C.accent : C.red)], icon: glyph(p.allWd ? Ph.stack : Ph.record, p.allWd ? C.accent : C.red), tap: true),
        sw('wifi', 'WI-FI', Ph.wifiHigh, p.wifi, C.sky),
        sw('ble', 'BLE', Ph.bluetooth, p.ble, C.hot),
        sw('open', 'OPEN WI-FI', Ph.lockOpen, p.open, C.green),
        sw('labels', 'NAMES', Ph.tag, p.labels, C.accent),
        sw('dets', 'DETECTIONS', Ph.crosshair, p.dets, C.red),
        itemOf('tracks', 'TRACKS', lines: [tracks], icon: glyph(Ph.path, tracks.$2 ?? C.silk), tap: true),
        sw('other', 'OTHER', Ph.hexagon, p.other, C.lime),
      ].take(d.car!.grid).toList(),
      'strip': [keyOf('style', title: 'STYLE', icon: glyph(Ph.mapTrifold, C.text))],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    final p = WdMapPrefs.I;
    switch (of) {
      case 'runs':
        d.key('runs');
      case 'wifi':
        p.set((p) => p.wifi = !p.wifi);
      case 'ble':
        p.set((p) => p.ble = !p.ble);
      case 'open':
        p.set((p) => p.open = !p.open);
      case 'other':
        p.set((p) => p.other = !p.other);
      case 'labels':
        p.set((p) => p.labels = !p.labels);
      case 'dets':
        p.set((p) => p.dets = !p.dets);
      case 'tracks':
        p.set(
          (p) => p.track = switch (p.track) {
            WdMapPrefs.trackSession => WdMapPrefs.trackAll,
            WdMapPrefs.trackAll => WdMapPrefs.trackOff,
            _ => WdMapPrefs.trackSession,
          },
        );
      case 'style':
        d.open(StylePage());
      case _:
        super.tap(d, of, on);
    }
  }
}

/// The map's pictures: one of the app's kinds of them, and whether new ones are fetched.
class StylePage extends AutoPage {
  StylePage({this.from = 0}) : super('style$from');
  final int from;

  @override
  Says says(AutoDesk d) {
    final s = App.I.s, now = currentLayerId(s.tileLayer), n = d.car!.list, left = mapLayers.length + 1 - from;
    final more = left > n;
    return {
      'kind': 'list',
      'title': 'MAP STYLE',
      'items': [
        if (from == 0)
          itemOf('online', 'New map pictures', lines: const [('from the internet, as you go', null)], icon: glyph(Ph.globe, s.tilesOnline ? C.green : C.silk), on: s.tilesOnline),
        for (final l in mapLayers.skip(math.max(0, from - 1)).take((more ? n - 1 : n) - (from == 0 ? 1 : 0)))
          itemOf('to:${l.id}', l.name, lines: [l.id == now ? ('ON', C.green) : (' ', null)], icon: glyph(l.id == now ? PhF.checkCircle : Ph.mapTrifold, l.id == now ? C.green : C.silk), tap: true),
        if (more) itemOf('more', 'More', lines: const [(' ', null)], icon: glyph(Ph.dotsThree, C.accent), tap: true, more: true),
      ],
      'map': AutoPage.mapKeys(d),
    };
  }

  @override
  void tap(AutoDesk d, String of, bool? on) {
    final s = App.I.s;
    switch (of) {
      case 'online':
        s.tilesOnline = on ?? !s.tilesOnline;
        unawaited(s.save());
      case 'more':
        d.swap(StylePage(from: from + d.car!.list - 1)); // (in its place: no step further)
      case _ when of.startsWith('to:'):
        s.tileLayer = of.substring(3);
        unawaited(s.save());
      case _:
        super.tap(d, of, on);
    }
  }
}

/// Something the phone has to allow first: said on the car's screen, asked on the phone's.
class AllowPage extends AutoPage {
  AllowPage(this.lack) : super('allow');

  /// What is missing, in words.
  final String lack;

  @override
  Says says(AutoDesk d) => {
    'kind': 'message',
    'title': 'OUI SPY',
    'body': 'Not allowed yet: $lack. Say yes on the phone while you stand.',
    'icon': glyph(Ph.deviceMobile, C.amber),
    'keys': [
      keyOf('ask', title: 'ASK', main: true, fill: C.green),
      keyOf('later', title: 'LATER'),
    ],
    'map': AutoPage.mapKeys(d),
  };

  @override
  void tap(AutoDesk d, String of, bool? on) {
    switch (of) {
      case 'ask':
        d.ask();
      case 'later':
        d.back();
      case _:
        super.tap(d, of, on);
    }
  }
}

/// The page about something on the map or in a list: 'wd' a device by its key, 'det' a detection, 'drone', 'net'.
AutoPage? pageOf(String what, String id) => switch (what) {
  'wd' => DevicePage(id.substring(id.indexOf('|') + 1), key: id),
  'det' => knownDrone(id) ? DronePage(id) : DevicePage(id),
  'drone' => DronePage(id),
  'net' => NetPage(id),
  'alerts' => AlertsPage(),
  'hunt' => HuntPage(),
  _ => null,
};
