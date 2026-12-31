// What the car's other tests do not come to (car_harness.dart): the board's page in each of its modules,
// with what a module says there and what can be set; a hunt swept with a yagi; the home's link and its
// counters; the probes by device; the signature library opened; a device that came along with us, one
// that stays around, one measured at its spot; a drone's kit; a Meshtastic radio linked; a key given by
// sound; a channel of the FPV receiver. Made-up places and devices throughout.
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' hide Path;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/follow.dart';
import 'package:ouispy_mesh/data/mesh_link.dart';
import 'package:ouispy_mesh/data/meshtastic_ble.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart' show Ph, Seg;
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:ouispy_mesh/views/follow_view.dart' show followTellOf;
import 'package:ouispy_mesh/views/fpv_detail.dart';
import 'package:ouispy_mesh/views/meshtastic_view.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/sound_key_view.dart';
import 'package:ouispy_mesh/views/tri_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';
import 'fpv_fixtures.dart' show fpvCh;
import 'sound_key_test.dart' show skey;

const _cam = '02:7A:62:0C:44:19', _guard = '02:25:DF:11:22:33', _tag = '02:4C:00:12:19:10';
double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

/// What the board prints in each of its modules.
const _modes = <String, List<String>>{
  'FOX': [
    'FOX {"target":"02:7a:62:0c:44:19","rssi":-61,"ago":800,"tracking":true,"buzzer":true,"led":false,"sweep":"once"}',
    'FOXNEAR {"mac":"02:7a:62:0c:44:19","rssi":-61,"ago":800,"name":"Axon body cam"}',
    'FOXNEAR {"mac":"02:4c:00:12:19:10","rssi":-67,"ago":2100,"name":""}',
    'FOXNEAR {"mac":"02:10:00:00:02:70","rssi":-84,"ago":14000,"name":"A speaker with a long name of its own"}',
    'OK fox near 3',
  ],
  'FOXPROBE': [
    'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true,"sweep":"continuous","probe":"CoffeeHouse","pmac":"02:5a:02:10:00:04","pago":3200}',
    'FOXPROBE {"ssid":"CoffeeHouse","mac":"02:5a:02:10:00:04","rssi":-58,"ch":6}',
    'FOXPROBE {"ssid":"CoffeeHouse","mac":"02:5a:02:10:00:09","rssi":-77,"ch":11}',
  ],
  'DETECTOR': [
    'DET {"filters":12,"devices":3,"live":5,"prev":true,"prev_bytes":20480,"presets":{"axon":true,"meta":true,"airtag_sep":false}}',
    'DETDEV {"mac":"02:7a:62:0c:44:19","rssi":-58,"ago":5000,"alias":"Car","filter":"Axon body cam: FE6B"}',
    'DETDEV {"mac":"02:25:df:11:22:33","rssi":-70,"ago":95000,"alias":"","filter":"WatchGuard Video: 00:25:DF"}',
    'DETDEV {"mac":"02:4c:00:12:19:10","rssi":-81,"ago":4000000,"alias":"","filter":"AirTag, separated: 004C:12"}',
    'OK det devices 3',
    '{"event":"detection","protocol":"ble","detection_method":"ble_oui","mac_address":"02:25:df:11:22:33","rssi":-58,"match_method":"oui","matched_signature":"00:25:DF","hit_count":1,"replay_source":"live"}',
    '{"mode":"ble_detector","fw":"1.1.0","uptime_s":60,"live_count":1,"prev_exists":true,"prev_bytes":900,"heap":150000}',
  ],
  'PCAP': [
    'CAP {"m":"pcap","state":"recording","total":1840,"pps":37,"dropped":0,"bytes":409600,"bytes154":2400,"cap":6291456,"chan":6,"sd":"SD 1 FILE","saved":"","cfg":{"mode":"hop","chan":6,"hopmask":1058,"dwell":300,"ftmask":7,"bssids":"","ouis":"02:5A:03"}}',
    'CAPFILE {"name":"pcap-0001.pcap","size":1000000}',
    'CAPFILE {"name":"ring:pcap","size":2000000,"ring":true}',
    'OK capfiles 2 (card)',
    '[Ch6 RSSI-54dBm] MGMT/BEACON src=02:5a:03:10:00:01 dst=ff:ff:ff:ff:ff:ff bssid=02:5a:03:10:00:01 len=212 ssid=A very long network name here',
    '[Ch11 RSSI-71dBm] DATA/QOS src=02:5a:03:10:00:02 dst=02:5a:04:10:00:07 bssid=02:5a:03:10:00:02 len=1404',
    '{"mode":"HOP","chan":11,"hopmask":"0x0421","dwell":250,"total":1840,"pps":37,"drop_pcap":0,"drop_dash":0,"fw":"1.0.0"}',
  ],
  'SNIFF': [
    'CAP {"m":"sniff","state":"stopped","total":10,"pps":0,"dropped":0,"bytes":4096,"bytes154":0,"cap":6291456,"chan":0,"sd":"NO CARD","saved":"","cfg":{"window":30,"interval":100,"ftmask":127}}',
    'CAPFILE {"name":"ring:sniff","size":4096,"ring":true}',
    'OK capfiles 1 (no card)',
    '[Ch37 RSSI-60dBm] ADV_IND rnd-s:02:ff:ee:00:11:22 name="Body cam with a long name" svc=0xFE6C,0x180F mfr=0059(Nordic)',
    '{"scan_win":30,"scan_int":100,"total":3,"pps":1,"drop_pcap":0,"state":"idle","session_bytes":0}',
  ],
  'FLOCK': [
    '{"event":"config","beep_mask":29,"oui_count":42,"tiers":[{"tier":0,"method":"wifi_ssid","beep":1},{"tier":1,"method":"wifi_oui_addr1_addr3","beep":0}]}',
    '{"event":"detection","detection_method":"wifi_oui_addr2","detection_tier":2,"protocol":"wifi_2_4ghz","mac_address":"02:1e:52:aa:bb:cc","oui":"021E52","device_name":"","rssi":-66,"channel":6,"frequency":2437,"ssid":"Flock-1234"}',
  ],
  'AXEOFF': [
    '{"mac":"02:25:df:aa:bb:cc","rssi":-72,"type":"BLE_SVC","match":"FE6C"}  Axon signature (svc UUID FE6C)',
    '[state] IDLE -> TRACKING',
  ],
  'SKYSPY': [
    '{"status":"scanning"}',
    '{"mac":"02:60:1f:11:22:33","rssi":-80,"band":"5GHz","channel":149,"drone_lat":40.2,"drone_long":-99.5,"drone_altitude":90,"basic_id":"C5DRONE","src":"c5"}',
  ],
  'SELECTOR': ['OUI SPY UNIFIED FIRMWARE v2.0', 'OUI SPY - Firmware Selector'],
};

/// A yagi turned once round: what was heard from each side.
String _sweep(String state, {int turned = 360}) {
  final rnd = math.Random(4);
  final raw = [for (var i = 0; i < 72; i++) i * 5 > turned ? 0 : (-80 + 23 * math.exp(-math.pow((((i * 5 - 62 + 540) % 360) - 180) / 34, 2)) + rnd.nextInt(5)).round()];
  return 'FOXSWEEP ${jsonEncode({
    'state': state, 'imu': true, 'fix': state == 'done', 'bearing': 62.0, 'peak_deg': 60, 'peak': -57, 'floor': -78, 'width': 64, 'contrast': 21, 'quality': 'GOOD', //
    'cover': turned * 355 ~/ 360, 'turned': turned, 'n': 195, 'rel': 12.0, 'turn': 50.0, 'rate': 30, 'ms': 11239, 'bin_deg': 5, 'bins': raw, 'smooth': raw,
  })}';
}

String _where() {
  final (la, lo) = townAt(-30, -44);
  final (ea, eo) = townAt(40, 95);
  return 'FOXGEO ${jsonEncode({
    'pos': true, 'lat': la, 'lon': lo, 'acc': 2.5, 'north': true, 'how': 'walk', 'north_age': 13, 'true_bearing': 62.0,
    'est': {'lat': ea, 'lon': eo, 'err': 34, 'n': 2, 'dist': 155, 'brg': 63},
    'lines': [
      {'lat': townAt(-90, 40).$1, 'lon': townAt(-90, 40).$2, 'brg': 21.0, 'width': 70, 'q': 'GOOD', 'ago': 119},
      {'lat': la, 'lon': lo, 'brg': 62.0, 'width': 64, 'q': 'GOOD', 'ago': 0},
    ],
  })}';
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the modules of the board, and what a device and a drone can be', (r) async {
    final m = r.m;
    await r.each({
      // ---- the board's page in each module
      for (final MapEntry(key: name, value: says) in _modes.entries)
        name: () async {
          void say() => says.forEach(Board.I.feed);
          say();
          await r.push(const BoardView());
          await r.look('mode-${name.toLowerCase()}', say: say, cut: {'"detection_method"', '"mac"', '"event"'});
          await r.down('mode-${name.toLowerCase()}', cut: {'"detection_method"', '"mac"', '"event"', '{"'});
        },

      // ---- a hunt on the Recon, swept with a yagi: under way, done, with where the lines cross
      'SWEEP': () async {
        Future<void> say() async {
          await boardHunt();
          Board.I
            ..feed(_where())
            ..feed(_sweep('done'));
        }

        await r.t.runAsync(say);
        await r.push(const ProximityView(mac: _cam, title: 'Axon body cam'));
        Board.I.feed(_sweep('sweeping', turned: 130));
        await r.look('sweep-on', say: () => Board.I.feed(_sweep('sweeping', turned: 130)));
        await r.look('sweep-done', say: say);
        await r.down('sweep-done');
        Board.I.feed('OK fox target off');
        Board.I.feed('FOX {"target":"","rssi":null,"ago":-1,"tracking":false,"buzzer":true,"led":true}');
      },

      // ---- the home's link on FLEET: its line, its counters, why a send failed
      'HOMELINK': () async {
        m.home = {
          'id': townRecon, 'role': 'home', 'ch': 4, 'rate': 'lr250', 'n': 4, 'up': 81234, 'enc': 1, 'rx': 120483, 'tx': 4820, 'dup': 311, 'txf': 12, 'bad': 3, //
          'pend': 2, 'lrssi': -58, 'heap': 142000, 'boots': 41, 'rr': 'BROWNOUT', 'cnt': 3600, 'txf_nomem': 12,
        };
        m.changed();
        await r.open('FLEET');
        await r.look('home-link');
        await r.tap(find.text('ENCRYPTED', skipOffstage: false));
        await r.look('home-link-open');
        await r.opens('home-link-why', () => r.tap(r.key('homeLink-why')));
        m.home = {...m.home, 'role': 'solo', 'enc': 0};
        m.changed();
        await r.look('home-link-off');
      },

      // ---- PCAP's probes: the networks asked for and the devices that asked, each way they can be put in order
      'PROBEDEVS': () async {
        Finder half(String w) => find.descendant(of: find.byWidgetPredicate((x) => x is Seg<int>), matching: find.text(w, skipOffstage: false), skipOffstage: false);
        await r.open('PCAP');
        await r.tap(half('PROBES'));
        await r.look('probes-nets');
        for (final by in const ['Recent', 'Asked', 'A-Z', 'Most devices']) {
          await r.tap(find.textContaining(RegExp('^$by\$', caseSensitive: false), skipOffstage: false));
          await r.look('probes-nets-${by.toLowerCase().replaceAll(' ', '-')}');
        }
        await r.down('probes-nets');
        await r.tap(half('DEVICES'));
        await r.look('probes-devs');
        for (final by in const ['Recent', 'Signal', 'Maker', 'Most networks']) {
          await r.tap(find.textContaining(RegExp('^$by\$', caseSensitive: false), skipOffstage: false));
          await r.look('probes-devs-${by.toLowerCase().replaceAll(' ', '-')}');
        }
        await r.down('probes-devs');
        await r.tap(half('NETWORKS'));
        await r.tap(half('PACKETS'));
      },

      // ---- the signature library, a section of it and a family opened, searched
      'LIBRARY': () async {
        await r.t.runAsync(Watch.I.load);
        await r.open('DETECT');
        await r.word('SIGNATURES');
        await r.settle(4);
        await r.word('EXPAND ALL');
        await r.look('library');
        final fam = Watch.I.library.first;
        await r.tap(find.text(fam.label, skipOffstage: false));
        await r.look('library-family');
        await r.tap(find.byIcon(Ph.square, skipOffstage: false));
        await r.look('library-watched');
      },

      // ---- a device that came with us, one that stays around, one of ours
      'FOLLOW': () async {
        final was = FollowLog.I;
        final f = FollowLog.I = FollowLog.test()..tellAfter = followTellOf;
        final t0 = _wall - 1500;
        var now = t0;
        f
          ..clock = (() => now)
          ..ours = ((n) => n == townRecon)
          ..configure(rules: FollowRules.medium);
        void heard(String mac, double ts, double north, double east) {
          now = math.max(now, ts);
          final (la, lo) = townAt(north, east);
          f.heard(mac, ts, node: townRecon, lat: la, lon: lo, acc: 8);
        }

        try {
          for (var i = 0; i <= 30; i++) {
            heard(_cam, t0 + i * 30, i * 120.0 - 1500, math.sin(i / 4) * 220);
          }
          for (var i = 0; i <= 3; i++) {
            heard(_guard, t0 + 1000 + i * 10, i * 200.0, 0);
          }
          for (final (mac, name) in const [(_cam, 'follows'), (_guard, 'stays')]) {
            await r.push(DeviceDetail(mac: mac));
            await r.to(r.key('followPanel'));
            await r.look('follow-$name');
            await r.down('follow-$name');
            await r.home();
          }
          await r.push(const DeviceDetail(mac: _cam));
          await r.tap(r.key('followMine'));
          await r.look('follow-mine');
        } finally {
          FollowLog.I = was;
        }
      },

      // ---- a device measured at its spot: the map, listening, what came of it
      'CALIBRATE': () async {
        final (la, lo) = townAt(0, 0);
        Future<void> heard() async {
          for (final (node, rssi) in const [('A2C402', -71), ('A2C403', -84), (townRecon, -58)]) {
            m.ingestDet({'mac': _tag, 'ts': m.now, 'node': node, 'type': 'BLE', 'match': 'sig', 'descr': 'AirTag, separated', 'dom': 'ble', 'rssi': rssi - math.Random().nextInt(3), 'source': 'mesh'});
          }
        }

        await heard();
        await r.sheet('calibrate', () => calibrateDevice(r.shell, _tag, near: LatLng(la, lo)), then: () async {
          await r.tap(find.byType(FlutterMap).hitTestable());
          await r.look('calibrate-spot');
          await r.words(RegExp('^listen', caseSensitive: false));
          for (var i = 0; i < 6; i++) {
            await heard();
            await r.t.pump(const Duration(seconds: 1));
          }
          await r.look('calibrate-listen', say: heard);
          for (var i = 0; i < 70; i++) {
            if (i % 4 == 0) await heard();
            await r.t.pump(const Duration(seconds: 1));
          }
          await r.settle();
          await r.look('calibrate-done');
        });
      },

      // ---- a drone and what flies with it: its kit, a part suggested; the part's own page
      'KITTED': () async {
        final mac = m.drones.keys.first, st = App.I.usb!.store;
        final now = _wall;
        st
          ..intel('02:60:1F:44:00:01', now - 120, dom: 'ble', type: 'CID', descr: 'Drones: DJI CID', name: 'DJI Goggles', node: townRecon, rssi: -60, info: {'name': 'DJI Goggles', 'cid': '08AA'})
          ..addDet({'id': 991, 'ts': now - 120, 'node': townRecon, 'mac': '02:60:1F:44:00:01', 'rssi': -60, 'type': 'CID', 'descr': 'Drones: DJI CID', 'dom': 'ble'}, now - 120)
          ..kitAdd(mac, '02:60:1F:44:00:02', 'controller');
        await r.push(DroneDetail(mac: mac));
        await r.look('drone-kit');
        await r.down('drone-kit');
        await r.home();
        await r.push(const DeviceDetail(mac: '02:60:1F:44:00:02'));
        await r.look('drone-part');
        await r.down('drone-part');
      },

      // ---- a Meshtastic radio linked over Bluetooth, and one that fails
      'LORA': () async {
        final l = MeshLink.I, was = (l.radioId, l.radioName, l.state, l.enabled);
        l
          ..radioId = '02:5A:09:10:00:01'
          ..radioName = 'Rover_4c19'
          ..enabled = true
          ..state = 'ready'
          ..sent = 41
          ..heard = 318
          ..radio = (MtRadio('02:5A:09:10:00:01')
            ..ready = true
            ..longName = 'Rover node'
            ..channels[1] = MtChannel(1, 2, 'fleet', Uint8List(32))
            ..channels[2] = MtChannel(2, 2, 'north lot', Uint8List(32)))
          ..summary = parseSummary('OSM1 S 6/7 12 A2C402:1:0,A2C403:1:-77,A2C404:0:-60', _wall - 40)
          ..inbox.addAll([(_wall - 60, 'Gate_77e0', 'anyone at the gate?'), (_wall - 500, 'Rover_4c19', 'position sent')]);
        try {
          await r.push(const MeshtasticView());
          await r.look('lora');
          await r.down('lora');
          l
            ..state = 'error'
            ..error = 'The radio did not answer within 90 s: is it paired with another phone?'
            ..radio = null;
          // ignore: invalid_use_of_protected_member, invalid_use_of_visible_for_testing_member
          l.notifyListeners();
          await r.look('lora-error');
        } finally {
          l
            ..radioId = was.$1
            ..radioName = was.$2
            ..state = was.$3
            ..enabled = was.$4
            ..error = ''
            ..radio = null
            ..summary = null
            ..inbox.clear();
        }
      },

      // ---- the fleet's key given and taken by sound, each step of it
      'BYSOUND': () async {
        for (final give in const [true, false]) {
          await r.sheet('sound-${give ? 'give' : 'take'}', () => showSoundKey(r.shell, Board.I, give: give), then: () async {
            for (final (name, line) in [
              if (give) ...[('beep', skey()), ('check', skey(st: 'check')), ('press', skey(st: 'press')), ('done', skey(st: 'done', end: 'given', left: 0))] else ...[
                ('listen', skey(role: 'take', st: 'listen', fp: '00000000', have: 'a1b2c3d4')),
                ('ask', skey(role: 'take', st: 'ask', have: 'a1b2c3d4', heard: 1, mch: 6, left: 30)),
                ('done', skey(role: 'take', st: 'done', end: 'taken', heard: 1, mch: 6, joined: 1)),
              ],
            ]) {
              await r.look('sound-${give ? 'give' : 'take'}-$name', say: () => Board.I.feed(line));
            }
          });
        }
      },

      // ---- a channel of the FPV receiver with its picture and what it measured
      'FPVCHANNEL': () async {
        await r.open('FPV');
        await r.t.runAsync(boardFpv);
        await r.push(FpvDetail(channel: fpvCh('A1')));
        await r.look('fpv-channel', say: boardFpv);
        await r.down('fpv-channel');
      },
    });
  });
}
