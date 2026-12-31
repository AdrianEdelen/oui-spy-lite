import 'lte_broadcast.dart';

// A row is one receiver tuning and PCI. The same signal may appear at multiple tunings.
class CellHit {
  CellHit(this.values, this.received, [this.fix]);
  final ({double lat, double lon, double accuracy, String source})? fix;
  int get group => pci ~/ 3;
  int get sector => pci % 3;
  LteBroadcast? broadcast;
  final List<int> values;
  final DateTime received;
  int get slot => values[0];
  int get khz => values[1];
  int get pci => values[2];
  int get pss => values[3];
  int get sss => values[4];
  int get count => values[5];
  DateTime get first => received.subtract(Duration(milliseconds: values[6]));
  DateTime get last => received.subtract(Duration(milliseconds: values[7]));
  int get bestP => values[8];
  int get bestS => values[9];
  int get trim => values[10];
  String get mhz => (khz / 1000).toStringAsFixed(1);
  // TS 36.101 table 5.7.3-1, restricted to the scanner's band plan.
  // These are hypotheses from the tuner setting, not decoded system information.
  String get channels {
    final delta = (khz - 2110000) ~/ 100;
    if (khz >= 2620000) return 'B7 ${2750 + (khz - 2620000) ~/ 100}';
    if (khz >= 2350000) return 'B30 ${9770 + (khz - 2350000) ~/ 100}';
    return [
      if (delta < 600) 'B1 $delta',
      if (delta < 450) 'B4 ${1950 + delta}',
      'B66 ${66436 + delta}',
    ].join(' / ');
  }

  String get bands => khz < 2155000
      ? 'B1/4/66'
      : khz < 2170000
      ? 'B1/66'
      : khz < 2200000
      ? 'B66'
      : khz < 2400000
      ? 'B30'
      : 'B7';
  static CellHit? read(dynamic row, DateTime now, [dynamic fix]) {
    if (row is! List || row.length != 11 || !row.every((v) => v is int)) {
      return null;
    }
    final v = row.cast<int>();
    if (v[0] < 0 ||
        v[0] >= 32 ||
        v[2] < 0 ||
        v[2] > 503 ||
        v[5] < 1 ||
        v[6] < v[7] ||
        v[7] < 0 ||
        v[6] > 0xffffffff ||
        v[10].abs() > 40) {
      return null;
    }
    if ([3, 4, 8, 9].any((i) => v[i] < 0 || v[i] > 100)) return null;
    final k = v[1];
    if (!(k >= 2110500 && k <= 2199500 ||
        k >= 2350500 && k <= 2359500 ||
        k >= 2620500 && k <= 2689500)) {
      return null;
    }
    if (fix case [num lat, num lon, num acc, int src]) {
      if (lat.abs() <= 90 &&
          lon.abs() <= 180 &&
          (lat != 0 || lon != 0) &&
          acc.isFinite &&
          acc >= 0 &&
          (src == 1 || src == 2)) {
        return CellHit(v, now, (
          lat: lat.toDouble(),
          lon: lon.toDouble(),
          accuracy: acc.toDouble(),
          source: src == 1 ? 'Recon' : 'Phone',
        ));
      }
    }
    return CellHit(v, now);
  }
}

class CellRx {
  final rows = <int, CellHit>{};
  String state = '';
  int? focus;
  bool mesh = false, pluto = false;
  int checks = 0, khz = 0, pass = 0, trim = 0, total = 0;
  DateTime? updated;
  void clear() {
    rows.clear();
    focus = null;
    mesh = pluto = false;
    state = '';
    updated = null;
    checks = khz = pass = trim = total = 0;
  }

  void line(Map<String, dynamic> j) {
    final now = DateTime.now();
    final h = CellHit.read(j['row'], now, j['fix']);
    if (h != null) {
      h.broadcast = LteBroadcast.read(j['mib'], j['sib']);
      rows[h.slot] = h;
      return;
    }
    if (![
          'state',
          'checks',
          'khz',
          'pass',
          'trim',
          'total',
        ].every(j.containsKey) ||
        j['state'] is! String ||
        !['checks', 'khz', 'pass', 'trim', 'total'].every((k) => j[k] is int)) {
      return;
    }
    final n = j['total'] as int;
    if (n < 0 || n > 32) return;
    if (mesh != (j['mesh'] == 1)) rows.clear();
    focus = [0, 1].contains(j['focus']) ? j['focus'] as int : null;
    mesh = j['mesh'] == 1;
    pluto = j['pluto'] == 1;
    rows.removeWhere((i, _) => i >= n);
    total = n;
    state = j['state'];
    khz = j['khz'];
    checks = j['checks'];
    pass = j['pass'];
    trim = j['trim'];
    updated = now;
  }

  bool repeated(CellHit h) =>
      rows.values.any((r) => r.pci == h.pci && r.khz != h.khz);
  String csv() => [
    'frequency_khz,possible_bands,candidate_earfcn,pci,group,nid2,pss_pct,sss_pct,peak_pss_pct,peak_sss_pct,hits,first_utc,last_utc,trim_khz,same_pci_elsewhere,mib_bandwidth_mhz,ports,sfn,sib1_band,plmns,tac,eci',
    for (final h in rows.values)
      [
        h.khz,
        h.bands,
        h.channels,
        h.pci,
        h.pci ~/ 3,
        h.pci % 3,
        h.pss,
        h.sss,
        h.bestP,
        h.bestS,
        h.count,
        h.first.toUtc().toIso8601String(),
        h.last.toUtc().toIso8601String(),
        h.trim,
        repeated(h),
        h.broadcast?.width ?? '',
        h.broadcast?.ports ?? '',
        h.broadcast?.frame ?? '',
        if (h.broadcast?.identified == true) ...[
          h.broadcast!.band,
          h.broadcast!.networks.join('/'),
          h.broadcast!.tac,
          h.broadcast!.eci,
        ] else ...[
          '',
          '',
          '',
          '',
        ],
      ].join(','),
  ].join('\n');
}
