// The motion tracker's two sounds (views/motion_tracker.dart, played by tracker_sound.dart): the contact
// tone as the user's reference has it, a synth recording made for them, cut out of it at 12 pitches along
// its contact's way in (the user: "the tone when something is detected is actually perfect"); and the
// knock as the Recon's own buzzer plays it, its notes (firmware tracker_core.c) through its piezo (the
// user: "the piezo thing sounds perfect"; the reference's own knock, out of phase across its two
// channels, lost its body to a mono cut). All in assets/sound.
import 'dart:typed_data';

import 'package:flutter/services.dart';

/// [pulse] the knock each wave goes out on, a short ringing burst of clicks; [ping] the contact tone, a
/// swell that comes round while someone is there, higher the closer they are.
enum TrackerTone { pulse, ping }

/// How close someone [m] metres away is, for a radar that sees [range] metres out (none or under half a
/// metre: 6): 0 at the edge of what it sees, or farther, or nobody placed; 1 inside half a metre. The
/// tone goes by it (the user: "remapping the detection sound to the exact detection distance that the
/// device has ... slow at end of detection range"), as the Recon's (firmware tracker_core.c
/// tracker_close, the same).
double trackerClose(double? m, double? range) {
  final r = range == null || !range.isFinite || range <= 0.5 ? 6.0 : range;
  if (m == null || !m.isFinite || m < 0) return 0;
  return ((r - m) / (r - 0.5)).clamp(0.0, 1.0);
}

/// The contact tone's pitch (Hz) for someone [m] metres off a radar that sees [range] out: the
/// reference's own, 1733 Hz at the edge of the range up to 2250 Hz inside half a metre.
double trackerToneHz(double? m, {double? range}) => 1733 + 517 * trackerClose(m, range);

/// The time (s) from one contact tone to the next: slow at the edge of the range, the reference's
/// 1.415 s, quickening to every knock (0.7045 s) inside half a metre.
double trackerToneEvery(double? m, {double? range}) => 1.415 - (1.415 - 0.7045) * trackerClose(m, range);

/// The pitches (Hz) the reference's tone was cut at as its contact came in:
/// `assets/sound/tracker-tone-1733.wav` and so on (the pitch, whole), 16 kHz mono, 0.92 s each.
const trackerToneCuts = <double>[1732.9, 1789.3, 1810.5, 1880.1, 1903.6, 1972.4, 2018.6, 2042.0, 2088.1, 2135.0, 2193.6, 2232.4];

/// The samples, -1 to 1 at 16 kHz, read once from the app's assets ([load]); none till then.
class TrackerSamples {
  static Float64List? knock;
  static final tones = <(double, Float64List)>[];
  static Future<void>? _loading;

  static bool get ready => knock != null && tones.length == trackerToneCuts.length;

  /// Read from the app's assets: once, and again after a failure.
  static Future<void> load() => _loading ??= _load();

  static Future<void> _load() async {
    try {
      final k = wavPcm(await rootBundle.load('assets/sound/tracker-knock.wav'));
      final t = [
        for (final hz in trackerToneCuts) (hz, wavPcm(await rootBundle.load('assets/sound/tracker-tone-${hz.round()}.wav'))),
      ];
      knock = k;
      tones
        ..clear()
        ..addAll(t);
    } catch (_) {
      _loading = null;
    }
  }

  /// Read with [read] at once (a test, from the files).
  static void loadWith(ByteData Function(String asset) read) {
    knock = wavPcm(read('assets/sound/tracker-knock.wav'));
    tones
      ..clear()
      ..addAll([for (final hz in trackerToneCuts) (hz, wavPcm(read('assets/sound/tracker-tone-${hz.round()}.wav')))]);
    _loading = Future.value();
  }
}

/// A PCM WAV's samples, -1 to 1: 16-bit, its first channel.
Float64List wavPcm(ByteData b) {
  var o = 12, ch = 1;
  while (o + 8 <= b.lengthInBytes) {
    final id = String.fromCharCodes([for (var i = 0; i < 4; i++) b.getUint8(o + i)]);
    final n = b.getUint32(o + 4, Endian.little);
    if (id == 'fmt ') ch = b.getUint16(o + 10, Endian.little);
    if (id == 'data') {
      final out = Float64List(n ~/ (2 * ch));
      for (var i = 0; i < out.length; i++) {
        out[i] = b.getInt16(o + 8 + i * 2 * ch, Endian.little) / 32768;
      }
      return out;
    }
    o += 8 + n + (n & 1);
  }
  throw const FormatException('no data in the WAV');
}

/// [k] at [rate] samples a second, -1 to 1 (the volume is the player's): the knock; or the contact
/// tone for someone [metres] off a radar that sees [range] out, the reference's own swell nearest in
/// pitch, re-pitched the rest of the way ([trackerToneHz]). Null until the samples are read
/// ([TrackerSamples.load]).
Float64List? trackerTone(TrackerTone k, {int rate = 16000, double? metres, double? range}) {
  if (!TrackerSamples.ready) return null;
  if (k == TrackerTone.pulse) return _resample(TrackerSamples.knock!, 16000 / rate);
  final hz = trackerToneHz(metres, range: range);
  final near = TrackerSamples.tones.reduce((a, b) => (a.$1 - hz).abs() <= (b.$1 - hz).abs() ? a : b);
  return _resample(near.$2, hz / near.$1 * 16000 / rate);
}

/// [y] read [r] of its samples a step (over 1: higher and shorter), straight lines between them.
Float64List _resample(Float64List y, double r) {
  if ((r - 1).abs() < 1e-9) return y;
  final out = Float64List(((y.length - 1) / r).floor() + 1);
  for (var i = 0; i < out.length; i++) {
    final x = i * r, j = x.floor(), f = x - j;
    out[i] = j + 1 < y.length ? y[j] + (y[j + 1] - y[j]) * f : y[j];
  }
  return out;
}
