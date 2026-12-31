// Our own DroneScout bridges: one the user calls ours from its page (a bridge heard by a board of
// the mesh, or by this phone listening for it), kept by its address in the settings. The Drones
// tab's top line says whether each is on: heard in the last minute, by which node or this phone.
// A bridge not ours stays a plain detection.
import '../main.dart';
import 'dronescout.dart';
import 'model.dart';

/// Ours is on while it was heard within this many seconds (its ping comes every 5 to 10 s, and a
/// board reports it every 2 s while it hears it).
const dsOnS = 60.0;

/// Whether the bridge at [mac] is ours.
bool dsIsOurs(String mac) => App.I.s.dsOurs.contains(mac.toUpperCase());

/// Call the bridge at [mac] ours, or not ours any more; kept, and every view told.
void dsSetOurs(String mac, bool ours) {
  final s = App.I.s;
  final k = mac.toUpperCase();
  if (ours ? !s.dsOurs.add(k) : !s.dsOurs.remove(k)) return;
  s.save();
  App.I.m.changed();
}

/// When the bridge at [mac] was last heard (model time) and by whom: the newest of a board's
/// detection of it (the node that heard it last) and this phone's own hearing of its ping; null
/// when neither heard it.
({double at, String by})? dsLastHeard(Model m, String mac, {DroneScout? ds}) {
  final k = mac.toUpperCase();
  var at = 0.0;
  var by = '';
  final t = m.targets[k];
  if (t != null && t.last > 0) {
    at = t.last;
    final s = t.seen.isEmpty ? null : t.seen.reduce((a, b) => a.age <= b.age ? a : b);
    by = s == null ? 'the mesh' : m.nodeName(s.node);
  }
  final p = (ds ?? DroneScout.I).bridgeSeen[k];
  if (p != null) {
    final ts = p.millisecondsSinceEpoch / 1000 + m.clockOffset;
    if (ts > at) {
      at = ts;
      by = 'this phone';
    }
  }
  return at > 0 ? (at: at, by: by) : null;
}
