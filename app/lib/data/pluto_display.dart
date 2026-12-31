import 'dart:typed_data';

/// One peak per two Recon pixels. A complete line fits in 180 bytes.
/// Display samples only, with no raw IQ or transmitter control.
String plutoDisplayLine(List<int> meta, Uint8List bins) {
  return _plot(meta, bins, 144, "plutoview");
}

/// Peaks only. Each wire bucket covers exactly two Recon display buckets.
String plutoBridgeLine(List<int> meta, Uint8List bins) =>
    _plot(meta, bins, 72, "cpzplot");

String _plot(List<int> meta, Uint8List bins, int width, String verb) {
  const alphabet = '0123456789abcdefghijklmnopqrstuvwxyz';
  final out = StringBuffer('$verb ${meta[0] ~/ 1000} ${meta[1] ~/ 1000} ');
  for (int x = 0; x < width; x++) {
    int peak = 0;
    final end = (x + 1) * bins.length ~/ width;
    for (int i = x * bins.length ~/ width; i < end; i++) {
      if (bins[i] > peak) peak = bins[i];
    }
    out.write(alphabet[(peak * 35 + 127) ~/ 255]);
  }
  return out.toString();
}
