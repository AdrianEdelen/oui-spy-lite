// With an OUI SPY on the phone the app names it, not "Recon", and says what it hears: its
// wardriver row read "Recon <id>" and "BLE ONLY" (an OUI SPY has no C5, so its status always says
// none, yet its own S3 sniffs 2.4 GHz Wi-Fi besides Bluetooth: hl_sniff.cpp), the wardrive list
// said "Turn on Wardriving on this Recon above.", and PCAP spoke of "the Recon", "No card in the
// Recon" (an OUI SPY has no card slot) and "the Recon's memory".
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/data/capture.dart';
import 'package:ouispy_mesh/views/capture_view.dart' show captureKept, captureKeptWhere, captureMemoryName, captureNoFilesText, captureStartText;
import 'package:ouispy_mesh/views/probes_view.dart' show probesIntroText;
import 'package:ouispy_mesh/views/wardrive_view.dart' show wdBoardNote, wdTurnOnText;

import 'ouispy_board_test.dart' show blueTlm, reconTlm;

class _Board implements Backend {
  @override
  final console = Console();
  @override
  String get label => 'dash';
  @override
  Future<bool> sendLine(String line) async => true;
  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

Future<void> _as(String tlm) async {
  final b = _Board();
  Board.I.attach(b);
  b.console.add(tlm);
  await Future<void>.delayed(const Duration(milliseconds: 30));
}

void main() {
  setUp(() {
    final m = Model(), s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  test('an OUI SPY on the phone: named an OUI SPY, its wardriver hearing Bluetooth and 2.4 GHz Wi-Fi', () async {
    await _as(blueTlm);
    expect(Board.I.ouiSpy, isTrue);
    expect(Board.I.named, 'OUI SPY', reason: 'its wardriver row: "OUI SPY <id>" when unnamed');
    expect(wdTurnOnText(), 'Turn on Wardriving on this OUI SPY above.');
    expect(wdBoardNote({'c5': 'none', 'ch': '1-13'}, on: true, ouiSpy: Board.I.ouiSpy), 'BLE + 2.4 GHZ');
    expect(captureStartText(), contains('every packet the OUI SPY hears'));
    expect(captureNoFilesText(true), 'No card on an OUI SPY: a capture stays in its memory, up to 4 MB.');
    expect(captureNoFilesText(false), captureNoFilesText(true), reason: 'no card ever, capturing or not');
    expect(captureMemoryName(), "Capture in the OUI SPY's memory");
    // its Kept readout: the capture in its memory, never "NO CARD" (it has no card slot)
    final c = Capture();
    expect(captureKept(c), '-', reason: 'nothing kept yet');
    c.line('PKTSTAT {"on":1,"w2":3,"w5":0,"zb":0,"ble":2,"shown":5,"drop":0,"rate":20,"file":"","fbytes":0,"ram":1572864,"card":0}');
    expect(captureKept(c), '1.5 MB');
    c.line('PKTSTAT {"on":1,"w2":3,"w5":0,"zb":0,"ble":2,"shown":5,"drop":0,"rate":20,"file":"","fbytes":0,"ram":4193792,"ramfull":1,"card":0}');
    expect(captureKept(c), 'FULL');
    expect(captureKeptWhere(c), 'NO CARD: UP TO 4 MB KEPT IN MEMORY', reason: 'the line under the controls while it captures');
    expect(probesIntroText(), contains('heard by the OUI SPY whenever it listens to Wi-Fi (wardriving, the PCAP mode or a capture)'));
  });

  test('a Recon on the phone: named a Recon, Bluetooth alone when its C5 is not linked', () async {
    await _as(reconTlm);
    expect(Board.I.named, 'Recon');
    expect(wdTurnOnText(), 'Turn on Wardriving on this Recon above.');
    expect(wdBoardNote({'c5': 'none'}, on: true, ouiSpy: Board.I.ouiSpy), 'BLE ONLY');
    expect(wdBoardNote({'c5': 'fpv', 'ch': '1,6,11'}, on: true, ouiSpy: false), 'CH 1,6,11 WI-FI PAUSED (FPV)');
    expect(wdBoardNote({'c5': 'scan'}, on: true, ouiSpy: false), '');
    expect(captureNoFilesText(true), 'No card in the Recon: put a microSD in to keep every packet.');
    expect(captureMemoryName(), "Capture in the Recon's memory");
    // its Kept readout: the card's file, or that a card is missing
    final c = Capture()
      ..line('PKTSTAT {"on":1,"w2":3,"w5":0,"zb":0,"ble":2,"shown":5,"drop":0,"rate":20,"file":"","fbytes":0,"ram":1048576,"ramfull":1,"card":0}');
    expect(captureKept(c), 'NO CARD');
    expect(captureKeptWhere(c), 'NO CARD: THE FIRST 1 MB KEPT IN MEMORY');
    c.line('PKTSTAT {"on":1,"w2":3,"w5":0,"zb":0,"ble":2,"shown":5,"drop":0,"rate":20,"file":"cap-0004.pcapng","fbytes":3145728,"ram":1048576}');
    expect(captureKept(c), '3.0 MB');
    expect(captureKeptWhere(c), 'EVERY ONE KEPT ON THE CARD');
    expect(probesIntroText(), contains('heard by the Recon whenever it scans (more during a capture)'));
  });

  test('no board on the phone: a wardriver anywhere', () {
    expect(wdTurnOnText(), startsWith('Turn on a wardriver: a Recon or an OUI SPY on the phone'));
  });
}
