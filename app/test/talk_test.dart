// TALK from the app (lib/data/talk.dart, views/talk_view.dart) with a board on a fake link and a
// fake speaker and microphone (both 16 kHz): the lease while a view is open (with the board's
// microphone when asked for; never from an OUI SPY, which has none), the board's TALKST lines (who
// has the floor, the channel and its frequency), voice packets (type 0x31) through the jitter
// buffer to the speaker (8 kHz ADPCM doubled, Opus as it is) and kept as a WAV with who, when, how
// long and how strong, played back and deleted; the board's microphone giving way to an over on
// the air; push to talk with this microphone (`talk pttapp on`, `talk up` frames: Opus to a board
// that carries it, else halved to ADPCM that decodes in a chain; END, `talk pttapp off`), refused
// while another talks; the board's microphone (`talk ptt`); the demux's hook; and the page.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fpv.dart' show linkPacket;
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/talk_codec.dart';
import 'package:ouispy_mesh/data/usb_link.dart' show ConsoleDemux;
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/chat_thread_view.dart';
import 'package:ouispy_mesh/views/talk_chat_view.dart' show chatTwoPaneWidth;
import 'package:ouispy_mesh/views/talk_view.dart';
import 'package:opus_codec/opus_codec.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';

/// The phone's speaker and microphone, faked: what was played, the microphone handed to the test.
class FakeAudio extends TalkAudio {
  final played = <Int16List>[];
  int starts = 0, stops = 0;
  bool allowed = true, askedPermission = false;
  void Function(Int16List pcm)? mic;
  @override
  bool get supported => true;
  @override
  Future<bool> playStart() async {
    starts++;
    return true;
  }

  @override
  Future<int> play(Int16List pcm) async {
    played.add(pcm);
    return 0;
  }

  @override
  Future<void> playStop() async => stops++;
  @override
  Future<bool> micPermission({bool ask = true}) async {
    if (ask) askedPermission = true;
    return allowed;
  }

  @override
  Future<bool> micStart(void Function(Int16List pcm) onPcm) async {
    mic = onPcm;
    return true;
  }

  @override
  Future<void> micStop() async => mic = null;

  Int16List get all => Int16List.fromList([for (final p in played) ...p]);
}

/// A tone at [hz], [n] samples from sample [from] ([rate]: a board's 8 kHz, or the app's 16).
Int16List tone(int n, {int from = 0, double hz = 440, double amp = 8000, int rate = talkRate}) =>
    Int16List.fromList([for (var i = 0; i < n; i++) (amp * math.sin(2 * math.pi * hz * (from + i) / rate)).round()]);

/// The same at the app's microphone's rate.
Int16List tone16(int n, {int from = 0, double hz = 440, double amp = 8000}) => tone(n, from: from, hz: hz, amp: amp, rate: talkAudioRate);

/// What the speaker gets of an ADPCM over heard in order: each frame decoded, doubled to 16 kHz.
Int16List up16(List<TalkFrame> frames) {
  final u = TalkUp2();
  final out = <int>[];
  for (final f in frames) {
    if (f.samples == 0) continue;
    final pcm = f.decode();
    if (out.isEmpty) u.prime(pcm.first);
    out.addAll(u.run(pcm));
  }
  return Int16List.fromList(out);
}

/// An over from an app's microphone as its board carries it (Opus, 16 kHz): [frames] of [tone16],
/// the last holding [last] samples (filled out with silence), END on it.
List<TalkFrame> opusOver(int sess, int frames, {int last = talkAudioFrameN, double hz = 300}) {
  final enc = OpusVoiceEncoder();
  final out = <TalkFrame>[];
  for (var k = 0; k < frames; k++) {
    final pcm = Int16List(talkAudioFrameN)..setAll(0, tone16(k == frames - 1 ? last : talkAudioFrameN, from: k * talkAudioFrameN, hz: hz));
    out.add(TalkFrame(codec: talkCodecOpus, sess: sess, seq: k, flags: k == frames - 1 ? talkFlagEnd : 0, data: enc.encode(pcm, cap: talkOpusMax)));
  }
  enc.dispose();
  return out;
}

/// What a decoder makes of [frames], in order and none lost.
List<Int16List> opusDecoded(List<TalkFrame> frames) {
  final dec = OpusVoiceDecoder();
  final out = [for (final f in frames) dec.decode(f.data)];
  dec.dispose();
  return out;
}

/// An over's frames as the talker's board makes them, each carrying its decoder's state.
List<TalkFrame> over(int sess, int frames, {int last = talkFrameN}) {
  final st = AdpcmState();
  return [
    for (var k = 0; k < frames; k++)
      () {
        final n = k == frames - 1 ? last : talkFrameN;
        final at = st.copy();
        return TalkFrame(sess: sess, seq: k, flags: k == frames - 1 ? talkFlagEnd : 0, st: at, data: adpcmEncode(st, tone(n, from: k * talkFrameN)));
      }(),
  ];
}

/// A voice packet as the board sends it: who, how strong, on which channel, then the body.
Uint8List voicePacket(TalkFrame f, {int kind = 1, List<int> id = const [0x1A, 0x2B, 0x3C], int rssi = -61, int ch = 4}) =>
    linkPacket(0x31, kind, f.seq, [...id, rssi & 0xFF, ch, ...f.build()!]);

/// A conversation's voice packet as the board hands it over opened (version 2): the body with its
/// conversation ([ck], [to]: the node it is for, or the group's id) after the header.
Uint8List convPacket(TalkFrame f, int ck, String to, {List<int> id = const [0x1A, 0x2B, 0x3C], int rssi = -61, int ch = 4}) {
  final v1 = f.build()!;
  final to3 = [for (var i = 0; i < 6; i += 2) int.parse(to.substring(i, i + 2), radix: 16)];
  final v2 = [talkWireVer2 << 4 | (v1[0] & 15), ...v1.sublist(1, 5), ck, ...to3, ...v1.sublist(5)];
  return linkPacket(0x31, 1, f.seq, [...id, rssi & 0xFF, ch, ...v2]);
}

Future<void> settle() async {
  for (var i = 0; i < 20; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(Lookup.I.load);
  late List<String> asked;
  late FakeAudio audio;
  late Directory dir;
  var now = 0;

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
    dir = await Directory.systemTemp.createTemp('talk_test');
    now = 1000;
    asked = [];
    final t = Talk.I;
    t.resetForTest();
    t
      ..timers = false
      ..ask = (l) async {
        asked.add(l);
        return true;
      }
      ..audio = (audio = FakeAudio())
      ..folder = (() async => dir)
      ..foreground = (() => true)
      ..ms = (() => now)
      ..wall = (() => 1764300000 + now / 1000);
    await t.load();
    final c = TalkChat.I;
    c.resetForTest();
    c
      ..ask = (l) async {
        asked.add(l);
        return true;
      }
      ..folder = (() async => dir)
      ..wall = (() => 1764300000 + now / 1000);
    await c.load();
    talkTab.value = 0;
    t.playHere = true;
    t.hearBoard = false;
    t.mic = TalkMic.app;
    asked.clear();
  });

  tearDown(() async {
    await settle(); // an over done writes its WAV in the background: it lands before the folder goes
    Talk.I.resetForTest();
    TalkChat.I.resetForTest();
    Board.I.detach();
    Board.I.reset();
    if (await dir.exists()) await dir.delete(recursive: true);
  });

  test("the lease: asked while a view is open, with the board's microphone when switched on; stopped when it closes", () async {
    final t = Talk.I;
    expect(t.supported, isTrue);
    expect(t.boardMic, isTrue, reason: 'a Recon has a microphone');
    t.view(true);
    expect(asked, ['talk app ${Talk.leaseS}', 'talk'], reason: 'the lease, and how it stands');
    expect(audio.starts, 1, reason: 'the speaker on, to play what comes');
    asked.clear();
    await t.setHearBoard(true);
    expect(asked, ['talk app ${Talk.leaseS} mic'], reason: "the board's microphone on at once");
    asked.clear();
    t.renew();
    expect(asked, ['talk app ${Talk.leaseS} mic'], reason: 'asked again every few seconds');
    asked.clear();
    t.view(false);
    expect(asked, ['talk app 0']);
    expect(audio.stops, 1, reason: 'the speaker off');
    asked.clear();
    t.renew();
    expect(asked, isEmpty, reason: 'no view: no lease');
  });

  test("an OUI SPY: it talks with the app's microphone, its own (none) greyed out and never asked for", () async {
    Board.I.detach();
    Board.I.reset();
    Board.I.attach(LocalMesh(App.I.m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"4943A8","role":"solo","kind":"ouispyblue","nodes":[]}');
    final t = Talk.I;
    expect(Board.I.ouiSpy, isTrue);
    expect(t.supported, isTrue, reason: 'it listens, and talks with the app');
    expect(t.boardMic, isFalse);
    await t.setHearBoard(true);
    await t.setMic(TalkMic.board);
    t.view(true);
    expect(asked.first, 'talk app ${Talk.leaseS}', reason: 'no `mic`: it has none');
    expect(t.micNow, TalkMic.app, reason: 'the press talks with the app');
    // a mesh-only OUI SPY build has no TALK at all
    Board.I.detach();
    Board.I.reset();
    Board.I.attach(LocalMesh(App.I.m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"A1B2C3","role":"solo","kind":"detector","nodes":[]}');
    expect(t.supported, isFalse);
    t.view(false);
  });

  test("the seal: what the board says seals the voice; enc alone (an older board) is the mesh's AES-256-GCM; none in the clear", () async {
    final t = Talk.I;
    expect(t.cipherShown, '', reason: 'nothing said yet: nothing shown');
    t.line('TALKST {"state":"idle","ch":4,"mhz":2427,"enc":1,"cipher":"AES-256-GCM"}', 0);
    expect(t.cipherShown, 'AES-256-GCM');
    t.line('TALKST {"state":"idle","ch":4,"mhz":2427,"enc":0,"cipher":"none"}', 0);
    expect(t.cipherShown, 'none', reason: 'no fleet key: in the clear');
    t.cipher = '';
    t.line('TALKST {"state":"idle","ch":4,"mhz":2427,"enc":1}', 0);
    expect(t.cipherShown, 'AES-256-GCM', reason: 'an older board: TALK has only sealed with the mesh\'s cipher');
  });

  test("TALKST: who has the floor, the channel and its frequency (worked out when the line has none); the board's ERR", () async {
    final t = Talk.I;
    t.view(true);
    Board.I.feed('TALKST {"state":"rx","refused":0,"peer":"1a2b3c","src":"dev","ch":4,"mhz":2427}');
    expect((t.state, t.refused, t.peer, t.src, t.ch, t.mhz), ('rx', false, '1A2B3C', 'dev', 4, 2427));
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"1A2B3C","src":"dev","ch":6}');
    expect((t.state, t.ch, t.mhz), ('idle', 6, 2437), reason: 'no mhz: 2407 + 5 x ch');
    Board.I.feed('TALKST {"state":"busy","refused":1,"peer":"1A2B3C","src":"dev"}');
    expect((t.state, t.refused, t.ch, t.mhz), ('busy', true, 6, 2437), reason: 'no channel in it: the one before stays');
    Board.I.feed('ERR talk ptt: no microphone on this board (it listens only)');
    expect(t.note, 'talk ptt: no microphone on this board (it listens only)');
    Board.I.feed('OK talk ptt off');
    expect(t.note, isEmpty);
    t.view(false);
  });

  test('voice heard: through the jitter buffer to the speaker, each frame once and in order, then kept as a WAV; played back and deleted', () async {
    final t = Talk.I;
    await t.setKeepClips(true);
    t.view(true);
    final frames = over(5, 6, last: 100);
    final expectPcm = up16(frames); // 8 kHz from the board, doubled for the speaker
    for (final f in frames) {
      t.packet(voicePacket(f));
      for (var i = 0; i < 4; i++) {
        now += 10;
        t.pump();
      }
    }
    for (var i = 0; i < 80; i++) {
      now += 10;
      t.pump();
    }
    expect(audio.all, expectPcm, reason: 'what played is what was sent, frame for frame');
    expect(t.signal.value?.rssi, -61);
    expect(t.signal.value?.ch, 4);
    expect(t.heardCh, 4);
    await settle();
    expect(t.overs, hasLength(1), reason: 'the over kept');
    final o = t.overs.single;
    expect((o.id, o.rssi, o.ch), ('1A2B3C', -61, 4));
    expect(o.secs, closeTo((5 * talkFrameN + 100) / talkRate, 1e-6));
    final wav = File('${dir.path}/${o.file}');
    expect(talkWavSamples(await wav.readAsBytes()), expectPcm, reason: 'the WAV holds the over');
    final index = jsonDecode(await File('${dir.path}/overs.json').readAsString()) as List;
    expect(TalkOver.fromJson(index.single)?.file, o.file);

    // played back: the same samples to the speaker
    audio.played.clear();
    await t.play(o);
    expect(t.playing, same(o));
    for (var i = 0; i < 200 && t.playing != null; i++) {
      now += 10;
      t.pump();
    }
    expect(audio.all, expectPcm);
    expect(t.playing, isNull, reason: 'done');

    // deleted off the phone
    await t.forget(o);
    expect(t.overs, isEmpty);
    expect(await wav.exists(), isFalse);
    expect(jsonDecode(await File('${dir.path}/overs.json').readAsString()), isEmpty);
    t.view(false);
  });

  test("clips: nothing heard is kept unless Keep what's heard is on (off at the start)", () async {
    final t = Talk.I;
    expect(t.keepClips, isFalse, reason: 'off unless switched on');
    t.view(true);
    for (final f in over(7, 5, last: 100)) {
      t.packet(voicePacket(f));
      now += 40;
      t.pump();
    }
    for (var i = 0; i < 30; i++) {
      now += 10;
      t.pump();
    }
    await settle();
    expect(t.overs, isEmpty, reason: 'played, not saved');
    expect(audio.played, isNotEmpty, reason: 'it still played live');
    t.view(false);
  });

  test("the channel: talk freq to a Recon (its C5 parks there), the mesh's own again; an OUI SPY stays on the mesh's", () async {
    final t = Talk.I;
    expect(t.freqSettable, isTrue);
    asked.clear();
    await t.setFreq(7);
    expect(asked, ['talk freq 7', 'talk']);
    t.line('TALK {"state":"idle","freq":7,"ch":7,"mhz":2442}', 0);
    expect((t.freq, t.ch, t.mhz), (7, 7, 2442));
    asked.clear();
    await t.setFreq(0);
    expect(asked, ['talk freq mesh', 'talk']);
    Board.I.detach();
    Board.I.reset();
    Board.I.attach(LocalMesh(App.I.m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"4943A8","role":"solo","kind":"ouispyblue","nodes":[]}');
    expect(t.freqSettable, isFalse, reason: 'one radio: the mesh is its channel');
    asked.clear();
    await t.setFreq(3);
    expect(asked, isEmpty);
  });

  test("a straggler of an over just done is not a new over; a frame that is not voice, or broken, plays nothing", () async {
    final t = Talk.I;
    t.view(true);
    for (final f in over(9, 3)) {
      t.packet(voicePacket(f));
      now += 40;
      t.pump();
    }
    for (var i = 0; i < 30; i++) {
      now += 10;
      t.pump();
    }
    expect(t.rxId, isEmpty, reason: 'its END played: done');
    final n = audio.played.length;
    // the END again, alone (the board sends it twice), and a frame of the airtime test
    t.packet(voicePacket(TalkFrame(sess: 9, seq: 3, flags: talkFlagEnd)));
    t.packet(voicePacket(TalkFrame(codec: talkCodecTest, sess: 0, seq: 1, data: Uint8List(40))));
    final broken = voicePacket(over(10, 1).first)..[20] ^= 0xFF; // its CRC no longer holds
    t.packet(broken);
    expect(t.bad, 1);
    for (var i = 0; i < 30; i++) {
      now += 10;
      t.pump();
    }
    expect(audio.played.length, n);
    expect(t.rxId, isEmpty);
    t.view(false);
  });

  test("the board's microphone (a = 2) plays until an over on the air comes, which goes first", () async {
    final t = Talk.I;
    await t.setHearBoard(true);
    t.view(true);
    final mic = over(1, 40);
    for (final f in mic.sublist(0, 3)) {
      t.packet(voicePacket(f, kind: 2, id: const [0x49, 0x70, 0x9C], rssi: 0, ch: 0));
      now += 40;
      t.pump();
    }
    expect(t.rxKind, 2);
    expect(t.signal.value, isNull, reason: "the board's own microphone is not a signal on the air");
    expect(audio.played, isNotEmpty);
    // an over on the air
    final air = over(7, 2);
    t.packet(voicePacket(air[0]));
    expect(t.rxKind, 1);
    expect(t.rxId, '1A2B3C');
    // the board's microphone meanwhile: not played
    t.packet(voicePacket(mic[3], kind: 2, id: const [0x49, 0x70, 0x9C], rssi: 0, ch: 0));
    expect(t.rxKind, 1);
    t.view(false);
    await t.setHearBoard(false);
  });

  test("a recording played goes before the board's microphone, which comes back once it is done", () async {
    final t = Talk.I;
    await t.setKeepClips(true);
    await t.setHearBoard(true);
    t.view(true);
    for (final f in over(3, 2)) {
      t.packet(voicePacket(f));
      now += 40;
      t.pump();
    }
    for (var i = 0; i < 30; i++) {
      now += 10;
      t.pump();
    }
    await settle();
    final o = t.overs.single;
    final mic = over(1, 60);
    var k = 0;
    void micFrame() => t.packet(voicePacket(mic[k++], kind: 2, id: const [0x49, 0x70, 0x9C], rssi: 0, ch: 0));
    micFrame();
    micFrame();
    expect(t.rxKind, 2);
    await t.play(o);
    expect(t.playing, same(o));
    expect(t.rxKind, 0, reason: "the board's microphone gave way");
    micFrame();
    expect(t.rxKind, 0, reason: 'and waits while the recording plays');
    for (var i = 0; i < 60 && t.playing != null; i++) {
      now += 10;
      t.pump();
    }
    expect(t.playing, isNull);
    micFrame();
    expect(t.rxKind, 2, reason: 'back once it is done');
    t.view(false);
    await t.setHearBoard(false);
  });

  test('push to talk with this microphone: pttapp on, a frame every 40 ms that decode in a chain, END, pttapp off', () async {
    final t = Talk.I;
    t.view(true);
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427}');
    asked.clear();
    await t.press(true);
    expect(t.pressed, isTrue);
    expect(asked, ['talk pttapp on']);
    expect(audio.mic, isNotNull, reason: 'the microphone on');
    final spoken = tone16(5 * talkAudioFrameN + 200, hz: 700);
    for (var off = 0; off < spoken.length; off += 320) {
      now += 20;
      audio.mic!(Int16List.sublistView(spoken, off, math.min(off + 320, spoken.length)));
      await settle();
    }
    expect(asked.where((l) => l.startsWith('talk up ')), hasLength(5), reason: 'one a frame, as each fills');
    await t.press(false);
    expect(audio.mic, isNull, reason: 'the microphone off');
    for (var i = 0; i < 5 && !asked.contains('talk pttapp off'); i++) {
      now += 40;
      t.txTick();
      await settle();
    }
    expect(asked.last, 'talk pttapp off');
    final bodies = [
      for (final l in asked)
        if (l.startsWith('talk up ')) TalkFrame.parse(base64Decode(l.substring(8)))!,
    ];
    expect(bodies, hasLength(6));
    expect([for (final f in bodies) f.seq], [0, 1, 2, 3, 4, 5]);
    expect([for (final f in bodies) f.end], [false, false, false, false, false, true], reason: 'END on the last');
    expect(bodies.every((f) => f.codec == talkCodecAdpcm), isTrue, reason: 'the board said nothing of Opus: ADPCM, as every board plays');
    expect([for (final f in bodies) f.samples], [320, 320, 320, 320, 320, 100], reason: '16 kHz halved to 8; the last holds what was left');
    expect(bodies.every((f) => f.sess == bodies.first.sess), isTrue);
    // each frame's header is where the one before left the decoder: a chain, any of them alone
    final d = AdpcmState();
    for (final f in bodies) {
      expect((f.st.pred, f.st.index), (d.pred, d.index));
      adpcmDecode(d, f.data);
    }
    expect(asked.first, 'talk pttapp on');
  });

  test('refused (another has the floor): no frames go, and the press ends with pttapp off alone', () async {
    final t = Talk.I;
    t.view(true);
    asked.clear();
    await t.press(true);
    Board.I.feed('TALKST {"state":"busy","refused":1,"peer":"1A2B3C","src":"dev","ch":4,"mhz":2427}');
    for (var k = 0; k < 4; k++) {
      now += 20;
      audio.mic!(tone16(320, from: k * 320));
      await settle();
    }
    expect(asked.where((l) => l.startsWith('talk up ')), isEmpty);
    await t.press(false);
    await settle();
    expect(asked, ['talk pttapp on', 'talk pttapp off']);
  });

  test("with the board's microphone: talk ptt on and off; the microphone here is never asked for", () async {
    final t = Talk.I;
    t.view(true);
    await t.setMic(TalkMic.board);
    asked.clear();
    await t.press(true);
    await t.press(false);
    expect(asked, ['talk ptt on', 'talk ptt off']);
    expect(audio.askedPermission, isFalse);
    await t.setMic(TalkMic.app);
  });

  test("the microphone not allowed: asked for once, and nothing goes on the air", () async {
    final t = Talk.I;
    t.view(true);
    asked.clear();
    audio.allowed = false;
    await t.press(true);
    expect(audio.askedPermission, isTrue);
    expect(t.pressed, isFalse);
    expect(t.note, contains('not allowed'));
    expect(asked, isEmpty);
  });

  /// [frames] heard (each as [pkt] makes it), the player run through them and after.
  void hear(List<TalkFrame> frames, Uint8List Function(TalkFrame f) pkt) {
    final t = Talk.I;
    for (final f in frames) {
      t.packet(pkt(f));
      for (var i = 0; i < 4; i++) {
        now += 10;
        t.pump();
      }
    }
    for (var i = 0; i < 80; i++) {
      now += 10;
      t.pump();
    }
  }

  test("a conversation's over: heard with no view open (the board sends it whatever shows), played in front, kept in its thread as a voice message", () async {
    final t = Talk.I, c = TalkChat.I;
    final frames = over(9, 4, last: 120);
    final pcm = up16(frames);
    hear(frames, (f) => convPacket(f, talkCkDm, '49709C'));
    expect(audio.all, pcm, reason: 'played: the app is in front');
    await settle();
    final m = c.thread('1A2B3C').single;
    expect(m.voice, closeTo((3 * talkFrameN + 120) / talkRate, 1e-6));
    expect((m.mine, m.from, m.sealed), (false, '1A2B3C', true));
    expect(talkWavSamples(File('${dir.path}/${m.clip}').readAsBytesSync()), pcm, reason: 'its sound kept for its thread');
    expect(c.convs['1A2B3C']!.unread, 1, reason: 'counted, as a message is');
    expect(t.overs, isEmpty, reason: "not one of the Talk tab's recordings");
    // a group's: in the group's thread
    hear(over(10, 2), (f) => convPacket(f, talkCkGrp, '6A11F0'));
    await settle();
    expect(c.thread('g6A11F0').single.voice, closeTo(2 * talkFrameN / talkRate, 1e-6));
  });

  test("not in front: a conversation's over does not play, and is kept for its thread all the same", () async {
    final t = Talk.I;
    t.foreground = () => false;
    hear(over(11, 3), (f) => convPacket(f, talkCkGrp, '6A11F0'));
    expect(audio.played, isEmpty);
    await settle();
    expect(TalkChat.I.thread('g6A11F0').single.clip, isNotNull);
    t.foreground = () => true;
  });

  test("the fleet's voice with only a conversation's thread open: not played, not kept (the Talk tab's own)", () async {
    final t = Talk.I;
    await t.setKeepClips(true);
    t.view(true, fleet: false);
    hear(over(12, 3), voicePacket);
    expect(audio.played, isEmpty);
    await settle();
    expect(t.overs, isEmpty);
    t.view(false, fleet: false);
  });

  test("push to talk in a conversation: pttapp on its node, frames up as before, pttapp off; the over kept in its thread as yours, with its sound", () async {
    final t = Talk.I, c = TalkChat.I;
    t.view(true, fleet: false);
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427,"conv":""}');
    expect(t.convVoice, isTrue, reason: 'its TALKST says conv: the board talks in conversations');
    asked.clear();
    await t.press(true, conv: 'AD5484');
    expect(asked, ['talk pttapp on AD5484']);
    expect(t.pressConv, 'AD5484');
    Board.I.feed('TALKST {"state":"tx","refused":0,"peer":"","src":"app","ch":4,"mhz":2427,"conv":"AD5484"}');
    expect(t.conv, 'AD5484');
    final spoken = tone16(3 * talkAudioFrameN, hz: 500);
    for (var off = 0; off < spoken.length; off += 320) {
      now += 20;
      audio.mic!(Int16List.sublistView(spoken, off, off + 320));
      await settle();
    }
    expect(asked.where((l) => l.startsWith('talk up ')), hasLength(3), reason: 'its frames go up as ever (the board seals them for it)');
    await t.press(false);
    for (var i = 0; i < 5 && !asked.contains('talk pttapp off'); i++) {
      now += 40;
      t.txTick();
      await settle();
    }
    expect(asked.last, 'talk pttapp off');
    await settle();
    final m = c.thread('AD5484').single;
    expect((m.mine, m.from), (true, '49709C'));
    expect(m.voice, closeTo(3 * talkFrameN / talkRate, 1e-6));
    expect(talkWavSamples(File('${dir.path}/${m.clip}').readAsBytesSync())!.length, 3 * talkAudioFrameN, reason: 'what the microphone said, at its 16 kHz');
    expect(t.pressConv, isNull);
  });

  test("refused in a conversation (the board has no key for it): nothing kept, the board's word shown for it", () async {
    final t = Talk.I;
    t.view(true, fleet: false);
    await t.press(true, conv: 'AD5484');
    Board.I.feed('ERR talk: no key for that yet: asked for it, talk again in a moment');
    for (var k = 0; k < 4; k++) {
      now += 20;
      audio.mic!(tone16(320, from: k * 320));
      await settle();
    }
    await t.press(false);
    await settle();
    expect(TalkChat.I.thread('AD5484'), isEmpty);
    expect(t.note, contains('no key for that yet'));
    expect(t.lastConv, 'AD5484');
  });

  test("refused in a direct message whose board did not answer for a post-quantum key: said plainly, nothing kept", () async {
    final t = Talk.I;
    t.view(true, fleet: false);
    await t.press(true, conv: 'AD5484');
    Board.I.feed('ERR talk: AD5484 did not answer for a post-quantum key (out of range, or firmware from before): nothing goes to it');
    await t.press(false);
    await settle();
    expect(TalkChat.I.thread('AD5484'), isEmpty);
    expect(t.note, startsWith("AD5484's board did not answer for a post-quantum key"));
    expect(t.note, contains('Nothing you say goes to it'));
  });

  test("with the board's microphone in a group: talk ptt on g..., kept as yours with how long it was (no sound of it here)", () async {
    final t = Talk.I;
    await t.setMic(TalkMic.board);
    t.view(true, fleet: false);
    asked.clear();
    await t.press(true, conv: 'g6A11F0');
    expect(asked, ['talk ptt on g6A11F0']);
    Board.I.feed('TALKST {"state":"tx","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427,"conv":"g6A11F0"}');
    now += 2500;
    await t.press(false);
    expect(asked.last, 'talk ptt off');
    await settle();
    final m = TalkChat.I.thread('g6A11F0').single;
    expect((m.mine, m.clip), (true, null));
    expect(m.voice, closeTo(2.5, 0.01));
    await t.setMic(TalkMic.app);
  });

  test("an app's over in Opus (16 kHz): each frame decoded once and in turn, to the speaker as it was made; kept as a WAV", () async {
    final t = Talk.I;
    await t.setKeepClips(true);
    t.view(true);
    final frames = opusOver(21, 6, last: 200);
    final want = Int16List.fromList([for (final p in opusDecoded(frames)) ...p]);
    hear(frames, voicePacket);
    expect(audio.all, want, reason: 'what played is what the decoder makes of it, frame for frame');
    await settle();
    final o = t.overs.single;
    expect(o.secs, closeTo(6 * talkFrameMs / 1000, 1e-6), reason: 'six 40 ms frames (the last filled out)');
    expect(talkWavSamples(File('${dir.path}/${o.file}').readAsBytesSync()), want, reason: 'the WAV holds it, at 16 kHz');
    t.view(false);
  });

  test('Opus, a frame lost and one out of turn: the lost one made again from the redundancy of the one after it; the late one goes', () async {
    final t = Talk.I;
    t.view(true);
    final frames = opusOver(22, 10, hz: 220);
    final dec = OpusVoiceDecoder();
    final want = <int>[
      for (final k in [0, 1, 2]) ...dec.decode(frames[k].data),
      ...dec.decode(frames[4].data, fec: true), // 3, never heard
      ...dec.decode(frames[4].data),
      ...dec.decode(frames[6].data, fec: true), // 5: its own comes after 6, too late
      for (final k in [6, 7, 8, 9]) ...dec.decode(frames[k].data),
    ];
    dec.dispose();
    hear([for (final k in [0, 1, 2, 4, 6, 5, 7, 8, 9]) frames[k]], voicePacket);
    expect(audio.all, Int16List.fromList(want), reason: 'ten frames in turn, none twice');
    t.view(false);
  });

  test("a conversation's over in Opus: played in front and kept in its thread as it was decoded", () async {
    final c = TalkChat.I;
    final frames = opusOver(23, 5, last: 320);
    final want = Int16List.fromList([for (final p in opusDecoded(frames)) ...p]);
    hear(frames, (f) => convPacket(f, talkCkDm, '49709C'));
    expect(audio.all, want);
    await settle();
    final m = c.thread('1A2B3C').single;
    expect(m.voice, closeTo(5 * talkFrameMs / 1000, 1e-6));
    expect(talkWavSamples(File('${dir.path}/${m.clip}').readAsBytesSync()), want, reason: 'its sound kept for its thread');
  });

  test('push to talk to a board that carries Opus ("opus":1): an Opus frame every 40 ms, END on the last (filled out), all decoding in turn', () async {
    final t = Talk.I;
    t.view(true);
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427,"opus":1}');
    expect(t.boardOpus, isTrue);
    asked.clear();
    await t.press(true);
    final spoken = tone16(3 * talkAudioFrameN + 200, hz: 300);
    for (var off = 0; off < spoken.length; off += 320) {
      now += 20;
      audio.mic!(Int16List.sublistView(spoken, off, math.min(off + 320, spoken.length)));
      await settle();
    }
    expect(asked.where((l) => l.startsWith('talk up ')), hasLength(3), reason: 'one a frame, as each fills');
    await t.press(false);
    for (var i = 0; i < 5 && !asked.contains('talk pttapp off'); i++) {
      now += 40;
      t.txTick();
      await settle();
    }
    expect(asked.last, 'talk pttapp off');
    final bodies = [
      for (final l in asked)
        if (l.startsWith('talk up ')) TalkFrame.parse(base64Decode(l.substring(8)))!,
    ];
    expect([for (final f in bodies) f.codec], List.filled(4, talkCodecOpus));
    expect([for (final f in bodies) f.seq], [0, 1, 2, 3]);
    expect([for (final f in bodies) f.end], [false, false, false, true], reason: 'END on the last, with what was left');
    expect(bodies.every((f) => f.data.isNotEmpty && f.data.length <= talkOpusMax), isTrue, reason: "each inside the board's frame");
    final dec = OpusVoiceDecoder();
    final out = [for (final f in bodies) dec.decode(f.data)];
    dec.dispose();
    expect(out.every((p) => p.length == talkAudioFrameN), isTrue);
    final rms = math.sqrt(out[2].fold(0.0, (a, v) => a + v * v.toDouble()) / talkAudioFrameN);
    expect(rms, greaterThan(300), reason: 'the voice came through');
  });

  test('the demux: a voice packet goes to TALK, never to the receivers', () {
    final lines = <String>[], pkts = <List<int>>[], voice = <List<int>>[];
    final was = ConsoleDemux.onVoice;
    ConsoleDemux.onVoice = voice.add;
    addTearDown(() => ConsoleDemux.onVoice = was);
    final d = ConsoleDemux(lines.add, pkts.add);
    final p = voicePacket(over(1, 1).first);
    d.feed([...'TALKST {"state":"rx"}\n'.codeUnits, ...p, ...'OK\n'.codeUnits]);
    expect(lines, ['TALKST {"state":"rx"}', 'OK']);
    expect(voice, [p]);
    expect(pkts, isEmpty);
  });

  testWidgets('the tab: the lease only while it is on view; another tab or a page over it lets go, and the C5 with it', (tester) async {
    // a tab out of sight stays built (main.dart's IndexedStack turns its tickers off)
    final shown = ValueNotifier(true);
    await tester.pumpWidget(MaterialApp(
      theme: buildTheme(),
      home: Scaffold(body: ValueListenableBuilder<bool>(valueListenable: shown, builder: (_, on, _) => TickerMode(enabled: on, child: const TalkView()))),
    ));
    await tester.pump();
    expect(asked.first, 'talk app ${Talk.leaseS}', reason: 'on view: the lease');
    asked.clear();
    shown.value = false;
    await tester.pump();
    await tester.pump();
    expect(asked, contains('talk app 0'), reason: 'out of view: let go');
    asked.clear();
    shown.value = true;
    await tester.pump();
    await tester.pump();
    expect(asked, contains('talk app ${Talk.leaseS}'), reason: 'on view again: the lease again');
    asked.clear();
    await tester.pumpWidget(const SizedBox());
    await tester.pump();
    expect(asked, contains('talk app 0'), reason: 'gone: let go');
  });

  Future<void> showProjectedTalk(WidgetTester tester, ValueNotifier<bool> visible) async {
    CarScreen.I.casts(true);
    addTearDown(() {
      AutoFinger.I.reset();
      CarScreen.I.casts(false);
    });
    await tester.pumpWidget(MaterialApp(
      theme: buildTheme(),
      home: Scaffold(body: ValueListenableBuilder<bool>(valueListenable: visible, builder: (_, on, _) => TickerMode(enabled: on, child: const TalkView()))),
    ));
    await tester.pump();
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427}');
    await tester.pump();
    asked.clear();
  }

  Future<void> carClick(WidgetTester tester) async {
    final point = tester.getCenter(find.byKey(const ValueKey('talk-button'))) * tester.view.devicePixelRatio;
    AutoFinger.I.take('click', [point.dx, point.dy]);
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 100));
  }

  testWidgets('projected TALK stays live between car clicks and sends audio and a stop', (tester) async {
    await showProjectedTalk(tester, ValueNotifier(true));
    final t = Talk.I;
    await carClick(tester);
    expect(t.pressed, isTrue);
    expect(audio.mic, isNotNull);
    expect(asked, contains('talk pttapp on'));
    expect(find.text('TAP TO STOP'), findsOneWidget);
    Board.I.feed('TALKST {"state":"tx","refused":0,"src":"app"}');
    await tester.pump(const Duration(seconds: 2));
    now += 2000;
    audio.mic!(tone16(talkAudioFrameN));
    await tester.pump();
    expect(asked.any((s) => s.startsWith('talk up ')), isTrue);
    await carClick(tester);
    expect(t.pressed, isFalse);
    expect(audio.mic, isNull);
    expect(find.text('TAP TO TALK'), findsOneWidget);
    for (var i = 0; i < 4; i++) {
      now += 40;
      t.txTick();
      await tester.pump();
    }
    expect(asked.last, 'talk pttapp off');
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1));
  });

  testWidgets('projected TALK releases on timeout, navigation, refusal and handoff', (tester) async {
    final visible = ValueNotifier(true);
    await showProjectedTalk(tester, visible);
    final t = Talk.I;
    Future<void> begin() async {
      now += 1000;
      await carClick(tester);
      expect(t.pressed, isTrue);
      expect(audio.mic, isNotNull);
    }
    void stopped() {
      expect(t.pressed, isFalse);
      expect(audio.mic, isNull);
    }

    await begin();
    await tester.pump(const Duration(seconds: 30));
    stopped();
    await begin();
    visible.value = false;
    await tester.pump();
    stopped();
    visible.value = true;
    await tester.pump();
    await tester.pump();
    await begin();
    Board.I.feed('TALKST {"state":"busy","refused":1,"peer":"1A2B3C"}');
    await tester.pump();
    stopped();
    Board.I.feed('TALKST {"state":"idle","refused":0}');
    await tester.pump();
    await begin();
    CarScreen.I.casts(false);
    stopped();
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1));
  });

  testWidgets('projected TALK handles a denied mic, the board mic and closing the view', (tester) async {
    final t = Talk.I;
    await showProjectedTalk(tester, ValueNotifier(true));
    audio.allowed = false;
    await carClick(tester);
    expect(audio.askedPermission, isTrue);
    expect(t.pressed, isFalse);
    expect(audio.mic, isNull);
    expect(asked, isEmpty);
    expect(find.textContaining('not allowed'), findsOneWidget);
    t.mic = TalkMic.board;
    await carClick(tester);
    expect(asked, ['talk ptt on']);
    expect(t.pressed, isTrue);
    expect(audio.mic, isNull);
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1));
    expect(asked.where((line) => line == 'talk ptt off'), hasLength(1));
    expect(t.pressed, isFalse);
  });

  testWidgets('a physical microphone button releases on lift or cancellation', (tester) async {
    final t = Talk.I;
    await tester.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: TalkView())));
    await tester.pump();
    expect(find.text('HOLD TO TALK'), findsOneWidget);
    for (final cancel in [false, true]) {
      final finger = await tester.startGesture(tester.getCenter(find.byKey(const ValueKey('talk-button'))));
      await tester.pump(const Duration(seconds: 1));
      expect(t.pressed, isTrue);
      expect(audio.mic, isNotNull);
      if (cancel) {
        await finger.cancel();
      } else {
        await finger.up();
      }
      await tester.pump();
      expect(t.pressed, isFalse);
      expect(audio.mic, isNull);
    }
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1));
  });

  testWidgets('the page: the frequency at the top, who talks, the OUI SPY\'s microphone greyed, the button held', (tester) async {
    final t = Talk.I;
    await tester.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: TalkView())));
    await tester.pump();
    expect(asked.first, 'talk app ${Talk.leaseS}', reason: 'open: the lease');
    Board.I.feed('TALKST {"state":"rx","refused":0,"peer":"1A2B3C","src":"dev","ch":4,"mhz":2427,"enc":1,"cipher":"AES-256-GCM"}');
    await tester.pump();
    expect(find.text('2427'), findsOneWidget);
    expect(find.text('CH 4'), findsOneWidget);
    expect(find.text('AES-256-GCM'), findsOneWidget, reason: 'the seal by the channel, before the state');
    expect(tester.getRect(find.text('AES-256-GCM')).left, greaterThan(tester.getRect(find.text('CH 4')).right));
    expect(tester.getRect(find.text('AES-256-GCM')).right, lessThan(tester.getRect(find.text('RX')).left));
    expect(find.text('1A2B3C is talking'), findsOneWidget);
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"1A2B3C","src":"dev","ch":4,"mhz":2427}');
    await tester.pump();
    asked.clear();
    await tester.startGesture(tester.getCenter(find.byKey(const ValueKey('talk-button'))));
    await tester.pump();
    expect(t.pressed, isTrue);
    expect(asked, contains('talk pttapp on'));
    await t.press(false);
    await tester.pump();
    // an OUI SPY: its microphone greyed out, the switch for it too
    Board.I.feed('TLM {"v":1,"id":"4943A8","role":"solo","kind":"ouispyblue","nodes":[]}');
    Board.I.family = BoardFamily.ouispy;
    Board.I.fwKind = ouispyBlueKind;
    t.notifyListeners();
    await tester.pump();
    final seg = tester.widget<Seg<TalkMic>>(find.byKey(const ValueKey('talk-mic')));
    expect(seg.off, contains(TalkMic.board));
    final sw = tester.widget<Switch>(find.byKey(const ValueKey('talk-hear-board')));
    expect(sw.onChanged, isNull);
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1)); // (the board's own redraw timer)
    expect(asked.last, 'talk app 0', reason: 'closed: the lease let go');
  });

  testWidgets('the seal fits a phone (360 wide): the longest frequency, NOT ENCRYPTED and BUSY on one row, nothing cut', (tester) async {
    tester.view.physicalSize = const Size(720, 1480);
    tester.view.devicePixelRatio = 2;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: TalkView())));
    await tester.pump();
    Board.I.feed('TALKST {"state":"busy","refused":1,"peer":"1A2B3C","src":"dev","ch":11,"mhz":2462,"enc":0,"cipher":"none"}');
    await tester.pump();
    expect(find.text('NOT ENCRYPTED'), findsOneWidget);
    expect(tester.takeException(), isNull, reason: 'no overflow');
    final seal = tester.getRect(find.byKey(const ValueKey('talk-seal')));
    expect(seal.right, lessThanOrEqualTo(360));
    expect(tester.getRect(find.text('BUSY')).right, lessThanOrEqualTo(360), reason: 'the state word whole');
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1)); // (the board's own redraw timer)
  });

  testWidgets('renders: Voice and Chat, phone (412 x 915), tablet upright (768 x 1024) and on its side (1024 x 768), desktop (1280 x 800), nothing overflowing', (tester) async {
    final png = Platform.environment['TALK_PNG_DIR'];
    if (png != null) {
      await tester.runAsync(() async {
        final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
        for (final f in manifest.cast<Map<String, dynamic>>()) {
          final loader = FontLoader(f['family'] as String);
          for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
            loader.addFont(rootBundle.load(a['asset'] as String));
          }
          await loader.load();
        }
      });
    }
    final shot = GlobalKey();
    Future<void> snap(String name) async {
      if (png == null) return;
      await tester.pump(const Duration(milliseconds: 300));
      await tester.runAsync(() async {
        final b = shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
        final img = await b.toImage(pixelRatio: 2);
        final bytes = await img.toByteData(format: ui.ImageByteFormat.png);
        Directory(png).createSync(recursive: true);
        File('$png/$name.png').writeAsBytesSync(bytes!.buffer.asUint8List());
      });
    }
    App.I.m.nodes['AD5484'] = FleetNode({'id': 'AD5484', 'alias': 'car'});
    App.I.m.nodes['8D04A8'] = FleetNode({'id': '8D04A8', 'alias': 'woods'});
    for (final (w, h, name) in const [(412.0, 915.0, 'phone'), (768.0, 1024.0, 'tablet'), (1024.0, 768.0, 'tablet-side'), (1280.0, 800.0, 'desktop')]) {
      tester.view.physicalSize = Size(w * 2, h * 2);
      tester.view.devicePixelRatio = 2;
      talkTab.value = 0;
      // (the whole app in the shot: a phone's thread is a page over the tab)
      await tester.pumpWidget(RepaintBoundary(key: shot, child: MaterialApp(theme: buildTheme(), debugShowCheckedModeBanner: false, home: const Scaffold(body: TalkView()))));
      await tester.pump();
      Board.I.feed('TALKST {"state":"rx","refused":0,"peer":"AD5484","src":"dev","ch":4,"mhz":2427,"enc":1,"cipher":"AES-256-GCM"}');
      await tester.pump();
      expect(tester.takeException(), isNull, reason: 'voice, $name');
      expect(find.byKey(const ValueKey('talk-walkie')), w >= talkWideFrom ? findsOneWidget : findsNothing, reason: 'two columns only on a wide window, $name');
      await snap('talk-voice-$name');
      await tester.tap(find.text('CHAT'));
      await tester.pump();
      // the fleet's room, a direct message, a group (its info, then its messages) and pictures
      final info = ChatInfo(ver: 1, icon: 4, colour: 3, members: ['49709C', 'AD5484', '8D04A8'], name: 'North lot');
      Board.I.feed('CHATINFO {"from":"AD5484","to":"*","g":"6A11F0","mid":90,"b":"${base64Encode(info.encode())}","mine":0,"old":0}');
      Board.I.feed('CHAT {"from":"8D04A8","to":"*","g":"6A11F0","mid":91,"text":"two trucks at the gate, no plates","mine":0,"old":0,"rssi":-70,"tm":3}');
      Board.I.feed('CHAT {"from":"AD5484","to":"*","mid":101,"text":"parked at the north lot, mesh looks good from here","mine":0,"old":0,"rssi":-58}');
      Board.I.feed('CHAT {"from":"49709C","to":"*","mid":102,"text":"copy, heading over now \u{1F44D}","mine":1,"old":0,"rssi":0}');
      Board.I.feed('CHAT {"from":"8D04A8","to":"49709C","mid":103,"text":"drone over the treeline again, same one as earlier","mine":0,"old":0,"rssi":-77}');
      Board.I.feed('CHAT {"from":"49709C","to":"8D04A8","mid":104,"text":"on it","mine":1,"old":0,"rssi":0}');
      Board.I.feed('CHATACK {"mid":102,"by":"AD5484"}');
      Board.I.feed('CHATACK {"mid":102,"by":"8D04A8"}');
      Board.I.feed('CHATACK {"mid":104,"by":"8D04A8"}');
      // a picture from the car (a dusk sky over a treeline, as a phone would send it) and one lost
      await tester.runAsync(() async {
        final im = img.Image(width: 480, height: 320);
        for (var y = 0; y < 320; y++) {
          for (var x = 0; x < 480; x++) {
            final ridge = 210 + (18 * math.sin(x / 37) + 9 * math.sin(x / 11)).round();
            im.setPixelRgb(x, y, y > ridge ? 12 : 40 + y ~/ 3, y > ridge ? 22 : 60 + y ~/ 4, y > ridge ? 18 : 120 - y ~/ 6);
          }
        }
        img.fillCircle(im, x: 330, y: 120, radius: 6, color: img.ColorRgb8(240, 240, 255)); // the drone's light
        final jpg = img.encodeJpg(im, quality: 60);
        Board.I.feed('CHATPICD {"from":"AD5484","mid":105,"o":0,"b":"${base64Encode(jpg)}"}');
        Board.I.feed('CHATPIC {"from":"AD5484","to":"*","mid":105,"n":${(jpg.length + 175) ~/ 176},"size":${jpg.length},"mine":0,"old":0,"rssi":-61}');
        await Future<void>.delayed(const Duration(milliseconds: 200));
        Board.I.feed('CHATPIC {"from":"8D04A8","to":"*","mid":106,"n":75,"lost":1,"had":71}');
        await Future<void>.delayed(const Duration(milliseconds: 50));
        await precacheImage(FileImage(File('${dir.path}/pics/AD5484-105.jpg')), shot.currentContext!);
      });
      await tester.pump();
      expect(tester.takeException(), isNull, reason: 'chats, $name');
      expect(find.text('North lot'), findsWidgets);
      await snap('talk-chats-$name');
      // the fleet's thread: a page of its own on a phone, beside the list on a wide window
      await tester.tap(find.byKey(const ValueKey('chat-conv-*')));
      await tester.pumpAndSettle();
      await tester.runAsync(() => precacheImage(FileImage(File('${dir.path}/pics/AD5484-105.jpg')), tester.element(find.byType(ChatThreadView))));
      await tester.pump();
      expect(tester.takeException(), isNull, reason: 'thread, $name');
      expect(find.byType(ChatThreadView), findsOneWidget);
      await snap('talk-thread-$name');
      if (w < chatTwoPaneWidth) {
        expect(tester.getSize(find.byType(ChatThreadView)).width, closeTo(w, 1), reason: 'a page of its own');
        await tester.tap(find.byKey(const ValueKey('chat-back')));
        await tester.pumpAndSettle();
      }
      await tester.pumpWidget(const SizedBox());
      await tester.pump(const Duration(seconds: 1));
      TalkChat.I.resetForTest(); // the messages cleared for the next size (the board's line hook stays)
    }
    tester.view.reset();
  });

  // The user: "talk doesn't span the whole viewport area like other tabs do in the mac recon app"
  // (the tab was held to 980 wide, centred, on the Mac and Linux apps).
  testWidgets("a wide desktop window (1440 x 900): Talk runs from the rail to the window's edge like the other tabs; Voice in two columns, the walkie on the left; Chat's list and thread side by side across it, a message still a readable width", (tester) async {
    tester.view.physicalSize = const Size(1440 * 2, 900 * 2);
    tester.view.devicePixelRatio = 2;
    addTearDown(tester.view.reset);
    App.I.m.nodes['AD5484'] = FleetNode({'id': 'AD5484', 'alias': 'car'});
    // the app's own frame, its tabs down the rail: Talk's page, stand-ins for the others
    await tester.pumpWidget(MaterialApp(
      theme: buildTheme(),
      debugShowCheckedModeBanner: false,
      home: Shell(pages: [for (var i = 0; i < 6; i++) i == 4 ? const TalkView() : SizedBox.expand(key: ValueKey('tab-$i'))]),
    ));
    await tester.pump();
    await tester.tap(find.text('TALK'));
    await tester.pump();
    await tester.pump();
    Board.I.feed('TALKST {"state":"idle","refused":0,"peer":"","src":"dev","ch":4,"mhz":2427,"enc":1,"cipher":"AES-256-GCM"}');
    await tester.pump();
    expect(tester.takeException(), isNull, reason: 'nothing overflowing');
    final page = tester.getRect(find.byType(TalkView));
    expect(page, tester.getRect(find.byKey(const ValueKey('tab-5'), skipOffstage: false)), reason: 'the room every other tab has');
    expect(page.left, closeTo(92, 1), reason: 'from the rail');
    expect(page.right, 1440, reason: "to the window's edge, not a column 980 wide in its middle");
    // the Voice and Chat switch across the page
    final seg = tester.getRect(find.byKey(const ValueKey('talk-tabs')));
    expect((seg.left - page.left, page.right - seg.right), (16, 16));
    // Voice: the walkie down the left, the rest beside it, the two the page's width
    final walkie = tester.getRect(find.byKey(const ValueKey('talk-walkie')));
    final side = tester.getRect(find.byKey(const ValueKey('talk-side')));
    expect((walkie.left, side.right), (page.left, page.right));
    expect(side.left, closeTo(walkie.right, 0.5));
    expect(walkie.width, closeTo(page.width * 9 / 20, 1));
    final strip = tester.getRect(find.byType(TalkStrip));
    expect((strip.left - walkie.left, walkie.right - strip.right), (16, 16), reason: 'the band across its column');
    final btn = tester.getRect(find.byKey(const ValueKey('talk-button')));
    final floor = tester.getRect(find.byKey(const ValueKey('talk-floor')));
    final mic = tester.getRect(find.byKey(const ValueKey('talk-mic')));
    expect(btn.center.dx, closeTo(walkie.center.dx, 0.5), reason: 'the button in the middle of its column');
    expect(mic.top, greaterThan(btn.bottom), reason: 'the microphone it talks with under it');
    expect(mic.bottom, lessThanOrEqualTo(walkie.bottom), reason: 'on screen: the column does not scroll on a window this tall');
    // the button in the middle of the room under the band, not packed up under it
    expect(btn.top - floor.bottom, greaterThan(100));
    expect(btn.top - floor.bottom, closeTo(walkie.bottom - mic.bottom, 16));
    // the channel, the switches and the overs heard on the right
    expect(side.contains(tester.getCenter(find.text('Mesh channel'))), isTrue);
    for (final k in ['talk-play', 'talk-chirp', 'talk-keep', 'talk-hear-board']) {
      expect(side.contains(tester.getCenter(find.byKey(ValueKey(k)))), isTrue, reason: k);
    }
    expect(side.contains(tester.getCenter(find.text('HEARD'))), isTrue);
    // Chat: the list and the thread side by side across the page
    await tester.tap(find.text('CHAT'));
    await tester.pump();
    const long = 'parked at the north lot, mesh looks good from here, two trucks at the gate and a drone over the treeline again, the same one as earlier: heading over now to have a look';
    Board.I.feed('CHAT {"from":"AD5484","to":"*","mid":120,"text":"$long","mine":0,"old":0,"rssi":-58}');
    await tester.pump();
    final list = tester.getRect(find.byKey(const ValueKey('chat-convs')));
    expect((list.left, list.width), (page.left, 360));
    await tester.tap(find.byKey(const ValueKey('chat-conv-*')));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 300));
    final thread = tester.getRect(find.byType(ChatThreadView));
    expect(thread.left, closeTo(list.right + 1, 0.5), reason: 'beside the list, past its rule');
    expect(thread.right, page.right, reason: "to the window's edge");
    final msg = tester.getRect(find.text(long));
    expect(msg.width, lessThanOrEqualTo(520), reason: 'a message still a readable width');
    expect(msg.left, lessThan(thread.left + 40), reason: "theirs along the thread's left");
    expect(tester.takeException(), isNull);
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 6)); // (the silent timer, the board's redraw)
  }, variant: TargetPlatformVariant({TargetPlatform.macOS, TargetPlatform.linux}));
}
