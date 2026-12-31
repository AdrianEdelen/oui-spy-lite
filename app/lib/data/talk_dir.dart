// Where Talk keeps what it holds, its folder talk/: TALK's recordings (overs.json and the WAVs of
// the overs kept) and the chat's (chat.json, its pictures in pics/, the conversations' photos in
// photos/, voice messages in voice/). A phone keeps it in the app's own documents, the Mac in
// ~/Documents, which is its user's alone. On Linux the documents folder is the person's own
// ~/Documents, or the home folder itself on a desktop that names no documents folder: open to
// whoever may read the home folder, and what sync tools and backups take, while a private
// conversation's messages, pictures and voice are this computer's alone. So on Linux Talk's folder
// is in the app's own data folder (~/.local/share/com.colonelpanic.ouispy.ouispy_mesh/talk), and
// the app's data folder is made the person's alone (700, as the keyring's logins are); what
// 0.2.269 to 0.2.273 kept in the documents folder's talk/ moves there once: the app's own files
// only, known by their names, anything else in that folder left where it is.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import 'public_files.dart' show appOwnDir;

Future<Directory>? _talk;

/// Talk's folder (made, and on Linux moved, once a run; asked again after a failure).
Future<Directory> talkDir() async {
  final f = _talk ??= _open();
  try {
    return await f;
  } catch (_) {
    if (identical(_talk, f)) _talk = null;
    rethrow;
  }
}

Future<Directory> _open() async {
  final docs = '${(await appOwnDir()).path}/talk';
  if (kIsWeb || !Platform.isLinux) return Directory(docs);
  try {
    return await linuxTalkDir((await getApplicationSupportDirectory()).path, docs);
  } catch (e) {
    // no data folder to be had (it always is on a desktop): where it was kept before
    debugPrint('talk: no data folder ($e): the documents folder');
    return Directory(docs);
  }
}

/// The names this app gives what it keeps in talk/: nothing else there is ever moved.
@visibleForTesting
bool talkOwn(String name, {required bool dir}) => dir
    ? const {'pics', 'photos', 'voice'}.contains(name)
    : name == 'chat.json' || name == 'overs.json' || _overWav.hasMatch(name);

/// An over kept by TALK: `yyyymmdd-hhmmss-TALKER-OVER[-N].wav` (talk.dart _keep).
final _overWav = RegExp(r'^\d{8}-\d{6}-[0-9A-Za-z]+-\d+(-\d+)?\.wav$');

/// Linux: [data]/talk, with [data] (the app's data folder) and it the person's alone, and the
/// app's own files moved into it from [old] (the documents folder's talk/). A name already in the
/// new folder stays as it is there (a folder of that name takes what it does not have yet); the
/// old folder goes once nothing is left in it.
@visibleForTesting
Future<Directory> linuxTalkDir(String data, String old) async {
  final d = Directory('$data/talk');
  await d.create(recursive: true);
  await _private(data);
  await _private(d.path);
  if (old == d.path) return d;
  try {
    final o = Directory(old);
    if (!await o.exists()) return d;
    final moved = <String>[];
    await for (final e in o.list(followLinks: false)) {
      final name = e.path.substring(e.path.lastIndexOf('/') + 1);
      if (e is Link || !talkOwn(name, dir: e is Directory)) continue;
      final to = '${d.path}/$name';
      if (await FileSystemEntity.type(to, followLinks: false) != FileSystemEntityType.notFound) {
        if (e is Directory) await _merge(e, Directory(to));
        continue;
      }
      await _move(e, to);
      moved.add(name);
    }
    if (await o.list().isEmpty) await o.delete();
    if (moved.isNotEmpty) debugPrint('talk: moved ${moved.join(', ')} from $old to ${d.path}');
  } catch (e) {
    debugPrint('talk: moving $old: $e');
  }
  return d;
}

/// [path] its owner's alone (700), when it is not already.
Future<void> _private(String path) async {
  try {
    if ((await FileStat.stat(path)).mode & 0x3F == 0) return;
    await Process.run('chmod', ['700', path]);
  } catch (_) {}
}

/// [e] to [to]: renamed, or (another file system) copied and then removed.
Future<void> _move(FileSystemEntity e, String to) async {
  try {
    await e.rename(to);
    return;
  } on FileSystemException {
    // across file systems
  }
  if (e is File) {
    await e.copy(to);
    await e.delete();
  } else if (e is Directory) {
    await Directory(to).create(recursive: true);
    await for (final c in e.list(followLinks: false)) {
      if (c is Link) continue;
      await _move(c, '$to/${c.path.substring(c.path.lastIndexOf('/') + 1)}');
    }
    await e.delete(recursive: true);
  }
}

/// What [from] has that [to] does not goes into [to]; [from] goes once it is empty.
Future<void> _merge(Directory from, Directory to) async {
  await for (final c in from.list(followLinks: false)) {
    if (c is Link) continue;
    final at = '${to.path}/${c.path.substring(c.path.lastIndexOf('/') + 1)}';
    if (await FileSystemEntity.type(at, followLinks: false) == FileSystemEntityType.notFound) await _move(c, at);
  }
  if (await from.list().isEmpty) await from.delete();
}

/// Forgets the folder found this run (tests).
@visibleForTesting
void talkDirReset() => _talk = null;
