// Talk's folder on Linux (data/talk_dir.dart): the app's own data folder, the person's alone, and
// what 0.2.269 to 0.2.273 kept in the documents folder's talk/ moved there once, the app's own files
// only.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/talk_dir.dart';

void main() {
  late Directory tmp;
  late String data, docs;

  setUp(() {
    tmp = Directory.systemTemp.createTempSync('talkdir');
    data = '${tmp.path}/share/com.colonelpanic.ouispy.ouispy_mesh';
    docs = '${tmp.path}/Documents/talk';
  });
  tearDown(() => tmp.deleteSync(recursive: true));

  void put(String path, String body) => (File(path)..createSync(recursive: true)).writeAsStringSync(body);
  String? read(String path) => File(path).existsSync() ? File(path).readAsStringSync() : null;
  int mode(String path) => FileStat.statSync(path).mode & 0x1FF;

  test("the app's own names, and nothing else", () {
    for (final n in ['chat.json', 'overs.json', '20261129-110122-1F2E3D-6.wav', '20261129-110122-talk-12-2.wav']) {
      expect(talkOwn(n, dir: false), isTrue, reason: n);
    }
    for (final n in ['notes.txt', 'song.wav', 'chat.json.bak', 'overs.json.tmp', 'pics']) {
      expect(talkOwn(n, dir: false), isFalse, reason: n);
    }
    for (final n in ['pics', 'photos', 'voice']) {
      expect(talkOwn(n, dir: true), isTrue, reason: n);
    }
    expect(talkOwn('mine', dir: true), isFalse);
    expect(talkOwn('chat.json', dir: true), isFalse, reason: 'a folder by a file\'s name is not the app\'s');
  });

  test("the app's files move into its data folder, made yours alone; anything else stays", () async {
    put('$docs/chat.json', '{"msgs":[]}');
    put('$docs/overs.json', '[]');
    put('$docs/20261129-110122-1F2E3D-6.wav', 'RIFF over');
    put('$docs/pics/1F2E3D-12.jpg', 'jpeg');
    put('$docs/photos/g6A11F0-2.jpg', 'photo');
    put('$docs/voice/1F2E3D-20261129-110122-6-60013.wav', 'RIFF voice');
    put('$docs/notes.txt', 'mine');
    put('$docs/mine/a.txt', 'mine too');
    final d = await linuxTalkDir(data, docs);
    expect(d.path, '$data/talk');
    for (final f in ['chat.json', 'overs.json', '20261129-110122-1F2E3D-6.wav', 'pics/1F2E3D-12.jpg', 'photos/g6A11F0-2.jpg', 'voice/1F2E3D-20261129-110122-6-60013.wav']) {
      expect(File('${d.path}/$f').existsSync(), isTrue, reason: '$f moved');
      expect(File('$docs/$f').existsSync(), isFalse, reason: '$f gone from the documents folder');
    }
    expect(read('${d.path}/chat.json'), '{"msgs":[]}');
    expect(read('$docs/notes.txt'), 'mine', reason: 'not the app\'s: left where it is');
    expect(read('$docs/mine/a.txt'), 'mine too');
    expect(mode(data), 0x1C0, reason: "the app's data folder: 700");
    expect(mode(d.path), 0x1C0, reason: 'talk/: 700');
  });

  test('the documents folder goes once nothing is left in it; a second run finds nothing to move', () async {
    put('$docs/chat.json', '{"msgs":[1]}');
    put('$docs/voice/a-1.wav', 'RIFF');
    await linuxTalkDir(data, docs);
    expect(Directory(docs).existsSync(), isFalse);
    expect(read('$data/talk/chat.json'), '{"msgs":[1]}');
    put('$data/talk/chat.json', '{"msgs":[1,2]}'); // used since
    final again = await linuxTalkDir(data, docs);
    expect(read('${again.path}/chat.json'), '{"msgs":[1,2]}');
  });

  test("a name the new folder has already stays as it is there; a folder takes what it lacks", () async {
    put('$data/talk/chat.json', 'newer');
    put('$data/talk/pics/b.jpg', 'b');
    put('$docs/chat.json', 'older');
    put('$docs/pics/a.jpg', 'a');
    put('$docs/pics/b.jpg', 'old b');
    await linuxTalkDir(data, docs);
    expect(read('$data/talk/chat.json'), 'newer');
    expect(read('$data/talk/pics/a.jpg'), 'a', reason: 'the picture it lacked');
    expect(read('$data/talk/pics/b.jpg'), 'b', reason: 'its own picture kept');
    expect(read('$docs/chat.json'), 'older', reason: 'never written over: left behind');
    expect(read('$docs/pics/b.jpg'), 'old b');
  });

  test('no documents folder at all: just the new folder, yours alone', () async {
    final d = await linuxTalkDir(data, '${tmp.path}/nowhere/talk');
    expect(d.existsSync(), isTrue);
    expect(mode(d.path), 0x1C0);
  });

  test('an open folder is made yours alone; one already so is left as it is', () async {
    Directory('$data/talk').createSync(recursive: true);
    await Process.run('chmod', ['755', data]);
    await Process.run('chmod', ['755', '$data/talk']);
    await linuxTalkDir(data, docs);
    expect(mode(data), 0x1C0);
    expect(mode('$data/talk'), 0x1C0);
  });
}
