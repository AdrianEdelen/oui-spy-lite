// A Radiacode radiation detector (Radiacode 110) over Bluetooth LE, spoken directly: its live
// readings, gamma spectrum and a few of its settings, for Sensors > BLUETOOTH.
//
//   service  e63215e5-7003-49d8-96b0-b024798fb901
//   write    e63215e6-...  a request in pieces of 18 bytes, without response
//   notify   e63215e7-...  the answer: a u32 length, then that many bytes, over several notifications
//
// A request is u32 length, u16 command, u8 0, u8 sequence (0x80 + 0..31), arguments; its answer
// starts with those same four header bytes. All little endian.
//
// The protocol is a Dart rewrite of cdump/radiacode (https://github.com/cdump/radiacode), whose
// notice follows. Service UUID and framing checked against ngxyzaudax/radiacode-toolkit too.
//
//   MIT License. Copyright (c) 2021 Maxim Andreev
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software
//   and associated documentation files (the "Software"), to deal in the Software without
//   restriction, including without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions:
//   The above copyright notice and this permission notice shall be included in all copies or
//   substantial portions of the Software.
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
//   BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
//   NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
//   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
//   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'ble_io.dart';
import 'ble_link.dart' show bleHere, blePermission, bleStatus;
import 'steady.dart';

final rcService = Uuid.parse('e63215e5-7003-49d8-96b0-b024798fb901');
final rcWrite = Uuid.parse('e63215e6-7003-49d8-96b0-b024798fb901');
final rcNotify = Uuid.parse('e63215e7-7003-49d8-96b0-b024798fb901');

const rcSetExchange = 0x0007, rcSetTime = 0x0A04, rcReadString = 0x0826, rcWriteRegister = 0x0825;
const rcDeviceTime = 0x0504, rcDataBuf = 0x100;
const rcReadBatch = 0x082A, rcWriteString = 0x0827;
// virtual strings: the device's configuration text, the spectrum since reset, the all-time one
const rcConfiguration = 2, rcSpectrum = 0x200, rcSpectrumAll = 0x205;
// registers
const rcBrightness = 0x0511, rcSoundOn = 0x0522, rcVibroOn = 0x0531, rcPlaySignal = 0x05E1;
const rcDoseAlarm1 = 0x8000, rcDoseAlarm2 = 0x8001, rcDoseReset = 0x8007;

/// The device's dose numbers times this are microsieverts (cdump's exporter does the same).
const rcToMicroSv = 10000.0;

// ------------------------------------------------------------------ framing

Uint8List _le32(int v) => (ByteData(4)..setUint32(0, v, Endian.little)).buffer.asUint8List();

/// One request, its length first.
Uint8List rcRequest(int command, int seq, [List<int> args = const []]) =>
    Uint8List.fromList([..._le32(4 + args.length), command & 0xFF, command >> 8, 0, 0x80 + seq % 32, ...args]);

/// SET_TIME's eight bytes.
List<int> rcTimeBytes(DateTime t) => [t.day, t.month, t.year - 2000, 0, t.second, t.minute, t.hour, 0];

/// Answers put back together from their notifications.
class RcAssembler {
  final _b = <int>[];
  int _want = -1;

  void clear() {
    _b.clear();
    _want = -1;
  }

  /// The whole answer (without its length) once its last piece is in.
  Uint8List? add(List<int> piece) {
    _b.addAll(piece);
    if (_want < 0) {
      if (_b.length < 4) return null;
      _want = ByteData.sublistView(Uint8List.fromList(_b.sublist(0, 4))).getUint32(0, Endian.little);
      _b.removeRange(0, 4);
      // not a length: a piece of an answer given up on
      if (_want < 4 || _want > 65536) {
        clear();
        return null;
      }
    }
    if (_b.length < _want) return null;
    final out = Uint8List.fromList(_b.sublist(0, _want));
    clear();
    return out;
  }
}

/// The string in a RD_VIRT_STRING answer (header taken off): u32 result (1), u32 length, bytes;
/// some firmware adds a zero byte after them. Null when it is not that.
Uint8List? rcString(Uint8List d) {
  if (d.length < 8) return null;
  final b = ByteData.sublistView(d);
  if (b.getUint32(0, Endian.little) != 1) return null;
  final n = b.getUint32(4, Endian.little), have = d.length - 8;
  if (have != n && !(have == n + 1 && d.last == 0)) return null;
  return Uint8List.sublistView(d, 8, 8 + n);
}

// ------------------------------------------------------------------ readings

/// What the buffered records of one read say, the newest of each kind.
class RcData {
  /// Counts per second and its error (%).
  double? cps, cpsErr;

  /// Dose rate (uSv/h) and its error (%).
  double? rate, rateErr;

  /// Dose built up (uSv) over [seconds]; the detector's temperature (C) and battery (%).
  double? dose, temp, battery;
  int? seconds;
}

/// The records of DATA_BUF: each u8 number, u8 event, u8 group, i32 time, then its fields. Reading
/// stops at a record that is not known, cut short, or out of turn.
RcData rcDecode(Uint8List d) {
  final out = RcData(), b = ByteData.sublistView(d);
  var i = 0;
  int? next;
  double f32(int at) => b.getFloat32(at, Endian.little);
  int u16(int at) => b.getUint16(at, Endian.little);
  double? num(double v) => v.isFinite && v >= 0 ? v : null;
  const sizes = [15, 8, 16, 14, 16, 16, 6, 4, 6, 6]; // event 0, groups 0..9
  while (d.length - i >= 7) {
    final seq = d[i], eid = d[i + 1], gid = d[i + 2];
    if (next != null && seq != next) break;
    next = (seq + 1) % 256;
    i += 7;
    int size;
    if (eid == 0 && gid < sizes.length) {
      size = sizes[gid];
    } else if (eid == 1 && gid >= 1 && gid <= 3) {
      if (d.length - i < 6) break;
      size = 6 + u16(i) * const [8, 16, 14][gid - 1];
    } else {
      break;
    }
    if (d.length - i < size) break;
    if (eid == 0 && gid == 0) {
      out.cps = num(f32(i));
      out.rate = num(f32(i + 4) * rcToMicroSv);
      out.cpsErr = u16(i + 8) / 10;
      out.rateErr = u16(i + 10) / 10;
    } else if (eid == 0 && gid == 3) {
      out.seconds = b.getUint32(i, Endian.little);
      out.dose = num(f32(i + 4) * rcToMicroSv);
      out.temp = (u16(i + 8) - 2000) / 100;
      out.battery = u16(i + 10) / 100;
    }
    i += size;
  }
  return out;
}

// ------------------------------------------------------------------ spectrum

/// A gamma spectrum: counts per channel over [seconds]; channel c is a0 + a1 c + a2 c^2 keV.
class RcSpectrum {
  const RcSpectrum(this.seconds, this.a0, this.a1, this.a2, this.counts);
  final int seconds;
  final double a0, a1, a2;
  final List<int> counts;
  double energy(num c) => a0 + a1 * c + a2 * c * c;
  int get total => counts.fold(0, (a, b) => a + b);
}

/// The spectrum string: u32 seconds, three f32, then the counts. [format] 0: a u32 each; 1: runs,
/// each a u16 (count of values in the upper 12 bits, their coding in the lower 4) and the values,
/// absolute bytes or differences from the one before. Null when it does not read as one.
RcSpectrum? rcDecodeSpectrum(Uint8List d, int format) {
  if (d.length < 16 || (format != 0 && format != 1)) return null;
  final b = ByteData.sublistView(d);
  final counts = <int>[];
  var i = 16;
  if (format == 0) {
    for (; i + 4 <= d.length; i += 4) {
      counts.add(b.getUint32(i, Endian.little));
    }
  } else {
    var last = 0;
    while (i + 2 <= d.length) {
      final head = b.getUint16(i, Endian.little);
      i += 2;
      final n = head >> 4, coding = head & 0x0F;
      if (coding > 5) return null;
      final size = const [0, 1, 1, 2, 3, 4][coding];
      for (var k = 0; k < n; k++) {
        if (i + size > d.length) return null;
        last = switch (coding) {
          0 => 0,
          1 => d[i],
          2 => last + b.getInt8(i),
          3 => last + b.getInt16(i, Endian.little),
          4 => last + (d[i] | d[i + 1] << 8 | b.getInt8(i + 2) << 16),
          _ => last + b.getInt32(i, Endian.little),
        };
        i += size;
        counts.add(last);
      }
    }
  }
  if (i != d.length || counts.length > 8192) return null;
  return RcSpectrum(b.getUint32(0, Endian.little), b.getFloat32(4, Endian.little), b.getFloat32(8, Endian.little), b.getFloat32(12, Endian.little), counts);
}

/// "SpecFormatVersion=n" of the configuration text; 0 when it says none.
int rcSpectrumFormat(String configuration) {
  final m = RegExp(r'SpecFormatVersion\s*=\s*(\d+)').firstMatch(configuration);
  return m == null ? 0 : int.parse(m.group(1)!);
}

/// The settings read from the detector. Dose-rate alarm levels in uSv/h.
class RcSettings {
  const RcSettings({required this.sound, required this.vibro, required this.brightness, required this.alarm1, required this.alarm2});
  final bool sound, vibro;
  final int brightness;
  final double alarm1, alarm2;
}

const rcSettingRegisters = [rcSoundOn, rcVibroOn, rcBrightness, rcDoseAlarm1, rcDoseAlarm2];

/// The batch answer for [rcSettingRegisters]: u32 which were read, then a u32 each. The one-byte
/// registers are answered in the top byte (cdump); the bottom one is taken too. Alarm levels are
/// kept in uR/h: 100 of them to a uSv/h.
RcSettings? rcDecodeSettings(Uint8List d) {
  if (d.length < 24) return null;
  final b = ByteData.sublistView(d);
  if (b.getUint32(0, Endian.little) != 0x1F) return null;
  int v(int n) => b.getUint32(4 + 4 * n, Endian.little);
  final brt = v(2);
  return RcSettings(sound: v(0) != 0, vibro: v(1) != 0, brightness: brt > 0xFFFFFF ? brt >> 24 : brt & 0xFF, alarm1: v(3) / 100, alarm2: v(4) / 100);
}

/// One reading kept for the export.
class RcSample {
  const RcSample(this.at, this.cps, this.rate);
  final DateTime at;
  final double cps, rate;
}

// ------------------------------------------------------------------ the detector

/// A detector heard nearby.
class RcFound {
  const RcFound(this.id, this.name, this.rssi);
  final String id, name;
  final int rssi;
}

enum RcState { idle, scanning, connecting, up, lost }

/// The one detector the app has: found, linked, read once a second, linked again when it drops.
class Radiacode extends ChangeNotifier {
  Radiacode._();
  static Radiacode I = Radiacode._();

  /// Tests: a new one, nothing remembered or running.
  @visibleForTesting
  static void reset() {
    I._halt();
    I = Radiacode._();
  }

  static const _key = 'radiacode';
  static const poll = Duration(seconds: 1), retry = Duration(seconds: 5), answerLimit = Duration(seconds: 10);

  RcState state = RcState.idle;

  /// The remembered detector ('' none).
  String id = '', name = '';

  /// Why it is not up, in words ('' nothing to say).
  String error = '';
  List<RcFound> found = const [];

  /// The remembered detector has not answered a link: off, far, or linked elsewhere. It goes on
  /// being looked for, and stays so until it answers or is let go.
  bool unheard = false;
  static const notHeard = 'Not heard. Switch it on and bring it near; another device may be holding it.';
  static const linkLimit = Duration(seconds: 15);
  Timer? _linkT;

  /// The newest of each reading, when the last count came, and the counts per second kept.
  final now = RcData();
  DateTime? heardAt;
  final history = <double>[];
  static const historyLen = 120;

  /// The spectrum on view: since reset, or all time ([allTime]).
  RcSpectrum? spectrum;
  bool allTime = false;

  /// A spectrum of the surroundings, taken away from the one on view (null: none).
  RcSpectrum? background;
  static const _bgKey = 'radiacodeBackground';

  /// How many views want the spectrum read now: read with every poll while any does.
  int spectrumViews = 0;
  int _skip = 0; // polls to leave it out of, after a slow read

  /// When the spectrum on view was last read.
  DateTime? spectrumHeard;

  /// The since-reset spectrum as it stood when LIVE started: at the first read, or at a restart.
  /// Outside [_dropSpectrum]: LIVE goes on across the screens and a link that drops and returns.
  RcSpectrum? _base;

  /// [s], read at [at], taken as the spectrum on view. The first since-reset one is where LIVE
  /// starts; one with anything lower than that start means a reset, and LIVE starts there again.
  @visibleForTesting
  void tookSpectrum(RcSpectrum s, DateTime at) {
    final b = _base;
    if (!allTime && (b == null || b.counts.length != s.counts.length || s.seconds < b.seconds || [for (var i = 0; i < s.counts.length; i++) s.counts[i] < b.counts[i]].contains(true))) {
      _base = s;
    }
    spectrum = s;
    spectrumHeard = at;
  }

  /// LIVE: what has come in since it started, in counts and the detector's seconds, on the
  /// spectrum's own axis (null: no since-reset spectrum on hand).
  RcSpectrum? get liveSpectrum {
    final s = spectrum, b = _base;
    if (allTime || s == null || b == null || b.counts.length != s.counts.length) return null;
    return RcSpectrum(s.seconds - b.seconds, s.a0, s.a1, s.a2, [for (var i = 0; i < s.counts.length; i++) s.counts[i] - b.counts[i]]);
  }

  /// LIVE started over from zero. The detector's own spectrum is not touched.
  void restartLive() {
    _base = allTime ? null : spectrum;
    notifyListeners();
  }

  /// The spectrum on view let go.
  void _dropSpectrum() {
    spectrum = null;
    spectrumHeard = null;
    _skip = 0;
  }
  int _format = 0;
  RcSettings? settings;

  /// The readings since the app started, oldest first, at most [logLen].
  final log = <RcSample>[];
  static const logLen = 36000;

  /// Requests go one at a time.
  Future<void> _queue = Future.value();

  bool _loaded = false, _want = false;
  int _gen = 0, _seq = 0;
  StreamSubscription<ConnectionStateUpdate>? _conn;
  StreamSubscription<List<int>>? _notify;
  Timer? _retryT, _pollT;
  final _in = RcAssembler();
  Completer<Uint8List>? _answer;
  List<int> _header = const [];

  BleIo get _ble => BleIo.I;
  QualifiedCharacteristic _c(Uuid c) => QualifiedCharacteristic(serviceId: rcService, characteristicId: c, deviceId: id);

  bool freshAt(DateTime t) => state == RcState.up && heardAt != null && t.difference(heardAt!) < const Duration(seconds: 10);

  /// The view opened: the remembered detector is linked again.
  Future<void> open() async {
    if (_loaded) return;
    _loaded = true;
    try {
      final p = await SharedPreferences.getInstance();
      background = _loadSpectrum(p.getStringList(_bgKey));
      final saved = p.getStringList(_key);
      if (saved != null && saved.length == 2 && id.isEmpty) {
        id = saved[0];
        name = saved[1];
        notifyListeners();
        if (bleHere) await connect();
      }
    } catch (_) {}
  }

  /// Why Bluetooth can't be used now; '' when it can.
  Future<String> _blocked() async {
    if (!bleHere) return 'This build has no Bluetooth';
    if (!await blePermission()) return 'Allow the app to use Bluetooth (Nearby devices), then try again';
    final s = await bleStatus();
    if (s == BleStatus.poweredOff) return 'Bluetooth is off';
    if (s == BleStatus.unauthorized) return 'Allow the app to use Bluetooth, then try again';
    return '';
  }

  /// Detectors in range, for [wait].
  Future<void> scan({Duration wait = const Duration(seconds: 6)}) async {
    if (state == RcState.scanning) return;
    _halt();
    final gen = _gen;
    state = RcState.scanning;
    error = '';
    found = const [];
    notifyListeners();
    final why = await _blocked();
    if (gen != _gen) return;
    final heard = <String, RcFound>{};
    StreamSubscription<DiscoveredDevice>? sub;
    if (why.isEmpty) {
      sub = _ble.scanForDevices(withServices: const [], scanMode: ScanMode.lowLatency, requireLocationServicesEnabled: false).listen((d) {
        if (gen != _gen) return;
        if (!d.name.toLowerCase().startsWith('radiacode') && !d.serviceUuids.contains(rcService)) return;
        heard[d.id] = RcFound(d.id, d.name.isEmpty ? 'Radiacode' : d.name, d.rssi);
        found = heard.values.toList()..sort((a, b) => b.rssi.compareTo(a.rssi));
        notifyListeners();
      }, onError: (Object e) => error = "Couldn't scan ($e)");
      await Future<void>.delayed(wait);
      await sub.cancel();
    }
    if (gen != _gen) return;
    state = RcState.idle;
    if (error.isEmpty) error = why.isNotEmpty ? why : (found.isEmpty ? 'No Radiacode heard. Turn its Bluetooth on and close any other app connected to it.' : '');
    notifyListeners();
  }

  /// Remember [d] and link it.
  Future<void> use(RcFound d) async {
    _halt();
    unheard = false;
    id = d.id;
    name = d.name;
    _clearReadings();
    try {
      await (await SharedPreferences.getInstance()).setStringList(_key, [id, name]);
    } catch (_) {}
    await connect();
  }

  Future<void> connect() async {
    if (id.isEmpty) return;
    _halt();
    _want = true;
    final gen = _gen;
    state = RcState.connecting;
    error = '';
    found = const [];
    notifyListeners();
    final why = await _blocked();
    if (gen != _gen) return;
    if (why.isNotEmpty) return _dropped(gen, why);
    // a link to a detector that is not there never answers (the Mac's waits for ever)
    var linked = false;
    void missed() {
      if (gen != _gen) return;
      unheard = true;
      _dropped(gen, notHeard);
    }

    _linkT = Timer(linkLimit, missed);
    _conn = _ble
        .connectToDevice(
          id: id,
          servicesWithCharacteristicsToDiscover: {
            rcService: [rcWrite, rcNotify],
          },
          connectionTimeout: const Duration(seconds: 15),
        )
        .listen(
          (u) {
            if (u.connectionState == DeviceConnectionState.connected) {
              linked = true;
              unheard = false;
              _linkT?.cancel();
              notifyListeners();
              unawaited(_start(gen));
            } else if (u.connectionState == DeviceConnectionState.disconnected) {
              linked ? _dropped(gen, "Can't reach it: out of range, off, or another app holds it") : missed();
            }
          },
          onError: (Object e) => linked ? _dropped(gen, "Can't reach it ($e)") : missed(),
        );
  }

  Future<void> _start(int gen) async {
    if (gen != _gen || _notify != null) return;
    try {
      _notify = _ble.subscribeToCharacteristic(_c(rcNotify)).listen(_heard, onError: (Object e) => _dropped(gen, 'The link broke ($e)'));
      await _ask(rcSetExchange, const [0x01, 0xFF, 0x12, 0xFF]);
      // the detector's clock set to this machine's, and its record times counted from now
      await _ask(rcSetTime, rcTimeBytes(timeNow()));
      await _ask(rcWriteRegister, [..._le32(rcDeviceTime), ..._le32(0)]);
      final conf = rcString(await _ask(rcReadString, _le32(rcConfiguration)));
      _format = conf == null ? 0 : rcSpectrumFormat(String.fromCharCodes(conf));
      await _readSettings(gen);
      if (gen != _gen) return;
      await _read(gen);
    } catch (e) {
      debugPrint('radiacode: $e');
      _dropped(gen, 'It did not answer as a Radiacode');
    }
  }

  Future<void> _read(int gen) async {
    try {
      final s = rcString(await _ask(rcReadString, _le32(rcDataBuf)));
      if (gen != _gen) return;
      if (s == null) throw const FormatException('not a record buffer');
      final d = rcDecode(s);
      if (d.cps != null) {
        now.cps = d.cps;
        now.cpsErr = d.cpsErr;
        now.rate = d.rate;
        now.rateErr = d.rateErr;
        heardAt = timeNow();
        history.add(d.cps!);
        log.add(RcSample(heardAt!, d.cps!, d.rate ?? 0));
        if (log.length > logLen) log.removeAt(0);
        if (history.length > historyLen) history.removeAt(0);
      }
      now.dose = d.dose ?? now.dose;
      now.seconds = d.seconds ?? now.seconds;
      now.temp = d.temp ?? now.temp;
      now.battery = d.battery ?? now.battery;
      // a long answer is the records kept while nothing read them, oldest first: read on at once
      final behind = s.length > 600;
      if (!behind && spectrumViews > 0) {
        if (_skip > 0) {
          _skip--;
        } else {
          // a link slow over it leaves the readings the polls between
          final took = Stopwatch()..start();
          await _readSpectrum(gen);
          if (gen != _gen) return;
          _skip = took.elapsed.inSeconds;
        }
      }
      state = RcState.up;
      error = '';
      notifyListeners();
      _pollT = Timer(behind ? const Duration(milliseconds: 100) : poll, () => unawaited(_read(gen)));
    } catch (e) {
      _dropped(gen, 'It stopped answering');
    }
  }

  Future<void> _readSpectrum(int gen) async {
    final all = allTime;
    final s = rcString(await _ask(rcReadString, _le32(all ? rcSpectrumAll : rcSpectrum)));
    if (gen != _gen || all != allTime || s == null) return;
    final read = rcDecodeSpectrum(s, _format);
    if (read == null) {
      _dropSpectrum();
    } else {
      tookSpectrum(read, timeNow());
    }
    notifyListeners();
  }

  Future<void> _readSettings(int gen) async {
    final a = await _ask(rcReadBatch, [..._le32(rcSettingRegisters.length), for (final r in rcSettingRegisters) ..._le32(r)]);
    if (gen != _gen) return;
    settings = rcDecodeSettings(a);
    notifyListeners();
  }

  void showAllTime(bool v) {
    if (v == allTime) return;
    allTime = v;
    _dropSpectrum();
    notifyListeners();
  }

  /// A command of the person's, while linked; a failure is said and the link made again.
  Future<void> _do(Future<void> Function(int gen) f) async {
    if (state != RcState.up) return;
    final gen = _gen;
    try {
      await f(gen);
    } catch (e) {
      debugPrint('radiacode: $e');
      _dropped(gen, 'It stopped answering');
    }
  }

  /// A register written; the detector answers 1 when it took it.
  Future<void> _write(int register, List<int> value) async {
    final a = await _ask(rcWriteRegister, [..._le32(register), ...value]);
    if (a.length < 4 || a[0] != 1) error = 'The detector did not take that';
  }

  /// A setting written, then all of them read back: what is shown is what the detector says.
  Future<void> _set(int register, int value) => _do((gen) async {
    await _write(register, _le32(value));
    await _readSettings(gen);
  });

  /// The detector sounds and buzzes, to be found.
  Future<void> beep() => _do((_) => _write(rcPlaySignal, _le32(1)));
  Future<void> setSound(bool on) => _set(rcSoundOn, on ? 1 : 0);
  Future<void> setVibro(bool on) => _set(rcVibroOn, on ? 1 : 0);
  Future<void> setBrightness(int v) => _set(rcBrightness, v.clamp(0, 9));
  Future<void> setAlarm(int level, double microSvH) => _set(level == 1 ? rcDoseAlarm1 : rcDoseAlarm2, (microSvH * 100).round());

  /// The accumulated dose on the detector put back to zero.
  Future<void> resetDose() => _do((_) async {
    await _write(rcDoseReset, const []);
    now.dose = null;
    notifyListeners();
  });

  /// The detector's since-reset spectrum cleared.
  Future<void> resetSpectrum() => _do((_) async {
    final a = await _ask(rcWriteString, [..._le32(rcSpectrum), ..._le32(0)]);
    if (a.length < 4 || a[0] != 1) error = 'The detector did not take that';
    _dropSpectrum();
    _base = null;
    notifyListeners();
  });

  static List<String> _saveSpectrum(RcSpectrum s) => ['${s.seconds}', '${s.a0}', '${s.a1}', '${s.a2}', s.counts.join(',')];

  static RcSpectrum? _loadSpectrum(List<String>? l) {
    if (l == null || l.length != 5) return null;
    try {
      return RcSpectrum(int.parse(l[0]), double.parse(l[1]), double.parse(l[2]), double.parse(l[3]), l[4].split(',').map(int.parse).toList());
    } catch (_) {
      return null;
    }
  }

  /// The spectrum on view kept as the surroundings' (null clears it).
  Future<void> setBackground(RcSpectrum? s) async {
    background = s;
    notifyListeners();
    try {
      final p = await SharedPreferences.getInstance();
      s == null ? await p.remove(_bgKey) : await p.setStringList(_bgKey, _saveSpectrum(s));
    } catch (_) {}
  }

  /// One request at a time; its answer after the echoed header.
  Future<Uint8List> _ask(int command, List<int> args) {
    final gen = _gen;
    final out = _queue.then((_) {
      if (gen != _gen) throw StateError('link let go');
      return _askNow(command, args);
    });
    _queue = out.then<void>((_) {}, onError: (_) {});
    return out;
  }

  Future<Uint8List> _askNow(int command, List<int> args) async {
    final req = rcRequest(command, _seq, args);
    _seq = (_seq + 1) % 32;
    final answer = _answer = Completer<Uint8List>();
    answer.future.ignore();
    _header = req.sublist(4, 8);
    _in.clear();
    for (var i = 0; i < req.length; i += 18) {
      await _ble.writeCharacteristicWithoutResponse(_c(rcWrite), value: req.sublist(i, i + 18 > req.length ? req.length : i + 18));
    }
    return answer.future.timeout(answerLimit);
  }

  void _heard(List<int> piece) {
    final a = _in.add(piece), w = _answer;
    if (a == null || w == null || w.isCompleted) return;
    if (listEquals(a.sublist(0, 4), _header)) w.complete(Uint8List.sublistView(a, 4));
  }

  void _dropped(int gen, String why) {
    if (gen != _gen) return;
    _halt();
    _want = true;
    state = RcState.lost;
    error = why;
    notifyListeners();
    _retryT = Timer(retry, () {
      if (_want) unawaited(connect());
    });
  }

  /// Everything of the link let go; what was running notices its [_gen] is past.
  void _halt() {
    _gen++;
    _queue = Future.value();
    _want = false;
    _retryT?.cancel();
    _pollT?.cancel();
    _linkT?.cancel();
    final w = _answer;
    _answer = null;
    if (w != null && !w.isCompleted) w.completeError(StateError('link let go'));
    unawaited(_notify?.cancel());
    unawaited(_conn?.cancel());
    _notify = null;
    _conn = null;
  }

  void _clearReadings() {
    now.cps = now.cpsErr = now.rate = now.rateErr = now.dose = now.temp = now.battery = null;
    now.seconds = null;
    heardAt = null;
    history.clear();
    log.clear();
    _dropSpectrum();
    _base = null;
    settings = null;
  }

  void disconnect() {
    _halt();
    _base = null; // the next link starts LIVE over
    unheard = false;
    state = RcState.idle;
    error = '';
    notifyListeners();
  }

  Future<void> forget() async {
    disconnect();
    id = name = '';
    found = const [];
    _clearReadings();
    notifyListeners();
    try {
      await (await SharedPreferences.getInstance()).remove(_key);
    } catch (_) {}
  }
}
