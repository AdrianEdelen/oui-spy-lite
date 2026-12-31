// A conversation's photo (lib/data/chat_photo.dart, TalkChat.setPhoto, views/chat_photo_view.dart):
// any picture cropped to a square of 128 pixels, a JPEG of a few KB that decodes, sharp enough for
// the circle and small enough for the mesh; a group's marked as its photo in a JPEG comment every
// decoder passes over, its group and info's version in it; a group's going to its members (its
// info, then the photo as a picture with no timer, never a message) and taken from them the same
// way, a newer one never undone by an older one, taken away by an info with an icon after it, sent
// again to someone put in; a direct message's on this device alone, kept across a restart; drawn
// in the circle wherever the conversation's picture is; picked on its info page.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/chat_photo.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/chat_info_view.dart';
import 'package:ouispy_mesh/views/chat_photo_view.dart';
import 'package:ouispy_mesh/views/chat_style.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';

/// A busy picture (a gradient under noise and shapes), as a JPEG: what a photo costs to encode.
Uint8List _picture(int w, int h) {
  final im = img.Image(width: w, height: h);
  var seed = 11;
  int rnd() => seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
  for (var y = 0; y < h; y++) {
    for (var x = 0; x < w; x++) {
      final n = rnd() % 40;
      im.setPixelRgb(x, y, (x * 255 ~/ w + n) % 256, (y * 255 ~/ h + n) % 256, ((x + y) * 3 + n) % 256);
    }
  }
  for (var k = 0; k < 30; k++) {
    img.fillCircle(im, x: rnd() % w, y: rnd() % h, radius: 8 + rnd() % 50, color: img.ColorRgb8(rnd() % 256, rnd() % 256, rnd() % 256));
  }
  return img.encodeJpg(im, quality: 92);
}

/// A photo as chatPhotoCrop makes one (128 pixels, a few KB), made directly: [shade] tells two apart.
Uint8List _photo({int shade = 90}) {
  final im = img.Image(width: chatPhotoSide, height: chatPhotoSide);
  for (var y = 0; y < chatPhotoSide; y++) {
    for (var x = 0; x < chatPhotoSide; x++) {
      im.setPixelRgb(x, y, (x * 2) % 256, shade, (y * 2) % 256);
    }
  }
  return img.encodeJpg(im, quality: 70);
}

Future<void> settle() async {
  for (var i = 0; i < 20; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

String _info(ChatInfo i) => base64Encode(i.encode());

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the photo itself', () {
    test('any picture cropped to a square of 128 pixels: a JPEG of a few KB that decodes; a small one made that size too; what is not a picture refused', () async {
      final s = await chatPhotoOpen(_picture(1600, 1200));
      expect(s, isNotNull);
      expect((s!.width, s.height), (1280, 960), reason: 'opened at its longer side 1280 at most');
      final jpg = await chatPhotoCrop(s.rgba, s.width, s.height, 160, 0, 960);
      s.dispose();
      expect(jpg, isNotNull);
      expect(jpg!.length, lessThanOrEqualTo(chatPhotoMax), reason: 'a few seconds on the mesh (${jpg.length} bytes)');
      final back = img.decodeJpg(jpg)!;
      expect((back.width, back.height), (chatPhotoSide, chatPhotoSide));
      // a square past the picture's edge: kept inside it
      final s2 = await chatPhotoOpen(_picture(300, 200));
      final edge = await chatPhotoCrop(s2!.rgba, s2.width, s2.height, 250, 150, 400);
      expect(img.decodeJpg(edge!)!.width, chatPhotoSide);
      // a small picture: still a photo of 128 pixels
      final small = await chatPhotoCrop(s2.rgba, s2.width, s2.height, 0, 0, 60);
      s2.dispose();
      expect(img.decodeJpg(small!)!.width, chatPhotoSide);
      expect(await chatPhotoOpen(Uint8List.fromList(utf8.encode('not a picture'))), isNull);
    });

    test("a group's photo's mark: its group and info's version in a JPEG comment every decoder passes over; taken out again as it was; none in any other picture", () async {
      final jpg = _photo();
      final marked = chatPhotoMark(jpg, 'g6A11F0', 9);
      expect(chatPhotoMarkOf(marked), (conv: 'g6A11F0', ver: 9));
      expect(chatPhotoUnmark(marked), jpg, reason: 'as it was made');
      expect(img.decodeJpg(marked)!.width, chatPhotoSide, reason: "the image library's decoder passes over it");
      final opened = await chatPhotoOpen(marked);
      expect(opened?.width, chatPhotoSide, reason: "and the platform's, which draws it");
      opened?.dispose();
      final again = chatPhotoMark(marked, 'g6A11F0', 12);
      expect(chatPhotoMarkOf(again), (conv: 'g6A11F0', ver: 12), reason: 'marked again: the new mark');
      expect(chatPhotoUnmark(again), jpg, reason: 'one mark, never two');
      expect(chatPhotoMarkOf(jpg), isNull, reason: 'any other picture');
      expect(chatPhotoMarkOf(Uint8List.fromList(List.generate(64, (i) => (i * 37) & 0xFF))), isNull);
      expect(chatPhotoMarkOf(marked.sublist(0, 12)), isNull, reason: 'cut short');
      expect(chatPhotoMarkOf(Uint8List.fromList(img.encodePng(img.Image(width: 4, height: 4)))), isNull);
    });
  });

  group('a conversation\'s photo in the chat', () {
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
      dir = await Directory.systemTemp.createTemp('chat_photo_test');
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
      TalkChat.stepWait = const Duration(milliseconds: 60);
      TalkChat.photoAfterInfo = const Duration(milliseconds: 10);
      m.nodes['AD5484'] = FleetNode({'id': 'AD5484', 'alias': 'car'});
      m.nodes['8D04A8'] = FleetNode({'id': '8D04A8', 'alias': 'woods'});
      asked.clear();
    });

    tearDown(() async {
      TalkChat.I.resetForTest();
      TalkChat.stepWait = const Duration(seconds: 4);
      TalkChat.photoAfterInfo = const Duration(seconds: 2);
      Talk.I.resetForTest();
      Board.I.detach();
      Board.I.reset();
      await settle();
      if (await dir.exists()) await dir.delete(recursive: true);
    });

    /// The board, faked: an info said back as its CHATINFO line (mine), a picture taken a piece at a
    /// time and said back as its CHATPIC line (mine). What came up of the picture: [onBoard].
    List<int> board(TalkChat c, {required String g}) {
      final onBoard = <int>[];
      var mid = 70;
      c.ask = (l) async {
        asked.add(l);
        unawaited(Future<void>.delayed(const Duration(milliseconds: 2), () {
          if (l.startsWith('chat info ')) {
            final b = l.split(' ')[3];
            c.line('CHATINFO {"from":"49709C","to":"*","g":"${g.substring(1)}","mid":${mid++},"b":"$b","mine":1,"old":0}', now);
          } else if (l.startsWith('chat picbegin')) {
            onBoard.clear();
            c.line('OK chat picbegin ${mid++}', 0);
          } else if (l.startsWith('chat picdata ')) {
            onBoard.addAll(base64Decode(l.split(' ')[3]));
            c.line('OK chat picdata ${onBoard.length}', 0);
          } else if (l == 'chat picsend') {
            final m = mid - 1;
            c.line('OK chat pic $m 9', 0);
            c.line('CHATPIC {"from":"49709C","to":"*","g":"${g.substring(1)}","mid":$m,"n":9,"size":${onBoard.length},"mine":1,"old":0,"rssi":0}', now);
          }
        }));
        return true;
      };
      return onBoard;
    }

    /// A picture heard whole in group [g] from [from]: its bytes, then its CHATPIC line.
    Future<void> heard(TalkChat c, String g, String from, int mid, Uint8List b, {bool old = false}) async {
      c.line('CHATPICD {"from":"$from","mid":$mid,"o":0,"b":"${base64Encode(b)}"}', now);
      c.line('CHATPIC {"from":"$from","to":"*","g":"${g.substring(1)}","mid":$mid,"n":9,"size":${b.length},"mine":0,"old":${old ? 1 : 0},"rssi":-61}', now);
      await settle();
    }

    List<String> notes(TalkChat c, String id) => [
      for (final m in c.thread(id))
        if (m.note && m.text.isNotEmpty) m.text,
    ];

    test("a group's photo set here: its info says the group shows its photo, then the photo goes up as a picture with no timer, marked for that info; in its thread a line, never a picture", () async {
      final c = TalkChat.I;
      final g = c.conv('g6A11F0')
        ..members = ['49709C', 'AD5484']
        ..ver = 3
        ..icon = 4
        ..colour = 2
        ..timer = 3
        ..name = 'crew';
      final onBoard = board(c, g: g.id);
      final jpg = _photo();
      expect(await c.setPhoto(g, jpg), isTrue);
      await settle();
      final i = ChatInfo.decode(base64Decode(asked.first.split(' ')[3]))!;
      expect((i.ver, i.icon, i.colour, i.timer, i.name), (4, chatPhotoIcon, 2, 3, 'crew'));
      expect(i.members, ['49709C', 'AD5484']);
      expect(asked[1], 'chat picbegin g6A11F0 ${onBoard.length}', reason: 'no timer: the photo is the group\'s, not a message');
      expect(onBoard, chatPhotoMark(jpg, 'g6A11F0', 4));
      expect(chatPhotoUnmark(Uint8List.fromList(onBoard)), jpg);
      expect(c.photoOf(g), onBoard, reason: 'shown here once its info came back');
      expect(File('${dir.path}/photos/g6A11F0-4.jpg').readAsBytesSync(), onBoard);
      expect(c.thread(g.id).where((m) => m.pic != null), isEmpty);
      expect(notes(c, g.id), ["You set the group's photo"]);
      expect(g.iconWas, 4, reason: 'what taking it away goes back to');
      // taken away: the icon it had, to the members
      asked.clear();
      expect(await c.removePhoto(g), isTrue);
      await settle();
      final out = ChatInfo.decode(base64Decode(asked.single.split(' ')[3]))!;
      expect((out.ver, out.icon), (5, 4));
      expect(c.photoOf(g), isNull);
      expect(File('${dir.path}/photos/g6A11F0-4.jpg').existsSync(), isFalse);
      expect(notes(c, g.id).last, "You took the group's photo away");
    });

    test("a group's photo heard: the group's picture once its info says so, said once in its thread; a copy, an older photo or an older info never undoes it; an info with an icon after it takes it away; another group's mark is a picture", () async {
      final c = TalkChat.I;
      final g = c.conv('g6A11F0')
        ..members = ['49709C', 'AD5484']
        ..ver = 3
        ..icon = 4
        ..name = 'crew';
      ChatInfo info(int ver, int icon) => ChatInfo(ver: ver, icon: icon, members: ['49709C', 'AD5484'], name: 'crew');
      c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":80,"b":"${_info(info(4, chatPhotoIcon))}","mine":0,"old":0}', now);
      expect((g.icon, g.iconWas, c.photoOf(g)), (chatPhotoIcon, 4, null), reason: 'its photo not here yet: its icon before it is drawn');
      final p4 = chatPhotoMark(_photo(), 'g6A11F0', 4);
      await heard(c, g.id, 'AD5484', 81, p4);
      expect(c.photoOf(g), p4);
      expect(notes(c, g.id), ["@AD5484 set the group's photo"]);
      expect(c.thread(g.id).where((m) => m.pic != null), isEmpty, reason: 'never a message');
      await heard(c, g.id, 'AD5484', 81, p4, old: true);
      expect(notes(c, g.id), hasLength(1), reason: 'the board saying it again: nothing new');
      await heard(c, g.id, 'AD5484', 82, chatPhotoMark(_photo(shade: 10), 'g6A11F0', 3));
      expect(c.photoOf(g), p4, reason: 'an older one');
      c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":83,"b":"${_info(info(3, 1))}","mine":0,"old":1}', now);
      expect(c.photoOf(g), p4, reason: 'an older info');
      c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":84,"b":"${_info(info(5, 2))}","mine":0,"old":0}', now);
      await settle();
      expect((c.photoOf(g), g.photo, g.icon), (null, null, 2), reason: 'an icon after it: gone');
      expect(File('${dir.path}/photos/g6A11F0-4.jpg').existsSync(), isFalse);
      expect(notes(c, g.id).last, "@AD5484 took the group's photo away");
      await heard(c, g.id, 'AD5484', 85, p4);
      expect(g.photo, isNull, reason: 'a late copy of the one taken away never brings it back');
      // another group's photo in this one: a picture as any other
      await heard(c, g.id, 'AD5484', 86, chatPhotoMark(_photo(), 'g000001', 9));
      expect(c.thread(g.id).where((m) => m.pic != null), hasLength(1));
    });

    test("someone put in a group with a photo gets it: the info, then the photo again, marked for that info, said nowhere", () async {
      final c = TalkChat.I;
      final g = c.conv('g6A11F0')
        ..members = ['49709C', 'AD5484']
        ..ver = 3
        ..icon = 4;
      c.line('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":80,"b":"${_info(ChatInfo(ver: 4, icon: chatPhotoIcon, members: ['49709C', 'AD5484']))}","mine":0,"old":0}', now);
      final jpg = _photo();
      await heard(c, g.id, 'AD5484', 81, chatPhotoMark(jpg, 'g6A11F0', 4));
      final onBoard = board(c, g: g.id);
      final before = notes(c, g.id).length;
      expect(await c.update(g, members: ['49709C', 'AD5484', '8D04A8']), isTrue);
      for (var k = 0; k < 6; k++) {
        await settle();
      }
      final i = ChatInfo.decode(base64Decode(asked.first.split(' ')[3]))!;
      expect((i.ver, i.icon), (5, chatPhotoIcon));
      expect(i.members, ['49709C', 'AD5484', '8D04A8']);
      expect(asked[1], 'chat picbegin g6A11F0 ${onBoard.length}');
      expect(chatPhotoMarkOf(Uint8List.fromList(onBoard)), (conv: 'g6A11F0', ver: 5));
      expect(chatPhotoUnmark(Uint8List.fromList(onBoard)), jpg);
      expect(notes(c, g.id).length - before, 1, reason: "the info's line (someone added) alone");
      expect(notes(c, g.id).last, contains('added'));
    });

    test("a direct message's photo is this device's alone: no line to the board, kept across a restart; an icon picked in its place, or Remove, takes it away", () async {
      final c = TalkChat.I;
      final dm = c.conv('AD5484');
      final jpg = _photo();
      expect(await c.setPhoto(dm, jpg), isTrue);
      expect(asked, isEmpty);
      expect(c.photoOf(dm), jpg);
      await Future<void>.delayed(const Duration(milliseconds: 600));
      c.resetForTest();
      c.folder = () async => dir;
      await c.load();
      final back = c.convs['AD5484']!;
      expect(c.photoOf(back), jpg, reason: 'kept across a restart');
      expect(await c.update(back, icon: 2), isTrue);
      expect((c.photoOf(back), back.icon), (null, 2), reason: 'an icon picked: in its place');
      await settle();
      expect(Directory('${dir.path}/photos').listSync(), isEmpty, reason: 'its file gone with it');
      expect(await c.setPhoto(back, jpg), isTrue);
      expect(await c.removePhoto(back), isTrue);
      expect(c.photoOf(back), isNull);
      expect(await c.setPhoto(c.conv(chatFleet), jpg), isFalse, reason: "the fleet's room has none");
    });

    testWidgets('drawn in the circle wherever the conversation\'s picture is; its icon without one; picked on its info page', (t) async {
      final c = TalkChat.I;
      final dm = c.conv('AD5484');
      final jpg = _photo();
      await t.runAsync(() => c.setPhoto(dm, jpg));
      await t.pumpWidget(MaterialApp(home: Row(children: [ChatAvatar(dm), ChatAvatar(c.conv('8D04A8'))])));
      expect(find.byKey(const ValueKey('chat-photo-AD5484')), findsOneWidget);
      expect(find.byKey(const ValueKey('chat-photo-8D04A8')), findsNothing);
      await t.pumpWidget(const MaterialApp(home: ChatInfoView('AD5484')));
      await t.pump();
      expect(find.byKey(const ValueKey('chat-photo-pick')), findsOneWidget);
      expect(find.byKey(const ValueKey('chat-photo-remove')), findsOneWidget);
      expect(find.text('A photo here is yours alone, as the name is: it never leaves this device.'), findsOneWidget);
      await t.tap(find.byKey(const ValueKey('chat-photo-remove')));
      await t.pump();
      expect(find.byKey(const ValueKey('chat-photo-remove')), findsNothing);
      expect(c.photoOf(dm), isNull);
      await t.pump(const Duration(milliseconds: 500)); // (the chat's save, after its pause)
    });

    testWidgets('the crop page: the picture opened under the circle, made a photo of 128 pixels when used', (t) async {
      final src = _picture(900, 600);
      Uint8List? got;
      await t.pumpWidget(
        MaterialApp(
          home: Builder(
            builder: (context) => TextButton(
              onPressed: () async => got = await Navigator.of(context).push<Uint8List>(MaterialPageRoute(builder: (_) => ChatPhotoCropView(src))),
              child: const Text('open'),
            ),
          ),
        ),
      );
      await t.tap(find.text('open'));
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      for (var k = 0; k < 40 && find.byKey(const ValueKey('chat-photo-crop')).evaluate().isEmpty; k++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
        await t.pump();
      }
      expect(find.byKey(const ValueKey('chat-photo-crop')), findsOneWidget);
      await t.tap(find.byKey(const ValueKey('chat-photo-use')));
      for (var k = 0; k < 60 && got == null; k++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
        await t.pump();
      }
      expect(got, isNotNull);
      final back = img.decodeJpg(got!)!;
      expect((back.width, back.height), (chatPhotoSide, chatPhotoSide));
      expect(got!.length, lessThanOrEqualTo(chatPhotoMax));
    });
  });
}
