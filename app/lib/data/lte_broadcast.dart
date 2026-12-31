import 'carrier_names.dart';

/// CRC-checked public broadcast fields. A network code may have more than
/// one directory entry. Retain leading zeroes and never infer the site GPS.
class LteBroadcast {
  LteBroadcast._(this.mib, this.sib);
  final int mib;
  final String sib;
  int get ports => mib >> 26;
  int get frame => ((mib >> 8) & 1020) | ((mib >> 24) & 3);
  String get width =>
      const ['1.4', '3', '5', '10', '15', '20'][(mib >> 21) & 7];
  String get phich =>
      '${mib & (1 << 20) == 0 ? "normal" : "extended"} · Ng ${const ["1/6", "1/2", "1", "2"][(mib >> 18) & 3]}';
  int number(int start, int end) =>
      int.parse(sib.substring(start, end), radix: 16);
  bool get identified => sib.isNotEmpty;
  int get tac => number(0, 4);
  int get eci => number(4, 12);
  int get band => number(12, 14);
  int get flags => number(14, 16);
  int get minimum => (number(16, 18) - 70) * 2;
  List<String> get networks => [
    for (int i = 18; i < sib.length; i += 6)
      '${sib.substring(i, i + 3)}-${sib.substring(i + 3, i + (sib[i + 5] == "f" ? 5 : 6))}',
  ];
  String get carriers => networks
      .map(
        (code) => plmnNames[code] == null ? code : '${plmnNames[code]} ($code)',
      )
      .join(' · ');
  String get summary => 'MIB · $width MHz · $ports ports · SFN $frame';
  String get detail => [
    summary,
    'PHICH $phich',
    if (identified) ...[
      'SIB1 · Band $band · $carriers',
      'Tracking area $tac (0x${sib.substring(0, 4).toUpperCase()})',
      'Cell identity $eci (0x${sib.substring(5, 12).toUpperCase()})',
      'Cell ${flags & 4 == 0 ? "barred" : "not barred"} · Intra-frequency reselection ${flags & 2 == 0 ? "allowed" : "restricted"}',
      'Closed subscriber group ${flags & 1 == 1 ? "yes" : "no"} · Minimum level $minimum dBm',
      'Names from offline directory (2023). Codes from broadcast.',
    ],
  ].join('\n');
  static LteBroadcast? read(dynamic mib, dynamic sib) {
    if (mib is! int || ![1, 2, 4].contains(mib >> 26) || ((mib >> 21) & 7) > 5)
      return null;
    final partial = LteBroadcast._(mib, '');
    if (sib is! String ||
        sib.length > 54 ||
        !RegExp(r'^[0-9a-f]{18}(?:[0-9]{5}[0-9f]){1,6}$').hasMatch(sib))
      return partial;
    final full = LteBroadcast._(mib, sib);
    if (full.eci > 0xfffffff ||
        full.band < 1 ||
        full.band > 64 ||
        full.flags > 7 ||
        full.minimum > -44)
      return partial;
    return full;
  }
}
