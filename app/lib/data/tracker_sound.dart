// The motion tracker's sound (views/motion_tracker.dart): its beat kept here on the speaker's own clock,
// so it holds time whatever the frames do. A knock every [knockEvery] s, whoever is there; while someone
// is, the contact tone, from the knock after they came, at the nearest's pitch and as often as they are
// close, over the radar's own range (trackerToneHz, trackerToneEvery): slow and low at its edge, every
// [toneEvery] s as the user's reference has it, quickening to every knock and climbing inside half a
// metre. The Recon's buzzer keeps the same beat (firmware tracker_core.c tracker_beat). Its samples are the reference's own (tracker_tones.dart). A notification's sound cannot beat
// twice a second, so these play through the app's own speaker, TALK's (talk_audio.dart): on Android,
// an iPhone, the Mac and Linux; elsewhere the tracker is silent. Mixed here a few tens of ms ahead of the speaker,
// so a tone and a knock that meet play over each other.
//
// Only while a tracker is on view (it holds the sound) and the Sound page lets it: All sounds and
// Motion tracker on, Silence all off. Never over TALK: while TALK has the speaker the tracker is
// quiet, and it never stops the speaker under TALK.
import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart' show visibleForTesting;

import '../main.dart';
import 'talk.dart';
import 'talk_audio.dart';
import 'talk_codec.dart' show talkAudioRate;
import 'tracker_tones.dart';

class TrackerSound {
  TrackerSound();
  static final I = TrackerSound();

  /// What it plays: so far ahead of the speaker (s).
  static const lead = 0.06;

  /// The speaker (a test sets its own).
  TalkAudio audio = TalkAudio.I;

  /// The Sound page lets it play: All sounds and Motion tracker on, Silence all off.
  bool Function() allowed = () => App.ready && App.I.s.alertSound && App.I.s.sndMotion && !App.I.m.muteAll;

  /// TALK has the speaker.
  bool Function() talking = () => Talk.I.speakerOn;

  /// Its volume, 0 to 1: the Sound page's.
  double Function() volume = () => App.ready ? App.I.s.volume.clamp(0, 100) / 100 : 0.8;

  /// A clock (s) that only goes forward.
  double Function() clock = () => _sw.elapsedMicroseconds / 1e6;
  static final _sw = Stopwatch()..start();

  int _holds = 0;
  bool _started = false;
  double _failedAt = -1e9;
  int _sent = 0; // samples handed to the speaker, counted on [clock]
  final _voices = <(int, Float64List)>[]; // each sound playing: its first sample, its samples
  final _pcm = <int, Float64List>{}; // the knock (-1), and the tone by its pitch (5 Hz steps)

  /// The beat: a knock every [knockEvery] s; the contact tone every [toneEvery] s at the edge of the
  /// radar's range, oftener the closer ([trackerToneEvery]).
  static const knockEvery = 0.7045, toneEvery = 1.415;
  int? _k0, _tCur, _tNext; // the beat's first knock, the tone begun last, the next (samples on [clock])
  int _kn = 0; // the next knock not yet placed
  double? _metres, _range; // the nearest's now, and how far the radar sees

  /// What [beat] placed, at which sample: the last 64 (kept in a debug build only, for a test).
  @visibleForTesting
  final placed = <(int, TrackerTone)>[];

  /// A tracker is on view: it may sound.
  void hold() => _holds++;

  /// A tracker went out of view; with none on view, quiet, and the speaker off (unless TALK has it).
  void release() {
    if (_holds > 0) _holds--;
    if (_holds > 0) return;
    _voices.clear();
    _k0 = _tCur = _tNext = null;
    if (_started && !talking()) unawaited(audio.playStop());
    _started = false;
  }

  /// The speaker is on for the tracker now.
  bool get speaking => _started;

  int _now() => (clock() * talkAudioRate).floor();

  /// From the tracker on view that sounds, each frame: someone there now or not, the nearest [metres]
  /// off a radar that sees [range] out. The beat's knocks and tones go in at their own samples, up to a
  /// little past what is sent; each tone, as it begins, sets when the next comes by how close they are
  /// then, its pitch by how close they are as it goes in.
  void beat({required bool contact, double? metres, double? range}) {
    if (_holds == 0 || !audio.supported) return;
    if (!allowed() || talking()) {
      _voices.clear();
      _k0 = _tCur = _tNext = null;
      return;
    }
    unawaited(TrackerSamples.load());
    final now = _now();
    if (_voices.isEmpty) _sent = math.max(_sent, now);
    if (_k0 == null) {
      _k0 = math.max(_sent, now);
      _kn = 0;
    }
    if (!contact) {
      _tCur = _tNext = null;
    } else {
      _metres = metres;
      _range = range;
      if (_tCur == null && _tNext == null) _tNext = _knock(_kn); // its round starts on the next knock
      // as a tone begins it sets when the next comes, by how close they are then (the Recon's the same)
      final cur = _tCur;
      if (cur != null && _tNext == null && now >= cur) {
        _tNext = cur + (trackerToneEvery(_metres, range: _range) * talkAudioRate).round();
      }
    }
    final ahead = math.max(_sent, now) + ((lead + 0.05) * talkAudioRate).round();
    while (_knock(_kn) < ahead) {
      _place(_knock(_kn++), TrackerTone.pulse);
    }
    final next = _tNext;
    if (next != null && next < ahead) {
      _place(next, TrackerTone.ping);
      _tCur = next;
      _tNext = null;
    }
    pump();
  }

  int _knock(int n) => _k0! + (n * knockEvery * talkAudioRate).round();

  /// [k] at sample [at] (nothing while its samples are still being read).
  void _place(int at, TrackerTone k) {
    final key = k == TrackerTone.pulse ? -1 : (trackerToneHz(_metres, range: _range) / 5).round();
    var pcm = _pcm[key];
    if (pcm == null) {
      final t = trackerTone(k, rate: talkAudioRate, metres: _metres, range: _range);
      if (t == null) return;
      pcm = _pcm[key] = t;
    }
    _voices.add((at, pcm));
    assert(() {
      placed.add((at, k));
      if (placed.length > 64) placed.removeAt(0);
      return true;
    }());
  }

  /// Seconds since the beat's last knock (the wave goes out on it); null before its first.
  double? sinceKnock() {
    final k0 = _k0, now = _now();
    if (k0 == null || now < k0) return null;
    final n = ((now - k0) / (knockEvery * talkAudioRate)).floor();
    return (now - _knock(n)) / talkAudioRate;
  }

  /// What is due goes to the speaker, [lead] ahead: each frame while a tracker is on view. While the
  /// beat runs it streams on, silence and all, so the speaker's queue never runs dry and each sound
  /// plays at its own sample (sent only with sound in it, each would start as it came, up to a frame
  /// off its beat).
  void pump() {
    if (_voices.isEmpty && _k0 == null) return;
    if (_holds == 0 || !allowed() || talking()) {
      _voices.clear();
      return;
    }
    final now = _now();
    if (_sent < now) _sent = now; // behind (the app was held up): what was due then is gone
    final until = now + (lead * talkAudioRate).round();
    if (until <= _sent) return;
    final n = until - _sent, mix = Float64List(n);
    var any = false;
    for (final (at, v) in _voices) {
      final a = math.max(at, _sent), b = math.min(at + v.length, until);
      for (var i = a; i < b; i++) {
        mix[i - _sent] += v[i - at];
        any = true;
      }
    }
    _sent = until;
    _voices.removeWhere((v) => v.$1 + v.$2.length <= _sent);
    if (!any && _k0 == null) return;
    // a soft top: a knock's clicks on a tone's peak bend over 0.8 instead of clipping
    final g = volume(), out = Int16List(n);
    for (var i = 0; i < n; i++) {
      var v = mix[i] * g;
      final a = v.abs();
      if (a > 0.8) v = v.sign * (0.8 + 0.2 * _tanh((a - 0.8) / 0.2));
      out[i] = (v * 32767).round().clamp(-32768, 32767);
    }
    _send(out);
  }

  void _send(Int16List pcm) {
    if (!_started) {
      // a speaker that would not start is asked again after a while, not each beat
      if (clock() - _failedAt < 10) return;
      _started = true;
      unawaited(
        audio.playStart().then((ok) {
          if (!ok) {
            _started = false;
            _failedAt = clock();
          }
        }),
      );
    }
    // nothing queued after a sound went: the speaker went off under it (TALK let it go), started
    // again with the next
    unawaited(audio.play(pcm).then((q) {
      if (q <= 0) _started = false;
    }));
  }
}

double _tanh(double x) {
  final e = math.exp(-2 * x.abs());
  return x.sign * (1 - e) / (1 + e);
}
