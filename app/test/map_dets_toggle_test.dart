// The main map's Detections button (wd_flag.dart detsOnMap): its own three states, whatever WD
// shows (the user, 2026-11-25: "detections session, detections all like the wd button,
// independent from the wardriving"): off; SESSION, the detections heard since the board
// connected; ALL, every one kept. Each once, newest first; one drawn as a target is left to it.
// The button is kept, and an older build's on/off carries over.
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:shared_preferences/shared_preferences.dart';

WdDevice dev(String mac, double last) => WdDevice(mac, 'ble')
  ..lat = 1
  ..lon = 2
  ..last = last;

void main() {
  const now = 100000.0, connected = now - 1800; // the board connected half an hour ago
  final fresh = dev('AA:00:00:00:00:01', now - 30); // a detection heard just now
  final plain = dev('AA:00:00:00:00:02', now - 30); // heard, not a detection
  final earlier = dev('AA:00:00:00:00:03', now - 1200); // a detection 20 min ago, this session
  final before = dev('AA:00:00:00:00:04', now - 7200); // a detection before the board connected
  final justNow = dev('AA:00:00:00:00:05', now - 10); // flagged a moment ago: not in the kept set yet
  final kept = [fresh, earlier, before];
  final memory = [fresh, plain, earlier, justNow];
  String? flag(WdDevice d) => d == plain ? null : 'Flock camera';
  List<WdDevice> macs(List<(WdDevice, String)> l) => [for (final f in l) f.$1];

  test('off: none', () {
    expect(detsOnMap(dets: 0, since: connected, flagged: kept, memory: memory, nowS: now, flag: flag), isEmpty);
  });

  test('SESSION: the detections heard since the board connected, whatever WD shows, newest first', () {
    final s = detsOnMap(dets: 1, since: connected, flagged: kept, memory: memory, nowS: now, flag: flag);
    expect(macs(s), [justNow, fresh, earlier], reason: 'not the one from before, nor the plain device; each once');
  });

  test('ALL: every detection kept, and one flagged a moment ago', () {
    final a = detsOnMap(dets: 2, since: connected, flagged: kept, memory: memory, nowS: now, flag: flag);
    expect(macs(a), [justNow, fresh, earlier, before]);
    // with no database, memory holds every device: each is looked at
    final old = dev('AA:00:00:00:00:06', now - 90000);
    final noDb = detsOnMap(dets: 2, since: connected, flagged: const [], memory: [...memory, old], nowS: now, all: true, flag: flag);
    expect(macs(noDb), [justNow, fresh, earlier, old]);
  });

  test('one drawn as a target is left to it', () {
    final a = detsOnMap(dets: 2, since: connected, flagged: kept, memory: memory, nowS: now, flag: flag, flagHere: (d) => d != fresh);
    expect(macs(a), isNot(contains(fresh)));
  });

  test("the button survives a restart, starts on SESSION, and an older build's on/off carries over", () async {
    SharedPreferences.setMockInitialValues({});
    final p = MapPrefs();
    await p.load();
    expect(p.dets, 1);
    p.dets = 2;
    await p.save();
    final again = MapPrefs();
    await again.load();
    expect(again.dets, 2);
    MapPrefs legacy(String json) => MapPrefs()..fromJson((jsonDecode(json) as Map).cast<String, dynamic>());
    expect(legacy('{"dets": true}').dets, 1, reason: 'on: the detections of now');
    expect(legacy('{"dets": false}').dets, 0);
    expect(legacy('{"nodes": false, "wd": 2}').dets, 1);
    expect(legacy('{"nodes": false, "wd": 2}').nodes, isFalse);
  });
}
