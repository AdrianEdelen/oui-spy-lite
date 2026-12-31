// The Recon's ROTOR MIC, live on the phone: the waterfall and the waveform its own screen draws,
// sent while the Rotor mic panel is open and Listen is on (data/rotor_mic.dart asks for them with
// `mic live <s> <span>`, again every few seconds; mic.cpp mic_live_service).
//
// Lines read here (recon_ctl.dart passes them on):
//   MICW {seq, span, n, fl, lv, d, w, rot, hm, clip}   about 8 a second: d one waterfall row, n
//        codes base64 (2 a dB from -140 dBFS, the highest bin of each column from 0 to span Hz),
//        fl the floor it came with in the same codes; w (every other line) the waveform, n pairs
//        of the lowest and the highest sample of each column as signed bytes (127 the screen's
//        full height, triggered and scaled as the Recon's screen does); lv the level, dBFS; rot
//        and hm while a rotor is marked: its blade-pass frequency and the harmonics found (bit
//        h-1); clip: 1 while the input clips
// Packets read here (usb_link.dart ConsoleDemux.onMic), from Recon firmware that streams binary
// (`mic live <s> <span> bin`): every row, about 16 a second, type 0x30 (link_proto.h LINK_T_MIC):
//   a 1 ROW   1, span u16, floor, level i8, rotor Hz x 10 u16, harmonics u16, flags (1 clip), codes
//   a 2 WAVE  1, then the waveform's columns as lowest, highest i8 pairs
// An older Recon answers the same ask with MICW lines at half the rate.
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/foundation.dart';

/// One waterfall row: the codes across 0 to [span] Hz and the floor it came with.
class MicRow {
  MicRow(this.d, this.floor, this.span);
  final Uint8List d;
  final int floor;
  final int span;
}

class MicLive extends ChangeNotifier {
  /// Rows kept: about 11 s at 8 a second.
  static const keep = 90;

  /// The newest first.
  final rows = <MicRow>[];

  /// The waveform: pairs of the lowest and the highest sample of each column, -127 to 127.
  Int8List? wave;
  int span = 6000;
  double level = -140;

  /// The rotor the Recon marks (0: none) and the harmonics it found (bit h-1).
  double rotHz = 0;
  int rotMask = 0;
  bool clip = false;

  /// When the newest line came (wall clock, s; 0: none yet).
  double ts = 0;

  /// The lines taken (a painter knows a new one by it).
  int seq = 0;

  /// Rows taken since start (the waterfall's scroll counts them: never reset).
  int received = 0;

  /// Rows a second as they come (16 from a binary stream, 8 from MICW lines), measured.
  double rowRate = 8;

  /// When the newest row came (phone clock, s; 0: none).
  double rowAt = 0;
  double Function() clock = () => DateTime.now().microsecondsSinceEpoch / 1e6;

  void _row(MicRow r) {
    if (r.span != span) {
      rows.clear(); // another span: the waterfall starts over, as on the Recon
      span = r.span;
    }
    rows.insert(0, r);
    if (rows.length > keep) rows.removeRange(keep, rows.length);
    received++;
    final now = clock(), dt = now - rowAt;
    if (rowAt > 0 && dt > 0.01 && dt < 1) rowRate = (rowRate * 0.92 + 0.08 / dt).clamp(2.0, 30.0);
    rowAt = now;
  }

  /// A binary packet from the Recon (A5 5A, type 0x30): checked, then a row or the waveform.
  void packet(List<int> p) {
    if (p.length < 8 || p[0] != 0xA5 || p[1] != 0x5A || p[2] != 0x30) return;
    final len = p[5];
    if (p.length != 8 + len || micCrc16(p, 2, 4 + len) != (p[6 + len] | p[7 + len] << 8)) return;
    final d = p.sublist(6, 6 + len);
    if (d.isEmpty || d[0] != 1) return; // a later version: not read
    if (p[3] == 1 && len > 10) {
      _row(MicRow(Uint8List.fromList(d.sublist(10)), d[3], d[1] | d[2] << 8));
      level = (d[4] > 127 ? d[4] - 256 : d[4]).toDouble();
      rotHz = (d[5] | d[6] << 8) / 10;
      rotMask = d[7] | d[8] << 8;
      clip = d[9] & 1 != 0;
      ts = clock();
      seq++;
      notifyListeners();
    } else if (p[3] == 2 && len > 1) {
      wave = Int8List.fromList([for (final b in d.skip(1)) b > 127 ? b - 256 : b]);
      seq++;
      notifyListeners();
    }
  }

  /// How long since the newest row (s).
  double get idleFor => rowAt == 0 ? 1e9 : clock() - rowAt;

  void line(Map<String, dynamic> j, double t) {
    final d = j['d'];
    if (d is! String) return;
    final Uint8List codes;
    try {
      codes = base64Decode(d);
    } catch (_) {
      return;
    }
    _row(MicRow(codes, (j['fl'] as num?)?.toInt() ?? 0, (j['span'] as num?)?.toInt() ?? span));
    final w = j['w'];
    if (w is String) {
      try {
        wave = Int8List.view(base64Decode(w).buffer);
      } catch (_) {}
    }
    level = (j['lv'] as num?)?.toDouble() ?? level;
    rotHz = (j['rot'] as num?)?.toDouble() ?? 0;
    rotMask = (j['hm'] as num?)?.toInt() ?? 0;
    clip = j['clip'] == 1 || j['clip'] == true;
    ts = t;
    seq++;
    notifyListeners();
  }

  void clear() {
    if (rows.isEmpty && wave == null && ts == 0) return;
    rows.clear();
    wave = null;
    rotHz = 0;
    rotMask = 0;
    clip = false;
    level = -140;
    ts = 0;
    seq++;
    notifyListeners();
  }
}

/// CRC-16/CCITT-FALSE over p[from .. from + n - 1] (link_proto.h link_crc16).
int micCrc16(List<int> p, int from, int n) {
  var c = 0xFFFF;
  for (var i = from; i < from + n; i++) {
    c ^= p[i] << 8;
    for (var k = 0; k < 8; k++) {
      c = c & 0x8000 != 0 ? ((c << 1) ^ 0x1021) & 0xFFFF : (c << 1) & 0xFFFF;
    }
  }
  return c;
}
