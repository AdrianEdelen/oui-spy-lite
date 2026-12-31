import 'sdr.dart';

// Offline reference, not signal identification. Frequency ranges are in MHz.
// US references: NTIA allocation chart, ARRL band plan, NOAA NWR,
// FAA AC 90-114, GPS SPS standard and 47 CFR 15.247 / 95.563.
// Reuse Recon's international cellular and channel tables where available.
class RadioMark {
  const RadioMark(this.label, this.lo, [this.hi]);
  final String label;
  final double lo;
  final double? hi;
  double get center => (lo + (hi ?? lo)) / 2;
  bool meets(double left, double right) => lo <= right && (hi ?? lo) >= left;
  String get range => hi == null ? '$lo MHz' : '$lo–$hi MHz';
}

final plutoGuide = <RadioMark>[
  const RadioMark('FM broadcast', 88, 108),
  const RadioMark('Air navigation', 108, 117.975),
  const RadioMark('Air voice', 118, 136.975),
  const RadioMark('2 m amateur', 144, 148),
  const RadioMark('NOAA Weather', 162.4, 162.55),
  const RadioMark('1.25 m amateur', 222, 225),
  const RadioMark('70 cm amateur', 420, 450),
  for (int i = 0; i < 7; i++) ...[
    RadioMark('FRS ${i + 1}', (4625625 + 250 * i) / 10000),
    RadioMark('FRS ${i + 8}', (4675625 + 250 * i) / 10000),
  ],
  for (int i = 0; i < 8; i++)
    RadioMark('FRS ${i + 15}', (462550 + 25 * i) / 1000),
  const RadioMark('ISM / 915', 902, 928),
  const RadioMark('ADS-B UAT', 978),
  const RadioMark('ADS-B / Mode S', 1090),
  const RadioMark('GPS L5', 1176.45),
  const RadioMark('GPS L2', 1227.60),
  const RadioMark('23 cm amateur', 1240, 1300),
  const RadioMark('GPS L1', 1575.42),
  const RadioMark('Wi-Fi / Bluetooth', 2400, 2483.5),
  const RadioMark('5.8 GHz ISM', 5725, 5850),
  for (final ch in sdrMarked(70, 6000))
    RadioMark(
      switch (ch.kind) {
        SdrChanKind.ble => 'BLE ${ch.name}',
        SdrChanKind.wifi => 'Wi-Fi ${ch.name}',
        SdrChanKind.fpv => 'FPV ${ch.name}',
        SdrChanKind.cell =>
          ch.name == 'PS4.9' ? 'Public safety' : 'Cell ${ch.name}',
        _ => ch.name,
      },
      ch.mhz.toDouble(),
      ch.isBand ? ch.hi.toDouble() : null,
    ),
]..sort((a, b) => a.lo.compareTo(b.lo));

List<RadioMark> plutoInView(double center, double span) =>
    [
      for (final item in plutoGuide)
        if (item.meets(center - span / 2, center + span / 2)) item,
    ]..sort((a, b) {
      final d = (a.center - center).abs().compareTo((b.center - center).abs());
      return d != 0 ? d : a.label.compareTo(b.label);
    });
