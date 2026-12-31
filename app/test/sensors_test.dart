import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';
import 'package:ouispy_mesh/data/temp_unit.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';

void main() {
  test('SENSOR lines: the unit, its chips, one value per kind', () {
    final c = ReconCtl();
    expect(c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44,qmp6988@70"}', 0), '');
    final s = c.sensors;
    expect(s.unit, 'ENV III');
    expect(s.sda, 8);
    expect(s.heard, isTrue);
    c.parse('SENSOR {"s":"qmp6988","a":112,"t":24.9,"p":1012.85}', 0);
    c.parse('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}', 0);
    final v = sensorValues(s);
    // the temperature from the chip listed first (sht30), not the one that spoke first; in
    // Fahrenheit until Celsius is picked
    expect(v.firstWhere((e) => e.key == 't').value, '74.1');
    tempFahrenheit.value = false;
    addTearDown(() => tempFahrenheit.value = true);
    expect(sensorValues(s).firstWhere((e) => e.key == 't').value, '23.4');
    expect(v.firstWhere((e) => e.key == 'h').value, '44');
    expect(v.firstWhere((e) => e.key == 'p').value, '1012.9');
    expect(v.where((e) => e.key == 't').length, 1);
  });

  test('a unit pulled out clears its readings; another unit starts clean', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"CO2","list":"scd40@62"}', 0);
    c.parse('SENSOR {"s":"scd40","a":98,"co2":612,"t":24.1,"h":40.2}', 0);
    expect(sensorValues(c.sensors).map((e) => e.key), containsAll(['co2', 't', 'h']));
    c.parse('SENSOR {"port":"none"}', 0);
    expect(c.sensors.unit, '');
    expect(c.sensors.chips, isEmpty);
    c.parse('SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"DLIGHT","list":"bh1750@23"}', 0);
    c.parse('SENSOR {"s":"bh1750","a":35,"lux":350.5}', 0);
    expect(sensorValues(c.sensors).single.value, '351');
  });

  test('a color reading carries its swatch', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"COLOR","list":"tcs34725@29"}', 0);
    c.parse('SENSOR {"s":"tcs34725","a":41,"c":900,"r":300,"g":200,"b":100,"rgb":"552B1C"}', 0);
    final v = sensorValues(c.sensors).single;
    expect(v.value, '#552B1C');
    expect(v.swatch, isNotNull);
  });

  test('distance, stick, clock and meter readings', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"TOF","list":"vl53l0x@29"}', 0);
    c.parse('SENSOR {"s":"vl53l0x","a":41,"mm":-1}', 0);
    expect(sensorValues(c.sensors).single.value, 'Far');
    c.parse('SENSOR {"s":"vl53l0x","a":41,"mm":412}', 0);
    expect(sensorValues(c.sensors).single.value, '412');
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"JOYSTICK","list":"joystick@52"}', 0);
    c.parse('SENSOR {"s":"joystick","a":82,"jx":127,"jy":3,"btn":1}', 0);
    expect(sensorValues(c.sensors).map((e) => e.label), ['Stick X', 'Stick Y', 'Button']);
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"RTC","list":"bm8563@51"}', 0);
    c.parse('SENSOR {"s":"bm8563","a":81,"time":"12:34:56","date":"2026-12-08"}', 0);
    final v = sensorValues(c.sensors);
    expect(v.firstWhere((e) => e.key == 'time').value, '12:34:56');
    expect(v.firstWhere((e) => e.key == 'date').value, '2026-12-08');
    c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"VMETER","list":"ads1115@49,eeprom@53"}', 0);
    c.parse('SENSOR {"s":"ads1115","a":73,"v":12.3456}', 0);
    expect(sensorValues(c.sensors).single.value, '12.346');
    expect(sensorValues(c.sensors).single.unit, 'V');
  });

  test('a serial unit: its messages, ours to it, and the answers', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"SERIAL"}', 0);
    final s = c.sensors;
    expect(s.serial, isTrue);
    expect(s.mesh, isFalse);
    expect((s.rx, s.tx, s.baud), (8, 9, 38400));
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}', 0);
    expect(s.mesh, isTrue);
    c.parse('SENSOR {"s":"uart","from":"ABCD","text":"hi \\"there\\""}', 0);
    c.parse('SENSOR {"s":"uart","mine":1,"id":3,"text":"hello mesh"}', 0);
    c.parse('SENSOR {"s":"uart","mine":1,"id":4,"text":"second"}', 0);
    expect(s.chips, isEmpty); // never a chip called uart
    expect(s.msgs.length, 3);
    expect(s.msgs[0].from, 'ABCD');
    expect(s.msgs[0].text, 'hi "there"');
    expect(s.msgs[0].mine, isFalse);
    expect(s.msgs[1].mine, isTrue);
    expect(s.msgs[1].sent, isNull);
    c.parse('SENSOR {"s":"uart","sent":10,"id":3}', 0);
    c.parse('SENSOR {"s":"uart","err":"not sent","id":4}', 0);
    expect(s.msgs[1].sent, isTrue);
    expect(s.msgs[2].sent, isFalse);
    expect(s.msgs[2].err, 'not sent');
    c.parse('ERR grove send: no serial unit', 0);
    expect(s.sendErr, 'no serial unit');
    c.parse('OK grove send 5 bytes', 0);
    expect(s.sendErr, '');
    // a line with no sender (not Meshtastic's "Name: text")
    c.parse('SENSOR {"s":"uart","text":"plain line"}', 0);
    expect(s.msgs.last.from, '');
    for (var i = 0; i < SensorPort.maxMsgs + 5; i++) {
      c.parse('SENSOR {"s":"uart","from":"N$i","text":"m$i"}', 0);
    }
    expect(s.msgs.length, SensorPort.maxMsgs);
    expect(s.msgs.last.text, 'm${SensorPort.maxMsgs + 4}');
  });

  test('Auto distinguishes a quiet C6L candidate from received Meshtastic text', () {
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":9,"tx":8,"baud":38400,"unit":"SERIAL"}', 0);
    expect(c.sensors.c6lCandidate, isTrue);
    expect(c.sensors.mesh, isFalse);
    c.parse('SENSOR {"s":"uart","mine":1,"id":1,"text":"test"}', 0);
    expect(c.sensors.c6lCandidate, isTrue);
    c.parse('SENSOR {"s":"uart","text":"plain"}', 0);
    expect(c.sensors.c6lCandidate, isFalse);
    c.parse('SENSOR {"port":"uart","rx":9,"tx":8,"baud":38400,"unit":"MESHTASTIC"}', 0);
    expect(c.sensors.mesh, isTrue);
    expect(c.sensors.c6lCandidate, isFalse);
    c.parse('SENSOR {"port":"none"}', 0);
    expect(c.sensors.mesh, isFalse);
    expect(c.sensors.c6lCandidate, isFalse);
  });

  testWidgets('the serial unit\'s messages: each whole, ours with its state', (tester) async {
    tester.view.physicalSize = const Size(390 * 3, 760 * 3);
    tester.view.devicePixelRatio = 3;
    addTearDown(tester.view.reset);
    final c = ReconCtl();
    c.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}', 0);
    final long = List.filled(24, 'wordy').join(' ');
    c.parse('SENSOR {"s":"uart","from":"ABCD","text":"$long"}', 0);
    c.parse('SENSOR {"s":"uart","mine":1,"id":1,"text":"on its way"}', 0);
    c.parse('SENSOR {"s":"uart","mine":1,"id":2,"text":"gone out"}', 0);
    c.parse('SENSOR {"s":"uart","sent":8,"id":2}', 0);
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveSerialView(c.sensors))));
    expect(find.text(long), findsOneWidget);
    expect(find.text('ABCD'), findsOneWidget);
    expect(find.text('SENDING'), findsOneWidget);
    expect(find.text('SENT'), findsOneWidget);
    expect(find.text('MESHTASTIC'), findsOneWidget); // SectionHead's title, in capitals
    expect(find.textContaining('GPIO8 (yellow)'), findsOneWidget);
    expect(tester.takeException(), isNull);
    // nothing yet: how to set the C6L up
    final e = ReconCtl();
    e.parse('SENSOR {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"SERIAL"}', 0);
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: GroveSerialView(e.sensors))));
    expect(find.text('No messages yet'), findsOneWidget);
    expect(find.text(c6lSetup), findsOneWidget);
    expect(tester.takeException(), isNull);
  });
}
