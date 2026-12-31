// TALK's codec (lib/data/talk_codec.dart) bit for bit with the firmware's (talk_core.c): the
// firmware's own reference vector (test/host/talk_test.cpp: audioop.lin2adpcm of gen(), nibbles
// swapped to the WAV order, the state it ends in, the decoded samples' FNV-1a), a voice-like
// signal through 40 ms frames that each decode alone from their header, and the talk body built
// and read back as talk_frame_build / talk_frame_parse do, the malformed ones refused; the app's
// 16 kHz: a board's 8 kHz doubled for its speaker and its microphone halved for ADPCM (flat
// through the voice, nothing folded onto it), its WAVs, and a lost frame's stand-in at 16 kHz.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/talk_codec.dart';

// firmware/oui-spy-recon-blue/test/host/talk_test.cpp
const refHex =
    'fffff7ff0f3193bc0a2404db8a4321bbad2413bacc3234bbcb4043c8aa1034b1bd3843b2fb2913a3cb2c3392bc8b4593'
    'bb0c4223ae992343dbaa4331baad411387b93032a9cb4a43c1aa1934b4bb4b4193eb2a2283cb0d3302cbbb3504babb53'
    '43acaa2235d99a3042b0ad3023b1cd3934a0cb3c33b4bb1c3483ae1a4103db8a1d12aa9d3331bbdc3223babc5043c8aa'
    '1034b1ae3832b2dc2914b3ba2e3291bb0c3494bb0b6213ad9a1433dbba3441aaad3213c8da3033c8bb5a43c1aa1934b3'
    'a63a41a3cb2b1484ab0d3311cbbb3504ab9c41439cba2353c9aa3152a89d3823c1da3943a0bb3d33b4bb1c3483ae1a32'
    '04db8a2314ba9e3331bbdc3223babc50';
const refPred = 4764, refIndex = 69, refDecFnv = 0x0daccdec;

/// The reference's input, integer only (talk_test.cpp gen()).
int gen(int i) {
  var tri = (i * 487) % 4000;
  tri = tri < 2000 ? tri : 4000 - tri;
  tri = (tri - 1000) * 9;
  final s = ((i * 1103515245 + 12345) & 0xFFFFFFFF) & 0x7FFFFFFF;
  final noise = ((s >> 16) & 2047) - 1024;
  final step = (i ~/ 128) % 2 == 1 ? 6000 : -6000;
  final v = tri + noise + step;
  return v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
}

Uint8List hex(String h) => Uint8List.fromList([for (var i = 0; i < h.length; i += 2) int.parse(h.substring(i, i + 2), radix: 16)]);

/// A voice, roughly: a pitch moving 110..170 Hz with its harmonics through three formants, in
/// syllables with gaps; peak [amp] of full scale.
Int16List voice(int n, double amp) {
  final v = Float64List(n);
  var ph = 0.0, pk = 0.0;
  for (var i = 0; i < n; i++) {
    final t = i / talkRate;
    final f0 = 140 + 30 * math.sin(2 * math.pi * 1.3 * t);
    ph += 2 * math.pi * f0 / talkRate;
    var s = 0.0;
    for (var k = 1; k * f0 < 3800; k++) {
      final f = k * f0;
      final g = 1 / (1 + math.pow((f - 650) / 120, 2)) + 0.7 / (1 + math.pow((f - 1150) / 150, 2)) + 0.4 / (1 + math.pow((f - 2600) / 250, 2));
      s += g * math.sin(k * ph) / k;
    }
    final syl = math.sin(2 * math.pi * 4 * t);
    v[i] = s * (syl > 0 ? math.sqrt(syl) : 0);
    pk = math.max(pk, v[i].abs());
  }
  return Int16List.fromList([for (final x in v) (x / pk * amp * 32767).round()]);
}

double snrDb(Int16List ref, Int16List got) {
  var s = 0.0, e = 0.0;
  for (var i = 0; i < ref.length; i++) {
    s += ref[i] * ref[i].toDouble();
    final d = ref[i] - got[i].toDouble();
    e += d * d;
  }
  return 10 * math.log(s / (e + 1)) / math.ln10;
}

void main() {
  test("IMA ADPCM: the firmware's reference bytes, state and decoded samples, bit for bit", () {
    final x = [for (var i = 0; i < 512; i++) gen(i)];
    final e = AdpcmState();
    final enc = adpcmEncode(e, x);
    final ref = hex(refHex);
    expect(enc.length, 256);
    var diff = 0;
    for (var i = 0; i < 256; i++) {
      if (enc[i] != ref[i]) diff++;
    }
    expect(diff, 0, reason: 'bytes that differ from audioop');
    expect((e.pred, e.index), (refPred, refIndex), reason: 'the state the encoder ends in');

    final d = AdpcmState();
    final y = adpcmDecode(d, ref);
    var h = 0x811c9dc5;
    for (final v in y) {
      final u = v & 0xFFFF;
      h = ((h ^ (u & 0xFF)) * 0x01000193) & 0xFFFFFFFF;
      h = ((h ^ (u >> 8)) * 0x01000193) & 0xFFFFFFFF;
    }
    expect(h, refDecFnv, reason: "the decoded samples' FNV-1a");
    expect((d.pred, d.index), (e.pred, e.index), reason: 'the decoder ends where the encoder did');
  });

  test('an odd sample count leaves the last one out, as the C does', () {
    final s = AdpcmState();
    expect(adpcmEncode(s, [100, 200, 300]).length, 1);
    final t = AdpcmState();
    adpcmEncode(t, [100, 200]);
    expect((s.pred, s.index), (t.pred, t.index));
  });

  test('a voice in 40 ms frames, each carrying its state: through at a good SNR, and any frame decodes alone', () {
    final pcm = voice(talkRate * 2, 0.5);
    final st = AdpcmState();
    final frames = <TalkFrame>[];
    for (var off = 0; off + talkFrameN <= pcm.length; off += talkFrameN) {
      final at = st.copy(); // what the frame's header carries
      final data = adpcmEncode(st, pcm, from: off, n: talkFrameN);
      frames.add(TalkFrame(sess: 7, seq: frames.length, st: at, data: data));
    }
    expect(frames.length, 50);
    // in order through one running decoder, and each alone from its own header: the same samples
    final run = AdpcmState();
    final out = Int16List(frames.length * talkFrameN);
    for (final (k, f) in frames.indexed) {
      final a = adpcmDecode(run, f.data);
      final b = TalkFrame.parse(f.build()!)!.decode();
      expect(b, a, reason: 'frame $k alone');
      out.setAll(k * talkFrameN, a);
    }
    final snr = snrDb(Int16List.sublistView(pcm, 0, out.length), out);
    expect(snr, greaterThan(11), reason: 'the voice through ADPCM at $snr dB');
  });

  test('the body: built and read back as the firmware does, its lengths', () {
    final data = Uint8List.fromList([for (var i = 0; i < talkFrameN ~/ 2; i++) (i * 7) & 0xFF]);
    final f = TalkFrame(sess: 0x9c, seq: 0x1234, st: AdpcmState(-1234, 55), data: data);
    final body = f.build()!;
    expect(body.length, talkBodyMax);
    expect(body.length, 168, reason: 'a whole frame: 8 bytes and 160 of samples');
    expect(body.sublist(0, 8), [0x11, 0x9c, 0x34, 0x12, 0x00, 0x2e, 0xfb, 55], reason: 'vc, sess, seq le, flags, pred le (-1234), index');
    final g = TalkFrame.parse(body)!;
    expect((g.codec, g.sess, g.seq, g.flags, g.st.pred, g.st.index), (talkCodecAdpcm, 0x9c, 0x1234, 0, -1234, 55));
    expect(g.data, data);
    expect(g.samples, talkFrameN);
    expect(g.end, isFalse);

    // an over's last: fewer samples, END; and an END with none
    final last = TalkFrame(sess: 1, seq: 9, flags: talkFlagEnd, st: AdpcmState(32767, 88), data: Uint8List(37)).build()!;
    expect(last.length, 8 + 37);
    final l = TalkFrame.parse(last)!;
    expect((l.end, l.samples, l.st.pred, l.st.index), (true, 74, 32767, 88));
    final alone = TalkFrame(sess: 1, seq: 10, flags: talkFlagEnd).build()!;
    expect(alone.length, 8);
    final a = TalkFrame.parse(alone)!;
    expect((a.end, a.samples), (true, 0));
    expect(a.decode(), isEmpty);
    expect(TalkFrame(st: AdpcmState(-32768, 0)).build()!.sublist(5, 7), [0x00, 0x80], reason: 'the lowest pred');
  });

  test('malformed bodies are refused, as talk_frame_parse refuses them', () {
    final body = TalkFrame(sess: 1, seq: 2, flags: talkFlagEnd).build()!;
    expect(TalkFrame.parse(body.sublist(0, 4)), isNull, reason: 'short');
    expect(TalkFrame.parse(body.sublist(0, 7)), isNull, reason: "an ADPCM frame without its decoder's state");
    expect(TalkFrame.parse([0x21, ...body.sublist(1)]), isNull, reason: 'another version');
    expect(TalkFrame.parse([...body.sublist(0, 7), 89]), isNull, reason: 'a step index past 88');
    final long = [...body, ...List.filled(talkFrameN ~/ 2 + 1, 0)];
    expect(TalkFrame.parse(long), isNull, reason: 'more samples than a whole frame');
    expect(TalkFrame.parse(long, maxData: talkLinkDataMax)?.samples, talkFrameN + 2, reason: 'unless told to take a longer one');
    expect(TalkFrame(data: Uint8List(talkFrameN ~/ 2 + 1)).build(), isNull, reason: '161 bytes of samples will not go');
    expect(TalkFrame(st: AdpcmState(0, 89)).build(), isNull, reason: 'nor a step index past 88');
    expect(TalkFrame(codec: 3).build(), isNull, reason: 'nor a codec it does not know');
    // the airtime test's filler: read, never played
    final t = TalkFrame(codec: talkCodecTest, data: Uint8List(50)).build()!;
    expect(t.length, 55);
    final p = TalkFrame.parse(t)!;
    expect((p.codec, p.samples), (talkCodecTest, 0));
    // picked out of a larger packet
    final pkt = [9, 9, 9, ...body, 9];
    expect(TalkFrame.parse(pkt, from: 3, n: body.length)?.seq, 2);
  });

  test("a conversation's voice (version 2, as the board hands it over opened): the conversation after the header, then the same codec bytes", () {
    final st = AdpcmState(-321, 17), data = Uint8List.fromList(List.generate(160, (i) => i * 3 & 0xFF));
    final v1 = TalkFrame(sess: 0x41, seq: 0x0203, st: st, data: data).build()!;
    // as talk_frame_to_conv makes it: version 2, then ck and to after byte 5
    List<int> v2(int ck, List<int> to) => [talkWireVer2 << 4 | (v1[0] & 15), ...v1.sublist(1, 5), ck, ...to, ...v1.sublist(5)];
    final dm = TalkFrame.parse(v2(talkCkDm, [0x49, 0x70, 0x9C]))!;
    expect(dm.ck, talkCkDm);
    expect(dm.to, '49709C');
    expect((dm.sess, dm.seq, dm.st.pred, dm.st.index), (0x41, 0x0203, -321, 17));
    expect(dm.data, data);
    expect(dm.decode(), TalkFrame.parse(v1)!.decode(), reason: 'the same voice');
    expect(dm.conv('AD5484'), 'AD5484', reason: 'a direct message: the one with its talker');
    final g = TalkFrame.parse(v2(talkCkGrp, [0x6A, 0x11, 0xF0]))!;
    expect(g.conv('AD5484'), 'g6A11F0', reason: 'a group: g and its id');
    expect(TalkFrame.parse(v1)!.conv('AD5484'), isNull, reason: "version 1: the fleet's");
    expect(TalkFrame.parse(v2(3, [1, 2, 3])), isNull, reason: 'a conversation of no kind it knows');
    expect(TalkFrame.parse(v2(talkCkDm, [1, 2, 3]).sublist(0, 8)), isNull, reason: 'cut short');
    expect(TalkFrame.parse([0x31, ...v1.sublist(1)]), isNull, reason: 'a version this app does not know');
  });

  test('the channel to its frequency', () {
    expect(talkMhz(1), 2412);
    expect(talkMhz(4), 2427);
    expect(talkMhz(6), 2437);
    expect(talkMhz(11), 2462);
    expect(talkMhz(14), 2484);
  });

  test('a WAV written and read back, with its rate (an older one 8 kHz, the app\'s now 16)', () {
    final pcm = Int16List.fromList([0, 1, -1, 32767, -32768, 1234]);
    final w = talkWav(pcm);
    expect(w.length, 44 + 12);
    expect(String.fromCharCodes(w.sublist(0, 4)), 'RIFF');
    expect(ByteData.sublistView(w).getUint32(24, Endian.little), 8000);
    expect(talkWavSamples(w), pcm);
    expect(talkWavSamples(Uint8List.fromList('not a wav at all'.codeUnits)), isNull);
    final (p8, r8) = talkWavRead(w)!;
    expect(p8, pcm);
    expect(r8, 8000);
    final w16 = talkWav(pcm, rate: talkAudioRate);
    expect(ByteData.sublistView(w16).getUint32(28, Endian.little), 32000, reason: 'bytes a second');
    final (p16, r16) = talkWavRead(w16)!;
    expect(p16, pcm);
    expect(r16, 16000);
    expect(talkWavRead(Uint8List(8)), isNull);
  });

  /// [hz]'s amplitude in [x] (at [rate]) over [n] samples from [from]: a whole number of its
  /// cycles there, so nothing of another tone leaks in.
  double amp(Int16List x, int from, int n, double hz, int rate) {
    var re = 0.0, im = 0.0;
    for (var i = 0; i < n; i++) {
      final w = 2 * math.pi * hz * (from + i) / rate;
      re += x[from + i] * math.cos(w);
      im += x[from + i] * math.sin(w);
    }
    return math.sqrt(re * re + im * im) * 2 / n;
  }

  Int16List sine(int n, double hz, int rate, {double a = 10000}) => Int16List.fromList([for (var i = 0; i < n; i++) (a * math.sin(2 * math.pi * hz * i / rate)).round()]);
  double db(double r) => 20 * math.log(r) / math.ln10;

  test("a board's 8 kHz doubled for the speaker: its own samples at every other place, flat through the voice, no image of it above 4 kHz; in pieces as whole", () {
    final x = Int16List.fromList([for (var i = 0; i < 1000; i++) gen(i)]);
    final y = (TalkUp2()..prime(x[0])).run(x);
    expect(y.length, 2 * x.length);
    for (var i = 15; i < x.length; i++) {
      expect(y[2 * i + 1], x[i - 15], reason: 'sample ${i - 15} as it was (15 late)');
    }
    // in pieces of any length: the same, no seam
    final u = TalkUp2()..prime(x[0]);
    final parts = <int>[];
    for (var o = 0; o < x.length; o += 37) {
      parts.addAll(u.run(Int16List.sublistView(x, o, math.min(o + 37, x.length))));
    }
    expect(parts, y);
    for (final (hz, flat, image) in const [(300.0, 0.05, -90.0), (1000.0, 0.05, -90.0), (2000.0, 0.05, -90.0), (3000.0, 0.05, -70.0), (3400.0, 0.1, -45.0)]) {
      final z = (TalkUp2()..prime(0)).run(sine(4000, hz, 8000));
      expect(db(amp(z, 800, 1600, hz, 16000) / 10000).abs(), lessThan(flat), reason: '$hz Hz through at its level');
      expect(db(amp(z, 800, 1600, 8000 - hz, 16000) / 10000), lessThan(image), reason: "$hz Hz's image at ${8000 - hz} Hz");
    }
    // a whole recording: each sample where it was, as many again between
    final w = talkUp2Whole(x);
    expect(w.length, 2 * x.length);
    expect([for (var i = 0; i < x.length; i++) w[2 * i]], x);
    expect(talkUp2Whole(Int16List(0)), isEmpty);
  });

  test("the app's 16 kHz halved for ADPCM: flat through the voice, what would fold onto it gone; in pieces of any length as whole", () {
    for (final hz in const [300.0, 1000.0, 3000.0, 3400.0]) {
      final z = TalkDown2().run(sine(8000, hz, 16000));
      expect(db(amp(z, 800, 1600, hz, 8000) / 10000).abs(), lessThan(0.1), reason: '$hz Hz through at its level');
    }
    for (final hz in const [5000.0, 6000.0, 7000.0]) {
      final z = TalkDown2().run(sine(8000, hz, 16000));
      expect(db(amp(z, 800, 1600, 8000 - hz, 8000) / 10000 + 1e-9), lessThan(-70), reason: '$hz Hz never folds onto ${8000 - hz}');
    }
    final x = Int16List.fromList([for (var i = 0; i < 2001; i++) gen(i)]);
    final whole = TalkDown2().run(x);
    expect(whole.length, 1001);
    final d = TalkDown2();
    final parts = <int>[];
    var at = 0;
    for (final n in const [1, 2, 3, 320, 641, 7, 1027]) {
      parts.addAll(d.run(Int16List.sublistView(x, at, at + n)));
      at += n;
    }
    expect(at, x.length);
    expect(parts, whole);
  });

  test("a lost frame's stand-in: the last pitch period repeated, fading; a lone loss is a smudge, not a hole", () {
    // a voice-like 200 Hz tone: 40 samples a period at 8 kHz
    Int16List tone(int start, int n) => Int16List.fromList([for (var i = start; i < start + n; i++) (8000 * math.sin(2 * math.pi * 200 * i / talkRate)).round()]);
    double rms(Int16List x) => math.sqrt(x.fold<double>(0, (a, v) => a + v * v.toDouble()) / x.length);
    final last = tone(0, talkFrameN);
    final t = talkPitchPeriod(last);
    expect(t % 40 <= 1 || t % 40 >= 39, isTrue, reason: 'a period of the tone (or two): $t');
    final (c1, ph1) = talkConceal(last, talkFrameN, 1, 0);
    expect(rms(c1) / rms(last), inInclusiveRange(0.5, 0.9), reason: 'the first: 0.9 down to 0.5 of it');
    final want = tone(talkFrameN, 1)[0] * 0.9;
    expect((c1[0] - want).abs(), lessThan(1200), reason: 'no jump where it joins the frame before: ${c1[0]} against $want');
    final (c2, _) = talkConceal(last, talkFrameN, 2, ph1);
    expect(rms(c2) / rms(last), inInclusiveRange(0.1, 0.5), reason: 'the second fades out');
    expect(c2.last.abs(), lessThan(200), reason: 'to nothing at its end');
    final (c3, _) = talkConceal(last, talkFrameN, 3, 0);
    expect(c3.every((v) => v == 0), isTrue, reason: 'the third in a row: silence');
    final (q, _) = talkConceal(Int16List(talkFrameN), talkFrameN, 1, 0);
    expect(q.every((v) => v == 0), isTrue, reason: 'after silence, silence');
  });

  test("the same at the app's 16 kHz: the pitch found in its own samples, the stand-in a whole 40 ms joining on", () {
    Int16List tone(int start, int n) => Int16List.fromList([for (var i = start; i < start + n; i++) (8000 * math.sin(2 * math.pi * 200 * i / talkAudioRate)).round()]);
    double rms(Int16List x) => math.sqrt(x.fold<double>(0, (a, v) => a + v * v.toDouble()) / x.length);
    final last = tone(0, talkAudioFrameN);
    final t = talkPitchPeriod(last, rate: talkAudioRate);
    expect(t % 80 <= 2 || t % 80 >= 78, isTrue, reason: 'a period of the tone at 16 kHz, 80 samples (or two): $t');
    final (c1, _) = talkConceal(last, talkAudioFrameN, 1, 0, rate: talkAudioRate);
    expect(c1.length, talkAudioFrameN);
    expect(rms(c1) / rms(last), inInclusiveRange(0.5, 0.9));
    final want = tone(talkAudioFrameN, 1)[0] * 0.9;
    expect((c1[0] - want).abs(), lessThan(1200), reason: 'no jump where it joins: ${c1[0]} against $want');
  });
}
