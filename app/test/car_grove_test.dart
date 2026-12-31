// Every unit the Recon's Grove port knows, on a car's screen (car_harness.dart): each with the lines the
// Recon's C5 writes of it (grove.cpp), at the sizes car radios have.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/views/grove_units.dart' show MidiPage, midiPage;

import 'car_harness.dart';

const _i2c = <String, String>{
  'TOF': '{"s":"vl53l0x","a":41,"mm":523}',
  'SONIC': '{"s":"sonic","a":87,"mm":2360}',
  'WEIGHT': '{"s":"scales","a":38,"wt":1523.4}',
  'NCIR': '{"s":"mlx90614","a":90,"obj":37.12,"amb":23.4}',
  'KMETER': '{"s":"kmeter","a":102,"amb":24.1,"probe":"FAULT"}',
  'CO2': '{"s":"scd40","a":98,"co2":2412,"t":23.1,"h":41.0}',
  'TVOC': '{"s":"sgp30","a":88,"eco2":400,"tvoc":300}',
  'DLIGHT': '{"s":"bh1750","a":35,"lux":312.5}',
  'VMETER': '{"s":"ads1115","a":73,"v":4.987}',
  'TMOS PIR': '{"s":"sths34pf80","a":90,"pres":1,"mot":0,"amb":23.5}',
  'IMU': '{"s":"mpu6886","a":104,"ax":0.5,"ay":0.3,"az":0.8,"t":31.2}',
  'COMPASS': '{"s":"qmc5883l","a":13,"hdg":231}',
  'COLOR': '{"s":"tcs34725","a":41,"c":900,"r":300,"g":200,"b":100,"rgb":"552B1C"}',
  'JOYSTICK': '{"s":"joystick","a":82,"jx":200,"jy":30,"btn":1}',
  'RTC': '{"s":"bm8563","a":81,"time":"12:34:56","date":"2026-12-08"}',
  'PM2.5': '{"s":"pmsa003","a":0,"pm1":5,"pm25":12,"pm10":20,"n03":900,"n05":750,"n10":600,"n25":450,"n50":300,"n100":150}',
  '4RELAY': '{"s":"4relay","a":38,"rl":5}',
  'DAC2': '{"s":"gp8413","a":89,"vo":5.000,"vo2":10.000,"rng":10}',
  '8SERVOS': '{"s":"8servos","a":37,"s3":90}',
  'ROLLER': '{"s":"roller","a":100,"on":1,"mode":"spd","rpm":1500,"pos":90.5,"i":0.123,"vin":12.05,"t":31}',
  'OLED': '{"s":"sh1107","a":60,"txt":"CO2|612 PPM"}',
  'ID': '{"s":"atecc608","a":53,"sn":"0123ABCD1122334401"}',
  'EXT.IO': '{"s":"pca9554","a":39,"io":90,"dir":255}',
};

const _others = <String, List<String>>{
  'HUB': [
    '{"port":"i2c","sda":8,"scl":9,"unit":"PAHUB","list":"pahub@70","hub":[0,2]}',
    '{"port":"hub","ch":0,"unit":"ENV III","list":"sht30@44,qmp6988@70"}',
    '{"port":"hub","ch":2,"unit":"TOF","list":"vl53l0x@29"}',
    '{"s":"sht30","a":68,"ch":0,"t":23.41,"h":44.2}',
    '{"s":"vl53l0x","a":41,"ch":2,"mm":523}',
  ],
  'CAMERA': [
    '{"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UNITV2"}',
    '{"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],["dog",81,12,40,200,160]]}',
  ],
  'MIDI': [
    '{"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"MIDI"}',
    '{"s":"synth","a":0,"prog":49,"vol":80,"rev":4,"thru":1}',
    '{"s":"midi","a":0,"n":12,"mch":1,"msg":"G4 ON 96","keys":[60,64,67],"bpm":120}',
  ],
  'SYNTH': ['{"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}', '{"s":"synth","a":0,"prog":1,"vol":60,"rev":0}'],
  'SERIAL': ['{"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}'],
  'UART': ['{"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UART"}'],
  'ASR': ['{"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"ASR"}', '{"s":"asr","a":0,"cmd":"turn on","cid":20,"hn":1}'],
  'LASER RX': ['{"port":"laser","pin":9,"unit":"LASER RX","list":"laserrx"}', '{"s":"laserrx","a":0,"beam":0,"brk":1,"brkms":0}', '{"s":"laserrx","a":0,"beam":1,"brk":1,"brkms":420}'],
  'LASER TX': ['{"port":"laser","pin":8,"unit":"LASER TX","list":"lasertx"}', '{"s":"lasertx","a":0,"laser":1,"blink":250,"link":0}'],
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every unit of the Grove port', (r) async {
    await r.open('SENSORS');
    await r.word('GROVE');
    void say(Iterable<String> lines) {
      for (final l in lines) {
        Board.I.feed('SENSOR $l');
      }
    }

    for (final e in {
      'NONE': const ['{"port":"none"}'],
      for (final MapEntry(key: unit, value: line) in _i2c.entries) unit: ['{"port":"i2c","sda":8,"scl":9,"unit":"$unit","list":"x@1"}', for (var i = 0; i < 4; i++) line],
      ..._others,
    }.entries) {
      if (!want(e.key)) continue;
      Board.I.feed('SENSOR {"port":"none"}');
      final name = 'grove-${e.key.toLowerCase().replaceAll(RegExp('[^a-z0-9]'), '')}';
      await r.look(name, say: () => say(e.value));
      // the synthesizer's and the MIDI unit's other pages, and those over the whole screen
      if (e.key != 'SYNTH' && e.key != 'MIDI') continue;
      for (final p in MidiPage.values) {
        if (p == MidiPage.played && e.key == 'SYNTH') continue;
        midiPage.value = p;
        await r.look('$name-${p.name}', say: () => say(e.value));
        await r.full();
        await r.look('$name-${p.name}-full', say: () => say(e.value));
        await r.back();
      }
      midiPage.value = null;
    }
  });
}
