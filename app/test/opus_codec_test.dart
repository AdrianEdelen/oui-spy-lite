// TALK's Opus (native/opus_codec: Xiph's 1.6.1 built from its source by the package's build hook)
// on this computer: 40 ms frames of 16 kHz speech-like sound through the encoder and back, their
// sizes (they fit TALK's frame with room to spare), a lost frame's stand-in, one recovered from the
// redundancy of the frame after it, and what is not one refused.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:opus_codec/opus_codec.dart';

/// [frames] frames of 640 samples (40 ms at 16 kHz): a voiced 140 Hz with its harmonics, slowly
/// swelling and fading, like a vowel held.
List<Int16List> speechish(int frames) {
  final out = <Int16List>[];
  for (var k = 0; k < frames; k++) {
    final f = Int16List(640);
    for (var i = 0; i < 640; i++) {
      final t = (k * 640 + i) / 16000, a = 0.5 + 0.5 * math.sin(2 * math.pi * 3 * t);
      var s = 0.0;
      for (var h = 1; h <= 20; h++) {
        s += math.sin(2 * math.pi * 140 * h * t) / h;
      }
      f[i] = (5000 * a * s).round();
    }
    out.add(f);
  }
  return out;
}

double energy(Iterable<Int16List> fs) => fs.fold(0.0, (e, f) => e + f.fold(0.0, (x, v) => x + v * v.toDouble()));

void main() {
  test('the library is here (built from its source for this computer)', () {
    expect(opusAvailable, isTrue);
  });

  test("40 ms frames of 16 kHz speech: about 20 kbps, each well inside TALK's frame; the sound comes back at its level", () {
    final enc = OpusVoiceEncoder(), dec = OpusVoiceDecoder();
    final ins = speechish(50);
    final packets = [for (final f in ins) enc.encode(f, cap: 160)];
    final sizes = packets.map((p) => p.length).toList();
    expect(sizes.reduce(math.max), lessThanOrEqualTo(160), reason: 'a packet never passes the cap given');
    final kbps = sizes.reduce((a, b) => a + b) * 8 / (50 * 0.04) / 1000;
    expect(kbps, inInclusiveRange(10, 24), reason: 'about the bitrate asked (${kbps.toStringAsFixed(1)} kbps)');
    final outs = [for (final p in packets) dec.decode(p)];
    expect(outs.every((o) => o.length == 640), isTrue, reason: 'each packet back as 40 ms');
    final db = 10 * math.log(energy(outs.skip(5)) / energy(ins.skip(5))) / math.ln10;
    expect(db.abs(), lessThan(1.5), reason: 'the level through it (${db.toStringAsFixed(2)} dB)');
    enc.dispose();
    dec.dispose();
  });

  test("a frame lost: the decoder's stand-in for it, or the frame recovered from the next one's redundancy", () {
    final enc = OpusVoiceEncoder(loss: 15), dec = OpusVoiceDecoder();
    final ins = speechish(30);
    final packets = [for (final f in ins) enc.encode(f, cap: 160)];
    for (var k = 0; k < 10; k++) {
      dec.decode(packets[k]);
    }
    final standIn = dec.decode(null);
    expect(standIn.length, 640, reason: 'the stand-in for a lost frame: a whole frame');
    expect(energy([standIn]), greaterThan(0), reason: 'not silence: the voice carried on');
    for (var k = 11; k < 20; k++) {
      dec.decode(packets[k]);
    }
    final recovered = dec.decode(packets[21], fec: true);
    expect(recovered.length, 640, reason: 'frame 20 recovered from the redundancy in 21');
    expect(dec.decode(packets[21]).length, 640, reason: 'then 21 itself');
    enc.dispose();
    dec.dispose();
  });

  test('what is not one refused: a frame of a length Opus cannot take, a broken packet, a used-up coder', () {
    final enc = OpusVoiceEncoder(), dec = OpusVoiceDecoder();
    expect(() => enc.encode(Int16List(333)), throwsStateError, reason: '333 samples is no frame length');
    expect(() => dec.decode(Uint8List.fromList([0xFF, 0xFF, 0xFF, 0xFF])), throwsStateError);
    enc.dispose();
    expect(() => enc.encode(Int16List(640)), throwsStateError);
    dec.dispose();
  });
}
