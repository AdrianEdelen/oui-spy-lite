// The Seeed MR60BHA2 radar kit (a XIAO ESP32-C6, the 60 GHz radar and a BH1750 light sensor) on
// the Recon's Grove port. The Recon's C5 finds it as an I2C unit at 0x6E and reads it up to 5 times
// a second; each reading comes as a SENSOR line (recon_ctl.dart SensorPort):
//   {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,
//    "tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}
// (keys only when known; "id" and "pres" always). It is the kit the mesh radars are
// (mesh_sensors.dart), so it is kept as one of them: the same readings, people and last minutes of
// each, shown by the same widgets. Only its freshness is its own: it reads 5 times a second, so a
// reading 3 s old is stale, and with none for [senseFreshS] (6 s) nobody counts as there.
//
// It makes no detection, alert or notification: what it reads stays on the GROVE tab.
import 'mesh_sensors.dart';

/// The unit and the chip the C5 names the kit by.
const groveRadarUnit = 'MR60BHA2', groveRadarChip = 'mr60';

/// A reading this old (s) is stale: the view says so.
const groveStaleS = 3.0;

/// Its people hold this long after a reading at most (s): it reads 5 a second, so seven missed; past it
/// the tracker says the radar is silent ([MeshSensor.peopleAt]).
const grovePeopleS = 1.5;

/// Whether the C5's port line ([unit], its chip [list] "mr60@6E") names the kit.
bool isGroveRadar(String unit, String list) =>
    unit.toUpperCase() == groveRadarUnit || list.split(',').any((e) => e.split('@').first.trim() == groveRadarChip);

/// The radar kit on the Grove port: a mesh radar fed by the port's readings. Its node is the kit's
/// own mesh id ("id"), '' until its first reading says it.
class GroveRadar extends MeshSensor {
  GroveRadar(super.node) {
    kind = 'radar';
  }

  static const _cone = {'fov', 'rng', 'vr'};

  /// A reading [j] (as the C5 sends it) at [now] (s).
  void take(Map<String, dynamic> j, double now) {
    final was = present;
    if (first == 0) first = now;
    frames++;
    last = readAt = saidAt = now;
    v = {
      for (final e in j.entries)
        if (e.key != 's' && e.key != 'a' && e.key != 'id') e.key: e.value,
    };
    final nums = <String, num>{
      for (final e in v.entries)
        if (e.value is num && (e.value as num).isFinite && !_cone.contains(e.key)) e.key: e.value as num,
    };
    // the graphs keep a point a second: it reads 5
    if (hist.isNotEmpty && hist.last.$1.floor() == now.floor()) hist.removeLast();
    hist.add((now, nums));
    while (hist.isNotEmpty && now - hist.first.$1 > senseHistS) {
      hist.removeAt(0);
    }
    if (present && !was) presentSince = now;
    if (!present && was) goneSince = now;
  }

  /// A reading came within [groveStaleS] of [now]: it reads 5 a second, so sooner stale than a mesh
  /// radar's report. Its people for the tracker are a mesh radar's ([contacts]).
  @override
  bool freshAt(double now) => last > 0 && now - last <= groveStaleS;

  /// Readings came, but none for [groveStaleS]: what it shows is no longer now.
  bool readingStale(double now) => last > 0 && now - last > groveStaleS;

  /// Its people hold [grovePeopleS]: it reads far oftener than a mesh radar reports.
  @override
  double get peopleS => grovePeopleS;

  /// Silent: no reading for [grovePeopleS], whatever the last one said (the port gone quiet), or as a
  /// mesh radar is.
  @override
  bool silentAt(double now) => (last > 0 && now - last > grovePeopleS) || super.silentAt(now);
}
