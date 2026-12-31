// Linux's serial port code (POSIX over dart:ffi, glibc's values) on a pseudo-terminal pair, no
// hardware: bytes both ways, the port held exclusively, the reader gone and the port free after
// close. As mac_serial_port_test.dart on the Mac; run on a Linux machine.
@TestOn('linux')
library;

import 'dart:convert';
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mac_serial_port.dart';

final _l = DynamicLibrary.process();
final _posixOpenpt = _l.lookupFunction<Int32 Function(Int32), int Function(int)>('posix_openpt');
final _grantpt = _l.lookupFunction<Int32 Function(Int32), int Function(int)>('grantpt');
final _unlockpt = _l.lookupFunction<Int32 Function(Int32), int Function(int)>('unlockpt');
final _ptsname = _l.lookupFunction<Pointer<Utf8> Function(Int32), Pointer<Utf8> Function(int)>('ptsname');
final _read = _l.lookupFunction<IntPtr Function(Int32, Pointer<Uint8>, Size), int Function(int, Pointer<Uint8>, int)>('read');
final _write = _l.lookupFunction<IntPtr Function(Int32, Pointer<Uint8>, Size), int Function(int, Pointer<Uint8>, int)>('write');
final _close = _l.lookupFunction<Int32 Function(Int32), int Function(int)>('close');

void masterWrite(int fd, String s) {
  final b = utf8.encode(s);
  final p = calloc<Uint8>(b.length);
  p.asTypedList(b.length).setAll(0, b);
  _write(fd, p, b.length);
  calloc.free(p);
}

String masterRead(int fd) {
  final p = calloc<Uint8>(4096);
  final n = _read(fd, p, 4096);
  final s = n > 0 ? utf8.decode(p.asTypedList(n)) : '';
  calloc.free(p);
  return s;
}

void main() {
  test('bytes both ways on a pty, held exclusively, free after close', () async {
    final m = _posixOpenpt(0x2 | 0x100); // O_RDWR | O_NOCTTY
    expect(m, greaterThanOrEqualTo(0));
    expect(_grantpt(m), 0);
    expect(_unlockpt(m), 0);
    final path = _ptsname(m).toDartString();

    final io = LinuxSerialBackend();
    final o = await io.open(path);
    expect(o, isNotNull, reason: io.lastError);
    final got = StringBuffer();
    final sub = o!.data.listen((d) => got.write(utf8.decode(d)));

    // a second open while it is held: busy
    expect(await io.open(path), isNull);
    expect(io.lastError, contains('busy'));

    masterWrite(m, 'TLM {"kind":"reconblue"}\n');
    final end = DateTime.now().add(const Duration(seconds: 2));
    while (!got.toString().contains('\n') && DateTime.now().isBefore(end)) {
      await Future.delayed(const Duration(milliseconds: 10));
    }
    expect(got.toString(), 'TLM {"kind":"reconblue"}\n', reason: 'raw: no echo, no CR/LF translation');

    await o.write(Uint8List.fromList(utf8.encode('\nstatus\n')));
    await Future.delayed(const Duration(milliseconds: 50));
    expect(masterRead(m), '\nstatus\n');

    await sub.cancel();
    await o.close();
    // released: it opens again at once
    final again = await io.open(path);
    expect(again, isNotNull, reason: io.lastError);
    await again!.close();
    _close(m);
  });

  test('a port it may not open says how to be let in', () async {
    final io = LinuxSerialBackend();
    expect(await io.open('/dev/ttyS-not-there'), isNull);
    expect(io.lastError, contains('errno'));
  });
}
