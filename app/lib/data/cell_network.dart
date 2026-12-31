import 'cell_rx.dart';

/// A time-limited report from Android. Never assign an operator by band alone.
class CellNetwork {
  CellNetwork(this.data, this.stamp);
  final Map data;
  final DateTime stamp;
  int? get pci => data['pci'];
  int? get channel => data['earfcn'];
  String get plmn => data['mcc'] != null && data['mnc'] != null
      ? "${data['mcc']}-${data['mnc']}"
      : '';
  String get carrier {
    final name = (data['name'] as String?)?.trim() ?? '';
    return name.isNotEmpty
        ? name
        : plmn.isNotEmpty
        ? 'PLMN $plmn'
        : 'Carrier unavailable';
  }

  int? get center {
    final n = channel;
    if (n == null) return null;
    for (final (start, stop, base) in [
      (0, 599, 2110000),
      (1950, 2399, 2110000),
      (2750, 3449, 2620000),
      (9770, 9869, 2350000),
      (66436, 67335, 2110000),
    ]) {
      if (n >= start && n <= stop && (n - start) >= 5 && (stop - n) >= 4) {
        return base + (n - start) * 100;
      }
    }
    return null;
  }

  bool matches(CellHit hit, DateTime now) =>
      pci == hit.pci &&
      center == hit.khz &&
      hit.count >= 2 &&
      fresh(now) &&
      stamp.difference(hit.last).inMilliseconds.abs() <= 15000;
  bool fresh(DateTime now) =>
      !stamp.isAfter(now) && now.difference(stamp).inMilliseconds <= 30000;
  String get details {
    final fields = <String>[
      if (plmn.isNotEmpty) 'MCC/MNC $plmn',
      if (data['eci'] case final int id)
        'ECI $id (0x${id.toRadixString(16).padLeft(7, "0")})',
      if (data['tac'] != null) "TAC ${data['tac']}",
      if (pci != null) 'PCI $pci',
      if (channel != null) 'EARFCN $channel',
      if (center != null) '${(center! / 1000).toStringAsFixed(1)} MHz',
      if (data['bw'] case final int bw) 'BW ${bw / 1000} MHz',
      if (data['bands'] case final List bands when bands.isNotEmpty)
        'Bands ${bands.join("/")} ',
      if (data['other'] case final List others when others.isNotEmpty)
        'Other PLMNs ${others.join(", ")}',
      for (final (key, label, unit) in [
        ('rsrp', 'RSRP', ' dBm'),
        ('rsrq', 'RSRQ', ' dB'),
        ('rssi', 'RSSI', ' dBm'),
        ('snr', 'RSSNR', ' dB'),
        ('cqi', 'CQI', ''),
        ('ta', 'Timing advance', ''),
      ])
        if (data[key] != null) '$label ${data[key]}$unit',
    ];
    return fields.join('  ·  ');
  }
}
