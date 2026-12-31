// What goes between the app and its map on a car's own screen (Android Auto). A second engine draws that map
// (AutoMap.kt): Android's has one picture to draw, and the phone's screen has it. Its Dart stands beside the app's
// and knows nothing of it: what the map shows is sent over (auto_feed.dart), what is done on it comes back. Both are of one
// isolate group: any object goes as it is, a copy of it.
import 'dart:isolate';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show IconData;

import '../data/net_finder.dart' show OpenNet;
import '../data/wardrive.dart';
import '../data/watch.dart' show Rule;

/// The name the app's end is found by (IsolateNameServer).
const autoPort = 'ouispy.auto';

// ---------------------------------------------------------------- to the app

/// The map is up: its news goes to [to], all of it from the beginning.
class AutoUp {
  const AutoUp(this.to);
  final SendPort to;
}

/// The map shows the devices of a wardrive, or its [tracks]: [run]'s or, null, every one's; [id] its number there.
class AutoWants {
  const AutoWants(this.id, this.run, {this.tracks = false});
  final int id;
  final String? run;
  final bool tracks;
}

/// It shows them no more.
class AutoDone {
  const AutoDone(this.id);
  final int id;
}

/// How the map stands: locked on you, turned your way, SESSION or ALL, how close in.
class AutoStands {
  const AutoStands({required this.lock, required this.drive, required this.all, required this.zoom});
  final bool lock, drive, all;
  final double zoom;
}

/// A finger on a device ('wd': its key), a drone ('drone') or one of FREEDRIVER's networks ('net': their address).
class AutoTouched {
  const AutoTouched(this.what, this.id);
  final String what, id;
}

// ---------------------------------------------------------------- to the map: a list of these at a time, taken in as one

/// What the app is set to, as its maps go by it.
class AutoSet {
  const AutoSet({
    required this.layer,
    required this.online,
    required this.dash,
    required this.dashHeaders,
    required this.dashLayers,
    required this.tiles,
    required this.maps,
    required this.meIcon,
    required this.meColor,
    required this.droneHues,
    required this.droneStaleS,
    required this.theme,
    required this.clock,
    required this.server,
    required this.names,
  });
  final String layer, dash, tiles, maps, meIcon;
  final bool online;
  final Map<String, String> dashHeaders, names; // (names: the user's own, by address)
  final Set<String> dashLayers;
  final int meColor, droneStaleS, theme;
  final Map<String, int> droneHues;
  final double clock, server; // the app's clock ahead of the time since the phone was switched on; the dashboard's ahead of that

  bool same(AutoSet o) =>
      layer == o.layer &&
      online == o.online &&
      dash == o.dash &&
      tiles == o.tiles &&
      maps == o.maps &&
      meIcon == o.meIcon &&
      meColor == o.meColor &&
      droneStaleS == o.droneStaleS &&
      theme == o.theme &&
      (clock - o.clock).abs() < 0.2 &&
      (server - o.server).abs() < 0.5 &&
      mapEquals(dashHeaders, o.dashHeaders) &&
      setEquals(dashLayers, o.dashLayers) &&
      mapEquals(droneHues, o.droneHues) &&
      mapEquals(names, o.names);
}

/// The maps saved on the phone changed.
class AutoMaps {
  const AutoMaps();
}

/// The wardrive map's switches.
class AutoPrefs {
  const AutoPrefs({required this.all, required this.track, required this.wifi, required this.ble, required this.other, required this.open, required this.labels, required this.dets});
  final bool all, wifi, ble, other, open, labels, dets;
  final int track;

  bool same(AutoPrefs o) =>
      all == o.all && wifi == o.wifi && ble == o.ble && other == o.other && open == o.open && labels == o.labels && dets == o.dets && track == o.track;
}

/// What makes a device a detection: the watch rules, those deleted from a long press, what the nodes caught.
class AutoFlags {
  const AutoFlags({required this.rules, required this.ver, required this.gone, required this.caught});
  final List<Rule> rules;
  final int ver;
  final Map<String, double> gone;
  final List<(String mac, String name, String descr, String type)> caught;

  bool same(AutoFlags o) => ver == o.ver && mapEquals(gone, o.gone) && listEquals(caught, o.caught);
}

/// Drones, as the app has them now: [raw] of those that changed, [gone] no longer there; [links] each one's other addresses.
class AutoDrones {
  const AutoDrones({required this.raw, required this.gone, required this.links});
  final List<Map<String, dynamic>> raw;
  final List<String> gone;
  final Map<String, String> links;
}

/// FREEDRIVER's networks: those that changed, and whether its check is on.
class AutoNets {
  const AutoNets({required this.on, required this.nets, required this.gone});
  final bool on;
  final List<OpenNet> nets;
  final List<String> gone;
}

/// Devices the map asked for ([AutoWants]): new ones and those heard again. [gen]: another number is all of it read
/// again, taken in place of the last once it is [whole].
class AutoDevices {
  const AutoDevices(this.id, this.gen, this.devices, {required this.whole});
  final int id, gen;
  final List<WdDevice> devices;
  final bool whole;
}

/// Tracks it asked for (null: the same still), and whether the live trail goes on from them.
class AutoTracks {
  const AutoTracks(this.id, this.tracks, {required this.live, required this.whole});
  final int id;
  final List<WdTrack>? tracks;
  final bool live, whole;
}

/// The way the Recon points.
class AutoHeading {
  const AutoHeading(this.deg);
  final double? deg;
}

/// What stands on the map besides: figures ([AutoFigure]) and lamps ([AutoLamp]).
class AutoSays {
  const AutoSays(this.figures, this.lamps);
  final List<AutoFigure> figures;
  final List<AutoLamp> lamps;

  bool same(AutoSays o) => listEquals(figures, o.figures) && listEquals(lamps, o.lamps);
}

typedef AutoFigure = ({String value, String word, int? color});
typedef AutoLamp = ({IconData icon, String word, int color});

/// A key of the car's for the map: 'lock', 'in', 'out', 'runs'.
class AutoKey {
  const AutoKey(this.what);
  final String what;
}
