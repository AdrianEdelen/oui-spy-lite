// A file written whole or not at all. A car's radio loses its power at any moment, and a disk fills up: one
// written over itself was then half of the new and nothing of the old.
import 'dart:io';

/// [say] (text or bytes) in [f]: beside it first and onto the disk to its end, then in its place. What was
/// there stays when that fails.
Future<void> writeWhole(File f, Object say) async {
  final t = File('${f.path}.tmp');
  say is String ? await t.writeAsString(say, flush: true) : await t.writeAsBytes(say as List<int>, flush: true);
  await t.rename(f.path);
}
