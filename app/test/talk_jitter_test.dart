// TALK's jitter buffer (lib/data/talk.dart TalkJitter): frames in by number, out in order at the
// player's pace. It waits for two frames (or 100 ms), plays in order, gives a missing frame up
// (its stand-in: the last frame's pitch, fading) only when the player can wait no longer, drops one that comes after its turn and a
// copy, starts from the middle of an over, ends on END or 500 ms of nothing, fills again after
// running dry, keeps the delay down after a burst (the oldest go; a frame held all through a
// second goes), and wraps its numbers. Then a player run as Talk runs it, frames coming with
// jitter and in pairs as Bluetooth hands them over: nothing lost, the delay near two frames.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_codec.dart';

/// A frame whose samples say its number (seq * 10 + 1, the number taken modulo 3000).
Int16List frame(int seq, [int n = talkFrameN]) => Int16List(n)..fillRange(0, n, (seq % 3000) * 10 + 1);

int put(TalkJitter j, int seq, int now, {bool end = false, int n = talkFrameN}) => j.put(seq & 0xFFFF, end, frame(seq, n), now);

/// What comes out, as a string: A and the number for audio (A- for an END with none), L lost, W wait, E end;
/// [queued] the player's queue for each ask.
String drain(TalkJitter j, int now, int max, {int queued = 0}) {
  final s = StringBuffer();
  for (var i = 0; i < max; i++) {
    final (k, pcm) = j.get(now, queuedMs: queued);
    switch (k) {
      case JbOut.audio:
        s.write(pcm!.isEmpty ? 'A- ' : 'A${(pcm[0] - 1) ~/ 10} ');
      case JbOut.lost:
        expect(pcm!.length, j.frameN, reason: 'a lost frame takes its whole time');
        s.write('L ');
      case JbOut.wait:
        s.write('W ');
        return s.toString();
      case JbOut.end:
        s.write('E ');
        return s.toString();
    }
  }
  return s.toString();
}

void main() {
  test('in order: waits for two, then each in turn, the END last', () {
    final j = TalkJitter()..start(1000);
    put(j, 0, 1000);
    expect(drain(j, 1000, 3), 'W ', reason: 'one frame: it waits');
    put(j, 1, 1040);
    put(j, 2, 1040);
    expect(drain(j, 1040, 10, queued: 20), 'A0 A1 A2 W ');
    put(j, 3, 1120, end: true);
    expect(drain(j, 1120, 10), 'A3 E ');
    expect(j.on, isFalse);
  });

  test('or 100 ms after the first, with one', () {
    final j = TalkJitter()..start(2000);
    put(j, 0, 2000);
    expect(drain(j, 2099, 2), 'W ');
    expect(drain(j, 2100, 2), startsWith('A0 '));
  });

  test('a missing frame is given up only when the player can wait no longer; late, it is dropped', () {
    final j = TalkJitter()..start(3000);
    put(j, 0, 3000);
    put(j, 1, 3040);
    expect(drain(j, 3040, 2, queued: 0), 'A0 A1 ');
    put(j, 3, 3120); // 2 not here
    expect(drain(j, 3120, 2, queued: 40), 'W ', reason: 'the player has 40 ms: 2 may still come');
    expect(drain(j, 3150, 2, queued: 10), 'L A3 ', reason: 'it has 10: 2 is silence, 3 follows');
    expect(j.lost, 1);
    expect(put(j, 2, 3160), -1, reason: 'too late now');
    expect(j.late, 1);
  });

  test('two swapped play in order; a copy is counted and not played twice', () {
    final j = TalkJitter()..start(4000);
    put(j, 0, 4000);
    put(j, 2, 4040);
    put(j, 1, 4045);
    expect(put(j, 1, 4050), -1);
    expect(j.dups, 1);
    expect(drain(j, 4050, 8, queued: 0), 'A0 A1 A2 W ');
    put(j, 3, 4080, end: true);
    expect(drain(j, 4080, 8, queued: 0), 'A3 E ');
  });

  test('heard from the middle of an over: the first heard starts it', () {
    final j = TalkJitter()..start(5000);
    put(j, 20, 5000);
    put(j, 21, 5040);
    expect(drain(j, 5040, 3), startsWith('A20 A21 '));
  });

  test('the talker gone quiet without an END: the over ends 500 ms after the last frame', () {
    final j = TalkJitter()..start(6000);
    put(j, 0, 6000);
    put(j, 1, 6040);
    expect(drain(j, 6040, 3, queued: 40), 'A0 A1 W ');
    expect(drain(j, 6500, 1, queued: 0), 'W ');
    expect(drain(j, 6541, 1, queued: 0), 'E ');
    expect(j.timedOut, isTrue);
  });

  test('nothing came at all: over after 500 ms', () {
    final j = TalkJitter()..start(7000);
    expect(drain(j, 7400, 1), 'W ');
    expect(drain(j, 7501, 1), 'E ');
  });

  test('ran dry: it fills again before it goes on, as at the start', () {
    final j = TalkJitter()..start(8000);
    put(j, 0, 8000);
    put(j, 1, 8040);
    expect(drain(j, 8040, 2, queued: 0), 'A0 A1 ');
    expect(drain(j, 8120, 1, queued: 0), 'W ', reason: 'nothing in, the player dry');
    expect(j.playing, isFalse);
    expect(j.under, 1);
    put(j, 2, 8130);
    expect(drain(j, 8130, 1, queued: 0), 'W ', reason: 'one frame: it waits for a second');
    put(j, 3, 8170);
    expect(drain(j, 8170, 3, queued: 0), 'A2 A3 W ');
  });

  test('a burst: more than three waiting, the oldest go', () {
    final j = TalkJitter()..start(9000);
    for (var i = 0; i < 8; i++) {
      put(j, i, 9000);
    }
    expect(drain(j, 9000, 1), 'A5 ');
    expect(j.trimmed, 5);
  });

  test('frames held longer than needed all through a second: one goes, and the delay comes down', () {
    final j = TalkJitter()..start(10000);
    // two ahead all along: each turn finds one more held than it needs
    put(j, 0, 10000);
    put(j, 1, 10000);
    put(j, 2, 10000);
    var now = 10000, seq = 3;
    final out = <String>[];
    for (var k = 0; k < 30; k++) {
      out.add(drain(j, now, 1, queued: 40).trim());
      put(j, seq++, now);
      now += 40;
    }
    expect(j.trimmed, 1, reason: 'one frame shed over 1.2 s');
    expect(out.contains('A26'), isFalse, reason: 'the frame shed is not played');
  });

  test('an END with no audio after the last', () {
    final j = TalkJitter()..start(11000);
    put(j, 0, 11000);
    put(j, 1, 11040);
    put(j, 2, 11050, end: true, n: 0);
    expect(drain(j, 11050, 5), 'A0 A1 A- E ');
  });

  test('far ahead of what it holds: the ones before are given up, and it goes on', () {
    final j = TalkJitter()..start(12000);
    put(j, 0, 12000);
    put(j, 1, 12040);
    expect(put(j, 40, 12080), -2);
    put(j, 41, 12120, end: true);
    expect(drain(j, 12120, 8), contains('A40 A41 E'));
  });

  test('its numbers wrap at 65536', () {
    final j = TalkJitter()..start(13000);
    put(j, 65534, 13000);
    put(j, 65535, 13040);
    expect(drain(j, 13040, 8), 'A2534 A2535 W ', reason: '65534 and 65535 (2534 and 2535 modulo 3000)');
    put(j, 0, 13080);
    put(j, 1, 13120, end: true);
    expect(drain(j, 13120, 8), 'A0 A1 E ', reason: 'then 0 and 1');
  });

  test('the player as Talk runs it: frames with jitter, in pairs over Bluetooth, none lost, the delay near two frames', () {
    final rnd = math.Random(7);
    // 250 frames (10 s), each sent at 40 ms; arriving with up to 30 ms of jitter, and every few
    // frames two together (a Bluetooth connection event carrying both)
    final arrive = <int>[];
    for (var k = 0; k < 250; k++) {
      var a = 40 * k + rnd.nextInt(30);
      if (k % 5 == 1) a = math.max(a, 40 * (k + 1)); // held, and comes with the next
      arrive.add(a);
    }
    final j = TalkJitter()..start(arrive.first);
    var until = 0.0, next = 0, ended = false, lost = 0;
    final playedAt = <int, int>{}; // seq -> when it began to play
    for (var now = 0; now < 40 * 260 && !ended; now += 10) {
      while (next < arrive.length && arrive[next] <= now) {
        j.put(next, next == arrive.length - 1, frame(next), now);
        next++;
      }
      for (var i = 0; i < 8; i++) {
        final queued = math.max(0, (until - now).ceil());
        if (queued > Talk.aheadMs - talkFrameMs) break;
        final (k, pcm) = j.get(now, queuedMs: queued);
        if (k == JbOut.end) {
          ended = true;
          break;
        }
        if (k == JbOut.wait) break;
        if (k == JbOut.lost) lost++;
        final start = math.max(until, now.toDouble());
        if (k == JbOut.audio) playedAt[(pcm![0] - 1) ~/ 10] = start.round();
        until = start + pcm!.length / 8;
      }
    }
    expect(ended, isTrue);
    expect(lost, 0, reason: 'jitter within the buffer costs nothing');
    expect(j.late, 0);
    final delays = [for (final e in playedAt.entries) e.value - arrive[e.key]];
    final mean = delays.reduce((a, b) => a + b) / delays.length;
    expect(playedAt.length + j.trimmed, 250);
    expect(mean, lessThan(100), reason: 'the mean delay from a frame coming to it playing: ${mean.toStringAsFixed(1)} ms');
  });

  test('a lost frame is filled by its stand-in, the last frame\'s pitch fading, not a hole of silence', () {
    Int16List tone(int seq) => Int16List.fromList([for (var i = 0; i < talkFrameN; i++) (6000 * math.sin(2 * math.pi * 250 * (seq * talkFrameN + i) / talkRate)).round()]);
    final j = TalkJitter()..start(0);
    j.put(0, false, tone(0), 0);
    j.put(1, false, tone(1), 0);
    final outs = [j.get(40), j.get(40)];
    j.put(3, false, tone(3), 120); // the third lost on the way
    outs.addAll([j.get(120), j.get(120)]);
    expect([for (final o in outs) o.$1], [JbOut.audio, JbOut.audio, JbOut.lost, JbOut.audio]);
    expect(outs[2].$2!.any((v) => v.abs() > 1000), isTrue, reason: 'its time filled with voice-like sound');
    expect(j.lost, 1);
  });
}
