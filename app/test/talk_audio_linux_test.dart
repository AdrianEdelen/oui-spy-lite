// TALK's speaker and microphone on Linux (lib/data/talk_audio_linux.dart): the system's own
// player and recorder through a pipe, 16 kHz mono s16le. Here shell commands stand in for them
// (pw-cat, pacat, aplay; pw-cat --record, parec, arecord): the samples go in and come out whole
// and in order, one that quits at once gives way to the next, none there is a no.
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/talk_audio_linux.dart';

Int16List _ramp(int n, int from) => Int16List.fromList([for (var i = 0; i < n; i++) ((from + i * 97) % 65536) - 32768]);

void main() {
  late Directory dir;
  setUp(() => dir = Directory.systemTemp.createTempSync('talk_audio_linux'));
  tearDown(() => dir.deleteSync(recursive: true));

  test('the speaker: samples go to the first player that keeps running, whole and in order; the ms queued counted', () async {
    final out = '${dir.path}/played.raw';
    var t = 1000.0; // the clock the queue is counted on, ms
    final a = LinuxTalkAudio(
      players: [
        ('no-such-player-here', []), // not installed
        ('/bin/sh', ['-c', 'exit 3']), // no sound server: it quits at once
        ('/bin/sh', ['-c', 'cat > "\$OUT"']),
      ],
      settle: const Duration(milliseconds: 200),
      env: {'OUT': out},
      nowMs: () => t,
    );
    expect(await a.playStart(), isTrue);
    final f1 = _ramp(640, 1), f2 = _ramp(640, 2), f3 = _ramp(320, 3), f4 = _ramp(640, 4), f5 = _ramp(640, 5);
    expect(a.play(f1), 40, reason: '640 samples at 16 kHz: 40 ms');
    expect(a.play(f2), 80);
    expect(a.play(f3), 100);
    t += 90;
    expect(a.play(f4), 50, reason: '90 ms played of the 100 queued, 40 more');
    t += 500;
    expect(a.play(f5), 40, reason: 'all played meanwhile: from now');
    await Future<void>.delayed(const Duration(milliseconds: 300));
    await a.playStop();
    expect(File(out).readAsBytesSync(), [for (final f in [f1, f2, f3, f4, f5]) ...LinuxTalkAudio.bytesOf(f)]);
    expect(a.play(f1), 0, reason: 'stopped: nothing plays');
  });

  test('what plays while the speaker starts is not lost, nor what went to one that quit', () async {
    final out = '${dir.path}/played.raw';
    final a = LinuxTalkAudio(
      players: [
        ('/bin/sh', ['-c', 'sleep 0.1; exit 3']), // took the first samples, then quit
        ('/bin/sh', ['-c', 'cat > "\$OUT"']),
      ],
      settle: const Duration(milliseconds: 300),
      env: {'OUT': out},
    );
    final f1 = _ramp(320, 4), f2 = _ramp(320, 5), f3 = _ramp(320, 6);
    final started = a.playStart();
    await Future<void>.delayed(const Duration(milliseconds: 50));
    a.play(f1);
    a.play(f2);
    expect(await started, isTrue);
    a.play(f3);
    await Future<void>.delayed(const Duration(milliseconds: 300));
    await a.playStop();
    expect(File(out).readAsBytesSync(), [...LinuxTalkAudio.bytesOf(f1), ...LinuxTalkAudio.bytesOf(f2), ...LinuxTalkAudio.bytesOf(f3)]);
  });

  test('stopped while it starts: off, and a new start starts afresh', () async {
    final out = '${dir.path}/played.raw';
    final a = LinuxTalkAudio(players: [('/bin/sh', ['-c', 'cat > "\$OUT"'])], settle: const Duration(milliseconds: 200), env: {'OUT': out});
    final first = a.playStart();
    await a.playStop();
    expect(await first, isFalse);
    expect(a.play(_ramp(320, 8)), 0, reason: 'off');
    expect(await a.playStart(), isTrue);
    final f = _ramp(320, 9);
    a.play(f);
    await Future<void>.delayed(const Duration(milliseconds: 300));
    await a.playStop();
    expect(File(out).readAsBytesSync(), LinuxTalkAudio.bytesOf(f));
  });

  test('no player at all: the speaker does not start', () async {
    final a = LinuxTalkAudio(players: [('no-such-player-here', []), ('/bin/sh', ['-c', 'exit 1'])], settle: const Duration(milliseconds: 100));
    expect(await a.playStart(), isFalse);
  });

  test('the microphone: its samples come whole and in order, half a sample kept for the read after; stopped, it is off', () async {
    final want = _ramp(500, 7);
    final raw = File('${dir.path}/mic.raw')..writeAsBytesSync([...LinuxTalkAudio.bytesOf(want), 0x55]);
    final a = LinuxTalkAudio(
      // three bytes (a sample and a half), a pause, the rest, then on as a microphone stays
      recorders: [('/bin/sh', ['-c', 'head -c 3 "\$IN"; sleep 0.2; tail -c +4 "\$IN"; sleep 30'])],
      settle: const Duration(milliseconds: 100),
      env: {'IN': raw.path},
    );
    expect(a.micAllowed(), isTrue);
    final got = <int>[];
    var chunks = 0;
    expect(
      await a.micStart((pcm) {
        chunks++;
        got.addAll(pcm);
      }),
      isTrue,
    );
    for (var i = 0; i < 100 && got.length < want.length; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
    expect(got, want, reason: 'every sample, none split');
    expect(chunks, greaterThanOrEqualTo(2));
    await a.micStop();
    expect(await a.micStart((_) {}), isTrue, reason: 'again after a stop');
    await a.micStop();
  });

  test('no recorder: the microphone is not allowed and does not start (stdbuf alone is none)', () async {
    final a = LinuxTalkAudio(recorders: [('no-such-recorder-here', []), ('stdbuf', ['-o0', 'no-such-recorder-here'])], settle: const Duration(milliseconds: 100), env: {'PATH': '/usr/bin:/bin'});
    expect(a.micAllowed(), isFalse);
    expect(await a.micStart((_) {}), isFalse);
  });

  test('the commands: 16 kHz mono 16-bit (any rate asked), the streams named for the app, PipeWire then PulseAudio then ALSA', () {
    expect([for (final c in LinuxTalkAudio.defaultPlayers) c.$1], ['pw-cat', 'pacat', 'aplay']);
    // pw-cat's stdout unbuffered (else 256 ms of voice at a time), plain pw-cat last
    expect([for (final c in LinuxTalkAudio.defaultRecorders) c.$1], ['stdbuf', 'parec', 'arecord', 'pw-cat']);
    expect(LinuxTalkAudio.defaultRecorders.first.$2.take(2), ['-o0', 'pw-cat']);
    for (final (cmd, args) in [...LinuxTalkAudio.defaultPlayers, ...LinuxTalkAudio.defaultRecorders]) {
      final all = args.join(' ');
      expect(all, contains('16000'), reason: cmd);
      expect(all, anyOf(contains('--channels 1'), contains('--channels=1'), contains('-c 1')), reason: cmd);
      expect(all, anyOf(contains('s16'), contains('S16_LE')), reason: cmd);
      if (cmd != 'aplay' && cmd != 'arecord') expect(all, contains('OUI SPY'), reason: cmd);
    }
    for (final (cmd, args) in [...LinuxTalkAudio.playersAt(8000), ...LinuxTalkAudio.recordersAt(8000)]) {
      expect(args.join(' '), allOf(contains('8000'), isNot(contains('16000'))), reason: '$cmd at 8 kHz');
    }
  });
}
