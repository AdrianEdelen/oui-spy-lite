// A node on the phone's USB port (Android, USB OTG), or a Recon on the Mac's or a Linux
// computer's (its S3 found by mac_serial.dart): its console as lines, the same stream the home
// dashboard reads (home-dashboard/sources.py).
//
// The XIAO ESP32-S3 is USB-Serial/JTAG (VID 0x303A, CDC ACM, 115200). Its DTR/RTS lines
// drive reset and boot, and setting them one at a time makes a reset pulse (AGENTS.md).
// usb_serial's CDC driver asserts both in one SET_CONTROL_LINE_STATE on open and drops
// both in one on close; on the Mac the OS asserts both on open and they are left alone on
// close. So this only ever opens and closes: never setDTR / setRTS.
// Like the dashboard it sends a newline on open (the first line written after opening is
// lost) and reopens after 12 s of silence (a stalled CDC after an abrupt close wakes up
// that way).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart' show MethodChannel;
import 'package:flutter/widgets.dart' show AppLifecycleState, WidgetsBinding;
import 'package:usb_serial/usb_serial.dart';

import 'car_screen.dart' show CarScreen;
import 'exp_flags.dart';
import 'mac_serial.dart';

/// A board on USB can be reached here: Android (USB OTG), the Mac and Linux. Not an iPhone: iOS
/// lets no app open a USB serial port (a board on its USB-C or Lightning port is not reachable),
/// so there Board on USB is greyed and says why, and boards link over Bluetooth. Tests run as a
/// phone unless they set debugDefaultTargetPlatformOverride.
bool get usbHere => switch (defaultTargetPlatform) {
  TargetPlatform.android || TargetPlatform.macOS || TargetPlatform.linux => true,
  _ => false,
};

/// Why there is no board on USB on an iPhone, in the app's words.
const usbNotOnIphone = 'iOS lets no app reach a board on the iPhone\'s USB port: link it over Bluetooth. A board on USB works with the Android app, the Mac app and the Linux app';

/// How a board links to this device, in the app's words ("connect it over ..."): Bluetooth or
/// USB, and on an iPhone ([usbHere]) Bluetooth alone.
String get boardLinks => usbHere ? 'Bluetooth or USB' : 'Bluetooth';

/// Rejects embedded CR/LF/NUL characters that could inject extra console commands.
void assertSingleLineCmd(String line) {
  if (line.contains('\n') || line.contains('\r') || line.contains('\x00')) {
    throw ArgumentError('Command contains control characters');
  }
}

/// A node's console, as lines. USB today; BLE implements the same.
abstract class LineLink {
  String get name;
  bool get open;
  Stream<String> get lines;
  Stream<bool> get state;
  bool get suppressWatchdog => false;
  set suppressWatchdog(bool v) {}
  Future<bool> start();
  Future<void> stop();
  Future<void> send(String line);
}

const espVid = 0x303A;

/// A board on USB, before it is opened.
abstract class UsbBoard {
  /// Who it is: a new key is a board plugged in anew.
  String get key;
  String get name;

  /// Opens it, or null with what went wrong given to [status].
  Future<UsbConn?> connect(void Function(String) status);

  /// The last [connect] got as far as its port, which did not open (and did not wait for a person's yes).
  bool get refused => false;
}

/// An open board on USB.
abstract class UsbConn {
  Stream<Uint8List> get input;
  Future<void> write(Uint8List bytes);
  Future<void> close();
}

/// The boards on this phone's or radio's USB by their numbers, and whether the app may open each
/// already: nobody is asked (MainActivity "usbBoards"). Null: it cannot be said.
Future<Map<String, bool>?> usbBoardsNow() async {
  if (defaultTargetPlatform != TargetPlatform.android) return null;
  try {
    final m = await const MethodChannel('ouispy/perm').invokeMapMethod<int, bool>('usbBoards');
    return m?.map((id, may) => MapEntry('$id', may));
  } catch (_) {
    return null;
  }
}

/// A board on Android's USB (usb_serial).
class AndroidUsbBoard extends UsbBoard {
  AndroidUsbBoard(this.device);
  final UsbDevice device;

  /// The board a car's driver said no to.
  static String? _no;

  @override
  bool get refused => _refused;
  bool _refused = false;
  static bool get _front => switch (WidgetsBinding.instance.lifecycleState) {
    null || AppLifecycleState.resumed => true,
    _ => false,
  };

  /// In a car one question, once. When a board is plugged in Android asks by itself whether to open
  /// the app for it, and a yes there is the permission too: ours waits for that one to go. A no stays
  /// one until the board is plugged in again (it has another number then).
  Future<bool> _mayAsk() async {
    for (var i = 0; ; i++) {
      if ((await usbBoardsNow())?[key] != false) return true; // it may already, or that cannot be said
      if (_no == key || !_front) return false;
      if (i == 8) return true;
      await Future<void>.delayed(const Duration(milliseconds: 250));
    }
  }

  // Android numbers a device anew each time it is plugged in
  @override
  String get key => '${device.deviceId}';
  @override
  String get name => device.productName ?? device.deviceName;

  @override
  Future<UsbConn?> connect(void Function(String) status) async {
    final car = CarScreen.I.on;
    _refused = false;
    if (car && !await _mayAsk()) {
      status(_no == key ? 'no USB permission: unplug it, plug it back in and tap OK' : 'Android asks whether the app may open it');
      return null;
    }
    status('asking for USB permission');
    final UsbPort? p;
    try {
      p = await device.create(UsbSerial.CDC); // asks the user for USB permission the first time
    } catch (_) {
      if (car && (await usbBoardsNow())?[key] == false) _no = key;
      rethrow;
    }
    if (p == null) {
      status('no USB permission: unplug it, plug it back in and tap OK');
      return null;
    }
    if (!await p.open()) {
      _refused = true;
      status('could not open the USB port: retrying');
      await _closePort(p);
      return null;
    }
    try {
      await p.setPortParameters(115200, UsbPort.DATABITS_8, UsbPort.STOPBITS_1, UsbPort.PARITY_NONE);
    } catch (e) {
      await _closePort(p);
      rethrow;
    }
    return _AndroidConn(p);
  }

  static Future<void> _closePort(UsbPort p) async {
    try {
      await p.close();
    } catch (_) {}
  }
}

class _AndroidConn implements UsbConn {
  _AndroidConn(this.p);
  final UsbPort p;
  @override
  Stream<Uint8List> get input => p.inputStream ?? const Stream.empty();
  @override
  Future<void> write(Uint8List b) => p.write(b);
  @override
  Future<void> close() => AndroidUsbBoard._closePort(p);
}

class UsbLink implements LineLink {
  UsbLink(this.board);
  final UsbBoard board;
  UsbConn? _port;
  StreamSubscription<Uint8List>? _sub;
  final _lines = StreamController<String>.broadcast();
  final _state = StreamController<bool>.broadcast();
  Timer? _watch;
  final _heardWatch = Stopwatch();
  bool _suppressWatchdog = false;
  bool _want = false;
  Future<bool>? _opening; // an open in flight (it may sit on Android's permission dialog)
  Future<void> _sending = Future<void>.value();
  int _sendGen = 0;

  void _sendsOff() {
    _sendGen++;
    _sending = Future<void>.value();
  }

  @override
  bool get suppressWatchdog => _suppressWatchdog;
  @override
  set suppressWatchdog(bool v) {
    _suppressWatchdog = v;
    if (!v && _port != null) _heardWatch..reset()..start();
  }

  /// Where the connection stands, in words, for the screens that wait on it.
  String status = 'starting';

  /// This board (a new key: plugged in anew).
  String get key => board.key;

  /// Every OUI-SPY board on the USB port (Espressif's VID), while Board on USB is [on]. On the
  /// Mac and Linux only a board's S3, once it has shown it is one ([MacUsb]); off stops its
  /// search.
  static Future<List<UsbBoard>> boards({bool on = true}) async {
    if (Platform.isMacOS || Platform.isLinux) {
      final f = MacUsb.I;
      if (f == null) return [];
      await f.enable(on);
      final b = f.board;
      return on && b != null ? [b] : [];
    }
    if (!on || !Platform.isAndroid) return [];
    try {
      return [
        for (final d in await UsbSerial.listDevices())
          if (d.vid == espVid) AndroidUsbBoard(d),
      ];
    } catch (_) {
      return [];
    }
  }

  /// What is on Android's USB [now] ([usbBoardsNow]) is not what is linked ([l], null: nothing).
  static bool astray(Map<String, bool> now, UsbLink? l) => l == null ? now.isNotEmpty : !now.containsKey(l.key);

  /// Not open: tried now, not at its next turn (unless it has failed a few times: [_rest]; [now]: all the same).
  void again({bool now = false}) {
    if (now) _rest = _failed = 0;
    if (_want && _port == null && _rest == 0) unawaited(_open());
  }

  /// In a car, a port that does not open is left alone longer after each try, up to a quarter of a minute: Android's
  /// side keeps something of every one. So many turns of the watch yet.
  int _rest = 0, _failed = 0;

  /// A board plugged in or pulled out (on the Mac and Linux: its S3 found or gone).
  static Stream<Object?>? get events => Platform.isAndroid ? UsbSerial.usbEventStream : (Platform.isMacOS || Platform.isLinux ? MacUsb.I?.events : null);

  @override
  String get name => board.name;
  @override
  bool get open => _port != null;
  @override
  Stream<String> get lines => _lines.stream;
  @override
  Stream<bool> get state => _state.stream;

  @override
  Future<bool> start() async {
    _want = true;
    final ok = await _open();
    _watch ??= Timer.periodic(const Duration(seconds: 3), (_) async {
      if (!_want || _opening != null || _suppressWatchdog) return;
      if (_port == null && _rest > 0) {
        _rest--;
        return;
      }
      // a receiver sends its status many times a second: silent 4 s and it is stuck
      final quiet = sawLinkPacket ? 4 : 12;
      if (_port == null || _heardWatch.elapsed.inSeconds > quiet) {
        if (_port != null) status = 'silent: reconnecting';
        await _close();
        await _open();
      }
    });
    return ok;
  }

  /// One open at a time: a second caller shares the one in flight.
  Future<bool> _open() => _opening ??= _doOpen().whenComplete(() => _opening = null);

  Future<bool> _doOpen() async {
    if (_port != null) return true;
    UsbConn? p;
    try {
      p = await board.connect((s) => status = s);
      if (p == null) {
        if (board.refused) _tiring();
        return false;
      }
      if (!_want) {
        // stopped while it opened
        await _closeConn(p);
        return false;
      }
      _port = p;
      _rest = _failed = 0;
      _heardWatch..reset()..start();
      _sub = p.input.listen(_rx, onDone: () => _close(), onError: (_) => _close());
      // the first line written after opening is lost: a blank one goes first
      await p.write(Uint8List.fromList([10]));
      status = 'connected';
      _state.add(true);
      CarScreen.I.cable(name.contains('JTAG') ? 'Recon' : name); // (the chip's own name for its port)
      return true;
    } catch (e) {
      status = 'USB error: $e';
      _tiring();
      if (p != null && _port != p) await _closeConn(p);
      await _close();
      return false;
    }
  }

  void _tiring() {
    if (CarScreen.I.on) _rest = math.min(_failed++, 4);
  }

  static Future<void> _closeConn(UsbConn p) async {
    try {
      await p.close();
    } catch (_) {}
  }

  /// Where binary link packets (the C5 VRX's video and status, `A5 5A ...`) go; set to the
  /// FPV engine. A Recon's display passes them through, a standalone C5 sends them itself.
  static void Function(List<int> packet)? onLinkPacket;

  /// Called when what a board on USB is changes: its first link packet, or its first TLM
  /// after one (the app then points board settings and FPV at the right connections).
  static void Function()? onRoleChange;

  /// This board has sent link packets: a C5 VRX, or a Recon display passing them through.
  bool sawLinkPacket = false;
  late final _demux = ConsoleDemux((l) => _lines.add(l), (p) {
    if (!sawLinkPacket) {
      sawLinkPacket = true;
      onRoleChange?.call();
    }
    onLinkPacket?.call(p);
  });

  void _rx(Uint8List data) {
    _heardWatch..reset()..start();
    _demux.feed(data);
  }

  Future<void> _close() async {
    _sendsOff();
    await _sub?.cancel();
    _sub = null;
    final p = _port;
    _port = null;
    if (p != null) {
      CarScreen.I.cable(null);
      await _closeConn(p);
      _state.add(false);
    }
  }

  @override
  Future<void> stop() async {
    _want = false;
    _watch?.cancel();
    _watch = null;
    await _close();
  }

  @override
  Future<void> send(String line) {
    assertSingleLineCmd(line);
    if (!ExpFlags.fastUsbFlash) {
      final p = _port;
      if (p == null) return Future<void>.value();
      return p.write(Uint8List.fromList(utf8.encode('${line.trim()}\n')));
    }
    final gen = _sendGen;
    final f = _sending.then((_) async {
      final p = _port;
      if (p == null || gen != _sendGen) return;
      await p.write(Uint8List.fromList(utf8.encode('${line.trim()}\n')));
    });
    _sending = f.then((_) {}, onError: (_) {});
    return f;
  }
}

/// A console byte stream into text lines and binary link packets (`A5 5A type a b len
/// payload crc16`). A packet is taken by its length whatever bytes it holds. 0xA5 also
/// occurs in UTF-8 text (a continuation byte: å is C3 A5), so an 0xA5 not followed by
/// 0x5A is text, and the byte after it is read again.
class ConsoleDemux {
  ConsoleDemux(this.onLine, this.onPacket);
  final void Function(String line) onLine;
  final void Function(List<int> packet) onPacket;

  /// Where the Recon's ROTOR MIC packets go (type 0x30, link_proto.h LINK_T_MIC; main.dart sets
  /// it): the live waterfall and waveform, never FPV's.
  static void Function(List<int> packet)? onMic;

  /// Where TALK's voice packets go (type 0x31, link_proto.h LINK_T_VOICE; main.dart sets it): the
  /// walkie-talkie's player (talk.dart), never FPV's (nor counted as a receiver's packets).
  static void Function(List<int> packet)? onVoice;

  /// Where the Recon's screen goes (type 0x32, remote_play.cpp LINK_T_SCREEN; main.dart sets it): GAMES
  /// (remote_play.dart), never FPV's.
  static void Function(List<int> packet)? onScreen;
  final _buf = BytesBuilder(copy: false);
  final _pkt = <int>[];
  int _want = 0;

  void feed(List<int> data) {
    for (final b in data) {
      if (_pkt.length == 1 && b != 0x5A) {
        // not a packet after all: the 0xA5 was text, and this byte starts afresh
        _pkt.clear();
        _text(0xA5);
      }
      if (_pkt.isNotEmpty) {
        _pkt.add(b);
        if (_pkt.length == 6) {
          _want = b + 2; // payload + CRC
        } else if (_pkt.length > 6 && --_want == 0) {
          final mic = onMic, voice = onVoice, screen = onScreen;
          if (_pkt[2] == 0x30 && mic != null) {
            mic(List.of(_pkt));
          } else if (_pkt[2] == 0x31 && voice != null) {
            voice(List.of(_pkt));
          } else if (_pkt[2] == 0x32 && screen != null) {
            screen(List.of(_pkt));
          } else {
            onPacket(List.of(_pkt));
          }
          _pkt.clear();
        }
        continue;
      }
      if (b == 0xA5) {
        _pkt.add(b);
      } else {
        _text(b);
      }
    }
  }

  void _text(int b) {
    if (b == 10) {
      final l = utf8.decode(_buf.takeBytes(), allowMalformed: true).trim();
      if (l.isNotEmpty) onLine(l);
    } else if (b != 13) {
      _buf.addByte(b);
      if (_buf.length > 65536) _buf.clear(); // no newline in 64 KB: junk
    }
  }
}
