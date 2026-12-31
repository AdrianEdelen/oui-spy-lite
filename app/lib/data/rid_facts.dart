// Everything a drone's Remote ID said, as label/value rows, for the map card and the drone
// page. Only what was actually sent: a field the drone left unknown, or that this link never
// carried (an older node's report, the dashboard's feed), gets no row. Values are the
// standard's (ASTM F3411 / ASD-STAN), with their units; nothing is estimated here.
import 'drone_links.dart';
import 'model.dart';
import 'rid_lookup.dart';

int? _i(Object? v) => v is num ? v.toInt() : int.tryParse('${v ?? ''}');
double? _d(Object? v) => v is num ? v.toDouble() : double.tryParse('${v ?? ''}');

const _hAcc = {1: '< 18.5 km', 2: '< 7.4 km', 3: '< 3.7 km', 4: '< 1.9 km', 5: '< 926 m', 6: '< 556 m', 7: '< 185 m', 8: '< 93 m', 9: '< 30 m', 10: '< 10 m', 11: '< 3 m', 12: '< 1 m'};
const _vAcc = {1: '< 150 m', 2: '< 45 m', 3: '< 25 m', 4: '< 10 m', 5: '< 3 m', 6: '< 1 m'};
const _sAcc = {1: '< 10 m/s', 2: '< 3 m/s', 3: '< 1 m/s', 4: '< 0.3 m/s'};
const _ploc = ['Takeoff point', 'Live GNSS', 'Fixed location'];
const _catEU = ['Undeclared', 'Open', 'Specific', 'Certified'];
const _classEU = ['Undeclared', 'C0', 'C1', 'C2', 'C3', 'C4', 'C5', 'C6'];
const _auth = ['None', 'UAS ID signature', 'Operator ID signature', 'Message set signature', 'Network Remote ID', 'Specific method'];

String _pick(List<String> t, Object? v) {
  final k = _i(v);
  return k != null && k >= 0 && k < t.length ? t[k] : '';
}

/// The height's label: what it is measured from, when the drone said.
String heightText(Drone d) {
  final h = d.hagl;
  if (h == null) return '';
  return switch (_i(d.raw['href'])) {
    1 => '${h.round()} m above ground',
    0 => '${h.round()} m above takeoff',
    _ => '${h.round()} m (reference not sent)',
  };
}

/// How old the drone's own position fix is, from its timestamp (seconds after the UTC
/// hour) against when it arrived; null when it sent none. Assumes the phone's clock is
/// right, so it is shown with the fix time itself.
double? fixAge(Drone d) {
  final fts = _d(d.raw['fts']), rx = _d(d.raw['fts_rx']);
  if (fts == null || rx == null) return null;
  final hour = rx % 3600;
  var age = hour - fts;
  if (age < -1800) age += 3600;
  if (age > 1800) age -= 3600;
  return age;
}

/// Rows for [d]: identity first, then where and how it flies, its pilot, its paperwork.
List<(String, String)> droneFacts(Drone d, Model m) {
  final r = d.raw;
  final who = RidLookup.I.describe(d);
  final out = <(String, String)>[];
  void add(String k, String v) {
    if (v.trim().isNotEmpty) out.add((k, v));
  }

  add('Remote ID', d.serial);
  add('ID type', who.idt);
  final id2 = '${r['id2'] ?? ''}'.trim();
  if (id2.isNotEmpty) add('Second ID', '$id2${ridIdTypeLabel(r['idt2']).isNotEmpty ? '  (${ridIdTypeLabel(r['idt2'])})' : ''}');
  add('Aircraft', d.ua);
  add('Status', d.status);
  add('Height', heightText(d));
  if (d.alt != null) add('Altitude', '${d.alt!.round()} m GPS (WGS84)');
  final altb = _d(r['altb']);
  if (altb != null) add('Pressure alt', '${altb.round()} m');
  if (d.spd != null) add('Speed', '${d.spd!.toStringAsFixed(1)} m/s  (${(d.spd! * 3.6).toStringAsFixed(0)} km/h)');
  if (d.vspd != null) add('Climb', '${d.vspd! >= 0 ? '+' : ''}${d.vspd!.toStringAsFixed(1)} m/s');
  if (d.hdg != null) add('Heading', '${d.hdg!.round()}°');
  if (d.hasPos) add('Position', '${d.lat!.toStringAsFixed(6)}, ${d.lon!.toStringAsFixed(6)}');
  add('Position acc', _hAcc[_i(r['hacc'])] ?? '');
  add('Height acc', _vAcc[_i(r['vacc'])] ?? '');
  add('Pressure acc', _vAcc[_i(r['bacc'])] ?? '');
  add('Speed acc', _sAcc[_i(r['sacc'])] ?? '');
  final fts = _d(r['fts']);
  if (fts != null) {
    final mm = (fts ~/ 60).toString().padLeft(2, '0'), ss = (fts % 60).toStringAsFixed(1).padLeft(4, '0');
    final age = fixAge(d);
    final tsa = _i(r['tsacc']);
    add('Fix time', 'xx:$mm:$ss UTC${tsa != null && tsa > 0 ? ' ±${(tsa / 10).toStringAsFixed(1)} s' : ''}${age != null ? ', ${age.toStringAsFixed(1)} s old on arrival' : ''}');
  }
  if (d.hasPilot) add('Pilot at', '${d.plat!.toStringAsFixed(6)}, ${d.plon!.toStringAsFixed(6)}');
  if (d.pilotDist != null) add('Pilot', '${d.pilotDist} m from the drone');
  add('Pilot fix', _pick(_ploc, r['ploc']));
  final palt = _d(r['palt']);
  if (palt != null) add('Pilot alt', '${palt.round()} m GPS (WGS84)');
  add('Operator', d.op);
  add('Description', d.desc);
  if (_i(r['cls']) == 1) {
    add('EU category', _pick(_catEU, r['cat']));
    add('EU class', _pick(_classEU, r['ecls']));
  }
  final acnt = _i(r['acnt']), arad = _i(r['arad']);
  if (arad != null && arad > 0) add('Area', '${acnt ?? 1} aircraft within $arad m');
  final aceil = _d(r['aceil']), aflr = _d(r['aflr']);
  if (aceil != null || aflr != null) add('Area height', '${aflr != null ? '${aflr.round()} m' : '?'} to ${aceil != null ? '${aceil.round()} m' : '?'}');
  final auth = _i(r['auth']);
  if (auth != null) add('Authentication', _pick(_auth, auth));
  final sts = _d(r['sts']);
  if (sts != null && sts > 0) {
    final t = DateTime.fromMillisecondsSinceEpoch((sts * 1000).round(), isUtc: true);
    add('System time', '${t.toIso8601String().substring(0, 19).replaceAll('T', ' ')} UTC');
  }
  if (d.rssi != null) add('Signal', '${d.rssi} dBm');
  add('Heard over', switch (d.src) {
    'wifi' => 'Wi-Fi beacon',
    'nan' => 'Wi-Fi NAN',
    'ble' => 'Bluetooth',
    'skyspy' => 'Sky-Spy',
    'phone' => radioName('phone'),
    _ => d.src,
  });
  // relayed by a DroneScout bridge (dronescout.dart): its note on the drone, how it heard it and
  // how loud, what kind it says, what its checks found; and how loud the phone hears the adverts
  final via = '${r['via'] ?? ''}';
  if (via.isNotEmpty) {
    final vr = _i(r['vrssi']);
    add('Relayed by', 'DroneScout bridge, heard over ${radioName(via)}${vr != null ? ' at $vr dBm' : ''}');
  }
  add('Bridge says', switch ('${r['vkind'] ?? ''}') {
    'drone' => 'Remote ID built in',
    'addon' => 'Add-on Remote ID module',
    'grounded' => 'Grounded, no GPS fix',
    _ => '',
  });
  final verr = _i(r['verr']);
  if (verr != null) add('Bridge checks', '$verr Remote ID error${verr == 1 ? '' : 's'} found (BlueMark\'s beta checks)');
  final pr = _i(r['prssi']);
  if (pr != null) add('Heard here', '$pr dBm over Bluetooth');
  if (d.closest.isNotEmpty) add('Closest node', m.nodeName(d.closest));
  add('Radio maker', d.vendor);
  add('MAC', d.mac);
  // the same drone on its other radios (the same ID from another address; drone_links.dart)
  for (final (lm, ls) in d.links) {
    final r = radioName(ls);
    add('Also as', r.isEmpty ? lm : '$lm  $r');
  }
  return out;
}
