// One drone heard on several radios: its Bluetooth Remote ID, its Wi-Fi beacon or NAN Remote ID,
// a Wi-Fi network named RID-<serial> (the Recon's C5). Each comes on an address of its own, and
// the boards report each as a drone of its own; the app keeps them as one drone, under the
// address heard first, matched by the ID they all send (the Recon's DASH does the same,
// firmware lib/oui_mesh/src/dash_link.h). Its other addresses are its links: a report from one
// lands on the drone, and its page lists them ("Also as").
//
// Matched only by an ID that names one aircraft:
//  - a serial number (ID type 1), and only a well-formed CTA-2063-A one: a module that sends the
//    same made-up number on every unit would make two drones one;
//  - a UTM-assigned UUID (3) or a specific session ID (4), unique on purpose;
//  - an ID with no type (0, or none said) only when it reads as a CTA-2063-A serial.
// Never a CAA registration ID (2): on many registries it is the operator's (the FAA's number for
// a recreational flyer covers every one of their drones), so two drones flown by one person can
// send the same one.
import 'dart:math' as math;
import 'dart:typed_data';

import 'desk.dart' show thisMachine;
import 'rid_lookup.dart';

/// [id] (with its ID type [idt], null when not said) names one aircraft.
bool idNamesOne(String id, Object? idt) {
  final v = id.trimRight();
  if (v.isEmpty) return false;
  final t = idt is num ? idt.toInt() : int.tryParse('${idt ?? ''}') ?? 0;
  switch (t) {
    case 0:
    case 1:
      return isCtaSerial(v);
    case 3:
    case 4:
      return true;
    default:
      return false; // a CAA registration (2), or a type Remote ID does not define
  }
}

/// [s] is a CTA-2063-A serial as sent: a 4-character maker code, a length character and exactly
/// that many characters, digits and capitals only.
bool isCtaSerial(String s) {
  if (s.length < 6 || s.length > 20 || !RegExp(r'^[0-9A-Z]+$').hasMatch(s)) return false;
  return RidSerial.lengthOf(s[4]) == s.length - 5;
}

/// Two drones sending these IDs are one drone.
bool sameAircraft(String a, Object? ta, String b, Object? tb) =>
    idNamesOne(a, ta) && idNamesOne(b, tb) && a.trimRight().toUpperCase() == b.trimRight().toUpperCase();

/// The radio a report came on, as the drone's page names it: [src] as the boards say it.
String radioName(String src) => switch (src.toLowerCase()) {
  'ble' => 'Bluetooth',
  'ble5' => 'Bluetooth 5 long range',
  // a drone the phone or computer heard itself (a DroneScout bridge's relay: dronescout.dart)
  'phone' => 'Bluetooth, on $thisMachine',
  'wifi' || 'beacon' => 'Wi-Fi beacon',
  'nan' => 'Wi-Fi NAN',
  'ssid' => 'Wi-Fi network name',
  'skyspy' => 'Wi-Fi (Sky Spy)',
  '' => '',
  _ => src,
};

/// Two positions this close (m) are one place: the same fix as two sources print it (the Recon's
/// C5 gives six decimals, a board's own radio and the phone seven: up to 0.06 m apart), or a drone
/// holding still.
const samePlaceM = 0.5;

/// ([lat], [lon]) and ([lat2], [lon2]) are one place ([samePlaceM]).
bool samePlace(double lat, double lon, double lat2, double lon2) {
  final dy = (lat - lat2) * 111320.0, dx = (lon - lon2) * 111320.0 * math.cos(lat * math.pi / 180);
  return dx * dx + dy * dy <= samePlaceM * samePlaceM;
}

/// Until when a drone (or its pilot) was seen still at a point of its track, kept beside the
/// point when later than the point's own time (when it got there): a drone holding still adds no
/// points, and the next one it reaches was not reached unseen (local_mesh.dart).
final heldTo = Expando<double>('held to');

/// Until when the drone was seen at track point [p].
double seenTo(List<double> p) => heldTo[p] ?? p[0];

/// Two tracks of one drone heard on two radios, as one: every point in time order ([ts, lat,
/// lon, ...]), a point at the same place as the one before it left out (the same fix from both
/// radios), the drone seen there until the later of the two.
List<List<double>> mergeTracks(List<List<double>> a, List<List<double>> b) {
  final all = [...a, ...b]..sort((x, y) => x[0].compareTo(y[0]));
  final out = <List<double>>[];
  for (final p in all) {
    if (p.length < 3) continue;
    if (out.isNotEmpty && samePlace(out.last[1], out.last[2], p[1], p[2])) {
      if (seenTo(p) > seenTo(out.last)) heldTo[out.last] = seenTo(p);
      continue;
    }
    out.add(p);
  }
  return out;
}

/// One line of a drone's path for [thinPath]: its items in their order, and when the drone was
/// seen at each, from [from] (when it got there) until [to].
typedef PathLine = ({List<int> items, double Function(int i) from, double Function(int i) to});

/// The items of a drone's path that stay when it is thinned to [target] (its track and its
/// pilot's, local_mesh.dart; its log, store.dart): of [n] items, oldest first, the ones [stay]
/// says always stay; of the rest every other one goes, oldest first, then every other one of
/// what is left, and so on, until [target] are left or no more may go: the whole flight stays,
/// finer the newer. An item goes only while, on each line it is on ([lines]), the two either
/// side of it were seen less than [gapS] apart: a stretch flown seen never comes to look flown
/// unseen (the maps dot one), one flown unseen keeps both its ends, and each line its first and
/// last. The indices that stay, in order.
List<int> thinPath(int n, int target, bool Function(int i) stay, List<PathLine> lines, double gapS) {
  final gone = List<bool>.filled(n, false);
  // on each line, the items either side of each that stay (-1: none, -2: not on that line)
  final before = [for (final _ in lines) Int32List(n)..fillRange(0, n, -2)];
  final after = [for (final _ in lines) Int32List(n)..fillRange(0, n, -2)];
  for (var k = 0; k < lines.length; k++) {
    final it = lines[k].items;
    for (var j = 0; j < it.length; j++) {
      before[k][it[j]] = j > 0 ? it[j - 1] : -1;
      after[k][it[j]] = j + 1 < it.length ? it[j + 1] : -1;
    }
  }
  bool may(int i) {
    for (var k = 0; k < lines.length; k++) {
      final a = before[k][i], b = after[k][i];
      if (a == -2) continue;
      if (a < 0 || b < 0 || lines[k].from(b) - lines[k].to(a) >= gapS) return false;
    }
    return true;
  }

  var left = n;
  for (var went = true; went && left > target;) {
    went = false;
    var skip = true; // every other one: the first that may go stays
    for (var i = 0; i < n && left > target; i++) {
      if (gone[i] || stay(i)) continue;
      if (skip) {
        skip = false;
        continue;
      }
      if (!may(i)) continue;
      gone[i] = true;
      left--;
      went = skip = true;
      for (var k = 0; k < lines.length; k++) {
        final a = before[k][i], b = after[k][i];
        if (a == -2) continue;
        if (a >= 0) after[k][a] = b;
        if (b >= 0) before[k][b] = a;
      }
    }
  }
  return [
    for (var i = 0; i < n; i++)
      if (!gone[i]) i,
  ];
}
