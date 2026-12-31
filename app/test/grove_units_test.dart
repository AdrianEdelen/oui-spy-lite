// The Grove port's units in the app (views/grove_units.dart): a thermal frame read from a SENSOR
// line as the Recon writes it (the 8 x 8 line below came out of the firmware's own thermal_img.h,
// run by test/host/grove_test.cpp), its picture drawn and tapped, its palettes the same as the
// Recon's to the last bit; each unit's own panel, drawn whole at a phone's width; distances that
// read right; the PaHub's channels each on their own; the UnitV2 camera's findings, its switches
// and the Recon's refusals; the weight unit's tare; the TVOC unit warming up (no reading, the
// seconds until one), at its start and when it is set up again; in every one of the Recon's
// themes, the kinds the units tell apart in the same colours.
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';
import 'package:ouispy_mesh/data/temp_unit.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/grove_units.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';

// thermal_json() on a Grid-EYE frame: bytes 0, 4, 8, ... 252, then 255.
const _gridEye =
    '{"s":"amg8833","a":104,"tmax":35.75,"tmin":20.00,"tc":27.88,"cols":8,"rows":8,'
    '"px":"AAQIDBAUGBwgJCgtMTU5PUFFSU1RVVldYWVpbXF1eX2ChoqOkpaanqKmqq6ytrq+wsbKztLX29/j5+vv8/f7/w=="}';

String _mlxLine({String? px, int w = 32, int h = 24}) {
  final b = Uint8List(w * h);
  for (var i = 0; i < b.length; i++) {
    b[i] = w > 1 ? (i % w) * 255 ~/ (w - 1) : 0;
  }
  if (w * h > 5 * w + 20) b[5 * w + 20] = 255;
  return 'SENSOR {"s":"mlx90640","a":51,"tmax":36.20,"tmin":21.45,"tc":29.10,"amb":24.30,"cols":$w,"rows":$h,'
      '"px":"${px ?? base64Encode(b)}"}';
}

void main() {
  tearDown(() => tempFahrenheit.value = true); // Fahrenheit, as the app starts

  test('a thermal frame from its SENSOR line, as the firmware writes it', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"GRID-EYE","list":"amg8833@68"}', 0);
    c.parse('SENSOR $_gridEye', 0);
    final f = ThermalFrame.of(c.sensors.chips.values.single.vals)!;
    expect((f.w, f.h, f.lo, f.hi, f.center), (8, 8, 20.0, 35.75, 27.88));
    expect(f.amb, isNull);
    expect(f.px.first, 0);
    expect(f.px.last, 255);
    expect(f.at(0, 0), 20.0);
    expect(f.at(7, 7), 35.75);
    expect(f.hottest, (7, 7));
    expect(f.at(1, 0), closeTo(20 + 4 * 15.75 / 255, 1e-9));
  });

  test('the readings are tiles, hottest first; the picture is not', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0);
    c.parse(_mlxLine(), 0);
    var v = sensorValues(c.sensors);
    expect(v.map((e) => e.key), ['tmax', 'tmin', 'tc', 'amb']);
    expect(v.map((e) => e.label), ['Hottest', 'Coldest', 'Center', 'Ambient']);
    expect(v.map((e) => e.value), ['97.2', '70.6', '84.4', '75.7'], reason: 'Fahrenheit at first');
    expect(v.every((e) => e.unit == '°F'), isTrue);
    tempFahrenheit.value = false;
    v = sensorValues(c.sensors);
    expect(v.map((e) => e.value), ['36.2', '21.4', '29.1', '24.3']);
    expect(v.every((e) => e.unit == '°C'), isTrue);
    // the unit's panel shows them: the tiles under it leave them out
    expect((groveUnitPanel(c.sensors, 'THERMAL', -1)! as ThermalPanel).frame, isNotNull);
    expect(sensorValues(c.sensors, skip: groveUnitKeys('THERMAL')), isEmpty);
  });

  test('no whole picture: the panel without it; no thermal reading: no panel', () {
    for (final bad in [
      _mlxLine(px: 'AAAA'), // too few bytes for 32 x 24
      _mlxLine(px: 'not base64!'),
      _mlxLine(w: 1, h: 1),
      'SENSOR {"s":"mlx90640","a":51,"tmax":36.2,"tmin":21.4}', // readings only
    ]) {
      final c = ReconCtl();
      c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0);
      c.parse(bad, 0);
      final p = groveUnitPanel(c.sensors, 'THERMAL', -1);
      expect(p, isA<ThermalPanel>(), reason: bad);
      expect((p! as ThermalPanel).frame, isNull, reason: bad);
    }
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0);
    c.parse('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}', 0);
    expect(groveUnitPanel(c.sensors, 'THERMAL', -1), isNull);
  });

  test('the palette is the Recon\'s, to the last bit', () {
    // thermal_color() in the firmware's thermal_img.h, printed by test/host/grove_test.cpp
    const fromC = {
      0: (12, 6, 48), 1: (13, 6, 50), 37: (60, 11, 135), 63: (94, 15, 197), 64: (96, 16, 200), 65: (98, 16, 200),
      100: (185, 25, 167), 127: (252, 31, 141), 128: (255, 32, 140), 129: (255, 33, 139), 150: (255, 72, 99),
      191: (255, 148, 22), 192: (255, 150, 20), 200: (255, 166, 28), 231: (255, 228, 59), 232: (255, 230, 60),
      233: (255, 231, 67), 254: (255, 253, 222), 255: (255, 255, 230),
    };
    for (final e in fromC.entries) {
      final c = thermalColor(e.key);
      expect(((c.r * 255).round(), (c.g * 255).round(), (c.b * 255).round()), e.value, reason: 'byte ${e.key}');
    }
    expect(thermalColor(-5), thermalColor(0));
    expect(thermalColor(300), thermalColor(255));
    // the Recon's RAINBOW (app_sensors.cpp k_rainbow, stops_rgb) and WHITE HOT, worked by hand
    (int, int, int) rgb(Color c) => ((c.r * 255).round(), (c.g * 255).round(), (c.b * 255).round());
    expect(rgb(paletteColor(2, 0)), (16, 0, 96));
    expect(rgb(paletteColor(2, 21)), (16 + (40 - 16) * 21 ~/ 42, 0 + 40 * 21 ~/ 42, 96 + (255 - 96) * 21 ~/ 42));
    expect(rgb(paletteColor(2, 128)), (30, 255, 100));
    expect(rgb(paletteColor(2, 200)), (255, 235 + (60 - 235) * 30 ~/ 43, 0));
    expect(rgb(paletteColor(2, 255)), (255, 40, 200));
    expect(rgb(paletteColor(1, 77)), (77, 77, 77));
    expect(paletteColor(0, 140), thermalColor(140));
    expect(paletteLut(2)[128], paletteColor(2, 128).toARGB32().toSigned(32));
  });

  test('each unit\'s line gives its own readings and nothing else (no key read as another unit\'s)', () {
    // the lines as the C5 writes them (grove.cpp), one unit each
    const lines = {
      'COLOR': ('tcs34725@29', '{"s":"tcs34725","a":41,"c":900,"r":300,"g":200,"b":100,"rgb":"552B1C"}', ['rgb']),
      'WEIGHT': ('scales@26', '{"s":"scales","a":38,"wt":123.4}', ['wt']),
      'KMETER': ('kmeter@66', '{"s":"kmeter","a":102,"tp":512.25,"amb":24.10}', ['tp', 'amb']),
      'TMOS PIR': ('sths34pf80@5A', '{"s":"sths34pf80","a":90,"pres":1,"mot":0,"amb":23.5}', ['pres', 'mot', 'amb']),
      'NCIR2': ('ncir2@5A', '{"s":"ncir2","a":90,"obj":37.12}', ['obj']),
      'TOF4M': ('vl53l1x@29', '{"s":"vl53l1x","a":41,"mm":1234}', ['mm']),
      'IMU': ('mpu6886@68', '{"s":"mpu6886","a":104,"ax":0.01,"ay":-0.02,"az":1.00,"t":31.2}', ['ax', 'ay', 'az', 't']),
    };
    for (final e in lines.entries) {
      final c = ReconCtl();
      c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"${e.key}","list":"${e.value.$1}"}', 0);
      c.parse('SENSOR ${e.value.$2}', 0);
      expect(sensorValues(c.sensors).map((v) => v.key).toList(), e.value.$3, reason: e.key);
    }
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TMOS PIR","list":"sths34pf80@5A"}', 0);
    c.parse('SENSOR {"s":"sths34pf80","a":90,"pres":1,"mot":0,"amb":23.5}', 0);
    expect([for (final v in sensorValues(c.sensors)) '${v.label} ${v.value}'], ['Presence Yes', 'Motion No', 'Ambient 74.3'],
        reason: 'its ambient in Fahrenheit at first');
    tempFahrenheit.value = false;
    expect([for (final v in sensorValues(c.sensors)) '${v.label} ${v.value} ${v.unit}'].last, 'Ambient 23.5 °C');
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"WEIGHT","list":"scales@26"}', 0);
    c.parse('SENSOR {"s":"scales","a":38,"wt":1523.4}', 0);
    expect([for (final v in sensorValues(c.sensors)) '${v.label} ${v.value} ${v.unit}'], ['Weight 1.523 kg']);
  });

  test('distances: millimetres, metres past one, nothing in range said so', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TOF","list":"vl53l0x@29"}', 0);
    String shown(int mm) {
      c.parse('SENSOR {"s":"vl53l0x","a":41,"mm":$mm}', 0);
      final v = sensorValues(c.sensors).single;
      expect(v.label, 'Distance');
      return '${v.value} ${v.unit}';
    }

    expect(shown(523), '523 mm');
    expect(shown(999), '999 mm');
    expect(shown(1523), '1.52 m');
    expect(shown(4500), '4.50 m');
    expect(shown(-1), 'Far ');
  });

  testWidgets('the picture draws, and a tap reads that spot', (tester) async {
    tempFahrenheit.value = false;
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0);
    c.parse(_mlxLine(), 0);
    final f = ThermalFrame.of(c.sensors.chips.values.single.vals)!;
    await tester.binding.setSurfaceSize(const Size(400, 800));
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(body: ListView(children: [ThermalPanel(frame: f)])),
      ),
    );
    expect(tester.takeException(), isNull);
    // the legend's ends and the HOTTEST / COLDEST cells
    expect(find.text('21.4 °C'), findsNWidgets(2));
    expect(find.text('36.2 °C'), findsNWidgets(2));
    expect(find.text('CENTER'), findsOneWidget);
    expect(find.text('SPOT'), findsNothing);
    // the right edge of the picture: the hottest column
    final box = tester.getRect(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is ThermalPainter));
    await tester.tapAt(Offset(box.right - 2, box.top + 2));
    await tester.pump();
    expect(find.text('SPOT'), findsOneWidget);
    expect(find.text('36.2 °C'), findsNWidgets(3));
    expect(find.textContaining('Spot 32, 1'), findsOneWidget);
    await tester.tapAt(Offset(box.right - 2, box.top + 2));
    await tester.pump();
    expect(find.text('SPOT'), findsNothing, reason: 'the same spot again: the centre');
    // the palettes, and the picture held
    await tester.tap(find.text('RAINBOW'));
    await tester.pump();
    expect(thermalPalette.value, 2);
    expect((tester.widget<CustomPaint>(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is ThermalPainter)).painter! as ThermalPainter).pal, 2);
    thermalPalette.value = 0;
    await tester.tap(find.text('Freeze'));
    await tester.pump();
    expect(find.text('FROZEN'), findsOneWidget);
    await tester.tap(find.text('Unfreeze'));
    await tester.pump();
    expect(find.text('FROZEN'), findsNothing);
    await tester.binding.setSurfaceSize(null);
  });

  test('the PaHub: each channel its own unit and readings; a channel emptied loses them', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"PAHUB","list":"pahub@70","hub":[0,2]}', 0);
    c.parse('SENSOR {"port":"hub","ch":0,"unit":"ENV III","list":"sht30@44,qmp6988@70"}', 0);
    c.parse('SENSOR {"port":"hub","ch":2,"unit":"TOF","list":"vl53l0x@29"}', 0);
    c.parse('SENSOR {"s":"sht30","a":68,"ch":0,"t":23.41,"h":44.2}', 0);
    c.parse('SENSOR {"s":"vl53l0x","a":41,"ch":2,"mm":523}', 0);
    final s = c.sensors;
    expect(s.hub, isTrue);
    expect(s.hubUnits, ['ENV III', '', 'TOF', '', '', '']);
    expect(sensorValues(s, ch: 0).map((v) => v.key), ['t', 'h']);
    expect(sensorValues(s, ch: 2).map((v) => v.key), ['mm']);
    expect(sensorValues(s), isEmpty, reason: 'nothing on the port itself');
    expect(s.numOn('mm', 2), 523);
    expect(s.numOn('mm'), isNull);
    expect(groveUnitPanel(s, 'TOF', 2), isNotNull);
    expect(groveUnitPanel(s, 'TOF', -1), isNull, reason: 'the port itself has no distance');
    expect(groveUnitPanel(s, 'ENV III', 0), isNull, reason: 'its readings are tiles');
    // the ToF unplugged: channel 2 empty, its readings gone, channel 0 kept
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"PAHUB","list":"pahub@70","hub":[0]}', 0);
    expect(s.hubUnits[2], '');
    expect(s.chipsOn(2), isEmpty);
    expect(sensorValues(s, ch: 0).map((v) => v.key), ['t', 'h']);
  });

  test("the UnitV2: its findings, a switch, its answers and the Recon's refusals", () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UNITV2"}', 0);
    final s = c.sensors;
    expect((s.serial, s.camOn, s.mesh), (true, true, false));
    c.parse('SENSOR {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],["dog",81,12,40,200,160]]}', 0);
    final k = s.cam;
    expect((k.fn, k.n, k.fresh), ('Object Recognition', 2, true));
    expect(k.obj.map((b) => '${b.type} ${b.p} ${b.x},${b.y} ${b.w}x${b.h}'), ['person 94 179,186 330x273', 'dog 81 12,40 200x160']);
    expect(s.chips, isEmpty, reason: 'its findings are not readings');
    // a switch asked from here: waited on until the camera says it runs (VIDEO ONLY sends nothing else)
    k.ask('Camera Stream');
    expect(k.pending, isTrue);
    c.parse('SENSOR {"s":"unitv2","msg":"function switched to Camera Stream."}', 0);
    expect((k.fn, k.pending, k.n), ('Camera Stream', false, -1));
    expect(k.obj, isEmpty);
    // the camera's own refusal
    k.ask('Face Detector');
    c.parse('SENSOR {"s":"unitv2","err":"invalid function."}', 0);
    expect((k.pending, k.replyErr, k.reply), (false, true, 'invalid function.'));
    // the Recon's
    k.ask('Face Detector');
    c.parse('ERR grove cam: no serial unit', 0);
    expect((k.pending, k.replyErr, k.reply), (false, true, 'no serial unit'));
    c.parse('OK grove cam Face Detector', 0);
    expect(k.reply, 'no serial unit', reason: 'an OK is no answer of the camera');
    // a code read, more than the link carries
    c.parse('SENSOR {"s":"unitv2","fn":"Code Detector","n":1,"o":[["QR/DM/Maxi",-1,100,100,80,80]],"txt":"https://example.com/a","more":1}', 0);
    expect((k.fn, k.txt, k.more, k.obj.single.p), ('Code Detector', 'https://example.com/a', true, -1));
    // a lane line
    c.parse('SENSOR {"s":"unitv2","fn":"Lane Line Tracker","lx":320,"ly":400,"lk":0.25}', 0);
    expect((k.lx, k.ly, k.lk), (320.0, 400.0, 0.25));
    expect(k.obj, isEmpty);
    // another unit on the port: the camera's state starts over
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}', 0);
    expect((s.camOn, s.cam.fn), (false, ''));
  });

  test("the weight unit's tare: zeroed, not, and why", () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"WEIGHT","list":"scales@26"}', 0);
    final s = c.sensors;
    c.parse('SENSOR {"s":"scales","a":38,"wt":123.4}', 0);
    c.parse('SENSOR {"s":"scales","tare":1}', 0);
    expect((s.tareOk, s.tareWhy), (true, ''));
    expect(DateTime.now().difference(s.tareAt).inSeconds, lessThan(2));
    expect(s.chips, hasLength(1), reason: 'the answer is no reading');
    expect(s.numOn('wt'), 123.4);
    c.parse('SENSOR {"s":"scales","err":"no weight unit"}', 0);
    expect((s.tareOk, s.tareWhy), (false, 'no weight unit'));
    c.parse('ERR grove tare: the C5 is not reading the port', 0);
    expect((s.tareOk, s.tareWhy), (false, 'the C5 is not reading the port'));
  });

  testWidgets("each unit's panel draws whole at a phone's width, and says what it reads", (tester) async {
    tempFahrenheit.value = false; // the C5's own numbers (Fahrenheit: the test after this one)
    // the lines as the C5 writes them (grove.cpp), and what each panel must then say
    const units = <String, List<(String, List<String>)>>{
      'TOF': [('{"s":"vl53l0x","a":41,"mm":523}', ['52.3', 'cm', 'NEAREST']), ('{"s":"vl53l0x","a":41,"mm":-1}', ['Far', 'NOTHING IN RANGE'])],
      'SONIC': [('{"s":"sonic","a":87,"mm":2360}', ['2.36', 'm', '4.5 m'])],
      'WEIGHT': [('{"s":"scales","a":38,"wt":123.4}', ['123.4', 'g', 'Tare', 'STEADY']), ('{"s":"scales","a":38,"wt":1523.4}', ['1.523', 'kg', 'PEAK'])],
      'NCIR': [('{"s":"mlx90614","a":90,"obj":37.12,"amb":23.4}', ['37.1', 'OBJECT', 'AMBIENT', '23.4 °C'])],
      'NCIR2': [('{"s":"ncir2","a":90,"obj":37.12}', ['37.1', 'PEAK'])],
      'KMETER': [
        ('{"s":"kmeter","a":102,"tp":512.25,"amb":24.10}', ['512.3', 'PROBE', 'INSIDE']),
        ('{"s":"kmeter","a":102,"amb":24.1,"probe":"FAULT"}', ['Fault', 'CHECK THE THERMOCOUPLE']),
      ],
      'CO2': [('{"s":"scd40","a":98,"co2":812,"t":23.1,"h":41.0}', ['812', 'ppm', 'GOOD', '23.1 °C', '41 %']), ('{"s":"scd40","a":98,"co2":2412,"t":23.1,"h":41.0}', ['2412', 'POOR'])],
      'TVOC': [
        ('{"s":"sgp30","a":88,"eco2":400,"tvoc":300}', ['300', 'ppb', 'FAIR', '400 ppm']),
        ('{"s":"sgp30","a":88,"warmup":12}', ['--', 'ppb', 'WARMING UP', 'A reading in 12 s']),
      ],
      'DLIGHT': [('{"s":"bh1750","a":35,"lux":312.5}', ['313', 'lx', 'INDOOR'])],
      'VMETER': [('{"s":"ads1115","a":73,"v":4.987}', ['4.987', 'V'])],
      'AMETER': [('{"s":"ads1115","a":72,"i":0.123}', ['0.123', 'A'])],
      'ADC': [('{"s":"ads1100","a":72,"adc":1234}', ['1234', 'LOWEST'])],
      'TMOS PIR': [('{"s":"sths34pf80","a":90,"pres":1,"mot":0,"amb":23.5}', ['Yes', 'No', 'Now', 'Not yet', '23.5 °C'])],
      'IMU': [('{"s":"mpu6886","a":104,"ax":0.01,"ay":-0.02,"az":1.00,"t":31.2}', ['PITCH', 'ROLL', 'LEVEL']), ('{"s":"mpu6886","a":104,"ax":0.5,"ay":0.3,"az":0.8,"t":31.2}', ['30.3°', '20.6°'])],
      'COMPASS': [('{"s":"qmc5883l","a":13,"hdg":231}', ['231°', 'South west'])],
      'COLOR': [('{"s":"tcs34725","a":41,"c":900,"r":300,"g":200,"b":100,"rgb":"552B1C"}', ['#552B1C', '85', '43', '28'])],
      'JOYSTICK': [('{"s":"joystick","a":82,"jx":200,"jy":30,"btn":1}', ['200', '30', 'Pressed'])],
      'RTC': [('{"s":"bm8563","a":81,"time":"12:34:56","date":"2026-12-08"}', ['12:34:56', '2026-12-08']), ('{"s":"bm8563","a":81,"time":"NOT SET"}', ['Not set'])],

      // M5Stack's units the Recon drives or shows on (grove-m5)
      'PM2.5': [('{"s":"pmsa003","a":0,"pm1":5,"pm25":12,"pm10":20,"n03":900,"n05":750,"n10":600,"n25":450,"n50":300,"n100":150}', ['12', 'MODERATE', 'PM10'])],
      '4RELAY': [('{"s":"4relay","a":38,"rl":5}', ['RELAYS', 'All off', 'All on'])],
      'DAC': [('{"s":"mcp4725","a":96,"vo":1.650}', ['1.65', 'V'])],
      'DAC2': [('{"s":"gp8413","a":89,"vo":5.000,"vo2":10.000,"rng":10}', ['5.00', '10.00', 'Output 1'])],
      '8SERVOS': [('{"s":"8servos","a":37,"s3":90}', ['SERVOS', '90'])],
      'ROLLER': [('{"s":"roller","a":100,"on":1,"mode":"spd","rpm":1500,"pos":90.5,"i":0.123,"vin":12.05,"t":31}', ['1500', 'ON, AT A SPEED', 'Off'])],
      'GLASS': [('{"s":"glass","a":61,"txt":"APP|CLOCK"}', ['APP  CLOCK'])],
      'GLASS2': [('{"s":"ssd1309","a":61,"txt":"APP|SENSORS"}', ['APP  SENSORS'])],
      'MINI / GLASS2': [('{"s":"ssd1315","a":60,"txt":"APP|MESH"}', ['APP  MESH'])],
      'TOF4M': [('{"s":"vl53l1x","a":41,"mm":3210}', ['3.21', '4 m']), ('{"s":"vl53l1x","a":41,"mm":-1}', ['Far', 'NOTHING IN RANGE'])],
      'OLED': [('{"s":"sh1107","a":60,"txt":"CO2|612 PPM"}', ['CO2  612 PPM'])],
      'LCD': [('{"s":"unitlcd","a":62,"txt":"RECON|12:34 UTC"}', ['RECON  12:34 UTC'])],
      'DIGI-CLOCK': [('{"s":"digiclock","a":48,"txt":"12:34"}', ['12:34'])],
      'ID': [('{"s":"atecc608","a":53,"sn":"0123ABCD1122334401"}', ['0123ABCD1122334401'])],
      'EXT.IO': [('{"s":"pca9554","a":39,"io":90,"dir":255}', ['PINS', 'High', 'Low'])],
    };
    for (final width in [320.0, 400.0]) {
      await tester.binding.setSurfaceSize(Size(width, 1000));
      for (final e in units.entries) {
        for (final (line, says) in e.value) {
          final c = ReconCtl();
          c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"${e.key}","list":"x@1"}', 0);
          for (var i = 0; i < 4; i++) {
            c.parse('SENSOR $line', 0); // four readings: a trace, and steady
          }
          final p = groveUnitPanel(c.sensors, e.key, -1);
          expect(p, isNotNull, reason: '${e.key} $line');
          await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [p!]))));
          expect(tester.takeException(), isNull, reason: '${e.key} $line at $width');
          for (final t in says) {
            expect(find.textContaining(t, findRichText: true), findsWidgets, reason: '${e.key} $line: "$t" at $width');
          }
        }
      }
    }
    // a unit whose readings are tiles: no panel of its own
    for (final u in ['ENV III', 'ENV PRO', 'HEART', 'TEMP / HUMIDITY', 'PRESSURE']) {
      final c = ReconCtl();
      c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"$u","list":"x@1"}', 0);
      c.parse('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}', 0);
      expect(groveUnitPanel(c.sensors, u, -1), isNull, reason: u);
      expect(groveUnitKeys(u), isEmpty, reason: u);
    }
    await tester.binding.setSurfaceSize(null);
  });

  testWidgets('temperatures in Fahrenheit at first, and in Celsius once picked on the thermal view', (tester) async {
    expect(tempFahrenheit.value, isTrue);
    const units = <String, (String, List<String>)>{
      'NCIR': ('{"s":"mlx90614","a":90,"obj":37.12,"amb":23.4}', ['98.8', '°F', 'AMBIENT', '74.1 °F']),
      'KMETER': ('{"s":"kmeter","a":102,"tp":100.00,"amb":24.10}', ['212.0', 'INSIDE', '75.4 °F']),
      'CO2': ('{"s":"scd40","a":98,"co2":812,"t":23.1,"h":41.0}', ['812', '73.6 °F', '41 %']),
      'TMOS PIR': ('{"s":"sths34pf80","a":90,"pres":1,"mot":0,"amb":23.5}', ['74.3 °F']),
      'IMU': ('{"s":"mpu6886","a":104,"ax":0.01,"ay":-0.02,"az":1.00,"t":31.2}', ['Its chip 88.2 °F']),
    };
    await tester.binding.setSurfaceSize(const Size(360, 1000));
    for (final e in units.entries) {
      final c = ReconCtl();
      c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"${e.key}","list":"x@1"}', 0);
      for (var i = 0; i < 4; i++) {
        c.parse('SENSOR ${e.value.$1}', 0);
      }
      await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [groveUnitPanel(c.sensors, e.key, -1)!]))));
      expect(tester.takeException(), isNull, reason: e.key);
      for (final t in e.value.$2) {
        expect(find.textContaining(t, findRichText: true), findsWidgets, reason: '${e.key}: "$t"');
      }
      expect(find.textContaining('°C', findRichText: true), findsNothing, reason: '${e.key}: nothing in Celsius');
    }
    // the thermal view: its readings and its legend in Fahrenheit, then Celsius picked on it
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0);
    c.parse(_mlxLine(), 0);
    final f = ThermalFrame.of(c.sensors.chips.values.single.vals)!;
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [ThermalPanel(frame: f)]))));
    expect(tester.takeException(), isNull);
    expect(find.text('70.6 °F'), findsNWidgets(2), reason: 'the legend and COLDEST');
    expect(find.text('97.2 °F'), findsNWidgets(2), reason: 'the legend and HOTTEST');
    expect(find.text('75.7 °F'), findsOneWidget, reason: 'AMBIENT');
    await tester.tap(find.text('°C'));
    await tester.pump();
    expect(tempFahrenheit.value, isFalse);
    expect(find.text('21.4 °C'), findsNWidgets(2));
    expect(find.text('36.2 °C'), findsNWidgets(2));
    expect(find.textContaining('°F'), findsOneWidget, reason: 'only the button to go back');
    await tester.tap(find.text('°F'));
    await tester.pump();
    expect(find.text('97.2 °F'), findsNWidgets(2));
    // the tiles of a unit without a panel of its own
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44"}', 0);
    c.parse('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}', 0);
    final t = sensorValues(c.sensors).firstWhere((v) => v.key == 't');
    expect((t.value, t.unit), ('74.1', '°F'));
    await tester.binding.setSurfaceSize(null);
  });

  test('the TVOC unit warming up: the seconds until a reading and none, then its readings, then again', () {
    final c = ReconCtl();
    final s = c.sensors;
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TVOC","list":"sgp30@58"}', 0);
    // its first 15 s after the C5 sets it up: how long until a reading, and no reading
    c.parse('SENSOR {"s":"sgp30","a":88,"warmup":15}', 0);
    expect(s.warmupOn(), 15);
    expect(s.numOn('tvoc'), isNull);
    expect(s.numOn('eco2'), isNull);
    expect(groveUnitPanel(s, 'TVOC', -1), isNotNull);
    expect(sensorValues(s), isEmpty); // the countdown is no reading of its own
    c.parse('SENSOR {"s":"sgp30","a":88,"warmup":1}', 0);
    expect(s.warmupOn(), 1);
    // its first reading: warming up no more
    c.parse('SENSOR {"s":"sgp30","a":88,"eco2":450,"tvoc":12}', 0);
    expect(s.warmupOn(), isNull);
    expect(s.numOn('tvoc'), 12);
    // set up again (a minute of 400 / 0): warming up again, what it read before no reading now
    c.parse('SENSOR {"s":"sgp30","a":88,"warmup":15}', 0);
    expect(s.warmupOn(), 15);
    expect(s.numOn('tvoc'), isNull);
    // counted down since its line; its lines stopped: said no more 5 s after it would have ended
    final chip = s.chipWith('warmup', -1)!;
    chip.at = DateTime.now().subtract(const Duration(milliseconds: 4200));
    expect(s.warmupOn(), 11);
    chip.at = DateTime.now().subtract(const Duration(seconds: 19));
    expect(s.warmupOn(), 1);
    chip.at = DateTime.now().subtract(const Duration(seconds: 21));
    expect(s.warmupOn(), isNull);
    // another unit on the port: its own from nothing
    c.parse('SENSOR {"s":"sgp30","a":88,"warmup":15}', 0);
    c.parse('SENSOR {"port":"none"}', 0);
    expect(s.warmupOn(), isNull);

    // behind a PaHub: that channel's own, and another chip's reading there says nothing of it
    final h = ReconCtl();
    h.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"PAHUB","list":"pahub@70","hub":[2]}', 0);
    h.parse('SENSOR {"port":"hub","ch":2,"unit":"TVOC","list":"sgp30@58"}', 0);
    h.parse('SENSOR {"s":"sgp30","a":88,"ch":2,"warmup":9}', 0);
    expect((h.sensors.warmupOn(2), h.sensors.warmupOn(), h.sensors.warmupOn(3)), (9, null, null));
    h.parse('SENSOR {"s":"sht30","a":68,"ch":2,"t":23.41,"h":44.2}', 0);
    expect(h.sensors.warmupOn(2), 9);
    h.parse('SENSOR {"s":"sgp30","a":88,"ch":2,"eco2":450,"tvoc":12}', 0);
    expect(h.sensors.warmupOn(2), isNull);
  });

  testWidgets('the TVOC unit set up again says it is warming up, not GOOD with what it read before', (tester) async {
    await tester.binding.setSurfaceSize(const Size(320, 1000));
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TVOC","list":"sgp30@58"}', 0);
    for (var i = 0; i < 4; i++) {
      c.parse('SENSOR {"s":"sgp30","a":88,"eco2":400,"tvoc":0}', 0); // clean air, a minute of it
    }
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [groveUnitPanel(c.sensors, 'TVOC', -1)!]))));
    expect(find.text('GOOD'), findsOneWidget);
    c.parse('SENSOR {"s":"sgp30","a":88,"warmup":15}', 0);
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [groveUnitPanel(c.sensors, 'TVOC', -1)!]))));
    expect(tester.takeException(), isNull);
    expect(find.text('GOOD'), findsNothing);
    expect(find.text('WARMING UP'), findsOneWidget);
    expect(find.text('A reading in 15 s'), findsOneWidget);
    expect(find.text('--'), findsWidgets); // the level, and eCO2
    expect(find.text('0'), findsNothing);
    expect(find.text('400 ppm'), findsNothing);
    await tester.binding.setSurfaceSize(null);
  });

  testWidgets('the UnitV2 camera view: its boxes and counts, a code to copy, its functions', (tester) async {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UNITV2"}', 0);
    c.parse('SENSOR {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],["dog",81,12,40,200,160]]}', 0);
    for (final width in [320.0, 400.0]) {
      await tester.binding.setSurfaceSize(Size(width, 1600));
      await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveCamView(c.sensors))));
      expect(tester.takeException(), isNull, reason: 'at $width');
      expect(find.text('Objects'), findsOneWidget);
      expect(find.text('2'), findsOneWidget);
      expect(find.text('person 94%, dog 81%'), findsOneWidget);
      expect(find.text('LIVE'), findsOneWidget);
    }
    // its functions in a sheet; one picked with no Recon linked: not started, and why
    await tester.tap(find.text('Function'));
    await tester.pumpAndSettle();
    expect(find.text('SHAPE MATCH'), findsOneWidget);
    await tester.tap(find.text('FACES'));
    await tester.pumpAndSettle();
    expect(find.text('SHAPE MATCH'), findsNothing);
    expect(c.sensors.cam.reply, 'the Recon is not linked');
    await tester.pump(const Duration(seconds: 1));
    expect(find.text('Not started: the Recon is not linked'), findsOneWidget);
    // a code read: whole, to copy
    c.parse('SENSOR {"s":"unitv2","fn":"Code Detector","n":1,"o":[["QR/DM/Maxi",-1,100,100,80,80]],"txt":"WIFI:S:demo;;","more":0}', 0);
    await tester.pump(const Duration(seconds: 1));
    expect(find.text('CODE READ'), findsOneWidget);
    expect(find.text('WIFI:S:demo;;'), findsOneWidget);
    expect(find.text('Copy'), findsOneWidget);
    // VIDEO ONLY: its page, on its own Wi-Fi
    c.parse('SENSOR {"s":"unitv2","msg":"function switched to Camera Stream."}', 0);
    await tester.pump(const Duration(seconds: 1));
    expect(find.text('Video only'), findsWidgets);
    expect(find.text('ON ITS WI-FI'), findsOneWidget);
    expect(find.text('Its page'), findsOneWidget);
    expect(tester.takeException(), isNull);
    await tester.pumpWidget(const SizedBox()); // its timer stops with it
    await tester.binding.setSurfaceSize(null);
  });

  testWidgets('U127 shows the latest gesture and counts repeated swipes', (tester) async {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"GESTURE","list":"paj7620@73"}', 0);
    Future<void> draw() => tester.pumpWidget(MaterialApp(
      home: Scaffold(body: ListView(children: [groveUnitPanel(c.sensors, 'GESTURE', -1)!])),
    ));
    await draw();
    expect(find.text('Ready'), findsOneWidget);
    for (int i = 1; i <= 2; i++) {
      c.parse('SENSOR {"s":"paj7620","a":115,"gest":"COUNTERCLOCKWISE","gcnt":$i}', 0);
      await draw();
      expect(find.text('COUNTERCLOCKWISE'), findsOneWidget);
      expect(find.textContaining('$i TOTAL'), findsOneWidget);
    }
  });

  testWidgets('a quiet serial unit: no camera picked by hand, the units are found by themselves', (tester) async {
    // GroveSerialView with no messages, a unit that is no Meshtastic node: its setup, and no UnitV2
    // functions to pick (a UnitV2 gets its own view once the port finds it)
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"SERIAL"}', 0);
    await tester.binding.setSurfaceSize(const Size(360, 1400));
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveSerialView(c.sensors))));
    expect(tester.takeException(), isNull);
    expect(find.text('No messages yet'), findsOneWidget);
    expect(find.text('A UNITV2 CAMERA?'), findsNothing);
    expect(find.text('OBJECTS'), findsNothing);
    expect(find.text('VIDEO ONLY'), findsNothing);
    await tester.pumpWidget(const SizedBox());
    await tester.binding.setSurfaceSize(null);
  });

  test('PM2.5 and ASR: serial units whose frames are readings, not messages', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":9600,"unit":"PM2.5"}', 0);
    expect(c.sensors.serial, isTrue);
    expect(c.sensors.serialReads, isTrue);
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"ASR"}', 0);
    c.parse('SENSOR {"s":"asr","a":0,"cmd":"turn on","cid":20,"hn":1}', 0);
    c.parse('SENSOR {"s":"asr","a":0,"cmd":"turn on","cid":20,"hn":1}', 0); // the same line again: not heard twice
    c.parse('SENSOR {"s":"asr","a":0,"cmd":"stop","cid":19,"hn":2}', 0);
    expect(c.sensors.asrHeard.map((e) => e.$1), ['turn on', 'stop']);
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"SERIAL"}', 0);
    expect(c.sensors.serialReads, isFalse);
    expect(c.sensors.asrHeard, isEmpty, reason: 'another unit: its commands gone');
  });

  testWidgets("the Laser RX: its beam and breaks counted; the Laser TX: its buttons; the port's mode", (tester) async {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"laser","pin":9,"unit":"LASER RX","list":"laserrx"}', 0);
    c.parse('SENSOR {"s":"laserrx","a":0,"beam":1,"brk":0,"brkms":0}', 0);
    expect(c.sensors.laser, isTrue);
    expect(c.sensors.mode, 'laser-rx');
    expect(c.sensors.rx, 9);
    c.parse('SENSOR {"s":"laserrx","a":0,"beam":0,"brk":1,"brkms":0}', 0);
    c.parse('SENSOR {"s":"laserrx","a":0,"beam":1,"brk":1,"brkms":420}', 0);
    expect(c.sensors.laserBreaks.length, 1);
    await tester.binding.setSurfaceSize(const Size(360, 1600));
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: SingleChildScrollView(child: groveUnitPanel(c.sensors, 'LASER RX', -1)!))));
    expect(tester.takeException(), isNull);
    expect(find.text('Received'), findsOneWidget);
    expect(find.text('420 ms'), findsOneWidget);
    expect(find.text('Laser RX'), findsOneWidget);

    c.parse('SENSOR {"port":"laser","pin":8,"unit":"LASER TX","list":"lasertx"}', 0);
    expect(c.sensors.laserBreaks, isEmpty);
    c.parse('SENSOR {"s":"lasertx","a":0,"laser":1,"blink":250,"link":0}', 0);
    expect(c.sensors.mode, 'laser-tx');
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: SingleChildScrollView(child: groveUnitPanel(c.sensors, 'LASER TX', -1)!))));
    expect(tester.takeException(), isNull);
    expect(find.text('Blink: 250 ms'), findsOneWidget);
    expect(find.text('Serial link'), findsOneWidget);

    c.parse('SENSOR {"port":"none"}', 0);
    expect(c.sensors.mode, 'auto');
    await tester.pumpWidget(const SizedBox());
    await tester.binding.setSurfaceSize(null);
  });

  testWidgets("the UnitV: its findings on the camera's view, its function its firmware", (tester) async {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UNITV"}', 0);
    c.parse('SENSOR {"s":"unitv2","fn":"FACE DETECT","n":1,"o":[["face",90,80,60,120,160]]}', 0);
    expect(c.sensors.camOn, isTrue);
    expect(c.sensors.camFixed, isTrue);
    await tester.binding.setSurfaceSize(const Size(360, 1600));
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveCamView(c.sensors))));
    expect(tester.takeException(), isNull);
    expect(find.textContaining('M5Burner'), findsOneWidget);
    expect(find.text('Function'), findsNothing);
    await tester.pumpWidget(const SizedBox());
    await tester.binding.setSurfaceSize(null);
  });

  test("a command the C5 could not carry out: its reason kept for the panel", () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"4RELAY","list":"4relay@26"}', 0);
    c.parse('SENSOR {"s":"grove","err":"relays 0-15"}', 0);
    expect(c.sensors.setErr, 'relays 0-15');
  });

  testWidgets("in every one of the Recon's themes the units' kinds keep their colours", (tester) async {
    // A theme's accent is for what is lit. Set against a colour that means something (a person's hot
    // pink, which NEON's and OUTRUN's accents come close to) the other kind is RECON's teal in every
    // theme, and so is a mark on a picture: each picture is drawn the same, call by call, in all twelve.
    addTearDown(() => applyReconTheme(0));
    await tester.binding.setSurfaceSize(const Size(400, 1600));
    // each paint's colour as 32-bit ARGB (a Paint gives its colour back in float32)
    List<int> inks(CustomPainter p, Size size) {
      final canvas = TestRecordingCanvas();
      p.paint(canvas, size);
      return [
        for (final call in canvas.invocations)
          for (final a in call.invocation.positionalArguments)
            if (a is Paint) a.color.toARGB32(),
      ];
    }

    void same(String what, CustomPainter p, Size size, List<Color> has) {
      applyReconTheme(0);
      final recon = inks(p, size);
      expect(recon, containsAll([for (final c in has) c.toARGB32()]), reason: what);
      for (final (i, t) in reconThemes.indexed.skip(1)) {
        applyReconTheme(i);
        expect(inks(p, size), recon, reason: '$what in ${t.name}');
      }
      applyReconTheme(0);
    }

    Finder painter(String type) => find.byWidgetPredicate((w) => w is CustomPaint && '${w.painter.runtimeType}' == type);
    void sameOnScreen(String what, String type, List<Color> has) =>
        same(what, tester.widget<CustomPaint>(painter(type)).painter!, tester.getSize(painter(type)), has);

    // the thermal picture: its hottest and coldest, and a spot tapped on it
    final th = ReconCtl()
      ..parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}', 0)
      ..parse(_mlxLine(), 0);
    final f = ThermalFrame.of(th.sensors.chips.values.single.vals)!;
    same('the thermal picture', ThermalPainter(f, spot: (5, 5)), const Size(320, 240), [C.hot, C.sky, C.teal]);

    // the PIR's timeline: presence over motion
    final pir = ReconCtl()..parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TMOS PIR","list":"x@1"}', 0);
    for (final (pres, mot) in [(1, 0), (0, 1), (1, 1)]) {
      pir.parse('SENSOR {"s":"sths34pf80","a":90,"pres":$pres,"mot":$mot,"amb":23.5}', 0);
    }
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [groveUnitPanel(pir.sensors, 'TMOS PIR', -1)!]))));
    sameOnScreen('presence and motion', '_TimelinePainter', [C.hot, C.teal]);

    // the joystick's pad, up and pressed
    for (final (btn, pad) in [(0, C.teal), (1, C.hot)]) {
      final joy = ReconCtl()..parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"JOYSTICK","list":"x@1"}', 0);
      joy.parse('SENSOR {"s":"joystick","a":82,"jx":200,"jy":30,"btn":$btn}', 0);
      await tester.pumpWidget(MaterialApp(home: Scaffold(body: ListView(children: [groveUnitPanel(joy.sensors, 'JOYSTICK', -1)!]))));
      sameOnScreen('the pad, its button $btn', '_PadPainter', [pad]);
    }

    // the camera: a person and a dog boxed and a lane line; the list's dots; the count
    final cam = ReconCtl()
      ..parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UNITV2"}', 0)
      ..parse(
        'SENSOR {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],["dog",81,12,40,200,160]],"lx":320,"ly":240,"lk":0.2}',
        0,
      );
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveCamView(cam.sensors))));
    sameOnScreen('the camera picture', '_CamPainter', [C.hot, C.teal]);
    Color ink(String text) => tester.widget<Text>(find.text(text)).style!.color!;
    for (final (i, t) in reconThemes.indexed) {
      pickReconTheme(i);
      await tester.pump();
      final list = find.ancestor(of: find.text('dog  81%'), matching: find.byType(Panel)).first;
      expect([for (final d in tester.widgetList<Dot>(find.descendant(of: list, matching: find.byType(Dot)))) d.color], [C.hot, C.teal], reason: t.name);
      expect(ink('2'), C.hot, reason: 'a person among them, in ${t.name}');
    }
    cam.parse('SENSOR {"s":"unitv2","fn":"Object Recognition","n":1,"o":[["dog",81,12,40,200,160]]}', 0);
    await tester.pump(const Duration(seconds: 1));
    for (final (i, t) in reconThemes.indexed) {
      pickReconTheme(i);
      await tester.pump();
      expect(ink('1'), C.teal, reason: 'no person among them, in ${t.name}');
    }
    pickReconTheme(0);
    await tester.pumpWidget(const SizedBox()); // its timer stops with it
    await tester.binding.setSurfaceSize(null);
  });
}
