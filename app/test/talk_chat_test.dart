// Talk > Chat (lib/data/talk_chat.dart, the views chat_*.dart and talk_chat_view.dart): the
// conversations (the fleet's room, direct messages, groups) from the board's lines, each kept once
// and counted unread until on view; sent as the board's chat verb (all, a node, g and a group,
// the conversation's timer after it); a conversation's info in the bytes the boards read (the
// firmware's chat_core.h chat_info_t, its host test the same layout); a group made, renamed,
// grown, left and taken out of, each change said in its thread; disappearing messages going at
// their time (yours from sending, others' from the moment they were on view) with their
// pictures; everything kept on the device, a file from before conversations read too; the
// board's groups joined again; and the screens: the list, a thread opened (a page on a phone),
// sending, a new group, the info page's timer, the emoji panel.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:emoji_picker_flutter/emoji_picker_flutter.dart';
import 'package:flutter/gestures.dart' show kSecondaryButton;
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/talk_codec.dart' show talkAudioRate, talkWavSamples;
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/chat_style.dart';
import 'package:ouispy_mesh/views/chat_thread_view.dart';
import 'package:ouispy_mesh/views/talk_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';

/// The phone's speaker and microphone, faked: what was played.
class _Audio extends TalkAudio {
  final played = <Int16List>[];
  @override
  bool get supported => true;
  @override
  Future<bool> playStart() async => true;
  @override
  Future<int> play(Int16List pcm) async {
    played.add(pcm);
    return 0;
  }

  @override
  Future<void> playStop() async {}
  @override
  Future<bool> micPermission({bool ask = true}) async => true;
  @override
  Future<bool> micStart(void Function(Int16List pcm) onPcm) async => true;
  @override
  Future<void> micStop() async {}
}

Future<void> settle() async {
  for (var i = 0; i < 20; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

/// Waits for [done], 10 s at most: a picture or a clip is written or deleted on disk in its own
/// time, which with the whole suite running at once can be longer than [settle]'s wait.
Future<void> until(bool Function() done) async {
  final limit = DateTime.now().add(const Duration(seconds: 10));
  while (!done() && DateTime.now().isBefore(limit)) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

/// The chat's save written, as a restart reads it: its timer (400 ms) run, then its write done.
Future<void> saved() async {
  await Future<void>.delayed(const Duration(milliseconds: 600));
  await TalkChat.I.saved();
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late List<String> asked;
  late Directory dir;
  var now = 1764300000.0;

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    final mesh = LocalMesh(m, FakeLink());
    mesh.c
      ..device = 'recon'
      ..link = Link.up;
    Board.I.attach(mesh);
    Board.I.feed('TLM {"v":1,"id":"49709C","role":"solo","kind":"reconblue","nodes":[]}');
    dir = await Directory.systemTemp.createTemp('chat_test');
    now = 1764300000;
    asked = [];
    Talk.I.resetForTest();
    Talk.I
      ..timers = false
      ..ask = ((l) async => true)
      ..folder = (() async => dir);
    final c = TalkChat.I;
    c.resetForTest();
    c
      ..ask = (l) async {
        asked.add(l);
        return true;
      }
      ..folder = (() async => dir)
      ..wall = (() => now);
    await c.load();
    talkTab.value = 1;
    m.nodes['AD5484'] = FleetNode({'id': 'AD5484', 'alias': 'car'});
    m.nodes['8D04A8'] = FleetNode({'id': '8D04A8', 'alias': 'woods'});
    asked.clear();
  });

  tearDown(() async {
    TalkChat.I.resetForTest();
    TalkChat.stepWait = const Duration(seconds: 4);
    Talk.I.resetForTest();
    Board.I.detach();
    Board.I.reset();
    await settle();
    if (await dir.exists()) await dir.delete(recursive: true);
  });

  test("conversations: the fleet's room, a direct message each way, a group: each line in its own, kept once, counted unread until on view", () {
    final c = TalkChat.I;
    Board.I.feed('CHAT {"from":"ad5484","to":"*","mid":1,"text":"fleet hi","mine":0,"old":0,"rssi":-60}');
    Board.I.feed('CHAT {"from":"AD5484","to":"*","mid":1,"text":"fleet hi","mine":0,"old":0,"rssi":-60}'); // a copy
    Board.I.feed('CHAT {"from":"AD5484","to":"49709C","mid":2,"text":"just you","mine":0,"old":0,"rssi":-60}');
    Board.I.feed('CHAT {"from":"49709C","to":"8D04A8","mid":3,"text":"to woods","mine":1,"old":0,"rssi":0}');
    Board.I.feed('CHAT {"from":"8D04A8","to":"*","g":"6a11f0","mid":4,"text":"group hi","mine":0,"old":0,"rssi":-70,"tm":2}');
    Board.I.feed('CHAT {"from":"AD5484","to":"*","mid":1,"text":"fleet hi","mine":0,"old":1,"rssi":-60}'); // chat list again
    expect(c.msgs, hasLength(4));
    expect([for (final m in c.msgs) m.conv], ['*', 'AD5484', '8D04A8', 'g6A11F0']);
    expect([for (final id in ['*', 'AD5484', '8D04A8', 'g6A11F0']) c.convs[id]!.unread], [1, 1, 0, 1], reason: 'its own is never unread');
    expect(c.unread, 3);
    expect(c.msgs.last.timer, 2);
    expect([for (final v in c.ordered) v.id], ['*', 'g6A11F0', '8D04A8', 'AD5484'], reason: 'the fleet first, then the latest');
    c.viewing('AD5484');
    expect((c.convs['AD5484']!.unread, c.unread), (0, 2));
    expect(c.thread('AD5484').single.readAt, now, reason: 'read now: its timer, if any, runs from here');
  });

  test('sent as the board\'s chat verb: all, a node, g and a group, the timer after; too long (emoji are 4 bytes), empty, or a group left never goes', () async {
    final c = TalkChat.I;
    expect(await c.send('*', ' hello fleet '), isTrue);
    expect(asked.last, 'chat all ${base64Encode(utf8.encode('hello fleet'))}');
    await c.send('AD5484', 'café');
    expect(asked.last, 'chat AD5484 ${base64Encode(utf8.encode('café'))}');
    c.conv('g6A11F0')
      ..members = ['49709C', 'AD5484']
      ..timer = 3;
    await c.send('g6A11F0', 'hi \u{1F44D}');
    expect(asked.last, 'chat g6A11F0 ${base64Encode(utf8.encode('hi \u{1F44D}'))} 3', reason: 'emoji as UTF-8, the timer after');
    asked.clear();
    expect(await c.send('*', 'x' * 181), isFalse);
    expect(c.note, contains('180'));
    expect(await c.send('*', '\u{1F44D}' * 46), isFalse, reason: '46 emoji are 184 bytes');
    expect(await c.send('*', '\u{1F44D}' * 45), isTrue, reason: '45 are 180');
    asked.clear();
    expect(await c.send('*', '   '), isFalse);
    c.conv('g6A11F0').left = true;
    expect(await c.send('g6A11F0', 'hi'), isFalse);
    expect(asked, isEmpty);
  });

  test("a conversation's info: the bytes the boards read (chat_core.h chat_info_t), both ways; what is not one refused", () {
    final i = ChatInfo(ver: 0x0102, icon: 7, colour: 3, timer: 4, members: ['AD5484', '49709C'], name: 'north lot équipe');
    final b = i.encode();
    expect(b.sublist(0, 6), [0x02, 0x01, 7, 3, 4, 2]);
    expect(b.sublist(6, 12), [0xAD, 0x54, 0x84, 0x49, 0x70, 0x9C]);
    expect(utf8.decode(b.sublist(12)), 'north lot équipe');
    final r = ChatInfo.decode(b)!;
    expect((r.ver, r.icon, r.colour, r.timer, r.name), (0x0102, 7, 3, 4, 'north lot équipe'));
    expect(r.members, ['AD5484', '49709C']);
    expect(ChatInfo.decode(b.sublist(0, 5)), isNull, reason: 'too short');
    expect(ChatInfo.decode([...b.sublist(0, 4), 6, ...b.sublist(5)]), isNull, reason: 'a timer it does not know');
    expect(ChatInfo.decode(b.sublist(0, 9)), isNull, reason: 'its members cut short');
  });

  test('a group: made (its info to its members, this node in it), renamed and grown by another, an older info let be, renamed here, left; taken out; each change said in its thread', () async {
    final c = TalkChat.I;
    final g = (await c.newGroup('North lot', 4, 3, ['ad5484']))!;
    final gid = g.id.substring(1);
    expect((g.group, gid.length), (true, 6));
    expect(asked.last, startsWith('chat info ${g.id} '));
    final sent = ChatInfo.decode(base64Decode(asked.last.split(' ').last))!;
    expect((sent.ver, sent.name, sent.icon, sent.colour), (1, 'North lot', 4, 3));
    expect(sent.members, ['49709C', 'AD5484']);
    // the board says it went (its own info line)
    c.line('CHATINFO {"from":"49709C","to":"*","g":"$gid","mid":10,"b":"${base64Encode(sent.encode())}","mine":1,"old":0}', now);
    expect((g.name, g.icon, g.colour, g.ver), ('North lot', 4, 3, 1));
    expect(g.members, ['49709C', 'AD5484']);
    expect(c.thread(g.id).single.note, isTrue);
    expect(c.thread(g.id).single.text, 'You made the group "North lot"');
    // the car renames it, adds woods and sets a timer, in one
    final next = ChatInfo(ver: 2, icon: 4, colour: 3, timer: 3, members: ['49709C', 'AD5484', '8D04A8'], name: 'Gate');
    c.line('CHATINFO {"from":"AD5484","to":"*","g":"$gid","mid":11,"b":"${base64Encode(next.encode())}","mine":0,"old":0}', now);
    expect((g.name, g.timer, g.members.length), ('Gate', 3, 3));
    expect(chatNoteText(c.thread(g.id).last.text), 'car named the group "Gate". car added woods. car set disappearing messages to 1 hour');
    // an older one (a chat list again) changes nothing
    final older = ChatInfo(ver: 1, members: ['49709C'], name: 'old');
    c.line('CHATINFO {"from":"AD5484","to":"*","g":"$gid","mid":9,"b":"${base64Encode(older.encode())}","mine":0,"old":1}', now);
    expect(g.name, 'Gate');
    // renamed here: the next version to its members, its timer and members as they are
    await c.update(g, name: 'North gate');
    final up = ChatInfo.decode(base64Decode(asked.last.split(' ').last))!;
    expect((up.ver, up.name, up.timer, up.members.length), (3, 'North gate', 3, 3));
    // left: its members without this node
    await c.leave(g);
    expect(ChatInfo.decode(base64Decode(asked.last.split(' ').last))!.members, ['AD5484', '8D04A8']);
    // taken out by the car: no longer in it, said so
    final out = ChatInfo(ver: 4, icon: 4, colour: 3, timer: 3, members: ['AD5484', '8D04A8'], name: 'Gate');
    c.line('CHATINFO {"from":"AD5484","to":"*","g":"$gid","mid":12,"b":"${base64Encode(out.encode())}","mine":0,"old":0}', now);
    expect(g.left, isTrue);
    expect(chatNoteText(c.thread(g.id).last.text), 'car took out you');
  });

  test("a direct message's name is this device's alone (nothing sent); its timer goes to the node", () async {
    final c = TalkChat.I;
    final d = c.dmWith('ad5484');
    await c.update(d, name: 'Car');
    expect((d.name, chatName(d)), ('Car', 'Car'));
    expect(asked, isEmpty);
    await c.update(d, timer: 2);
    expect(asked.single, startsWith('chat info AD5484 '));
    final i = ChatInfo.decode(base64Decode(asked.single.split(' ').last))!;
    expect((i.timer, i.name), (2, ''));
    expect(i.members, isEmpty);
  });

  test("disappearing: ours goes its time after it was sent, another's its time after it was on view; a picture's file with it", () async {
    final c = TalkChat.I;
    c.line('CHAT {"from":"AD5484","to":"*","mid":20,"text":"gone soon","mine":0,"old":0,"rssi":-60,"tm":1}', now);
    c.line('CHAT {"from":"49709C","to":"*","mid":21,"text":"mine too","mine":1,"old":0,"rssi":0,"tm":1}', now);
    final pic = Uint8List.fromList(List.generate(300, (i) => i & 0xFF));
    c.line('CHATPICD {"from":"8D04A8","mid":22,"o":0,"b":"${base64Encode(pic)}"}', now);
    c.line('CHATPIC {"from":"8D04A8","to":"*","mid":22,"n":2,"size":300,"mine":0,"old":0,"rssi":-70,"tm":1}', now);
    await settle();
    await until(() => c.msgs.any((m) => m.mid == 22));
    expect(File('${dir.path}/pics/8D04A8-22.jpg').existsSync(), isTrue);
    expect(c.msgs.first.expiresAt, isNull, reason: 'not on view yet');
    now += 100;
    c.expireNow();
    expect([for (final m in c.msgs) m.mid], [20, 22], reason: 'ours went 30 s after it was sent');
    c.viewing('*');
    expect(c.msgs.first.expiresAt, now + 30);
    now += 29;
    c.expireNow();
    expect(c.msgs, hasLength(2));
    now += 2;
    c.expireNow();
    await settle();
    expect(c.msgs, isEmpty);
    await until(() => !File('${dir.path}/pics/8D04A8-22.jpg').existsSync());
    expect(File('${dir.path}/pics/8D04A8-22.jpg').existsSync(), isFalse, reason: 'its picture gone with it');
  });

  test('kept on this device: conversations and messages back after the app starts again; a file from before conversations read as the fleet and direct messages', () async {
    final c = TalkChat.I;
    c.line('CHAT {"from":"AD5484","to":"*","g":"6A11F0","mid":30,"text":"in the group","mine":0,"old":0}', now);
    c.conv('g6A11F0')
      ..name = 'Gate'
      ..members = ['49709C', 'AD5484'];
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":31,"text":"dm","mine":0,"old":0}', now);
    await saved(); // the save, a moment after
    c.resetForTest();
    await c.load();
    expect((c.convs['g6A11F0']!.name, c.convs['g6A11F0']!.unread), ('Gate', 1));
    expect([for (final m in c.msgs) m.conv], ['g6A11F0', 'AD5484']);
    // 0.2.266's file: a list of messages
    File('${dir.path}/chat.json').writeAsStringSync(
      jsonEncode([
        {'from': 'AD5484', 'to': '*', 'mid': 1, 'text': 'old fleet', 't': 1.0, 'mine': false},
        {'from': '49709C', 'to': '8D04A8', 'mid': 2, 'text': 'old dm', 't': 2.0, 'mine': true},
      ]),
    );
    c.resetForTest();
    await c.load();
    expect([for (final m in c.msgs) m.conv], ['*', '8D04A8']);
  });

  test("keys of a conversation's own: what the board has says each conversation's seal; the safety code is the same at both ends; a changed key holds everything until it is trusted", () async {
    final c = TalkChat.I;
    final dm = c.conv('AD5484'), g = c.conv('g6A11F0')..members = ['49709C', 'AD5484'];
    expect(c.sealOf(dm), ChatSeal.fleet, reason: 'not known yet: as before keys');
    await c.refresh();
    expect(asked, containsAllInOrder(['chat list', 'chat groups', 'chat keys']));
    Board.I.feed('CHATKEY {"id":"49709C","fp":"0011223344556677","state":"me"}');
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok"}');
    Board.I.feed('OK chat keys 1 0');
    expect((c.keysOn, c.myFp, c.myKept), (true, '0011223344556677', true));
    expect(c.sealOf(dm), ChatSeal.own);
    expect(c.sealOf(g), ChatSeal.waiting, reason: 'a group with no key yet');
    expect(c.sealOf(c.conv('*')), ChatSeal.fleet, reason: "the fleet's room: the fleet key alone");
    expect(c.sealOf(c.conv('*'), fleetOpen: true), ChatSeal.open);
    Board.I.feed('CHATGKEY {"g":"6a11f0","epoch":2,"from":"AD5484"}');
    expect((c.sealOf(g), c.gkeys['g6A11F0']), (ChatSeal.own, 2));
    // the safety code: both keys in order, eight groups of five digits; the other end's the same
    final code = c.safetyCode('AD5484');
    expect(code, '00017 08755 17493 26231 34969 43707 52445 61183');
    c.myFp = '8899aabbccddeeff';
    c.keys['AD5484'] = ChatKey('0011223344556677');
    expect(c.safetyCode('AD5484'), code, reason: 'the same on both boards');
    c.myFp = '0011223344556677';
    // its key changed: nothing goes to it, the code with the new key, trusted
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","next":"ffeeddccbbaa9988","state":"changed"}');
    expect(c.sealOf(dm), ChatSeal.changed);
    expect(c.keys['AD5484']!.next, 'ffeeddccbbaa9988');
    asked.clear();
    expect(await c.send('AD5484', 'hi'), isTrue, reason: 'a change cuts nothing off: it goes under the key first heard');
    expect(asked.single, startsWith('chat AD5484 '));
    expect(c.safetyCode('AD5484'), isNot(code));
    await c.trust('ad5484');
    expect(asked.last, 'chat trust AD5484 ffeeddccbbaa9988', reason: "trusted with the new key's fingerprint, the one its code showed");
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"ffeeddccbbaa9988","state":"ok"}');
    expect(c.sealOf(dm), ChatSeal.own);
    // a listing that no longer names a key: it is gone
    await c.refresh();
    Board.I.feed('CHATKEY {"id":"49709C","fp":"0011223344556677","state":"me-unsaved"}');
    Board.I.feed('OK chat keys 0 0');
    expect(c.keys, isEmpty);
    expect(c.gkeys, isEmpty);
    expect(c.myKept, isFalse, reason: 'its key not kept: a new one at every start');
    expect(c.sealOf(dm), ChatSeal.waiting);
    // a message sealed under its own key says so
    Board.I.feed('CHAT {"from":"AD5484","to":"49709C","mid":9,"text":"sealed one","mine":0,"old":0,"rssi":-60,"sealed":1}');
    Board.I.feed('CHAT {"from":"AD5484","to":"49709C","mid":10,"text":"fleet one","mine":0,"old":0,"rssi":-60}');
    expect([for (final m in c.msgs) m.sealed], [true, false]);
  });

  test("post-quantum keys: where a direct message is as the board says (up, making, silent, none; none of it on older firmware), never kept here; a group's key said post-quantum", () async {
    final c = TalkChat.I;
    final dm = c.conv('AD5484');
    await c.refresh();
    Board.I.feed('CHATKEY {"id":"49709C","fp":"0011223344556677","state":"me"}');
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok","pq":"up","mlkem":1}');
    Board.I.feed('OK chat keys 1 0');
    final k = c.keys['AD5484']!;
    expect((k.pq, k.mlkem, k.postQuantum, c.sealOf(dm)), ('up', true, true, ChatSeal.own));
    expect(k.toJson().containsKey('pq'), isFalse, reason: "the boards keep these keys in memory only: what this app last heard is never kept");
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok","pq":"making","mlkem":1}');
    expect((c.keys['AD5484']!.pq, c.keys['AD5484']!.postQuantum, c.sealOf(dm)), ('making', false, ChatSeal.own));
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok","pq":"silent"}');
    expect((c.keys['AD5484']!.pq, c.keys['AD5484']!.silent, c.keys['AD5484']!.mlkem), ('silent', true, false), reason: 'no answer: away, or a board from before ML-KEM');
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok"}');
    expect((c.keys['AD5484']!.pq, c.keys['AD5484']!.mlkem), (null, false), reason: "this board's firmware has none of it");
    // a group's key handed out only under post-quantum keys says so; one from before (or older firmware) does not
    final g = c.conv('g6A11F0')..members = ['49709C', 'AD5484'];
    Board.I.feed('CHATGKEY {"g":"6a11f0","epoch":2,"from":"AD5484","pq":1}');
    expect((c.sealOf(g), c.gpq.contains('g6A11F0')), (ChatSeal.own, true));
    Board.I.feed('CHATGKEY {"g":"6a11f0","epoch":3,"from":"AD5484"}');
    expect(c.gpq.contains('g6A11F0'), isFalse);
    Board.I.feed('CHATGKEY {"g":"6a11f0","epoch":4,"from":"49709C","pq":1}');
    Board.I.feed('CHATGKEY {"g":"6a11f0","epoch":0}');
    expect((c.gkeys.containsKey('g6A11F0'), c.gpq.contains('g6A11F0')), (false, false), reason: 'its key gone: both');
  });

  test("what the board gave up on (no post-quantum key for it): marked not sent with why, kept so; said again by `chat list` for an app that was away; sent again in its place; a board from before said", () async {
    final c = TalkChat.I;
    Board.I.feed('CHAT {"from":"49709C","to":"AD5484","mid":77,"text":"are you there","mine":1,"old":0,"rssi":0,"sealed":1}');
    final m = c.thread('AD5484').single;
    expect(m.failed, isNull, reason: 'shown at once: it waits on the board for its key');
    Board.I.feed('CHATNOTE {"id":"AD5484","why":"noanswer","mid":77}');
    expect(m.failed, 'noanswer');
    expect(c.note, isEmpty, reason: 'on the message, not a line over the thread');
    expect(m.toJson()['failed'], 'noanswer', reason: 'kept with it');
    expect(ChatMsg.fromJson(m.toJson())!.failed, 'noanswer');
    // `chat list` again: the board's own line says it (an app away when it happened gets it there)
    Board.I.feed('CHAT {"from":"49709C","to":"AD5484","mid":77,"text":"are you there","mine":1,"old":1,"rssi":0,"sealed":1,"failed":"late"}');
    expect((c.thread('AD5484').length, m.failed), (1, 'late'));
    Board.I.feed('CHAT {"from":"49709C","to":"AD5484","mid":78,"text":"missed","mine":1,"old":1,"rssi":0,"sealed":1,"failed":"noanswer"}');
    expect(c.thread('AD5484').last.failed, 'noanswer', reason: 'first heard in the list: not sent all the same');
    Board.I.feed('CHAT {"from":"AD5484","to":"49709C","mid":79,"text":"theirs","mine":0,"old":0,"rssi":-60,"sealed":1,"failed":"late"}');
    expect(c.thread('AD5484').last.failed, isNull, reason: "only this board's own can fail");
    // a picture of yours the same
    Board.I.feed('CHATPIC {"from":"49709C","to":"AD5484","mid":90,"n":3,"size":600,"mine":1,"old":0,"rssi":0,"sealed":1}');
    await settle();
    Board.I.feed('CHATNOTE {"id":"AD5484","why":"late","pic":90}');
    expect(c.thread('AD5484').firstWhere((x) => x.mid == 90).failed, 'late');
    // sent again: a new one goes, the one that did not takes its leave (and the board's list does not bring it back)
    asked.clear();
    expect(await c.again(m), isTrue);
    expect(asked, ['chat AD5484 ${base64Encode(utf8.encode('are you there'))}']);
    expect(c.thread('AD5484').any((x) => x.mid == 77), isFalse);
    Board.I.feed('CHAT {"from":"49709C","to":"AD5484","mid":77,"text":"are you there","mine":1,"old":1,"rssi":0,"sealed":1,"failed":"late"}');
    expect(c.thread('AD5484').any((x) => x.mid == 77), isFalse);
    expect(await c.again(c.thread('AD5484').firstWhere((x) => x.mid == 79)), isFalse, reason: 'not yours: nothing to send again');
    // a board on firmware from before post-quantum keys sent something: said for it, until it answers for a key
    Board.I.feed('CHATNOTE {"id":"ad5484","why":"old"}');
    expect(c.oldFw.containsKey('AD5484'), isTrue);
    expect(chatPqNote(c.conv('AD5484')), contains('firmware from before post-quantum keys'));
    final g = c.conv('g6A11F0')..members = ['49709C', 'AD5484'];
    expect(chatPqNote(g), contains("the group's key does not go to that board"));
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok","pq":"up","mlkem":1}');
    expect((c.oldFw.containsKey('AD5484'), chatPqNote(c.conv('AD5484')), chatPqNote(g)), (false, null, null));
  });

  test("a message for a conversation whose key is not here waits in its thread (a node's key asked for, a group's made with its info) and goes once it comes; kept across a restart", () async {
    final c = TalkChat.I;
    await c.refresh();
    Board.I.feed('CHATKEY {"id":"49709C","fp":"0011223344556677","state":"me"}');
    Board.I.feed('OK chat keys 0 0');
    asked.clear();
    expect(await c.send('AD5484', 'are you there'), isTrue);
    await settle();
    expect(asked, ['chat ask AD5484'], reason: 'not sent: its key asked for');
    expect(c.thread('AD5484').single.waiting, isTrue);
    expect(c.msgs, isEmpty);
    // kept: it waits again after the app starts again
    await saved();
    c.resetForTest();
    await c.load();
    expect(c.waiting.single.text, 'are you there');
    expect(c.keysOn, isTrue, reason: 'the keys as the board last said them');
    asked.clear();
    Board.I.feed('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"new"}');
    await settle();
    expect(asked, ['chat AD5484 ${base64Encode(utf8.encode('are you there'))} !'], reason: 'its key came: it goes, marked (never under the fleet key alone)');
    expect(c.waiting, isEmpty);
    // a group with no key yet: its info again (the board makes the key with it), then the text
    c.conv('g6A11F0')
      ..members = ['49709C', 'AD5484']
      ..ver = 3
      ..name = 'north'
      ..timer = 2;
    asked.clear();
    expect(await c.send('g6A11F0', 'hello group'), isTrue);
    expect(await c.send('g6A11F0', 'and again'), isTrue);
    await settle();
    expect(asked, hasLength(1), reason: 'one info, however many wait');
    expect(asked.single, startsWith('chat info g6A11F0 '));
    expect(asked.single, endsWith(' !'));
    final i = ChatInfo.decode(base64Decode(asked.single.split(' ')[3]))!;
    expect((i.ver, i.name, i.timer), (4, 'north', 2));
    expect(i.members, ['49709C', 'AD5484']);
    asked.clear();
    Board.I.feed('CHATGKEY {"g":"6A11F0","epoch":1,"from":"49709C"}');
    await settle();
    expect(asked, [
      'chat g6A11F0 ${base64Encode(utf8.encode('hello group'))} 2 !',
      'chat g6A11F0 ${base64Encode(utf8.encode('and again'))} 2 !',
    ]);
    // one waiting taken back never goes
    c.conv('8D04A8');
    await c.send('8D04A8', 'never mind');
    c.unwait(c.waiting.single);
    asked.clear();
    Board.I.feed('CHATKEY {"id":"8D04A8","fp":"1111111111111111","state":"new"}');
    await settle();
    expect(asked, isEmpty);
  });

  test("a board from before keys: `chat keys` answered with the usage line, everything under the fleet key, no note; messages go as before", () async {
    final c = TalkChat.I;
    await c.refresh();
    Board.I.feed(
      'ERR usage: chat <all|NODEID|gGROUP> <base64 of the text> [timer 0-5] | chat info <to> <base64> | chat list | chat groups | chat join|leave gGROUP | chat picbegin|picdata|picsend|picget',
    );
    expect((c.keysOn, c.note), (false, ''));
    expect(c.sealOf(c.conv('AD5484')), ChatSeal.fleet);
    expect(c.sealOf(c.conv('g6A11F0')), ChatSeal.fleet);
    asked.clear();
    expect(await c.send('AD5484', 'hi'), isTrue);
    expect(asked.single, 'chat AD5484 ${base64Encode(utf8.encode('hi'))}');
    // a later usage line (not the answer to `chat keys`) still says the board did not take it
    Board.I.feed('ERR usage: chat <all|NODEID|gGROUP> <base64 of the text>');
    expect(c.note, contains('older'));
  });

  test("the board's groups: a group this node is in and the board is not is joined on it (a board flashed again)", () async {
    final c = TalkChat.I;
    c.conv('g6A11F0').members = ['49709C', 'AD5484'];
    c.conv('g000001').members = ['AD5484']; // not in it
    c.conv('g000002')
      ..members = ['49709C']
      ..left = true;
    c.conv('g123456').members = ['49709C'];
    c.line('OK chat groups g123456', now);
    await settle();
    expect(asked, ['chat join g6A11F0']);
  });

  test('a picture sent in a group with its timer: picbegin names the group and the timer; up a piece at a time; shown once the board says it went', () async {
    final c = TalkChat.I;
    TalkChat.stepWait = const Duration(milliseconds: 60);
    c.conv('g6A11F0')
      ..members = ['49709C', 'AD5484']
      ..timer = 3;
    final jpg = Uint8List.fromList(List.generate(2000, (i) => (i * 31 + 5) & 0xFF));
    final onBoard = <int>[];
    c.ask = (l) async {
      asked.add(l.length > 44 ? l.substring(0, 44) : l);
      unawaited(Future<void>.delayed(const Duration(milliseconds: 2), () {
        if (l.startsWith('chat picbegin')) {
          c.line('OK chat picbegin 77', 0);
        } else if (l.startsWith('chat picdata ')) {
          final w = l.split(' ');
          onBoard.addAll(base64Decode(w[3]));
          c.line('OK chat picdata ${onBoard.length}', 0);
        } else if (l == 'chat picsend') {
          c.line('OK chat pic 77 12', 0);
          c.line('CHATPIC {"from":"49709C","to":"*","g":"6A11F0","mid":77,"n":12,"size":2000,"mine":1,"old":0,"rssi":0,"tm":3}', now);
        }
      }));
      return true;
    };
    expect(await c.sendPic('g6A11F0', jpg), isTrue);
    await settle();
    expect(asked.first, 'chat picbegin g6A11F0 2000 3');
    expect(onBoard, jpg);
    final m = c.thread('g6A11F0').single;
    expect((m.mine, m.pic, m.timer), (true, 'pics/49709C-77.jpg', 3));
    expect(File('${dir.path}/pics/49709C-77.jpg').readAsBytesSync(), jpg);
  });

  test("voice messages: an over in a conversation kept as a message (its clip, how long), across a restart; its preview; gone at its timer with its clip, and with its conversation", () async {
    final c = TalkChat.I;
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":90,"text":"hi","mine":0,"old":0,"rssi":-60}', now);
    final pcm = Int16List.fromList(List.generate(talkAudioRate, (i) => (i * 37) & 0x3FFF)); // 1 s at 16 kHz
    await c.voiceIn(conv: 'AD5484', from: 'AD5484', mine: false, t: now, pcm: pcm, sess: 3);
    final m = c.thread('AD5484').last;
    expect(m.voice, 1.0);
    expect(talkWavSamples(File('${dir.path}/${m.clip}').readAsBytesSync()), pcm, reason: 'its sound in the chat folder');
    expect((voiceText(m), voiceLen(75.4)), ('Voice, 0:01', '1:15'));
    expect(c.convs['AD5484']!.unread, 2, reason: 'counted as a message is');
    expect(m.mid, lessThan(0), reason: "its own number, never a board's");
    await saved();
    c.resetForTest();
    await c.load();
    final back = c.thread('AD5484').last;
    expect((back.voice, back.clip, back.sealed), (1.0, m.clip, true), reason: 'kept across a restart');
    // with the conversation's timer: gone 30 s after it was on view, its clip with it
    c.conv('AD5484').timer = 1;
    await c.voiceIn(conv: 'AD5484', from: 'AD5484', mine: false, t: now, pcm: pcm, sess: 4);
    final timed = c.thread('AD5484').last;
    c.viewing('AD5484');
    now += 31;
    c.expireNow();
    await settle();
    expect(c.thread('AD5484').any((x) => x.key == timed.key), isFalse);
    await until(() => !File('${dir.path}/${timed.clip}').existsSync());
    expect(File('${dir.path}/${timed.clip}').existsSync(), isFalse, reason: 'its clip gone with it');
    // the conversation deleted: its clips with it
    await c.forget(c.convs['AD5484']!);
    await settle();
    await until(() => !File('${dir.path}/${m.clip}').existsSync());
    expect(File('${dir.path}/${m.clip}').existsSync(), isFalse);
    // the fleet's room keeps none (the Talk tab's voice)
    await c.voiceIn(conv: '*', from: 'AD5484', mine: false, t: now, pcm: pcm);
    expect(c.thread('*').where((x) => x.voice > 0), isEmpty);
  });

  // the board's last few again (its `chat list`): a line as it was heard, old
  String again(String l) => l.replaceFirst('"old":0', '"old":1');

  test("deleted here: a direct message's messages and pictures go, and what waits for its key (never sent); the board's last few do not bring it back, after a restart either; a new message does", () async {
    final c = TalkChat.I;
    const l1 = 'CHAT {"from":"AD5484","to":"49709C","mid":50,"text":"just you","mine":0,"old":0,"rssi":-60}';
    const l2 = 'CHAT {"from":"49709C","to":"AD5484","mid":51,"text":"ok","mine":1,"old":0,"rssi":0}';
    const p1 = 'CHATPIC {"from":"AD5484","to":"49709C","mid":52,"n":2,"size":300,"mine":0,"old":0,"rssi":-70}';
    c.line(l1, now);
    c.line(l2, now);
    final pic = Uint8List.fromList(List.generate(300, (i) => i & 0xFF));
    c.line('CHATPICD {"from":"AD5484","mid":52,"o":0,"b":"${base64Encode(pic)}"}', now);
    c.line(p1, now);
    c.line('CHAT {"from":"AD5484","to":"*","mid":53,"text":"fleet","mine":0,"old":0,"rssi":-60}', now);
    await settle();
    await until(() => c.thread('AD5484').any((m) => m.pic != null));
    expect(File('${dir.path}/pics/AD5484-52.jpg').existsSync(), isTrue);
    expect(c.convs['AD5484']!.unread, 2);
    await c.forget(c.convs['AD5484']!);
    await settle();
    expect(c.convs.containsKey('AD5484'), isFalse);
    expect(c.thread('AD5484'), isEmpty);
    await until(() => !File('${dir.path}/pics/AD5484-52.jpg').existsSync());
    expect(File('${dir.path}/pics/AD5484-52.jpg').existsSync(), isFalse, reason: 'its picture gone with it');
    expect(c.unread, 1, reason: "the fleet's one alone");
    asked.clear();
    c.line(again(l1), now);
    c.line(again(l2), now);
    c.line(again(p1), now);
    await settle();
    expect(c.convs.containsKey('AD5484'), isFalse, reason: "the board's last few again: not back");
    expect(asked, isEmpty, reason: 'its picture not asked for again');
    await saved();
    c.resetForTest();
    await c.load();
    c.line(again(l1), now);
    expect(c.convs.containsKey('AD5484'), isFalse, reason: 'after a restart too');
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":54,"text":"hello again","mine":0,"old":0,"rssi":-60}', now);
    expect([for (final m in c.thread('AD5484')) m.text], ['hello again'], reason: 'a new message: back, with that one alone');
    // one waiting for its key goes with it
    await c.refresh();
    Board.I.feed('CHATKEY {"id":"49709C","fp":"0011223344556677","state":"me"}');
    Board.I.feed('OK chat keys 0 0');
    expect(await c.send('8D04A8', 'are you there'), isTrue);
    await c.forget(c.convs['8D04A8']!);
    expect(c.waiting, isEmpty);
    asked.clear();
    Board.I.feed('CHATKEY {"id":"8D04A8","fp":"1111111111111111","state":"new"}');
    await settle();
    expect(asked, isEmpty, reason: 'never sent');
  });

  test("deleted here, a group this node is still in: out of the list, its name and members kept; back whole once someone writes in it; one it left gone for good; the fleet's room emptied, never gone", () async {
    final c = TalkChat.I;
    final info = ChatInfo(ver: 2, icon: 4, colour: 3, members: ['49709C', 'AD5484'], name: 'Gate');
    final il = 'CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":60,"b":"${base64Encode(info.encode())}","mine":0,"old":0}';
    const tl = 'CHAT {"from":"AD5484","to":"*","g":"6A11F0","mid":61,"text":"in the group","mine":0,"old":0}';
    c.line(il, now);
    c.line(tl, now);
    final g = c.convs['g6A11F0']!;
    await c.forget(g);
    expect([for (final x in c.ordered) x.id], ['*']);
    expect(c.thread('g6A11F0'), isEmpty);
    expect((g.name, g.members.length, g.unread), ('Gate', 2, 0));
    c.line(again(il), now);
    c.line(again(tl), now);
    expect([for (final x in c.ordered) x.id], ['*'], reason: "the board's last few again: not back");
    await saved();
    c.resetForTest();
    await c.load();
    expect([for (final x in c.ordered) x.id], ['*'], reason: 'after a restart too');
    c.line('CHAT {"from":"AD5484","to":"*","g":"6A11F0","mid":62,"text":"anyone","mine":0,"old":0}', now);
    final back = c.convs['g6A11F0']!;
    expect([for (final x in c.ordered) x.id], ['*', 'g6A11F0']);
    expect((back.name, back.icon, back.members.length, back.unread), ('Gate', 4, 2, 1), reason: 'back whole');
    expect([for (final m in c.thread('g6A11F0')) m.text], ['anyone']);
    back.left = true;
    await c.forget(back);
    expect(c.convs.containsKey('g6A11F0'), isFalse, reason: 'one it left: gone');
    const fl = 'CHAT {"from":"AD5484","to":"*","mid":63,"text":"fleet","mine":0,"old":0,"rssi":-60}';
    c.line(fl, now);
    await c.forget(c.convs['*']!);
    c.line(again(fl), now);
    expect((c.thread('*').length, c.convs['*']!.unread, c.ordered.length), (0, 0, 1), reason: "the fleet's room: emptied, there still");
  });

  Future<void> app(WidgetTester t, {double w = 412, double h = 915}) async {
    t.view.physicalSize = Size(w * 2, h * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), debugShowCheckedModeBanner: false, home: const Scaffold(body: TalkView())));
    await t.pump();
  }

  Future<void> done(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6)); // (the silent timer, the board's redraw)
  }

  testWidgets('the list: the fleet first; a tap opens its thread, a page of its own on a phone; what is typed goes; back to the list', (t) async {
    await app(t);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"*","mid":40,"text":"anyone near the gate","mine":0,"old":0,"rssi":-60}', now);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"49709C","mid":41,"text":"just you","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    expect(find.byKey(const ValueKey('chat-conv-*')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-conv-AD5484')), findsOneWidget);
    expect(find.text('anyone near the gate'), findsNothing, reason: 'the list says who and what: car: ...');
    expect(find.text('car: anyone near the gate'), findsOneWidget);
    expect(find.text('CHAT  2'), findsOneWidget, reason: 'the unread on the tab');
    await t.tap(find.byKey(const ValueKey('chat-conv-*')));
    await t.pumpAndSettle();
    expect(find.byType(ChatThreadView), findsOneWidget);
    expect(find.text('anyone near the gate'), findsOneWidget);
    expect(TalkChat.I.convs['*']!.unread, 0, reason: 'on view: read');
    expect(find.byKey(const ValueKey('chat-key')), findsOneWidget, reason: 'the key it is sealed with');
    asked.clear();
    await t.enterText(find.byKey(const ValueKey('chat-text')), 'on my way');
    await t.pump();
    await t.tap(find.byKey(const ValueKey('chat-send')));
    await t.pump();
    expect(asked.single, 'chat all ${base64Encode(utf8.encode('on my way'))}');
    await t.tap(find.byKey(const ValueKey('chat-back')));
    await t.pumpAndSettle();
    expect(find.byType(ChatThreadView), findsNothing);
    await done(t);
  });

  testWidgets('a wide window: the list and the thread side by side', (t) async {
    await app(t, w: 1280, h: 800);
    TalkChat.I.line('CHAT {"from":"AD5484","to":"*","mid":42,"text":"side by side","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    await t.tap(find.byKey(const ValueKey('chat-conv-*')));
    await t.pumpAndSettle();
    expect(find.byType(ChatThreadView), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-convs')), findsOneWidget, reason: 'the list still there');
    expect(find.byKey(const ValueKey('chat-back')), findsNothing, reason: 'no back: nothing over it');
    await done(t);
  });

  testWidgets('a new group: its name and a member picked, made: its info to the board, its thread open', (t) async {
    await app(t);
    await t.tap(find.byKey(const ValueKey('chat-new')));
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-new-group')));
    await t.pumpAndSettle();
    await t.enterText(find.byKey(const ValueKey('chat-group-name')), 'Gate crew');
    await t.tap(find.byKey(const ValueKey('chat-icon-4')));
    await t.tap(find.byKey(const ValueKey('chat-colour-3')));
    await t.tap(find.byKey(const ValueKey('chat-group-node-AD5484')));
    await t.pump();
    asked.clear();
    await t.tap(find.byKey(const ValueKey('chat-group-make')));
    await t.pumpAndSettle();
    expect(asked.single, startsWith('chat info g'));
    final i = ChatInfo.decode(base64Decode(asked.single.split(' ').last))!;
    expect((i.name, i.icon, i.colour), ('Gate crew', 4, 3));
    expect(i.members, ['49709C', 'AD5484']);
    expect(find.byType(ChatThreadView), findsOneWidget, reason: 'its thread open');
    await done(t);
  });

  testWidgets("a thread's info: its timer picked goes to whoever is in it", (t) async {
    await app(t);
    await t.tap(find.byKey(const ValueKey('chat-conv-*')));
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-head')));
    await t.pumpAndSettle();
    asked.clear();
    await t.tap(find.byKey(const ValueKey('chat-timer-3')));
    await t.pump();
    expect(asked.single, startsWith('chat info all '));
    expect(ChatInfo.decode(base64Decode(asked.single.split(' ').last))!.timer, 3);
    await done(t);
  });

  // the info page's own list (its name's text field has a Scrollable of its own)
  Finder infoList() => find.descendant(of: find.byType(ListView).last, matching: find.byType(Scrollable)).first;

  testWidgets("a direct message's key: the badge says Private, the info page its safety code; a changed key shown, trusted from there", (t) async {
    await app(t);
    final c = TalkChat.I;
    c
      ..keysOn = true
      ..myFp = '0011223344556677';
    c.keys['AD5484'] = ChatKey('8899aabbccddeeff');
    c.dmWith('AD5484');
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    expect(find.descendant(of: find.byKey(const ValueKey('chat-key')), matching: find.text('PRIVATE')), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('chat-head')));
    await t.pumpAndSettle();
    await t.scrollUntilVisible(find.byKey(const ValueKey('chat-safety')), 300, scrollable: infoList());
    expect(find.byKey(const ValueKey('chat-safety')), findsOneWidget);
    expect(find.text('00017  08755  17493  26231'), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-key-limits')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-trust')), findsNothing);
    c.line('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","next":"ffeeddccbbaa9988","state":"changed"}', now);
    await t.pumpAndSettle();
    expect(find.text('Key changed'), findsOneWidget);
    expect(find.text('SAFETY CODE WITH THE NEW KEY'), findsOneWidget);
    asked.clear();
    await t.scrollUntilVisible(find.byKey(const ValueKey('chat-trust')), 200, scrollable: infoList());
    await t.tap(find.byKey(const ValueKey('chat-trust')));
    await t.pump();
    expect(asked, ['chat trust AD5484 ffeeddccbbaa9988']);
    await done(t);
  });

  testWidgets("a direct message whose boards made a post-quantum key: the badge says Post-quantum, the info page what it stands on; a board that did not answer for one: no answer, said", (t) async {
    await app(t);
    final c = TalkChat.I;
    c
      ..keysOn = true
      ..myFp = '0011223344556677';
    c.keys['AD5484'] = ChatKey('8899aabbccddeeff', pq: 'up', mlkem: true);
    c.dmWith('AD5484');
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    expect(find.descendant(of: find.byKey(const ValueKey('chat-key')), matching: find.text('POST-QUANTUM')), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('chat-head')));
    await t.pumpAndSettle();
    await t.scrollUntilVisible(find.text('Private, post-quantum'), 300, scrollable: infoList());
    expect(find.text('Private, post-quantum'), findsOneWidget);
    expect(find.textContaining('ML-KEM-768 on top of their X25519 key'), findsOneWidget);
    c.line('CHATKEY {"id":"AD5484","fp":"8899aabbccddeeff","state":"ok","pq":"silent"}', now);
    await t.pumpAndSettle();
    expect(find.text('Private, post-quantum'), findsNothing);
    await t.scrollUntilVisible(find.text('Post-quantum, no answer'), 300, scrollable: infoList());
    expect(find.textContaining('its firmware is from before post-quantum keys'), findsOneWidget);
    await done(t);
  });

  testWidgets("a message the board gave up on: NOT SENT on it, the thread's note, why in its details and Send again there (no question after)", (t) async {
    await app(t);
    final c = TalkChat.I;
    c
      ..keysOn = true
      ..myFp = '0011223344556677';
    c.keys['AD5484'] = ChatKey('8899aabbccddeeff', pq: 'silent');
    c.dmWith('AD5484');
    c.line('CHAT {"from":"49709C","to":"AD5484","mid":77,"text":"are you there","mine":1,"old":0,"rssi":0,"sealed":1}', now);
    c.line('CHATNOTE {"id":"AD5484","why":"noanswer","mid":77}', now);
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-not-sent-77')), findsOneWidget);
    expect(find.descendant(of: find.byKey(const ValueKey('chat-key')), matching: find.text('NO ANSWER')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-pq-note')), findsOneWidget, reason: 'its board never answered: said over the line to type');
    await t.longPress(find.byKey(const ValueKey('chat-not-sent-77')));
    await t.pumpAndSettle();
    expect(find.textContaining("Not sent: car's board did not answer for a post-quantum key"), findsOneWidget);
    expect(find.text('HAS IT'), findsNothing);
    asked.clear();
    await t.tap(find.byKey(const ValueKey('chat-again')));
    await t.pumpAndSettle();
    expect(asked, ['chat AD5484 ${base64Encode(utf8.encode('are you there'))} !']);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question after');
    expect(find.byKey(const ValueKey('chat-not-sent-77')), findsNothing, reason: 'the new one goes in its place');
    await done(t);
  });

  testWidgets('emoji: the panel opens by the line to type', (t) async {
    await app(t);
    await t.tap(find.byKey(const ValueKey('chat-conv-*')));
    await t.pumpAndSettle();
    TalkChat.I.supported = true;
    await t.tap(find.byKey(const ValueKey('chat-emoji')));
    await t.pump();
    expect(find.byType(EmojiPicker), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('chat-emoji')));
    await t.pump();
    expect(find.byType(EmojiPicker), findsNothing, reason: 'closed again: the keyboard');
    await done(t);
  });

  testWidgets("a long press on a conversation: its sheet; Delete takes it out of the list at once, no question after; the board's last few do not bring it back", (t) async {
    await app(t);
    final c = TalkChat.I;
    const l = 'CHAT {"from":"AD5484","to":"49709C","mid":70,"text":"just you","mine":0,"old":0,"rssi":-60}';
    c.line(l, now);
    await t.pump();
    await t.longPress(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-sheet')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-sheet-leave')), findsNothing, reason: 'a direct message has nothing to leave');
    await t.tap(find.byKey(const ValueKey('chat-sheet-delete')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-sheet')), findsNothing);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question after');
    expect(find.byKey(const ValueKey('chat-conv-AD5484')), findsNothing);
    c.line(again(l), now);
    await t.pump();
    expect(find.byKey(const ValueKey('chat-conv-AD5484')), findsNothing, reason: "the board's last few again: not back");
    await done(t);
  });

  testWidgets("a long press on a group this node is in: Leave (its members told; its messages stay) and Delete; on the fleet's room: Clear, the room stays", (t) async {
    await app(t);
    final c = TalkChat.I;
    final info = ChatInfo(ver: 2, icon: 4, colour: 3, members: ['49709C', 'AD5484'], name: 'Gate');
    c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":71,"b":"${base64Encode(info.encode())}","mine":0,"old":0}', now);
    c.line('CHAT {"from":"AD5484","to":"*","mid":72,"text":"fleet hello","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    await t.longPress(find.byKey(const ValueKey('chat-conv-g6A11F0')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-sheet-delete')), findsOneWidget);
    asked.clear();
    await t.tap(find.byKey(const ValueKey('chat-sheet-leave')));
    await t.pumpAndSettle();
    expect(asked.single, startsWith('chat info g6A11F0 '));
    expect(ChatInfo.decode(base64Decode(asked.single.split(' ')[3]))!.members, ['AD5484']);
    expect(find.byKey(const ValueKey('chat-conv-g6A11F0')), findsOneWidget, reason: 'left, not deleted');
    await t.longPress(find.byKey(const ValueKey('chat-conv-*')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-sheet-delete')), findsNothing, reason: "the fleet's room is never gone");
    await t.tap(find.byKey(const ValueKey('chat-sheet-clear')));
    await t.pumpAndSettle();
    expect(c.thread('*'), isEmpty);
    expect(find.byKey(const ValueKey('chat-conv-*')), findsOneWidget, reason: 'the room stays');
    await done(t);
  });

  testWidgets('a wide window: a right-click on a conversation opens its sheet; the one open beside the list deleted, it closes', (t) async {
    await app(t, w: 1280, h: 800);
    final c = TalkChat.I;
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":73,"text":"beside","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    expect(find.byType(ChatThreadView), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')), buttons: kSecondaryButton);
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-sheet-delete')));
    await t.pumpAndSettle();
    expect(find.byType(ChatThreadView), findsNothing);
    expect(c.convs.containsKey('AD5484'), isFalse, reason: 'nothing on screen brought it back');
    await done(t);
  });

  testWidgets("the info page's Delete: back on the list, the conversation gone (the screens closing do not bring it back)", (t) async {
    await app(t);
    final c = TalkChat.I;
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":74,"text":"just you","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-head')));
    await t.pumpAndSettle();
    await t.scrollUntilVisible(find.byKey(const ValueKey('chat-forget')), 300, scrollable: infoList());
    await t.ensureVisible(find.byKey(const ValueKey('chat-forget')));
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-forget')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-forget')), findsNothing, reason: 'the info page closed');
    expect(find.byType(ChatThreadView), findsNothing);
    expect(find.byKey(const ValueKey('chat-convs')), findsOneWidget, reason: 'back on the list');
    expect(find.byKey(const ValueKey('chat-conv-AD5484')), findsNothing);
    expect(c.convs.containsKey('AD5484'), isFalse);
    await done(t);
  });

  testWidgets("the list reads as an inbox, not a node list: no heading, no card, solid pictures, no node ids, a group's long name whole; the compose button starts one", (t) async {
    await app(t);
    final c = TalkChat.I;
    const long = 'The north gate crew on the long night shift';
    final info = ChatInfo(ver: 1, icon: 4, colour: 3, members: ['49709C', 'AD5484'], name: long);
    c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":80,"b":"${base64Encode(info.encode())}","mine":0,"old":0}', now);
    c.line('CHAT {"from":"AD5484","to":"49709C","mid":81,"text":"just you","mine":0,"old":0,"rssi":-60}', now);
    await t.pump();
    final list = find.byKey(const ValueKey('chat-convs'));
    expect(find.descendant(of: list, matching: find.text('Conversations')), findsNothing);
    expect(find.descendant(of: list, matching: find.byType(Group)), findsNothing, reason: 'rows, not a card of them');
    expect(find.descendant(of: list, matching: find.textContaining('AD5484', findRichText: true)), findsNothing, reason: 'no node ids in the list');
    Finder disc(String id) => find.descendant(of: find.descendant(of: find.byKey(ValueKey('chat-conv-$id')), matching: find.byType(ChatAvatar)), matching: find.byType(Container));
    for (final (id, colour) in [('*', C.accent), ('g6A11F0', chatColours[3])]) {
      final d = t.widget<Container>(disc(id)).decoration! as BoxDecoration;
      expect(d.color, colour, reason: 'a solid disc of its colour');
      expect(d.border, isNull, reason: 'no ring');
    }
    final name = t.widget<RichText>(
      find.descendant(of: find.byKey(const ValueKey('chat-conv-g6A11F0')), matching: find.byWidgetPredicate((w) => w is RichText && w.text.toPlainText() == long)),
    );
    expect(name.maxLines, isNull, reason: 'a name is never cut');
    expect(name.overflow, TextOverflow.clip);
    await t.tap(find.byKey(const ValueKey('chat-new')));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('chat-new-dm')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-new-group')), findsOneWidget);
    await done(t);
  });

  testWidgets("a direct message's thread: nothing typed, send is a microphone; held, the over talks in it; its voice messages play", (t) async {
    final audio = _Audio();
    Talk.I
      ..audio = audio
      ..ask = (l) async {
        asked.add(l);
        return true;
      };
    await app(t);
    final c = TalkChat.I;
    c
      ..keysOn = true
      ..myFp = '0011223344556677';
    c.keys['AD5484'] = ChatKey('8899aabbccddeeff');
    c.dmWith('AD5484');
    await t.pumpAndSettle();
    await t.tap(find.byKey(const ValueKey('chat-conv-AD5484')));
    await t.pumpAndSettle();
    Talk.I.line('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427,"conv":""}', 0);
    await t.pump();
    expect(find.byKey(const ValueKey('chat-send')), findsNothing, reason: 'nothing typed: the microphone');
    expect(find.byKey(const ValueKey('chat-talk')), findsOneWidget);
    asked.clear();
    final g = await t.startGesture(t.getCenter(find.byKey(const ValueKey('chat-talk'))));
    await t.pump();
    await t.pump(const Duration(milliseconds: 50));
    expect(asked, contains('talk pttapp on AD5484'), reason: 'held: the over talks in the conversation');
    Talk.I.line('TALKST {"state":"tx","refused":0,"peer":"","src":"app","ch":4,"mhz":2427,"conv":"AD5484"}', 0);
    await t.pump();
    expect(find.text('ON THE AIR: to car'), findsOneWidget, reason: 'the strip says so');
    await g.up();
    await t.pump(const Duration(milliseconds: 50));
    expect(Talk.I.pressed, isFalse);
    // one heard in it: its length, and its clip plays
    await t.runAsync(() => c.voiceIn(conv: 'AD5484', from: 'AD5484', mine: false, t: now, pcm: Int16List(2 * talkAudioRate)));
    await t.pump();
    final m = c.thread('AD5484').last;
    expect(find.text('0:02'), findsOneWidget);
    // its button's tap, run where a file can be read (a widget test's clock is not)
    final play = t.widget<InkWell>(find.byKey(ValueKey('chat-voice-${m.mid}'))).onTap!;
    await t.runAsync(() async {
      play();
      await Future<void>.delayed(const Duration(milliseconds: 100));
    });
    await t.pump();
    expect(Talk.I.playingClip, m.key);
    expect(audio.played, isNotEmpty, reason: 'its sound to the speaker');
    Talk.I.stopPlaying();
    // something typed: send again
    await t.enterText(find.byKey(const ValueKey('chat-text')), 'hello');
    await t.pump();
    expect(find.byKey(const ValueKey('chat-send')), findsOneWidget);
    expect(find.byKey(const ValueKey('chat-talk')), findsNothing);
    Talk.I.audio = TalkAudio.I;
    await done(t);
  });
}
