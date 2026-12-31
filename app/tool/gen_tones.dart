import 'dart:io';

import 'package:ouispy_mesh/data/tones.dart';

void main() {
  final dir = Directory('android/app/src/main/res/raw');
  if (!dir.existsSync()) dir.createSync(recursive: true);
  var count = 0;
  for (final s in Sfx.values) {
    final notes = tunes[s]!;
    for (final v in volumes) {
      final path = '${dir.path}/${toneName(s, v)}.wav';
      File(path).writeAsBytesSync(toneWav(notes, v));
      count++;
    }
  }
  stdout.writeln('Generated $count WAV files in ${dir.path}');
}
