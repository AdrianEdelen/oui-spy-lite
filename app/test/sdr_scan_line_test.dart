import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/sdr.dart';
import 'package:ouispy_mesh/views/sdr_view.dart' show sdrScanLabel, sdrScanLineColor;

void main() {
  test('the scan line names the channel it is on in the FPV scan, the MHz otherwise', () {
    expect(sdrScanLabel(5732, fpv: true), 'R3 5732');
    expect(sdrScanLabel(5739, fpv: true), 'F1 5740');
    expect(sdrScanLabel(5650, fpv: true), 'E4 5645');
    expect(sdrScanLabel(2437.4, fpv: false), '2437 MHz');
    expect(sdrScanLineColor.toARGB32(), 0xFF8CFF1A, reason: 'lime');
  });

  test('each step the Recon reports moves the scan at once, only on a sweep', () {
    final s = SdrState();
    s.line('SDRA', {'at': 5700}, 1);
    expect(s.scanSeq, 0, reason: 'no sweep shown yet');
    s.line('SDRS', {'f': 5800, 'sr': 300000000, 'n': 4, 'd': 'AAAA', 'sw': 1, 'at': 5660, 'pms': 3000, 'seq': 1}, 2);
    final seq = s.scanSeq;
    expect(s.scanAt, 5660);
    s.line('SDRA', {'at': 5680}, 3);
    expect(s.scanAt, 5680);
    expect(s.scanSeq, seq + 1);
  });
}
