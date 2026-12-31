// The Recon's mode controls with no AP (recon_ctl.dart): the reply lines of the firmware's
// verbs (oui-spy-recon-blue lib/recon_shell/src/mode_ctl.cpp, MESH.md "Mode control verbs"),
// the capture download over the console, and the panels on the Board screen.

import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/recon_ctl_view.dart';

class FakeBackend implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  void Function(String)? onSend;
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    console.add(line, src: 'phone');
    onSend?.call(line);
    return true;
  }

  void feed(String l) => console.add(l);

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

Future<void> pump() => Future<void>.delayed(Duration.zero);

void main() {
  late Board b;
  late FakeBackend fake;
  setUp(() {
    b = Board(clock: () => 1000);
    fake = FakeBackend();
    b.attach(fake);
  });

  test('crc32 is zlib\'s', () {
    expect(crc32(utf8.encode('123456789')), 0xCBF43926);
    expect(crc32(utf8.encode('56789'), crc32(utf8.encode('1234'))), 0xCBF43926);
  });

  test('FOX and FOXNEAR make it a Recon foxhunter with a target and a nearby list', () async {
    fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
    fake.feed('FOXNEAR {"mac":"11:22:33:44:55:66","rssi":-40,"ago":100,"name":"Tag"}');
    fake.feed('FOXNEAR {"mac":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"name":""}');
    fake.feed('OK fox near 2');
    await pump();
    expect(b.family, BoardFamily.recon);
    expect(b.modeId, 'foxhunter');
    expect(b.ctl.foxTarget, 'AA:BB:CC:DD:EE:FF');
    expect(b.fox.target, 'AA:BB:CC:DD:EE:FF');
    expect(b.ctl.foxTracking, isTrue);
    expect(b.ctl.foxBuzzer, isFalse);
    expect(b.ctl.near.map((n) => n.mac), ['11:22:33:44:55:66', 'AA:BB:CC:DD:EE:FF']);
    // a second list replaces the first
    fake.feed('OK fox near 0');
    await pump();
    expect(b.ctl.near, isEmpty);
  });

  test('the verbs are spelled as the firmware reads them', () async {
    await b.foxSetTarget('aa:bb:cc:dd:ee:ff');
    await b.foxSetTarget('');
    await b.detSetPreset('axon', true);
    await b.detSetPreset('meta', false);
    await b.capSet('pcap', 'bssids', '');
    await b.capOp('sniff', 'record');
    await b.setWebui(false);
    expect(fake.sent, [
      'fox target aa:bb:cc:dd:ee:ff',
      'fox target -',
      'det preset axon',
      'det unpreset meta',
      'pcap set bssids -',
      'sniff record',
      'webui 0',
    ]);
  });

  test('DET, DETDEV and the reply lines', () async {
    fake.feed('DET {"filters":12,"devices":1,"live":5,"prev":true,"prev_bytes":2048,"presets":{"axon":true,"meta":false}}');
    fake.feed('DETDEV {"mac":"aa:bb:cc:dd:ee:01","rssi":-70,"ago":5000,"alias":"Car","filter":"Axon body cam: FE6B"}');
    fake.feed('OK det devices 1');
    fake.feed('ERR det preset: unknown preset nope');
    await pump();
    expect(b.modeId, 'detector');
    expect(b.ctl.detFilters, 12);
    expect(b.ctl.presetOn('axon'), isTrue);
    expect(b.ctl.presetOn('meta'), isFalse);
    expect(b.ctl.devices.single.alias, 'Car');
    expect(b.ctl.lastReply, startsWith('ERR det'));
  });

  test('CAP and CAPFILE: the session and the files', () async {
    fake.feed('CAP {"m":"pcap","state":"recording","total":10,"pps":3,"dropped":0,"bytes":4096,"bytes154":24,"cap":6291456,"chan":6,"sd":"SD 1 FILE","saved":"","cfg":{"mode":"lock","chan":6,"hopmask":1058,"dwell":300,"ftmask":7,"bssids":"","ouis":""}}');
    fake.feed('CAPFILE {"name":"pcap-0001.pcap","size":1000}');
    fake.feed('CAPFILE {"name":"ring:pcap","size":2000,"ring":true}');
    fake.feed('OK capfiles 2 (card)');
    await pump();
    expect(b.modeId, 'pcap');
    expect(b.ctl.pcap.live, isTrue);
    expect(b.ctl.pcap.bytes, 4120);
    expect(b.ctl.pcap.cfg['mode'], 'lock');
    expect(b.ctl.card, isTrue);
    expect(b.ctl.files.map((f) => f.name), ['pcap-0001.pcap', 'ring:pcap']);
    expect(b.ctl.files.last.mode, 'pcap');
    // a save announces itself
    fake.feed('CAPFILE {"name":"pcap-0002.pcap","size":3000,"saved":true}');
    await pump();
    expect(b.ctl.files.map((f) => f.name), contains('pcap-0002.pcap'));
  });

  group('capget download', () {
    // a fake board: answers each capget with CAPGET / CAPD / CAPEND for the asked range
    void board(Uint8List file, {bool corruptOnce = false}) {
      var corrupt = corruptOnce;
      fake.onSend = (l) {
        final w = l.split(' ');
        if (w.first != 'capget') return;
        final off = int.parse(w[2]), len0 = int.parse(w[3]);
        final len = (file.length - off).clamp(0, len0);
        Future.microtask(() {
          fake.feed('CAPGET {"name":"${w[1]}","size":${file.length},"off":$off,"len":$len}');
          var crc = 0;
          for (var o = off; o < off + len; o += 240) {
            final e = (o + 240).clamp(0, off + len);
            final part = Uint8List.sublistView(file, o, e);
            crc = crc32(part, crc);
            if (corrupt && o == off) {
              corrupt = false;
              continue; // a lost line
            }
            fake.feed('CAPD $o ${base64.encode(part)}');
          }
          fake.feed('CAPEND {"name":"${w[1]}","off":$off,"len":$len,"crc":$crc}');
        });
      };
    }

    test('ranges come together into the file', () async {
      final file = Uint8List.fromList(List.generate(70000, (i) => (i * 7) & 0xFF));
      board(file);
      final got = await b.capDownload('pcap-0001.pcap');
      expect(got, file);
      expect(fake.sent.where((l) => l.startsWith('capget')).length, 3); // 32 KB ranges
      expect(b.ctl.dl, isNull);
    });

    test('a range with a lost line is asked again', () async {
      final file = Uint8List.fromList(List.generate(1000, (i) => i & 0xFF));
      board(file, corruptOnce: true);
      final got = await b.capDownload('ring:pcap');
      expect(got, file);
      expect(fake.sent.where((l) => l.startsWith('capget')).length, 2);
    });

    test('CAPERR ends it with the error', () async {
      fake.onSend = (l) {
        if (l.startsWith('capget')) Future.microtask(() => fake.feed('CAPERR {"name":"x.pcap","off":0,"error":"no such file"}'));
      };
      await expectLater(b.capDownload('x.pcap'), throwsA(isA<StateError>()));
    });

    test('a file that is not there is asked for once, not three times', () async {
      fake.onSend = (l) {
        if (l.startsWith('capget')) Future.microtask(() => fake.feed('ERR capget log/0235/detections.csv: no such file'));
      };
      await expectLater(b.capDownload('log/0235/detections.csv'), throwsA(isA<StateError>()));
      expect(fake.sent.where((l) => l.startsWith('capget')).length, 1);
      expect(b.ctl.dl, isNull);
    });

    test('a timed-out or failed range is still asked again; a refusal or a deleted file is not', () {
      expect(ReconCtl.capFinal('capget log/0235/detections.csv: no such file'), isTrue);
      expect(ReconCtl.capFinal('capget: no card'), isTrue);
      expect(ReconCtl.capFinal('logget: bad name (log/NNNN/<file>)'), isTrue);
      expect(ReconCtl.capFinal('deleted'), isTrue);
      expect(ReconCtl.capFinal('timed out'), isFalse);
      expect(ReconCtl.capFinal('console stalled'), isFalse);
      expect(ReconCtl.capFinal('read failed (session restarted or card removed)'), isFalse);
      expect(ReconCtl.capFinal('range 0 failed its check (got 10 of 1000 bytes)'), isFalse);
    });
  });

  group('capdel * (every capture in one command)', () {
    test('one command, its last CAPDEL line is the answer, then the list is asked again', () async {
      fake.onSend = (l) {
        if (l != 'capdel *') return;
        Future.microtask(() {
          fake.feed('CAPDEL {"deleted":3,"left":0,"failed":1,"kept":[{"name":"cap-0004.pcapng","why":"being written"},{"name":"ring:cap","why":"recording"}],"done":true}');
          fake.feed('OK capdel * 3 deleted, 2 kept (cap-0004.pcapng being written, ring:cap recording), 1 failed');
        });
      };
      final r = await b.capDeleteAll();
      expect(r.ok, isTrue);
      expect((r.deleted, r.failed), (3, 1));
      expect(r.kept, [(name: 'cap-0004.pcapng', why: 'being written'), (name: 'ring:cap', why: 'recording')]);
      expect(fake.sent.where((l) => l.startsWith('capdel')), ['capdel *'], reason: 'one command, not one a file');
      expect(fake.sent.last, 'capfiles');
      expect(b.ctl.deleting, isFalse);
    });

    test('its progress lines hold the wait open; a board that goes quiet is no answer', () async {
      fake.onSend = (l) {
        if (l != 'capdel *') return;
        () async {
          for (var left = 400; left > 0; left -= 100) {
            await Future<void>.delayed(const Duration(milliseconds: 60));
            fake.feed('CAPDEL {"deleted":${400 - left},"left":$left}');
          }
          await Future<void>.delayed(const Duration(milliseconds: 60));
          fake.feed('CAPDEL {"deleted":400,"left":0,"failed":0,"kept":[],"done":true}');
        }();
      };
      final r = await b.ctl.deleteAll(b.send, quiet: const Duration(milliseconds: 150));
      expect((r.ok, r.deleted, r.kept.length), (true, 400, 0), reason: 'five 60 ms steps, each under the 150 ms quiet');
      fake.onSend = (l) {
        if (l == 'capdel *') Future.microtask(() => fake.feed('CAPDEL {"deleted":0,"left":30}'));
      };
      final q = await b.ctl.deleteAll(b.send, quiet: const Duration(milliseconds: 80));
      expect((q.ok, q.error), (false, 'no answer'));
      expect(b.ctl.deleting, isFalse);
    });

    test('firmware from before it answers with its usage line: unsupported, nothing more sent', () async {
      fake.onSend = (l) {
        if (l == 'capdel *') Future.microtask(() => fake.feed('ERR usage: capdel <name>'));
      };
      final r = await b.ctl.deleteAll(b.send);
      expect((r.ok, r.unsupported), (false, true));
      expect(fake.sent, ['capdel *']);
    });

    test("the board's own refusal is the error; a second one while it runs is refused here", () async {
      fake.onSend = (l) {
        if (l == 'capdel *') Future.microtask(() => fake.feed('ERR capdel *: deleting already (12 left)'));
      };
      final r = await b.ctl.deleteAll(b.send);
      expect((r.ok, r.error), (false, 'deleting already (12 left)'));
      fake.onSend = null;
      final first = b.ctl.deleteAll(b.send, quiet: const Duration(milliseconds: 100));
      final second = await b.ctl.deleteAll(b.send);
      expect(second.error, 'a delete is running');
      expect((await first).error, 'no answer');
      // a single file's ERR is not the delete's answer
      fake.onSend = (l) {
        if (l != 'capdel *') return;
        Future.microtask(() {
          fake.feed('ERR capdel: no such file');
          fake.feed('CAPDEL {"deleted":1,"left":0,"failed":0,"kept":[],"done":true}');
        });
      };
      expect((await b.ctl.deleteAll(b.send)).deleted, 1);
    });

    test('no connection: nothing waits', () async {
      b.detach();
      final r = await b.capDeleteAll();
      expect((r.ok, r.error), (false, 'not connected'));
    });
  });


  test('normMac takes any form of a MAC and nothing else', () {
    expect(normMac('aa:bb:cc:dd:ee:ff'), 'AA:BB:CC:DD:EE:FF');
    expect(normMac('AABBCCDDEEFF'), 'AA:BB:CC:DD:EE:FF');
    expect(normMac('aa-bb-cc-dd-ee-ff'), 'AA:BB:CC:DD:EE:FF');
    expect(normMac('aa:bb:cc'), isNull);
    expect(normMac('zz:bb:cc:dd:ee:ff'), isNull);
  });

  test('foxHunt: at once in Foxhunter, else switch and set it when the mode is up', () async {
    fake.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"detector","mstate":"up","nodes":[]}');
    await pump();
    expect(b.modeId, 'detector');
    await b.foxHunt('AA:BB:CC:DD:EE:FF');
    expect(fake.sent.last, 'blue foxhunter');
    expect(b.ctl.foxPending, 'AA:BB:CC:DD:EE:FF');
    fake.sent.clear();
    // the Recon reboots into Foxhunter
    fake.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"foxhunter","mstate":"up","nodes":[]}');
    await pump();
    await Future<void>.delayed(const Duration(milliseconds: 900));
    expect(fake.sent, contains('fox target AA:BB:CC:DD:EE:FF'));
    expect(b.ctl.foxPending, isEmpty);
    fake.sent.clear();
    await b.foxHunt('11:22:33:44:55:66');
    expect(fake.sent, ['fox target 11:22:33:44:55:66']);
  });

  test('foxHunt: a pick the Recon did not take up within 10 s is dropped, never replayed', () async {
    var now = 1000.0;
    final b2 = Board(clock: () => now);
    final f2 = FakeBackend();
    b2.attach(f2);
    f2.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"detector","mstate":"up","nodes":[]}');
    await pump();
    await b2.foxHunt('AA:BB:CC:DD:EE:FF');
    expect(b2.ctl.foxPending, 'AA:BB:CC:DD:EE:FF');
    f2.sent.clear();
    // Foxhunter comes up much later (a reflash, a power-up, the user's own pick on the Recon):
    // the app's old pick must not take over the Recon's target
    now += 11;
    f2.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"foxhunter","mstate":"up","nodes":[]}');
    await pump();
    await Future<void>.delayed(const Duration(milliseconds: 900));
    expect(f2.sent.where((l) => l.startsWith('fox target')), isEmpty);
    expect(b2.ctl.foxPending, isEmpty);
    b2.dispose();
  });

  test('foxHunt: a new link drops a pick made before it', () async {
    fake.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"detector","mstate":"up","nodes":[]}');
    await pump();
    await b.foxHunt('AA:BB:CC:DD:EE:FF');
    expect(b.ctl.foxPending, 'AA:BB:CC:DD:EE:FF');
    final again = FakeBackend();
    b.attach(again);                      // the link dropped and came back
    expect(b.ctl.foxPending, isEmpty);
    again.feed('TLM {"v":1,"id":"49709C","role":"remote","mesh":1,"ch":4,"kind":"reconblue","app":"foxhunter","mstate":"up","nodes":[]}');
    await pump();
    await Future<void>.delayed(const Duration(milliseconds: 900));
    expect(again.sent.where((l) => l.startsWith('fox target')), isEmpty);
  });

  test('fox sweep mode: FOX and FOXSWEEP say it, the app sets it', () async {
    expect(b.ctl.foxSweepMode, isEmpty);                 // a firmware without the setting: no chip
    fake.feed('FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true,"sweep":"once"}');
    await pump();
    expect(b.ctl.foxSweepMode, 'once');
    fake.feed('FOXSWEEP {"state":"sweeping","live":true,"mode":"continuous","imu":true,"fix":false}');
    await pump();
    expect(b.ctl.foxSweepMode, 'continuous');
    fake.sent.clear();
    await b.foxSetSweepMode(true);
    expect(fake.sent, ['fox sweep mode once']);
    expect(b.ctl.foxSweepMode, 'once');
  });


  test('blename: the board\'s name in other people\'s scans, and the name itself', () async {
    expect(ReconCmd.blename, 'blename');
    fake.feed('OK blename hidden "OUI-SPY Recon 49709C"');
    await pump();
    expect(b.ctl.bleAirState, 'hidden');
    expect(b.ctl.bleAirName, 'OUI-SPY Recon 49709C');
    fake.feed('OK blename shown 179s "OUI-SPY 49709C"');
    await pump();
    expect(b.ctl.bleAirState, 'shown');
    expect(b.ctl.bleAirName, 'OUI-SPY 49709C');
    fake.feed('OK blename always "OUI-SPY Recon 49709C"');
    await pump();
    expect(b.ctl.bleAirState, 'always');
    fake.feed('ERR usage: blename [show|on|off]');
    await pump();
    expect(b.ctl.bleAirState, 'always', reason: 'a refusal changes nothing');
  });

  test('wd: WDST and OK wd set the Recon wardriver state', () async {
    await b.wdSet(true);
    expect(fake.sent, ['wd on', 'wd']);
    fake.feed('OK wd on');
    fake.feed('WDST {"on":true,"wifi":12,"ble":3,"zb":0,"gps":true,"fix":false}');
    await pump();
    expect(b.ctl.wdOn, isTrue);
    expect(b.ctl.wd['wifi'], 12);
    fake.feed('OK wd off');
    await pump();
    expect(b.ctl.wdOn, isFalse);
    // switched on the Recon's own screen: its TLM says so
    fake.feed('TLM {"v":1,"id":"49709C","kind":"reconblue","app":"detector","wdon":1,"wd":[12,3],"wdch":"1-13"}');
    await pump();
    expect(b.ctl.wdOn, isTrue);
    fake.feed('TLM {"v":1,"id":"49709C","kind":"reconblue","app":"detector","wdon":0,"wd":[12,3]}');
    await pump();
    expect(b.ctl.wdOn, isFalse);
  });


  test('OK blue ... (live): the Recon switched in place, no reboot pending', () async {
    fake.feed('OK blue foxhunter (live)');
    await pump();
    expect(b.family, BoardFamily.recon);
    expect(b.modeId, 'foxhunter');
    expect(b.pendingMode, isEmpty);
    fake.feed('OK blue - (live)');
    await pump();
    expect(b.modeId, isEmpty);
    // older firmware still reboots
    fake.feed('OK blue detector — rebooting');
    await pump();
    expect(b.pendingMode, 'detector');
  });

  testWidgets('the panels render and ask for their state', (tester) async {
    fake.feed('FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true}');
    fake.feed('FOXNEAR {"mac":"11:22:33:44:55:66","rssi":-40,"ago":100,"name":"Tag"}');
    fake.feed('OK fox near 1');
    fake.feed('CAP {"m":"sniff","state":"stopped","total":10,"pps":0,"dropped":0,"bytes":4096,"bytes154":0,"cap":6291456,"chan":0,"sd":"NO CARD","saved":"","cfg":{"window":30,"interval":100,"ftmask":127}}');
    fake.feed('CAPFILE {"name":"ring:sniff","size":4096,"ring":true}');
    fake.feed('OK capfiles 1 (no card)');
    fake.feed('DET {"filters":0,"devices":0,"live":0,"prev":false,"prev_bytes":0,"presets":{}}');
    await tester.runAsync(pump);
    for (final w in [ReconFoxCtl(b), ReconCapCtl(b, 'sniff'), ReconDetCtl(b)]) {
      await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [w]))));
      await tester.pump();
    }
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [ReconFoxCtl(b)]))));
    await tester.pump();
    expect(find.text('Tag'), findsOneWidget);
    expect(find.text('none'), findsOneWidget);
    expect(fake.sent, containsAll(['fox', 'fox near 30', 'sniff', 'capfiles', 'det', 'det devices']));
    await tester.pumpWidget(const SizedBox());
  });
}
