// A Recon is asked for the video (`fpv stream 1 <s>`) only while an FPV screen is on view and
// the app is in front, again every 5 s, and told `fpv stream 0` when the last one goes: asked
// always, it kept its C5 on video (no scanning) and flooded USB with picture packets.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/app_front.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/fpv.dart';

class _Rec implements Backend {
  _Rec(this.label);
  @override
  final String label;
  @override
  final console = Console();
  final sent = <String>[];
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => super.noSuchMethod(i);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('connecting alone asks for nothing', () {
    final b = _Rec('ble');
    Fpv.I.attach(b);
    expect(b.sent.where((l) => l.startsWith('fpv stream')), isEmpty);
  });

  test('switched off, an open FPV screen asks for nothing; the switch starts and stops it', () {
    final b = _Rec('usb');
    Fpv.I.attach(b);
    Fpv.I.setEnabled(false);
    final tab = Object();
    Fpv.I.watch(tab, true);
    expect(b.sent.where((l) => l.startsWith('fpv stream')), isEmpty);
    Fpv.I.setEnabled(true);
    expect(b.sent.last, 'fpv stream 1 $fpvLeaseS');
    Fpv.I.setEnabled(false);
    expect(b.sent.last, 'fpv stream 0');
    Fpv.I.watch(tab, false);
  });

  test('a screen on view asks; the last one leaving stops it', () {
    final b = _Rec('usb');
    Fpv.I.attach(b);
    Fpv.I.setEnabled(true);
    final tab = Object(), page = Object();
    Fpv.I.watch(tab, true);
    expect(b.sent.last, 'fpv stream 1 $fpvLeaseS');
    Fpv.I.watch(page, true);
    Fpv.I.watch(tab, false);
    expect(b.sent.where((l) => l == 'fpv stream 0'), isEmpty);
    Fpv.I.watch(page, false);
    expect(b.sent.last, 'fpv stream 0');
    expect(Fpv.I.watched, isFalse);
  });

  test('a reconnect while watching asks the new connection', () {
    Fpv.I.setEnabled(true);
    final tab = Object();
    Fpv.I.watch(tab, true);
    final b = _Rec('ble');
    Fpv.I.attach(b);
    expect(b.sent.last, 'fpv stream 1 $fpvLeaseS');
    Fpv.I.watch(tab, false);
  });

  testWidgets('on view, the ask goes again every 5 s (the Recon keeps the video 15 s after each, so a phone that stops asking gives the C5 back by itself); off view or the switch off, no more asks', (t) async {
    final b = _Rec('usb');
    Fpv.I.attach(b);
    Fpv.I.setEnabled(true);
    final tab = Object();
    Fpv.I.watch(tab, true);
    int asks() => b.sent.where((l) => l == 'fpv stream 1 $fpvLeaseS').length;
    expect(asks(), 1);
    await t.pump(const Duration(seconds: 5));
    expect(asks(), 2);
    await t.pump(const Duration(seconds: 10));
    expect(asks(), 4, reason: 'every 5 s, with or without video');
    Fpv.I.watch(tab, false);
    expect(b.sent.last, 'fpv stream 0');
    b.sent.clear();
    await t.pump(const Duration(seconds: 20));
    expect(b.sent, isEmpty);
    Fpv.I.setEnabled(false);
  });

  testWidgets('the app in the background (the FPV tab still selected, in a pocket): the asks stop and the video goes (fpv stream 0), so the C5 goes back to scanning; back in front it is asked for again', (t) async {
    final b = _Rec('usb');
    Fpv.I.attach(b);
    Fpv.I.setEnabled(true);
    final tab = Object();
    Fpv.I.watch(tab, true);
    expect(b.sent.last, 'fpv stream 1 $fpvLeaseS');
    addTearDown(() => AppFront.I.value = true);
    AppFront.I.value = false;
    expect(b.sent.last, 'fpv stream 0');
    b.sent.clear();
    await t.pump(const Duration(seconds: 30));
    expect(b.sent, isEmpty, reason: 'nothing asked from a pocket');
    AppFront.I.value = true;
    expect(b.sent, ['fpv stream 1 $fpvLeaseS']);
    Fpv.I.watch(tab, false);
    Fpv.I.setEnabled(false);
  });

  test('entering FPV is not a find: nothing in its first seconds, only real video after', () {
    var t = 50000.0;
    Fpv.debugNow = () => t;
    Fpv.warmupS = fpvWarmupS;
    final f = Fpv.I;
    f.dets.clear();
    f.contacts.clear();
    const strong = 'FPV {"mhz":5843,"ch":"R6","idx":13,"lock":1,"video":1,"level":0.7}';
    f.debugLine(strong); // the first line after a silence: the receiver just started
    expect(f.dets, isEmpty);
    t += 2;
    f.debugLine(strong);
    expect(f.dets, isEmpty);
    t += 4;
    f.debugLine('FPV {"mhz":5865,"ch":"A1","idx":8,"lock":1,"video":1,"level":0.0}'); // no signal
    f.debugLine('FPV {"mhz":5845,"ch":"A2","idx":9,"lock":1,"video":0,"level":0.6}'); // no picture
    expect(f.dets, isEmpty);
    f.debugLine(strong);
    expect(f.dets.single.name, 'R6');
    Fpv.debugNow = null;
  });
  test('opening starts hop on the first empty channel, preserves a picture and honors stop', () async {
    final f = Fpv.I, tab = Object(), b = _Rec('usb');
    f.attach(b);
    f.setEnabled(false);
    void report(bool video) {
      final data = List<int>.filled(20, 0)..[0] = 2..[1] = video ? 150 : 0..[2] = video ? 2 : 0..[12] = 8;
      f.feedBytes(linkPacket(linkInfo, 0, 0, data));
    }
    for (final mode in ['empty', 'video', 'stop']) {
      f.openView(tab, true);
      await Future<void>.delayed(Duration.zero);
      if (mode == 'stop') await f.stop();
      report(mode == 'video');
      report(false);
      expect(b.sent.where((line) => line == 'fpv hop').length, mode == 'empty' ? 1 : 0);
      f.openView(tab, false);
      b.sent.clear();
    }
    f.setEnabled(false);
  });

}
