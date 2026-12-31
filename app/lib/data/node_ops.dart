// The node page's records beyond the node itself (app.js node drawer): lost / found, forget,
// and carrying a node with this phone. Each goes to whichever backend the app is on: the
// dashboard's REST (/api/nodes/<id>/lost, DELETE /api/nodes/<id>, /api/nodes/<id>/gps) or,
// on a node's USB, the phone's own store plus the console (`rdeny all <ids>`).
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:geolocator/geolocator.dart';

import 'gps_keep.dart';
import '../main.dart';
import 'dashboard.dart';
import 'firmware.dart';
import 'local_mesh.dart';
import 'desk.dart' show deskBuild, thisMachine;
import 'linux_location.dart' show LinuxLocation;
import 'steady.dart';

/// Report [id] lost (every node drops it and reports it if it shows up again) or found.
Future<String?> reportLost(String id, bool lost, {String note = ''}) async {
  final l = App.I.link;
  if (l is LocalMesh) {
    final r = await l.setLost(id, lost, note: note);
    return r == null ? 'the lost list is kept, but the fleet did not take it yet' : null;
  }
  if (l is Dashboard) {
    final r = await dashReq(l, 'POST', '/api/nodes/$id/lost', json: {'lost': lost, 'note': note});
    if (r.$1 != 200) return dashError(r, 'lost');
    App.I.m.toast(lost ? 'reported lost' : 'cleared');
    l.fetchState();
    return null;
  }
  return 'no backend';
}

/// Forget an offline node: off the fleet list and the map.
Future<String?> forgetNode(String id) async {
  final l = App.I.link;
  if (l is LocalMesh) return l.forget(id) ? null : 'it is online: only an offline node can be forgotten';
  if (l is Dashboard) {
    final r = await dashReq(l, 'DELETE', '/api/nodes/$id');
    if (r.$1 != 200) return dashError(r, 'forget');
    App.I.m.toast('forgotten');
    return null;
  }
  return 'no backend';
}

/// This phone's GPS as the position of the nodes carried with it: each gets a fix every 2 s, or
/// sooner once the phone moved 3 m. Any number at once, each taken and let go on its own (the
/// user: "in fleet list we can take multiples somehow"); one GPS stream serves them all. The
/// board on this phone's link is not one of them: a Recon there has the phone's GPS already
/// ([ReconGps], a stream of its own), and carrying other nodes leaves that as it is.
class Carry extends ChangeNotifier {
  Carry._();
  static final I = Carry._();

  /// The nodes carried now, in the order they were taken.
  final nodes = <String>[];
  String info = '';
  double? acc;
  GpsKeep? _sub;
  Future<bool>? _opening;
  Position? _now; // the latest fix: a node taken while others are carried is placed by it at once
  final _sent = <String, DateTime>{};
  final _last = <String, Position>{};

  /// A test's stand-in for the backend: each fix a node gets comes here, no GPS is opened and
  /// nothing is said. Fixes go in through [fixForTest].
  @visibleForTesting
  Future<void> Function(String id, Position p)? testPlace;

  @visibleForTesting
  Future<void> fixForTest(Position p) => _fix(p);

  bool carrying(String id) => nodes.contains(id);

  /// What it waits for: a phone's GPS fix, a computer's location (GeoClue's, or the Mac's).
  static String get _waiting => deskBuild ? "waiting for $thisMachine's location" : 'waiting for a GPS fix';

  Future<void> start(String id) async {
    if (nodes.contains(id)) return;
    if (testPlace == null && _sub == null && !await (_opening ??= _open().whenComplete(() => _opening = null))) {
      // location off, not allowed, or none on this computer: said, as the map says it (the node's
      // page shows [info] only while a node is carried)
      App.I.m.toast("can't carry ${App.I.m.nodeName(id)}: $info");
      return;
    }
    if (nodes.contains(id)) return; // taken twice while the GPS was opening
    nodes.add(id);
    final p = _now;
    if (p != null && timeNow().difference(p.timestamp).inSeconds < 30) await _place(id, p);
    if (testPlace == null) {
      App.I.m.toast("carrying ${App.I.m.nodeName(id)}: ${deskBuild ? "$thisMachine's location" : "$thisMachine's GPS"} positions it");
    }
    notifyListeners();
  }

  /// Location on and allowed, then the one stream every carried node's fixes come from.
  Future<bool> _open() async {
    try {
      if (!await Geolocator.isLocationServiceEnabled()) {
        info = 'location is off on $thisMachine';
        notifyListeners();
        return false;
      }
      // Linux: no GeoClue, nothing to give a location (said before anything is asked)
      if (await LinuxLocation.whyNone() case final why?) {
        info = why;
        notifyListeners();
        return false;
      }
      var p = await Geolocator.checkPermission();
      if (p == LocationPermission.denied) p = await Geolocator.requestPermission();
      if (p == LocationPermission.denied || p == LocationPermission.deniedForever) {
        info = 'location permission denied';
        notifyListeners();
        return false;
      }
      await LinuxLocation.asked(p); // Linux: carrying asked for this computer's location
    } catch (e) {
      info = deskBuild ? 'no location ($e)' : 'no GPS ($e)';
      notifyListeners();
      return false;
    }
    if (_sub != null) return true;
    info = _waiting;
    _sub = GpsKeep(
      () => const LocationSettings(accuracy: LocationAccuracy.best, distanceFilter: 0),
      name: 'carrying',
      _fix,
      onError: (_) {
        if (_sub?.off == true) return; // location is off: said by onOff
        info = deskBuild ? 'no location yet' : 'no GPS fix yet';
        notifyListeners();
      },
      // the phone's location switched off: nothing asked for until it is on again
      onOff: (off) {
        info = off ? 'location is off on $thisMachine' : _waiting;
        notifyListeners();
      },
    );
    return true;
  }

  Future<void> _fix(Position p) async {
    if (nodes.isEmpty) return;
    _now = p;
    acc = p.accuracy;
    for (final id in List.of(nodes)) {
      final last = _last[id];
      final moved = last == null ? 1e9 : Geolocator.distanceBetween(last.latitude, last.longitude, p.latitude, p.longitude);
      if (timeNow().difference(_sent[id] ?? DateTime(0)).inMilliseconds >= 2000 || moved >= 3) await _place(id, p);
    }
    info = '${deskBuild ? 'location' : 'GPS'} live, accuracy ${p.accuracy.round()} m';
    notifyListeners();
  }

  Future<void> _place(String id, Position p) async {
    _sent[id] = timeNow();
    _last[id] = p;
    final t = testPlace;
    if (t != null) return t(id, p);
    final l = App.I.link;
    if (l is LocalMesh) {
      l.place(id, p.latitude, p.longitude);
    } else if (l is Dashboard) {
      await dashReq(l, 'POST', '/api/nodes/$id/gps', json: {'lat': p.latitude, 'lon': p.longitude, 'acc': p.accuracy}, timeout: const Duration(seconds: 6));
    }
  }

  /// Lets [id] go, or every node carried when it is null; the GPS stops with the last one.
  Future<void> stop([String? id]) async {
    final gone = [
      for (final n in nodes)
        if (id == null || n == id) n,
    ];
    nodes.removeWhere(gone.contains);
    for (final g in gone) {
      _sent.remove(g);
      _last.remove(g);
    }
    if (nodes.isEmpty) {
      await _sub?.cancel();
      _sub = null;
      _now = null;
      info = '';
      acc = null;
    }
    notifyListeners();
    if (testPlace != null) return;
    final l = App.I.link;
    if (l is Dashboard) {
      for (final g in gone) {
        await dashReq(l, 'DELETE', '/api/nodes/$g/gps');
      }
    }
  }
}

/// How a node's page keeps that node with you (the Fleet's node page), first that fits:
/// - [KeepWay.carry] while this phone carries it ([Carry]): its Stop stays in reach
/// - [KeepWay.gps] / [KeepWay.ownGps]: it is the board on this phone's link, taking the phone's
///   GPS already, or set to its own
/// - [KeepWay.riding] / [KeepWay.ride] / [KeepWay.rideFull]: that board carries riders (its
///   firmware has `ride`, RIDE said so): this node rides with it, can, or cannot (the list is full).
///   Riding needs no phone: the board places it by its own position, on its map and the mesh.
/// - [KeepWay.carry] otherwise: the phone's GPS carries it, as before boards had riders
enum KeepWay { gps, ownGps, riding, ride, rideFull, carry }

/// [board] is the node id of the board on the link with the Recon's verbs ('' with none), [phoneGps]
/// whether this phone sends it its GPS ([ReconGps.wants]), the rest what its RIDE line said.
KeepWay keepWay(
  String id, {
  required String board,
  required bool phoneGps,
  required bool carried,
  required bool rideKnown,
  required List<String> riders,
  required int rideMax,
}) {
  final me = id.toUpperCase();
  if (carried) return KeepWay.carry;
  if (board.isNotEmpty && me == board.toUpperCase()) return phoneGps ? KeepWay.gps : KeepWay.ownGps;
  if (board.isEmpty || !rideKnown) return KeepWay.carry;
  if (riders.contains(me)) return KeepWay.riding;
  return riders.length >= rideMax ? KeepWay.rideFull : KeepWay.ride;
}
