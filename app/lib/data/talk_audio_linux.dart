// TALK's speaker and microphone on Linux (talk_audio.dart: Android's and the Mac's are native).
// The app carries no audio package and the Linux runner nothing for it: the system's own tools
// stream the voice, mono 16-bit little-endian at the rate asked (16 kHz), through a pipe, as the alert tones play
// (desk_audio.dart):
//   the speaker     the first of pw-cat (PipeWire), pacat (PulseAudio, or PipeWire's) and aplay
//                   (ALSA) that keeps running, the samples on its stdin;
//   the microphone  the first of pw-cat --record, parec and arecord, the samples on its stdout,
//                   handed on as they come (about 20 ms at a time: pw-cat runs under stdbuf -o0,
//                   else it writes 4 KB at a time, 256 ms of voice in bursts).
// One that quits at once (pw-cat with no PipeWire running, pacat with no sound server) gives way
// to the next. The streams are named OUI SPY / TALK, in the phone's role, so the desktop's sound
// settings list them by the app. A desktop asks nothing before an app hears its microphone (a
// sandboxed app asks through its portal; this one is not sandboxed): the microphone is allowed
// when a recorder is there.
import 'dart:async';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';

import 'talk_codec.dart' show talkAudioRate;

/// A command and its arguments.
typedef TalkCmd = (String, List<String>);

class LinuxTalkAudio {
  LinuxTalkAudio({List<TalkCmd>? players, List<TalkCmd>? recorders, this.settle = const Duration(milliseconds: 300), Map<String, String>? env, double Function()? nowMs})
    : _players = players,
      _recorders = recorders,
      _env = env,
      _nowMs = nowMs;

  /// The clock the speaker's queue is counted on, in ms (a test's own; else a stopwatch).
  final double Function()? _nowMs;

  /// The speakers to try, in order (a test's own; else [playersAt] the rate): each plays mono
  /// s16le from its stdin.
  final List<TalkCmd>? _players;

  /// The microphones to try, in order (a test's own; else [recordersAt] the rate): each writes
  /// mono s16le to its stdout.
  final List<TalkCmd>? _recorders;
  List<TalkCmd> players([int rate = talkAudioRate]) => _players ?? playersAt(rate);
  List<TalkCmd> recorders([int rate = talkAudioRate]) => _recorders ?? recordersAt(rate);

  /// How long one must keep running to count as started.
  final Duration settle;

  /// PATH to look in (a test's own; else this process's).
  final Map<String, String>? _env;

  static const _props = '{ application.name = "OUI SPY" media.name = "TALK" application.icon-name = "com.colonelpanic.ouispy.ouispy_mesh" }';
  static const _pa = ['--client-name=OUI SPY', '--stream-name=TALK', '--property=media.role=phone', '--property=application.icon_name=com.colonelpanic.ouispy.ouispy_mesh'];

  /// The players at [rate]: PipeWire, then PulseAudio (or PipeWire's), then ALSA.
  static List<TalkCmd> playersAt(int rate) => [
    ('pw-cat', ['--playback', '--rate', '$rate', '--channels', '1', '--format', 's16', '--latency', '40ms', '--media-role', 'Communication', '-P', _props, '-']),
    ('pacat', ['--playback', '--raw', '--rate=$rate', '--channels=1', '--format=s16le', '--latency-msec=40', ..._pa]),
    ('aplay', ['-q', '-t', 'raw', '-f', 'S16_LE', '-r', '$rate', '-c', '1', '--period-time=20000', '--buffer-time=120000', '-']),
  ];

  static List<String> _pwRecord(int rate) => ['--record', '--rate', '$rate', '--channels', '1', '--format', 's16', '--latency', '20ms', '--media-role', 'Communication', '-P', _props, '-'];

  /// The recorders at [rate]: pw-cat unbuffered (stdbuf), parec, arecord, pw-cat in bursts.
  static List<TalkCmd> recordersAt(int rate) => [
    ('stdbuf', ['-o0', 'pw-cat', ..._pwRecord(rate)]),
    ('parec', ['--raw', '--rate=$rate', '--channels=1', '--format=s16le', '--latency-msec=20', ..._pa]),
    ('arecord', ['-q', '-t', 'raw', '-f', 'S16_LE', '-r', '$rate', '-c', '1', '--period-time=20000', '--buffer-time=80000', '-']),
    ('pw-cat', _pwRecord(rate)), // where there is no stdbuf: in bursts, but heard
  ];

  /// The commands at the app's rate ([talkAudioRate]).
  static final defaultPlayers = playersAt(talkAudioRate), defaultRecorders = recordersAt(talkAudioRate);

  /// [c] can run here: its command on PATH (and, under stdbuf, the one it runs).
  bool there(TalkCmd c) => which(c.$1) != null && (c.$1 != 'stdbuf' || which(c.$2[1]) != null);

  /// [cmd]'s path on PATH, or null when it is not there.
  String? which(String cmd) {
    if (cmd.contains('/')) return File(cmd).existsSync() ? cmd : null;
    final path = ((_env ?? Platform.environment)['PATH'] ?? '/usr/bin:/bin').split(':');
    for (final d in path) {
      if (d.isEmpty) continue;
      if (File('$d/$cmd').existsSync()) return '$d/$cmd';
    }
    return null;
  }

  /// The first of [cmds] that keeps running, [onOut] reading its stdout from the start; null
  /// when none does.
  Future<Process?> _start(List<TalkCmd> cmds, void Function(Process p) onOut, String what) async {
    for (final (cmd, args) in cmds) {
      final at = which(cmd);
      if (at == null || !there((cmd, args))) continue;
      final Process p;
      try {
        p = await Process.start(at, args, environment: _env);
      } catch (e) {
        debugPrint('talk: $cmd did not start: $e');
        continue;
      }
      onOut(p);
      final err = <int>[];
      p.stderr.listen((d) => err.addAll(d.take(math.max(0, 600 - err.length))), onError: (_) {});
      int? quit;
      unawaited(p.exitCode.then((c) => quit = c));
      await Future.any<Object?>([p.exitCode, Future<void>.delayed(settle)]);
      if (quit == null) return p;
      debugPrint('talk: no $what from $cmd (it quit, $quit): ${String.fromCharCodes(err).trim()}');
    }
    return null;
  }

  // ------------------------------------------------------------ the speaker

  Process? _player; // the player that kept running
  Process? _trying; // one just started, not yet known to keep running
  BytesBuilder? _early; // all played since the start, while no player is known to keep running
  Future<bool>? _starting;
  int _playN = 0; // which start is the current one (a stop ends it)
  final _clock = Stopwatch()..start();
  double _until = 0; // when what was written ends, on [_clock] (ms)

  int _playRate = talkAudioRate;

  /// The speaker on at [rate]; false when no player keeps running. What is played while it starts
  /// is kept and goes to the player that does.
  Future<bool> playStart({int rate = talkAudioRate}) async {
    if (rate != _playRate && (_player != null || _starting != null)) await playStop(); // (another rate: started again)
    _playRate = rate;
    if (_player != null) return true;
    return _starting ??= _begin(++_playN);
  }

  Future<bool> _begin(int n) async {
    _early = BytesBuilder();
    _until = 0;
    final p = await _start(players(_playRate), (p) {
      p.stdout.listen((_) {}, onError: (_) {});
      p.stdin.done.catchError((Object _) {}); // the pipe goes with the player: nothing to say
      if (n != _playN) return;
      _trying = p;
      final e = _early;
      if (e != null && e.length > 0) {
        try {
          p.stdin.add(e.toBytes());
        } catch (_) {}
      }
    }, 'speaker');
    if (n != _playN) {
      p?.kill(); // stopped meanwhile
      return false;
    }
    _starting = null;
    _trying = null;
    _early = null;
    if (p == null) return false;
    _player = p;
    unawaited(
      p.exitCode.then((_) {
        if (identical(_player, p)) _player = null;
      }),
    );
    return true;
  }

  /// [pcm] after what was played before; the ms still to play, as written against the clock.
  int play(Int16List pcm) {
    final p = _player ?? _trying;
    final e = _early;
    if (pcm.isEmpty || (p == null && e == null)) return 0;
    final b = bytesOf(pcm);
    e?.add(b);
    if (p != null) {
      try {
        p.stdin.add(b);
      } catch (_) {}
    }
    final now = _nowMs?.call() ?? _clock.elapsedMicroseconds / 1000;
    _until = math.max(_until, now) + pcm.length * 1000 / _playRate;
    return (_until - now).round();
  }

  /// The speaker off, what was queued dropped.
  Future<void> playStop() async {
    _playN++;
    _starting = null;
    _early = null;
    final p = _player ?? _trying;
    _player = _trying = null;
    if (p == null) return;
    p.kill();
    try {
      await p.stdin.close();
    } catch (_) {}
  }

  // ------------------------------------------------------------ the microphone

  Process? _rec;
  int _recN = 0; // which start the samples coming are of
  int? _odd; // a byte of half a sample, left from the read before

  /// A recorder is there: nothing else asks on a desktop.
  bool micAllowed() => recorders().any(there);

  /// The microphone on at [rate], its samples to [onPcm] as they come; false when no recorder
  /// keeps running.
  Future<bool> micStart(void Function(Int16List pcm) onPcm, {int rate = talkAudioRate}) async {
    await micStop();
    final n = ++_recN;
    _odd = null;
    final p = await _start(recorders(rate), (p) {
      p.stdout.listen((d) {
        if (n != _recN) return;
        final pcm = _take(d);
        if (pcm.isNotEmpty) onPcm(pcm);
      }, onError: (_) {});
    }, 'microphone');
    if (p == null || n != _recN) {
      p?.kill();
      return false;
    }
    _rec = p;
    unawaited(
      p.exitCode.then((_) {
        if (identical(_rec, p)) _rec = null;
      }),
    );
    return true;
  }

  Future<void> micStop() async {
    _recN++;
    final p = _rec;
    _rec = null;
    p?.kill();
  }

  /// [d]'s whole samples, with the byte of half a sample from the read before.
  Int16List _take(List<int> d) {
    final b = BytesBuilder(copy: false);
    final odd = _odd;
    if (odd != null) b.addByte(odd);
    b.add(d);
    final all = b.takeBytes();
    _odd = all.length.isOdd ? all.last : null;
    return samplesOf(Uint8List.sublistView(all, 0, all.length & ~1));
  }

  @visibleForTesting
  static Uint8List bytesOf(Int16List pcm) {
    final b = ByteData(pcm.length * 2);
    for (var i = 0; i < pcm.length; i++) {
      b.setInt16(2 * i, pcm[i], Endian.little);
    }
    return b.buffer.asUint8List();
  }

  @visibleForTesting
  static Int16List samplesOf(Uint8List d) {
    final b = ByteData.sublistView(d);
    final out = Int16List(d.length ~/ 2);
    for (var i = 0; i < out.length; i++) {
      out[i] = b.getInt16(2 * i, Endian.little);
    }
    return out;
  }
}
