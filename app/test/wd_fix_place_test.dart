// Finds land where they were heard: a line without its own position takes where we were at
// its time (between the fixes around it), and a coarse Wi-Fi/cell location the phone slips
// in for a moment is skipped while a good GPS fix is recent.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/wardrive.dart';

const t0 = 1762250000.0;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('a late line is placed where we were when it was heard', () {
    final w = Wardrive(persist: false);
    w.gotFixAt(const WdFix(35.6000, -82.5, 4), t0);
    w.gotFixAt(const WdFix(35.6010, -82.5, 4), t0 + 10);
    w.ingestLine('WD {"t":"wifi","mac":"AA:BB:CC:00:11:22","ssid":"x","ch":6,"rssi":-60,"sec":"open","hidden":0,"wps":0,"new":1}', ts: t0 + 5);
    final d = w.devices.values.single;
    expect(d.lat, closeTo(35.6005, 1e-7));
  });

  test('heard after the newest fix: placed where we were then, run on at the GPS\'s speed', () {
    final w = Wardrive(persist: false);
    // 15 m/s due east, the newest fix 0.8 s before the line
    w.gotFixAt(const WdFix(35.6, -82.5, 4, 15, 90), t0);
    w.ingestLine('WD {"t":"wifi","mac":"AA:BB:CC:00:11:33","ssid":"y","ch":6,"rssi":-60,"sec":"open","hidden":0,"wps":0,"new":1}', ts: t0 + 0.8);
    final d = w.devices.values.single;
    final eastM = (d.lon! - -82.5) * 111195 * 0.8131; // cos(35.6)
    expect(eastM, closeTo(12, 0.3)); // 0.8 s at 15 m/s, not pinned to the fix
    expect(d.lat, closeTo(35.6, 1e-6));
  });

  test('a coarse fallback cannot move the map even after a long GPS outage', () {
    final w = Wardrive(persist: false);
    w.gotFixAt(const WdFix(35.6000, -82.5, 5), t0);
    w.gotFixAt(const WdFix(35.6040, -82.5, 80), t0 + 2); // network location, 400 m off
    expect(w.fix!.lat, 35.6000);
    w.gotFixAt(const WdFix(35.6041, -82.5, 80), t0 + 15); // no GPS for 15 s
    expect(w.fix!.lat, 35.6000);
    expect(w.whereAt(t0 + 8), isNull);
    w.gotFixAt(const WdFix(35.6001, -82.5, 6), t0 + 16);
    expect(w.whereAt(t0 + 8), isNull);
    expect(w.fix!.lat, 35.6001);
  });
}
