// The alert tones on a desktop: the jingles the phone plays (tones.dart, the Tab5's), at the
// same five volumes, and the find-it beep. Flutter has no audio player of its own and the app
// carries no audio package; a phone plays them as notification-channel sounds (sounds.dart). A
// desktop plays the same WAVs through the system's own player: afplay on the Mac, and on Linux
// the first of pw-play (PipeWire), paplay (PulseAudio) and aplay (ALSA) that is there. The WAVs
// are made once, from tones.dart, into the app's own folder.
import 'dart:async';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import 'tones.dart';

class DeskAudio {
  DeskAudio._();
  static final I = DeskAudio._();

  /// The find-it beep: one short high pip (the phone's is the system click).
  static const click = [(2637, 22)];

  Directory? _dir;
  (String, List<String>)? _player; // the command and its arguments before the file
  bool _looked = false;

  /// The player on this computer, or null when there is none.
  Future<(String, List<String>)?> player() async {
    if (_looked) return _player;
    _looked = true;
    if (Platform.isMacOS) {
      if (await File('/usr/bin/afplay').exists()) _player = ('/usr/bin/afplay', const []);
    } else if (Platform.isLinux) {
      final path = (Platform.environment['PATH'] ?? '/usr/bin:/bin').split(':');
      for (final (cmd, args) in const [('pw-play', <String>[]), ('paplay', <String>[]), ('aplay', ['-q'])]) {
        final at = path.map((d) => '$d/$cmd').where((f) => File(f).existsSync()).firstOrNull;
        if (at != null) {
          _player = (at, args);
          break;
        }
      }
    }
    if (_player == null) debugPrint('desk audio: no player found, alerts are silent');
    return _player;
  }

  /// The file for [name], made from [make] the first time it is wanted.
  Future<File?> _wav(String name, Uint8List Function() make) async {
    try {
      final d = _dir ??= Directory('${(await getApplicationSupportDirectory()).path}/tones');
      final f = File('${d.path}/$name.wav');
      if (!await f.exists()) {
        await d.create(recursive: true);
        final tmp = File('${f.path}.tmp');
        await tmp.writeAsBytes(make(), flush: true);
        await tmp.rename(f.path);
      }
      return f;
    } catch (_) {
      return null;
    }
  }

  /// Plays [e]'s tone at [vol] (snapped to the five volumes the phone has).
  Future<void> play(Sfx e, int vol) async {
    final v = snapVolume(vol);
    final f = await _wav(toneName(e, v), () => toneWav(tunes[e]!, v));
    if (f != null) await _run(f);
  }

  /// The find-it beep at [vol].
  Future<void> beep(int vol) async {
    final v = snapVolume(vol);
    final f = await _wav('click_$v', () => toneWav(click, v));
    if (f != null) await _run(f);
  }

  Future<void> _run(File f) async {
    final p = await player();
    if (p == null) return;
    try {
      await Process.start(p.$1, [...p.$2, f.path], mode: ProcessStartMode.detached);
    } catch (_) {}
  }
}
