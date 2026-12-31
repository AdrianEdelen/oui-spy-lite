// The Mac's serial ports: listed from IOKit (MainFlutterWindow.swift, channel ouispy/serial),
// opened, read and written through the C library (POSIX: open, termios, poll, read, write).
// Linux's ([LinuxSerialBackend]): listed from sysfs (/sys/class/tty, each port's USB device
// with its IDs, serial number and product), opened the same way through glibc with Linux's
// values ([_Os]).
//
// A port is opened plainly. The OS asserts DTR and RTS together when the port opens; nothing
// here sets either line (no TIOCMSET/TIOCMBIS/TIOCMBIC, no B0 speed), and HUPCL is cleared so
// closing leaves them alone too: on the XIAO S3 a line set on its own resets the chip or drops
// it into download mode. The port is raw (no echo, no line editing) and held exclusively
// (TIOCEXCL and flock): while the app holds it, another program's open fails as busy.
//
// Reading runs on an isolate of its own, so the console is drained at once whatever the UI is
// doing (the S3's USB console blocks its println for about 2 s when nobody reads). The isolate
// is stopped, and gone, before the port is closed.
import 'dart:async';
import 'dart:ffi';
import 'dart:io' show Directory, File, Platform;
import 'dart:isolate';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';
import 'package:flutter/services.dart' show MethodChannel;

import 'mac_serial.dart';

/// The C library's values that differ between macOS and Linux.
class _Os {
  // macOS (arm64), from <fcntl.h>, <sys/ttycom.h>, <termios.h>, <errno.h>
  const _Os.mac()
    : oNonblock = 0x4,
      oNoctty = 0x20000,
      oCloexec = 0x1000000,
      tiocExcl = 0x2000740d, // _IO('t', 13)
      tiocNxcl = 0, // (closing the port clears exclusive use: nothing to do)
      termiosSize = 72, // tcflag_t is 8 bytes: iflag, oflag, cflag, lflag, cc[20], speeds
      cflagAt = 16,
      cflagWide = true,
      hupcl = 0x4000,
      clocal = 0x8000,
      cread = 0x800,
      speed = 115200,
      eAgain = 35,
      eWouldBlock = 35,
      errnoFn = '__error';

  // glibc (x86_64 and aarch64 alike), from <fcntl.h>, <asm-generic/ioctls.h>, <termios.h>,
  // <errno.h>
  const _Os.linux()
    : oNonblock = 0x800,
      oNoctty = 0x100,
      oCloexec = 0x80000,
      tiocExcl = 0x540c,
      tiocNxcl = 0x540d, // exclusive use outlives a close on Linux (a pty's while its other end is open)
      termiosSize = 60, // tcflag_t is 4 bytes: iflag, oflag, cflag, lflag, line, cc[32], speeds
      cflagAt = 8,
      cflagWide = false,
      hupcl = 0x400,
      clocal = 0x800,
      cread = 0x80,
      speed = 0x1002, // B115200
      eAgain = 11,
      eWouldBlock = 11,
      errnoFn = '__errno_location';

  final int oNonblock, oNoctty, oCloexec, tiocExcl, tiocNxcl, termiosSize, cflagAt, hupcl, clocal, cread, speed;
  final bool cflagWide; // tcflag_t is 8 bytes (macOS), else 4
  final int eAgain, eWouldBlock;
  final String errnoFn;

  static final current = Platform.isLinux ? const _Os.linux() : const _Os.mac();
}

// the same on both, from <fcntl.h>, <sys/file.h>, <poll.h>, <errno.h>
const _oRdwr = 0x2;
const _lockEx = 2, _lockNb = 4;
const _pollIn = 0x1, _pollErr = 0x8, _pollHup = 0x10, _pollNval = 0x20;
const _eIntr = 4, _eBusy = 16, _eAcces = 13, _ePerm = 1;

class _Libc {
  _Libc() : _l = DynamicLibrary.process(), os = _Os.current;
  final DynamicLibrary _l;
  final _Os os;
  late final open = _l.lookupFunction<Int32 Function(Pointer<Utf8>, Int32), int Function(Pointer<Utf8>, int)>('open');
  late final close = _l.lookupFunction<Int32 Function(Int32), int Function(int)>('close');
  late final read = _l.lookupFunction<IntPtr Function(Int32, Pointer<Uint8>, Size), int Function(int, Pointer<Uint8>, int)>('read');
  late final write = _l.lookupFunction<IntPtr Function(Int32, Pointer<Uint8>, Size), int Function(int, Pointer<Uint8>, int)>('write');
  late final ioctl = _l.lookupFunction<Int32 Function(Int32, UnsignedLong), int Function(int, int)>('ioctl'); // no argument (TIOCEXCL)
  // with a pointer (the Mac's IOSSIOSPEED); ioctl is variadic, and on arm64 macOS a variadic
  // argument goes on the stack
  late final ioctlP = _l.lookupFunction<Int32 Function(Int32, UnsignedLong, VarArgs<(Pointer<Uint64>,)>), int Function(int, int, Pointer<Uint64>)>('ioctl');
  late final flock = _l.lookupFunction<Int32 Function(Int32, Int32), int Function(int, int)>('flock');
  late final tcgetattr = _l.lookupFunction<Int32 Function(Int32, Pointer<Uint8>), int Function(int, Pointer<Uint8>)>('tcgetattr');
  late final tcsetattr = _l.lookupFunction<Int32 Function(Int32, Int32, Pointer<Uint8>), int Function(int, int, Pointer<Uint8>)>('tcsetattr');
  late final cfmakeraw = _l.lookupFunction<Void Function(Pointer<Uint8>), void Function(Pointer<Uint8>)>('cfmakeraw');
  late final cfsetspeed = _l.lookupFunction<Int32 Function(Pointer<Uint8>, UnsignedLong), int Function(Pointer<Uint8>, int)>('cfsetspeed');
  late final poll = _l.lookupFunction<Int32 Function(Pointer<Uint8>, UnsignedInt, Int32), int Function(Pointer<Uint8>, int, int)>('poll');
  late final _errno = _l.lookupFunction<Pointer<Int32> Function(), Pointer<Int32> Function()>(os.errnoFn);
  int get errno => _errno().value;
}

class MacSerialBackend implements SerialBackend {
  static const _ch = MethodChannel('ouispy/serial');
  final _c = _Libc();
  String _err = '';

  @override
  String get lastError => _err;

  @override
  Future<List<SerialInfo>> list() async {
    final rows = await _ch.invokeListMethod<Map>('list') ?? const [];
    return [
      for (final r in rows)
        SerialInfo('${r['path']}', vid: r['vid'] as int?, pid: r['pid'] as int?, serial: '${r['serial'] ?? ''}', product: '${r['product'] ?? ''}'),
    ];
  }

  /// Why an open failed, in words.
  String _why(int e) => e == _eBusy
      ? 'busy: another program has it'
      : (e == _eAcces || e == _ePerm) && Platform.isLinux
      ? 'no permission: add yourself to the group that owns the port (dialout on Debian and Ubuntu, uucp on Arch), then log in again'
      : 'could not open it (errno $e)';

  /// Linux's termios code for a speed (B115200...), or null for one it has none for.
  static int? linuxSpeed(int baud) => const {9600: 0xd, 19200: 0xe, 38400: 0xf, 57600: 0x1001, 115200: 0x1002, 230400: 0x1003, 460800: 0x1004, 500000: 0x1005, 576000: 0x1006, 921600: 0x1007, 1000000: 0x1008}[baud];

  /// Opens [path] at [baud]: 115200 unless given (a board's USB CDC port ignores the speed; a
  /// USB-serial adapter such as a LiDAR's CH340 or CP210x does not).
  @override
  Future<SerialOpen?> open(String path, {int baud = 115200}) async {
    final c = _c, os = c.os;
    final p = path.toNativeUtf8();
    final fd = c.open(p, _oRdwr | os.oNonblock | os.oNoctty | os.oCloexec);
    malloc.free(p);
    if (fd < 0) {
      _err = _why(c.errno);
      return null;
    }
    // held exclusively: another program's open (pyserial, esptool, the MCP bridge) fails as busy
    if (c.flock(fd, _lockEx | _lockNb) != 0) {
      c.close(fd);
      _err = 'busy: another program has it';
      return null;
    }
    c.ioctl(fd, os.tiocExcl);
    // raw, 115200 8N1 (a USB CDC port ignores the speed), HUPCL off so closing leaves DTR and
    // RTS alone; the control lines themselves are never set
    final t = calloc<Uint8>(os.termiosSize + 8);
    try {
      if (c.tcgetattr(fd, t) == 0) {
        c.cfmakeraw(t);
        // the Mac's termios takes the number itself up to 230400; a faster one is set after, by
        // IOSSIOSPEED. Linux takes its B code.
        final mac = !Platform.isLinux;
        c.cfsetspeed(t, mac ? (baud > 230400 ? 230400 : baud) : (linuxSpeed(baud) ?? os.speed));
        if (os.cflagWide) {
          final cf = t.cast<Uint64>() + (os.cflagAt ~/ 8);
          cf.value = (cf.value | os.clocal | os.cread) & ~os.hupcl;
        } else {
          final cf = t.cast<Uint32>() + (os.cflagAt ~/ 4);
          cf.value = (cf.value | os.clocal | os.cread) & ~os.hupcl;
        }
        c.tcsetattr(fd, 0, t); // TCSANOW
        if (mac && baud > 230400) {
          final sp = calloc<Uint64>()..value = baud;
          c.ioctlP(fd, 0x80085402, sp); // IOSSIOSPEED: _IOW('T', 2, speed_t)
          calloc.free(sp);
        }
      }
    } finally {
      calloc.free(t);
    }
    final o = _FdOpen(c, fd);
    await o._start();
    return o;
  }
}

/// Linux's serial ports: the USB ones (/dev/ttyACM*, as an S3's USB-Serial/JTAG port is, and
/// /dev/ttyUSB*), each with its USB device's IDs, serial number and product name, read from
/// sysfs. Listing opens nothing. Opened as on the Mac ([MacSerialBackend.open]).
class LinuxSerialBackend extends MacSerialBackend {
  LinuxSerialBackend({this.sys = '/sys/class/tty', this.dev = '/dev'});

  /// Where the ports are listed, and where their device files are (tests).
  final String sys, dev;

  // The Cardputer broker owns the selected S3, even during reconnection.
  // Keep the physical identity for board selection and route only its console.
  @override
  Future<SerialOpen?> open(String path, {int baud = 115200}) async {
    final home = Platform.environment['HOME'];
    final runtime = Platform.environment['XDG_RUNTIME_DIR'];
    if (Platform.isLinux && home != null && runtime != null &&
        path.startsWith('$dev/ttyACM')) {
      final config = File('$home/.config/recon-bridge.env');
      if (await config.exists()) {
        final target = (await config.readAsString()).trim();
        for (final port in await list()) {
          if (port.path != path || port.vid != 0x303a || port.pid != 0x1001) continue;
          final id = port.serial.replaceAll(':', '').toUpperCase();
          if (id.length == 12 && (target == 'BRIDGE_PORT=s3-$id' ||
              (target.startsWith('BRIDGE_PORT=/dev/serial/by-id/') &&
               target.contains(port.serial)))) {
            return super.open('$runtime/recon-bridge/console-$id', baud: baud);
          }
        }
      }
    }
    return super.open(path, baud: baud);
  }

  @override
  Future<List<SerialInfo>> list() async {
    final out = <SerialInfo>[];
    final d = Directory(sys);
    if (!await d.exists()) return out;
    await for (final e in d.list(followLinks: false)) {
      final name = e.path.split('/').last;
      if (!name.startsWith('ttyACM') && !name.startsWith('ttyUSB')) continue;
      // the port's device, then up to the USB device that has the IDs (an ACM port's interface
      // is one below it, a USB-serial adapter's port two)
      String? usb;
      try {
        var at = Directory('${e.path}/device').resolveSymbolicLinksSync();
        for (var i = 0; i < 4 && at.length > 1; i++) {
          if (File('$at/idVendor').existsSync()) {
            usb = at;
            break;
          }
          at = at.substring(0, at.lastIndexOf('/'));
        }
      } catch (_) {}
      String read(String f) {
        if (usb == null) return '';
        try {
          return File('$usb/$f').readAsStringSync().trim();
        } catch (_) {
          return '';
        }
      }

      out.add(
        SerialInfo(
          '$dev/$name',
          vid: int.tryParse(read('idVendor'), radix: 16),
          pid: int.tryParse(read('idProduct'), radix: 16),
          serial: read('serial'),
          product: read('product'),
        ),
      );
    }
    out.sort((a, b) => a.path.compareTo(b.path));
    return out;
  }
}

class _FdOpen implements SerialOpen {
  _FdOpen(this._c, this._fd);
  final _Libc _c;
  final int _fd;
  final _data = StreamController<Uint8List>();
  Isolate? _iso;
  ReceivePort? _rx, _exit;
  bool _closed = false;

  Future<void> _start() async {
    final rx = ReceivePort(), exit = ReceivePort();
    _rx = rx;
    _exit = exit;
    rx.listen((m) {
      if (_data.isClosed) return;
      if (m is TransferableTypedData) {
        _data.add(m.materialize().asUint8List());
      } else if (m is String) {
        // the port went away (unplugged): the reader has stopped
        _data.addError(StateError(m));
        unawaited(_data.close());
      }
    });
    _iso = await Isolate.spawn(_read, (_fd, rx.sendPort), onExit: exit.sendPort, debugName: 'usb-read');
  }

  /// The reader: waits up to 100 ms for bytes, sends what came; stops when the port goes.
  static void _read((int, SendPort) a) {
    final c = _Libc();
    final (fd, out) = a;
    final pfd = calloc<Uint8>(8); // struct pollfd { int fd; short events; short revents; }
    final buf = calloc<Uint8>(65536);
    pfd.cast<Int32>().value = fd;
    final ev = (pfd + 4).cast<Int16>(), rev = (pfd + 6).cast<Int16>();
    try {
      while (true) {
        ev.value = _pollIn;
        rev.value = 0;
        final r = c.poll(pfd, 1, 100);
        if (r < 0) {
          if (c.errno == _eIntr) continue;
          out.send('poll failed (errno ${c.errno})');
          return;
        }
        if (r == 0) continue;
        final re = rev.value;
        if (re & _pollNval != 0) {
          out.send('port closed');
          return;
        }
        if (re & _pollIn != 0) {
          final n = c.read(fd, buf, 65536);
          if (n > 0) {
            out.send(TransferableTypedData.fromList([Uint8List.fromList(buf.asTypedList(n))]));
            continue;
          }
          if (n == 0) {
            out.send('port gone');
            return;
          }
          final e = c.errno;
          if (e == c.os.eAgain || e == _eIntr) continue;
          out.send('read failed (errno $e)');
          return;
        }
        if (re & (_pollHup | _pollErr) != 0) {
          out.send('port gone');
          return;
        }
      }
    } finally {
      calloc.free(pfd);
      calloc.free(buf);
    }
  }

  @override
  Stream<Uint8List> get data => _data.stream;

  @override
  Future<void> write(Uint8List bytes) async {
    if (_closed) return;
    final p = calloc<Uint8>(bytes.length);
    try {
      p.asTypedList(bytes.length).setAll(0, bytes);
      var off = 0;
      final end = DateTime.now().add(const Duration(seconds: 2));
      while (off < bytes.length && !_closed) {
        final n = _c.write(_fd, p + off, bytes.length - off);
        if (n > 0) {
          off += n;
          continue;
        }
        final e = _c.errno;
        if (n < 0 && e != _c.os.eAgain && e != _c.os.eWouldBlock && e != _eIntr) throw StateError('write failed (errno $e)');
        if (DateTime.now().isAfter(end)) throw StateError('write timed out');
        await Future.delayed(const Duration(milliseconds: 5));
      }
    } finally {
      calloc.free(p);
    }
  }

  @override
  Future<void> close() async {
    if (_closed) return;
    _closed = true;
    final iso = _iso, exit = _exit;
    _iso = null;
    if (iso != null && exit != null) {
      // the reader stops (its poll waits at most 100 ms), and is gone, before the port closes
      final gone = exit.first;
      iso.kill(priority: Isolate.immediate);
      await gone.timeout(const Duration(seconds: 2), onTimeout: () => null);
    }
    exit?.close();
    _rx?.close();
    if (_c.os.tiocNxcl != 0) _c.ioctl(_fd, _c.os.tiocNxcl); // Linux: let others open it again
    _c.close(_fd); // the flock (and on the Mac TIOCEXCL) go with it
    if (!_data.isClosed) unawaited(_data.close()); // (its future waits for a listener)
  }
}
