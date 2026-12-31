// TALK's voice as the boards carry it, bit for bit with the firmware's (talk_core.c): IMA ADPCM at
// 8 kHz, 4 bits a sample (32 kbps), the first sample of each byte in its LOW nibble (the WAV
// order; Python's audioop puts it in the high one, otherwise the same), and the talk body every
// frame travels in: on the mesh, to the app (link packets type 0x31, talk.dart) and from it
// (`talk up <base64>`):
//   0     vc     version (high 4 bits, 1) and codec (low 4 bits, 1 = IMA ADPCM 8 kHz): 0x11
//   1     sess   the over (one press of a talk button)
//   2-3   seq    u16 little-endian, the frame's number in the over, 0 first
//   4     flags  bit 0 END: the over's last frame
//   5-6   pred   i16 little-endian, the decoder's last sample before this frame
//   7     index  u8 0..88, the decoder's step index before this frame
//   8..   the samples, two a byte: 160 bytes (320 samples, 40 ms) a whole frame, fewer in an
//         over's last, none in an END alone
// Each frame carries the decoder's state, so a lost frame costs only itself.
//
// An over in a direct message or a group comes as version 2 (the board opened it: on the air it is
// sealed under the conversation's own key, which only its boards have): the same 5 bytes (the
// version 2), then
//   5     ck     1 a direct message, 2 a group
//   6-8   to     the node a direct message is for, or the group's id
//   9..   the codec's bytes, as version 1's from its byte 5
// The app talks in one with `talk pttapp on <NODEID|gGROUP>`; its frames go up as version 1 (the
// board seals them for the conversation).
//
// Codec 2 is Opus (native/opus_codec: Xiph's, built from its source): 16 kHz wideband speech, 40 ms a
// packet (about 20 kbps, 80 to 110 bytes), its in-band redundancy carrying the frame before it. The
// app talks Opus to a board that says it carries it (its TALK line's "opus"), IMA ADPCM to one
// that does not; it hears both. The app's speaker and microphone run at 16 kHz ([talkAudioRate]):
// an 8 kHz voice (ADPCM: a board's own microphone, an older app) is doubled for them ([TalkUp2]),
// and halved again ([TalkDown2]) to go as ADPCM.
//
// And the app's microphone levelled as a board levels its own (talk_core.c's TX chain, less its
// 32 to 8 kHz decimator: the phone's and the Mac's microphones come at 8 kHz already), so a
// voice from the app is as loud on the far side as a voice from a Recon.
import 'dart:math' as math;
import 'dart:typed_data';

const talkRate = 8000;
const talkFrameMs = 40;

/// The samples in a whole frame: 320, 40 ms.
const talkFrameN = talkRate * talkFrameMs ~/ 1000;
const talkWireVer = 1;
const talkCodecAdpcm = 1;

/// Opus, 16 kHz, one packet a frame (native/opus_codec).
const talkCodecOpus = 2;

/// The most bytes an Opus frame's packet is let take: a frame's body stays inside version 1's
/// whole one (168 bytes).
const talkOpusMax = 160;

/// The rate the app's speaker and microphone run at: 16 kHz (Opus's wideband; an 8 kHz voice is
/// doubled for it, [TalkUp2]).
const talkAudioRate = 16000;

/// A frame of it: 640 samples.
const talkAudioFrameN = talkAudioRate * talkFrameMs ~/ 1000;

/// A conversation's voice (a direct message's or a group's), as the board hands it over opened.
const talkWireVer2 = 2, talkCkDm = 1, talkCkGrp = 2, talkV2Hdr = 9;

/// The airtime test's frames (`talk air`): read, never played.
const talkCodecTest = 15;
const talkFlagEnd = 0x01;
const talkHdrLen = 5, talkAdpcmHdr = 3;

/// A whole frame's body: 168 bytes.
const talkBodyMax = talkHdrLen + talkAdpcmHdr + talkFrameN ~/ 2;

/// The most sample bytes a link packet can carry (its length is one byte: 255, less the talker's
/// id, rssi and channel and the body's 8). The app plays a frame of any length it is sent.
const talkLinkDataMax = 255 - 5 - talkHdrLen - talkAdpcmHdr;

/// The frequency of a 2.4 GHz channel, MHz (channel 14 is the odd one out).
int talkMhz(int ch) => ch == 14 ? 2484 : 2407 + 5 * ch;

// ------------------------------------------------------------ IMA ADPCM

const _step = <int>[
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, //
  31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, //
  130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, //
  544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, //
  2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, //
  9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
];
const _indexAdj = <int>[-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8];

/// The decoder's state: its last sample and its step index (0..88). The encoder runs the same
/// one, so the two agree.
class AdpcmState {
  AdpcmState([this.pred = 0, this.index = 0]);
  int pred;
  int index;
  AdpcmState copy() => AdpcmState(pred, index);
}

/// The decoder's step for [code], the state moved on.
void _apply(AdpcmState s, int code) {
  final step = _step[s.index];
  var vp = step >> 3;
  if (code & 4 != 0) vp += step;
  if (code & 2 != 0) vp += step >> 1;
  if (code & 1 != 0) vp += step >> 2;
  final p = s.pred + (code & 8 != 0 ? -vp : vp);
  s.pred = p > 32767 ? 32767 : (p < -32768 ? -32768 : p);
  final i = s.index + _indexAdj[code & 15];
  s.index = i < 0 ? 0 : (i > 88 ? 88 : i);
}

int _code(AdpcmState s, int x) {
  var step = _step[s.index];
  var diff = x - s.pred, code = 0;
  if (diff < 0) {
    code = 8;
    diff = -diff;
  }
  if (diff >= step) {
    code |= 4;
    diff -= step;
  }
  step >>= 1;
  if (diff >= step) {
    code |= 2;
    diff -= step;
  }
  step >>= 1;
  if (diff >= step) code |= 1;
  _apply(s, code);
  return code;
}

/// [n] samples of [pcm] from [from] (an even count; an odd last one is left out) to n / 2 bytes,
/// the first of each pair in the low nibble; [s] moves on as the decoder's will.
Uint8List adpcmEncode(AdpcmState s, List<int> pcm, {int from = 0, int? n}) {
  final count = (n ?? pcm.length - from) & ~1;
  final out = Uint8List(count >> 1);
  for (var i = 0; i < count; i += 2) {
    final lo = _code(s, pcm[from + i]);
    final hi = _code(s, pcm[from + i + 1]);
    out[i >> 1] = lo | hi << 4;
  }
  return out;
}

/// Two samples a byte of [data], decoded from [s] (which moves on).
Int16List adpcmDecode(AdpcmState s, List<int> data) {
  final out = Int16List(data.length * 2);
  for (var i = 0; i < data.length; i++) {
    final b = data[i];
    _apply(s, b & 15);
    out[2 * i] = s.pred;
    _apply(s, b >> 4);
    out[2 * i + 1] = s.pred;
  }
  return out;
}

// ------------------------------------------------------------ the frame

/// One frame's body: the over, its number, END, and for IMA ADPCM the decoder's state before its
/// first sample and the samples (a codec this cannot play keeps its bytes as they came).
class TalkFrame {
  TalkFrame({this.codec = talkCodecAdpcm, this.sess = 0, this.seq = 0, this.flags = 0, AdpcmState? st, Uint8List? data, this.ck = 0, this.to = ''})
    : st = st ?? AdpcmState(),
      data = data ?? Uint8List(0);
  final int codec, sess, seq, flags;
  final AdpcmState st;
  final Uint8List data;

  /// A conversation's (version 2): [talkCkDm] or [talkCkGrp], and [to] (its node or group, hex);
  /// 0 and '' the fleet's.
  final int ck;
  final String to;

  /// The conversation it is in as the app names it, said by [talker]: a direct message is the one
  /// with its talker, a group g and its id; null for the fleet's.
  String? conv(String talker) => ck == talkCkDm ? talker : (ck == talkCkGrp ? 'g$to' : null);

  bool get end => flags & talkFlagEnd != 0;

  /// The samples it carries at its codec's rate (none for a codec this cannot play): Opus's a
  /// whole frame at 16 kHz when it has a packet.
  int get samples => codec == talkCodecAdpcm ? 2 * data.length : (codec == talkCodecOpus && data.isNotEmpty ? talkAudioFrameN : 0);

  /// Its samples, decoded from its own state (a lost frame before it costs nothing here).
  Int16List decode() => codec == talkCodecAdpcm ? adpcmDecode(st.copy(), data) : Int16List(0);

  /// The body, as talk_frame_build makes it; null when it is not one (more samples than a whole
  /// frame, a step index past 88, a codec it does not know).
  Uint8List? build() {
    final adpcm = codec == talkCodecAdpcm;
    if (adpcm && (data.length > talkFrameN ~/ 2 || st.index < 0 || st.index > 88)) return null;
    if (codec == talkCodecOpus && data.length > talkOpusMax) return null;
    if (!adpcm && codec != talkCodecTest && codec != talkCodecOpus) return null;
    final h = adpcm ? talkHdrLen + talkAdpcmHdr : talkHdrLen;
    final out = Uint8List(h + data.length);
    out[0] = talkWireVer << 4 | (codec & 15);
    out[1] = sess & 0xFF;
    out[2] = seq & 0xFF;
    out[3] = (seq >> 8) & 0xFF;
    out[4] = flags & 0xFF;
    if (adpcm) {
      out[5] = st.pred & 0xFF;
      out[6] = (st.pred >> 8) & 0xFF;
      out[7] = st.index;
    }
    out.setAll(h, data);
    return out;
  }

  /// A body read, as talk_frame_parse reads it: null when it is not a voice frame of this version
  /// (short, another version, a step index past 88, more samples than [maxData] bytes: a whole
  /// frame by default). [from] and [n] pick it out of a larger packet.
  static TalkFrame? parse(List<int> b, {int from = 0, int? n, int maxData = talkFrameN ~/ 2}) {
    final len = n ?? b.length - from;
    if (len < talkHdrLen || from + len > b.length) return null;
    final ver = b[from] >> 4;
    if (ver != talkWireVer && ver != talkWireVer2) return null;
    // a conversation's: which, then its codec's bytes after the longer header
    var h = talkHdrLen, ck = 0, to = '';
    if (ver == talkWireVer2) {
      if (len < talkV2Hdr || (b[from + 5] != talkCkDm && b[from + 5] != talkCkGrp)) return null;
      ck = b[from + 5];
      to = [for (var i = 6; i < 9; i++) b[from + i].toRadixString(16).padLeft(2, '0')].join().toUpperCase();
      h = talkV2Hdr;
    }
    final codec = b[from] & 15, sess = b[from + 1], seq = b[from + 2] | b[from + 3] << 8, flags = b[from + 4];
    if (codec == talkCodecAdpcm) {
      if (len < h + talkAdpcmHdr) return null;
      final p = b[from + h] | b[from + h + 1] << 8;
      final index = b[from + h + 2];
      final nd = len - h - talkAdpcmHdr;
      if (index > 88 || nd > maxData) return null;
      final d = Uint8List.fromList(b.sublist(from + h + talkAdpcmHdr, from + len));
      return TalkFrame(codec: codec, sess: sess, seq: seq, flags: flags, st: AdpcmState(p >= 0x8000 ? p - 0x10000 : p, index), data: d, ck: ck, to: to);
    }
    // another codec: its bytes as they are
    return TalkFrame(codec: codec, sess: sess, seq: seq, flags: flags, data: Uint8List.fromList(b.sublist(from + h, from + len)), ck: ck, to: to);
  }
}

// ------------------------------------------------------------ the app's microphone, levelled

/// talk_core.c's TX chain, at [rate] (the app's microphone's 16 kHz): a 300 Hz high-pass, then
/// levelled (speech from a hand's length to a mouth's comes out near [target] RMS, about -16 dBFS)
/// behind a gate (under it, a room and the gaps between words, the gain holds and the sound goes
/// down by 20 dB), held under full scale by a soft limit.
class TalkLevel {
  TalkLevel({this.rate = talkRate})
    : _att = _pole(40, rate),
      _rel = _pole(300, rate),
      _fatt = _pole(2, rate),
      _frel = _pole(60, rate),
      _gdown = _pole(20, rate),
      _gup = _pole(400, rate),
      _xopen = _pole(3, rate),
      _xclose = _pole(150, rate) {
    // the RBJ cookbook's high-pass (talk_bq_hpf), normalised
    final w = 2 * math.pi * 300 / rate, c = math.cos(w), al = math.sin(w) / (2 * 0.707), a0 = 1 + al;
    _b0 = (1 + c) / 2 / a0;
    _b1 = -(1 + c) / a0;
    _b2 = (1 + c) / 2 / a0;
    _a1 = -2 * c / a0;
    _a2 = (1 - al) / a0;
  }

  static const target = 0.16, gmax = 40.0, gate = 0.0016;
  late final double _b0, _b1, _b2, _a1, _a2;
  double _z1 = 0, _z2 = 0;
  double _e2 = (target / 8) * (target / 8); // the level's envelope (power): what the gain follows
  double _fenv = 0; // a fast peak envelope: what the gate opens on
  double gain = 8; // +18 dB to start: a voice at a hand's length
  double _xg = 0.1; // the gate's own gain: 1 open, 0.1 shut, eased
  bool open = false;

  /// The last run's input level after the high-pass, RMS, 0..1 (full scale 1).
  double level = 0;

  /// Its samples' rate (8 kHz a board's; the app's microphone 16).
  final int rate;
  static double _pole(double ms, int rate) => 1 - math.exp(-1000 / (ms * rate));
  final double _att, _rel, _fatt, _frel, _gdown, _gup, _xopen, _xclose;

  static double _limit(double z) {
    final a = z.abs();
    if (a <= 0.7) return z;
    final u = (a - 0.7) / 0.27, e = math.exp(2 * math.min(u, 20.0));
    final y = 0.7 + 0.27 * (e - 1) / (e + 1);
    return z < 0 ? -y : y;
  }

  /// [pcm] (at [rate]) levelled, as many samples out as in.
  Int16List run(Int16List pcm) {
    final out = Int16List(pcm.length);
    var sum = 0.0;
    for (var i = 0; i < pcm.length; i++) {
      final x = pcm[i] / 32768;
      final y = _b0 * x + _z1;
      _z1 = _b1 * x - _a1 * y + _z2;
      _z2 = _b2 * x - _a2 * y;
      final p = y * y, a = y.abs();
      _fenv += (a > _fenv ? _fatt : _frel) * (a - _fenv);
      open = _fenv > gate * 1.4; // a peak follower reads about 1.4x the RMS
      if (open) {
        // speech: levelled over about a syllable; the gaps keep the gain they had
        _e2 += (p > _e2 ? _att : _rel) * (p - _e2);
        final env = math.sqrt(_e2);
        final want = (env > 1e-7 ? target / env : gmax).clamp(0.25, gmax);
        gain += (want < gain ? _gdown : _gup) * (want - gain);
      }
      final xw = open ? 1.0 : 0.1; // shut, the room goes down by 20 dB: it opens in 3 ms and shuts over 150
      _xg += (xw > _xg ? _xopen : _xclose) * (xw - _xg);
      out[i] = (_limit(y * gain * _xg) * 32767).round().clamp(-32767, 32767);
      sum += p;
    }
    if (pcm.isNotEmpty) level = math.sqrt(sum / pcm.length);
    return out;
  }
}

// ------------------------------------------------------------ a lost frame's stand-in

/// The pitch period at the end of [pcm], in samples: 20 to 120 at 8 kHz (400 Hz down to 67 Hz),
/// the lag where its last 20 ms best match themselves; [fallback] when there is no clear one
/// (unvoiced, near silence, a short frame).
int talkPitchPeriod(Int16List pcm, {int fallback = 80, int rate = talkRate}) {
  final k = rate ~/ talkRate, minL = 20 * k, maxL = 120 * k, win = 160 * k;
  fallback *= k;
  final end = pcm.length;
  if (end < maxL + win ~/ 2) return fallback;
  final w = math.min(win, end - maxL);
  var e0 = 0.0;
  for (var i = end - w; i < end; i++) {
    e0 += pcm[i] * pcm[i].toDouble();
  }
  if (e0 < w * 100.0) return fallback; // RMS under 10 of 32768: nothing to follow
  var best = 0.0, bestL = fallback;
  for (var l = minL; l <= maxL; l++) {
    var c = 0.0, e1 = 0.0;
    for (var i = end - w; i < end; i++) {
      final b = pcm[i - l].toDouble();
      c += pcm[i] * b;
      e1 += b * b;
    }
    final r = c / math.sqrt(e0 * e1 + 1e-9);
    if (r > best) {
      best = r;
      bestL = l;
    }
  }
  return best > 0.3 ? bestL : fallback;
}

/// A lost frame's stand-in, [n] samples, so a lone loss is a smudge, not a 40 ms hole: the last
/// pitch period of [prev] (the last frame that came) repeated, fading. [run] is how many are lost
/// in a row so far: the first goes from 0.9 to 0.5, the second from 0.5 to nothing, after that
/// silence. [phase] is where in the period the stand-in before it stopped (0 after a frame that
/// came); the stand-in and where it stopped come back.
(Int16List, int) talkConceal(Int16List prev, int n, int run, int phase, {int rate = talkRate}) {
  final out = Int16List(n);
  if (run < 1 || run > 2 || prev.isEmpty) return (out, 0);
  final t = math.min(talkPitchPeriod(prev, rate: rate), prev.length);
  final start = prev.length - t;
  final g0 = run == 1 ? 0.9 : 0.5, g1 = run == 1 ? 0.5 : 0.0;
  var ph = phase % t;
  for (var i = 0; i < n; i++) {
    final g = g0 + (g1 - g0) * i / n;
    out[i] = (prev[start + ph] * g).round().clamp(-32768, 32767);
    ph = (ph + 1) % t;
  }
  return (out, ph);
}

// ------------------------------------------------------------ WAV

/// [pcm] as a WAV file: 8 kHz (or [rate]), mono, 16-bit.
Uint8List talkWav(Int16List pcm, {int rate = talkRate}) {
  final data = pcm.length * 2;
  final b = ByteData(44 + data);
  void str(int o, String s) {
    for (var i = 0; i < s.length; i++) {
      b.setUint8(o + i, s.codeUnitAt(i));
    }
  }

  str(0, 'RIFF');
  b.setUint32(4, 36 + data, Endian.little);
  str(8, 'WAVE');
  str(12, 'fmt ');
  b.setUint32(16, 16, Endian.little);
  b.setUint16(20, 1, Endian.little); // PCM
  b.setUint16(22, 1, Endian.little); // mono
  b.setUint32(24, rate, Endian.little);
  b.setUint32(28, rate * 2, Endian.little);
  b.setUint16(32, 2, Endian.little);
  b.setUint16(34, 16, Endian.little);
  str(36, 'data');
  b.setUint32(40, data, Endian.little);
  for (var i = 0; i < pcm.length; i++) {
    b.setInt16(44 + i * 2, pcm[i], Endian.little);
  }
  return b.buffer.asUint8List();
}

/// The samples of a WAV [talkWav] wrote (16-bit mono PCM; its data chunk found by name), or null
/// when it is not one.
Int16List? talkWavSamples(Uint8List f) {
  if (f.length < 12 || String.fromCharCodes(f.sublist(0, 4)) != 'RIFF' || String.fromCharCodes(f.sublist(8, 12)) != 'WAVE') return null;
  final b = ByteData.sublistView(f);
  var o = 12;
  while (o + 8 <= f.length) {
    final id = String.fromCharCodes(f.sublist(o, o + 4));
    final n = b.getUint32(o + 4, Endian.little);
    if (id == 'fmt ' && (o + 24 > f.length || b.getUint16(o + 8, Endian.little) != 1 || b.getUint16(o + 22, Endian.little) != 16)) return null;
    if (id == 'data') {
      final m = ((f.length - o - 8 < n ? f.length - o - 8 : n)) ~/ 2;
      final out = Int16List(m);
      for (var i = 0; i < m; i++) {
        out[i] = b.getInt16(o + 8 + 2 * i, Endian.little);
      }
      return out;
    }
    o += 8 + n + (n & 1);
  }
  return null;
}

/// A WAV [talkWav] wrote: its samples and their rate (an older one's 8 kHz), or null when it is
/// not one.
(Int16List, int)? talkWavRead(Uint8List f) {
  final pcm = talkWavSamples(f);
  if (pcm == null) return null;
  var rate = talkRate;
  if (f.length >= 28 && String.fromCharCodes(f.sublist(12, 16)) == 'fmt ') rate = ByteData.sublistView(f).getUint32(24, Endian.little);
  return (pcm, rate);
}

// ------------------------------------------------------------ 8 and 16 kHz

/// The half-band low-pass both ways use: a 63-tap windowed sinc (Blackman) cut at a quarter of
/// 16 kHz, flat to about 3.3 kHz and 74 dB down past 4.7. Every other tap is 0 but the middle one,
/// so only its other half is kept: [_halfSide] (32 taps, oldest sample last), each pair summing
/// with the middle's 1/2 to exactly 1 (the voice's level the same both ways, no tone at 8 kHz).
const _halfN = 63, _halfMid = 31;
final Float64List _halfSide = () {
  final h = Float64List(32);
  var sum = 0.0;
  for (var j = 0; j < 32; j++) {
    final i = 2 * j, x = i - _halfMid; // odd: the sinc's own taps
    final w = 0.42 - 0.5 * math.cos(2 * math.pi * i / (_halfN - 1)) + 0.08 * math.cos(4 * math.pi * i / (_halfN - 1));
    h[j] = math.sin(math.pi * x / 2) / (math.pi * x) * w;
    sum += h[j];
  }
  for (var j = 0; j < 32; j++) {
    h[j] *= 0.5 / sum;
  }
  return h;
}();

int _s16(double v) => v.round().clamp(-32768, 32767);

/// 8 kHz up to 16 kHz: each sample as it was, and one made between each two by the half-band
/// low-pass (all 15 samples late, under 2 ms). Run over an over's frames in order, its state
/// carries from one to the next with no seam; [prime] starts it on a frame that does not follow the
/// one before (one lost before it), as if the voice had held there.
class TalkUp2 {
  final _h = Float64List(31); // the input before this chunk, its last 31 samples, oldest first
  void prime(int v) => _h.fillRange(0, 31, v.toDouble());
  void reset() => _h.fillRange(0, 31, 0);
  Int16List run(Int16List pcm8) {
    final n = pcm8.length;
    final x = Float64List(31 + n)..setAll(0, _h);
    for (var i = 0; i < n; i++) {
      x[31 + i] = pcm8[i].toDouble();
    }
    final out = Int16List(2 * n);
    for (var i = 0; i < n; i++) {
      final c = 31 + i; // x[c] is the newest
      var y = 0.0;
      for (var j = 0; j < 32; j++) {
        y += _halfSide[j] * x[c - j];
      }
      out[2 * i] = _s16(2 * y); // half-way between x[c - 16] and x[c - 15]
      out[2 * i + 1] = _s16(x[c - 15]);
    }
    _h.setAll(0, Float64List.sublistView(x, n));
    return out;
  }
}

/// A whole recording's 8 kHz doubled ([TalkUp2]), its samples where they were: twice as many, each
/// of its own at an even place, none late or cut off at the end.
Int16List talkUp2Whole(Int16List pcm8) {
  if (pcm8.isEmpty) return Int16List(0);
  final u = TalkUp2()..prime(pcm8.first);
  final out = u.run(Int16List.fromList([...pcm8, for (var i = 0; i < 16; i++) pcm8.last]));
  return Int16List.sublistView(out, 31, 31 + 2 * pcm8.length);
}

/// 16 kHz down to 8 kHz: under 4 kHz through the half-band low-pass, every other sample kept. Run
/// over a microphone's chunks in order: its state carries from one to the next (a chunk of any
/// length, odd too).
class TalkDown2 {
  final _h = Float64List(62); // the input before this chunk, its last 62 samples, oldest first
  int _phase = 0; // 0: an output at the next sample in
  void reset() {
    _h.fillRange(0, 62, 0);
    _phase = 0;
  }

  Int16List run(Int16List pcm16) {
    final n = pcm16.length;
    final x = Float64List(62 + n)..setAll(0, _h);
    for (var i = 0; i < n; i++) {
      x[62 + i] = pcm16[i].toDouble();
    }
    final first = _phase == 0 ? 0 : 1;
    final out = Int16List(n > first ? (n - first + 1) ~/ 2 : 0);
    for (var k = 0, i = first; i < n; k++, i += 2) {
      final c = 62 + i;
      var y = 0.5 * x[c - _halfMid];
      for (var j = 0; j < 32; j++) {
        y += _halfSide[j] * x[c - 2 * j];
      }
      out[k] = _s16(y);
    }
    _phase = (_phase + n) & 1;
    _h.setAll(0, Float64List.sublistView(x, n));
    return out;
  }
}
