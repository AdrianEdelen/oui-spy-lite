// The Recon on a car radio's USB: one question to the driver at most, found with or without Android's
// word that it was plugged in. On a phone all stays as it was.
import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:usb_serial/usb_serial.dart';

void main() {
  const perm = MethodChannel('ouispy/perm'), usb = MethodChannel('usb_serial');
  final on = <int, bool>{}; // the boards on the USB, and whether the app may open them
  var looks = 0, asked = 0; // how often the app looked, and how often it put a question of its own
  var yes = true; // the driver's answer to that
  var opens = true; // the port opens (or another app has it)
  var tries = 0;

  AndroidUsbBoard board(int id) => AndroidUsbBoard(UsbDevice('/dev/bus/usb/001/$id', 0x303A, 0x1001, 'USB JTAG/serial debug unit', 'Espressif', id, '', 3));

  setUp(() {
    on.clear();
    looks = asked = 0;
    yes = opens = true;
    tries = 0;
    final t = TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
    t.setMockMethodCallHandler(perm, (c) async {
      if (c.method != 'usbBoards') return null;
      looks++;
      return Map.of(on);
    });
    t.setMockMethodCallHandler(usb, (c) async {
      final id = (c.arguments as Map)['deviceId'] as int;
      if (on[id] != true) {
        asked++;
        if (!yes) throw PlatformException(code: 'usb', message: 'Failed to acquire permissions.');
        on[id] = true;
      }
      t.setMockMethodCallHandler(const MethodChannel('usb_serial/UsbSerialPortAdapter/1'), (c) async {
        if (c.method != 'open') return null;
        tries++;
        return opens;
      });
      return 'usb_serial/UsbSerialPortAdapter/1';
    });
    CarScreen.I.wear(true);
  });
  tearDown(() => CarScreen.I.wear(false));

  /// What a try to open it comes to, [at] most this long: open, no, or still at it.
  Future<String> tried(WidgetTester t, UsbBoard b, Duration at) async {
    var end = 'still';
    b.connect((_) {}).then((c) => end = c == null ? 'no' : 'open', onError: (_) => end = 'no');
    for (var ms = 0; ms <= at.inMilliseconds; ms += 50) {
      await t.pump(const Duration(milliseconds: 50));
    }
    return end;
  }

  testWidgets('with the permission it opens at once', (t) async {
    on[5] = true;
    expect(await tried(t, board(5), const Duration(milliseconds: 100)), 'open');
    expect(asked, 0);
  });

  testWidgets('Android asks at the plug: the app does not ask as well, and opens on that yes', (t) async {
    on[6] = false;
    final b = board(6);
    expect(await tried(t, b, const Duration(milliseconds: 600)), 'still');
    t.binding.handleAppLifecycleStateChanged(AppLifecycleState.inactive); // its question over the app
    expect(await tried(t, board(6), const Duration(seconds: 1)), 'no');
    expect(asked, 0);
    on[6] = true; // yes
    t.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
    expect(await tried(t, b, const Duration(milliseconds: 100)), 'open');
    expect(asked, 0);
  });

  testWidgets('nothing asks by itself: the app does, once; a no stays one until it is plugged in again', (t) async {
    on[7] = false;
    yes = false;
    expect(await tried(t, board(7), const Duration(milliseconds: 1500)), 'still');
    await t.pump(const Duration(seconds: 1));
    expect(asked, 1);
    for (var i = 0; i < 5; i++) {
      expect(await tried(t, board(7), const Duration(seconds: 3)), 'no');
    }
    expect(asked, 1);
    on
      ..clear()
      ..[8] = false; // plugged in anew
    yes = true;
    expect(await tried(t, board(8), const Duration(seconds: 3)), 'open');
    expect(asked, 2);
  });

  testWidgets('a port that will not open is tried less and less often, and at once when the app is back in front', (t) async {
    on[10] = true;
    opens = false;
    final l = UsbLink(board(10));
    Future<int> during(int s) async {
      tries = 0;
      for (var i = 0; i < s; i++) {
        await t.pump(const Duration(seconds: 1));
        if (i % 3 == 1) l.again(); // (App.lookUsb)
      }
      return tries;
    }

    unawaited(l.start());
    await t.pump(const Duration(milliseconds: 100));
    expect((l.open, tries), (false, 1));
    final first = await during(30), later = await during(60);
    expect(first, inInclusiveRange(3, 8));
    expect(later, inInclusiveRange(4, 6), reason: 'four or so a minute');
    // at rest, until the app is back in front
    for (var i = 0; i < 20 && (await during(1)) == 0; i++) {}
    tries = 0;
    l.again();
    await t.pump();
    expect(tries, 0);
    l.again(now: true);
    await t.pump();
    expect(tries, 1);
    opens = true; // the other app let go of it
    await during(20);
    expect(l.open, isTrue);
    unawaited(l.stop());
    await t.pump(const Duration(minutes: 6)); // (what it told Android of the cable)
  });

  testWidgets('a phone asks as it always did', (t) async {
    CarScreen.I.wear(false);
    on[9] = false;
    expect(await tried(t, board(9), const Duration(milliseconds: 100)), 'open');
    expect((asked, looks), (1, 0));
  });

  test('what is on the USB and what is linked: looked over without a word from Android', () {
    final l = UsbLink(board(5));
    expect(UsbLink.astray({}, null), false);
    expect(UsbLink.astray({'5': true}, null), true); // there, and not linked
    expect(UsbLink.astray({'5': false}, l), false); // its own (asked about, or open)
    expect(UsbLink.astray({}, l), true); // pulled out
    expect(UsbLink.astray({'6': true}, l), true); // back from the radio's sleep, under another number
  });

  testWidgets('the Recon on the USB is kept with the app behind another one, and for five minutes after it went; not on a phone', (t) async {
    final said = <Map<Object?, Object?>>[];
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(perm, (c) async {
      if (c.method == 'carCable') said.add(c.arguments as Map<Object?, Object?>);
      return null;
    });
    List<Map<Object?, Object?>> news() {
      final n = [...said];
      said.clear();
      return n;
    }

    final s = CarScreen.I;
    s.cable('Recon');
    expect(news(), [
      {'name': 'Recon'},
    ]);
    // a loose plug
    s.cable(null);
    await t.pump(const Duration(minutes: 1));
    s.cable('Recon');
    await t.pump(const Duration(minutes: 10));
    expect(news(), [
      {'away': true},
      {'name': 'Recon'},
    ]);
    // unplugged for good
    s.cable(null);
    await t.pump(const Duration(minutes: 4));
    expect(news(), [
      {'away': true},
    ]);
    await t.pump(const Duration(minutes: 2));
    expect(news(), [<Object?, Object?>{}]);
    s.cable(null);
    expect(news(), isEmpty);
    // car mode switched on with the Recon there already, and off again
    s.wear(false);
    s.cable('Recon');
    expect(news(), isEmpty);
    s.wear(true);
    expect(news(), [
      {'name': 'Recon'},
    ]);
    s.wear(false);
    expect(news(), [<Object?, Object?>{}]);
    s.cable(null);
    expect(news(), isEmpty);
  });

  testWidgets('what Android says of the boards reads as it is sent', (t) async {
    on.addAll({5: true, 6: false});
    expect(await usbBoardsNow(), {'5': true, '6': false});
  });
}
