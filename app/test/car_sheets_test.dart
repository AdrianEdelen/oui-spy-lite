// Every sheet, menu and dialog of the app on a car's screen (car_harness.dart): each opened as it is in
// the app, nothing of it cut short or past the screen, with the on-screen keyboard up where it is typed into.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/drone_export.dart';
import 'package:ouispy_mesh/data/drone_kits.dart';
import 'package:ouispy_mesh/data/hunt_deletes.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/radar_array.dart';
import 'package:ouispy_mesh/data/rotor_mic.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/data/tiles.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart' show Ph;
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/cap_files.dart';
import 'package:ouispy_mesh/views/chat_info_view.dart';
import 'package:ouispy_mesh/views/chat_photo_view.dart';
import 'package:ouispy_mesh/views/chat_thread_view.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/det_menu.dart';
import 'package:ouispy_mesh/views/detect_map.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/drone_kit_view.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:ouispy_mesh/views/export_sheet.dart';
import 'package:ouispy_mesh/views/fleet_control_view.dart';
import 'package:ouispy_mesh/views/fleet_view.dart' show NodeDetail, askTyped;
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/grove_units.dart';
import 'package:ouispy_mesh/views/heard_here.dart';
import 'package:ouispy_mesh/views/hunt_delete.dart';
import 'package:ouispy_mesh/views/map_edit.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/mcp_settings_view.dart';
import 'package:ouispy_mesh/views/meshtastic_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';
import 'package:ouispy_mesh/views/probe_hunt.dart';
import 'package:ouispy_mesh/views/radar_array_view.dart';
import 'package:ouispy_mesh/views/rotor_mic_view.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:ouispy_mesh/views/sound_key_view.dart';
import 'package:ouispy_mesh/views/talk_view.dart';
import 'package:ouispy_mesh/views/tri_view.dart';
import 'package:ouispy_mesh/views/tx_fail_sheet.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/watch_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

const _cam = '02:7A:62:0C:44:19';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the sheets, the menus and the dialogs', (r) async {
    final m = r.m, c = r.shell, b = Board.I, w = Wardrive.I;
    final truck = m.nodes['A2C402']!, drone = m.drones.values.first;
    final (la, lo) = townAt(40, 60);
    final at = LatLng(la, lo);
    await r.each({
      'ASK': () async {
        await r.sheet('ask-name', () => askRenameDevice(c, _cam), typed: true);
        await r.sheet('ask-notes', () => askText(c, 'Notes', '', maxLines: 4), typed: true);
        await r.sheet('ask-clear-all', () => clearAllDataAsk(c));
        await r.sheet('ask-clear-node', () => clearDetsAsk(c, node: 'A2C402'));
        await r.sheet('ask-wipe', () => askTyped(c, 'Wipe Rover?', 'Its whole memory goes: its settings, its fleet key, its signatures. It starts as new.', 'WIPE'), typed: true);
        await r.sheet('ask-fleet-key', () => askNewFleetKey(c, 'the Recon'));
        await r.sheet('ask-path', () => showPath(c, 'Saved', '/storage/emulated/0/Download/OUI SPY/wardrive-2026-12-13.kmz'));
        await r.sheet('ask-wifi', () => reconWifiSheet(c, b), typed: true);
      },
      'CHANNEL': () => r.sheet('talk-channel', () => pickTalkChannel(c)),
      'NODES': () => r.sheet('pick-nodes', () => pickNodes(c, title: 'Add to the group', many: true)),
      'EXPORT': () async {
        await r.sheet(
          'export-period',
          () => exportDrones(c),
          then: () async {
            await r.word('Last 24 hours');
            await r.look('export-format');
            await r.word(formatName(ExportFormat.csv));
            await r.look('export-names');
          },
        );
        await r.sheet('export-dates', () => exportDrones(c), then: () async {
          await r.word('Pick dates');
          await r.look('export-dates-pick', cut: {'Dec', 'Select'});
        });
        await r.sheet('export-wardrive', () => exportWardriveSheet(c));
        await r.sheet('export-device', () => exportDetectedDevice(c, _cam, 'Axon body cam'));
        await r.sheet('history-tools', () => historyTools(c));
        await r.sheet('wigle', () => wigleAccountSheet(c), typed: true);
      },
      'DETMENU': () async {
        await r.sheet('det-menu', () => detMenu(c, title: 'Axon body cam', sub: _cam, what: 'It goes from the feed, the alerts and the map.', delete: () async => ''));
        await r.sheet('hunt-delete', () => huntDeleteSheet(c, mac: _cam, name: 'Axon body cam', list: HuntList.detections, count: 14, hunted: true, keepsHunted: true));
        await r.sheet('det-card', () => showDetectionCard(c, mac: drone.mac, at: at, ts: m.now - 40));
      },
      'DEVICE': () async {
        await r.push(const DeviceDetail(mac: _cam));
        await r.opens('device-group', () => r.word('GROUP'));
        await r.sheet('calibrate', () => calibrateDevice(c, _cam, near: at));
      },
      'KIT': () async {
        await r.sheet('kit-role', () => pickKitRole(c));
        kitStore().kitAdd(drone.mac, _cam, KitRole.all.first.id);
        await r.push(DroneDetail(mac: drone.mac));
        await r.opens('kit-add', () => r.word('ADD PART'), typed: true);
        await r.opens('kit-part', () => r.words('Axon body cam'));
      },
      'MARK': () async {
        await r.sheet('hue', () => pickHue(c, 100));
        await r.sheet('mark-new', () => editMark(c, {'kind': 'pin', 'lat': la, 'lon': lo}, isNew: true), typed: true);
        await r.sheet('area-new', () => editMark(c, {
          'kind': 'area',
          'pts': [
            [la, lo],
            [la + 0.001, lo],
            [la, lo + 0.001],
          ],
        }, isNew: true), typed: true);
      },
      'NODE': () async {
        await r.sheet('node-card', () => nodeCard(c, truck, tracking: true));
        await r.sheet('node-color', () => nodeAction(c, truck, 'color'));
        await r.sheet('node-icon', () => pickNodeIcon(c));
        await r.sheet('node-icon-own', () => pickNodeIcon(c, node: truck.id, label: truck.label));
        await r.sheet('me-icon', () => pickMeIcon(c));
        await r.sheet('me', () => meSheet(c, following: true, track: true, where: 'GPS on the Recon'));
        await r.sheet('drone-card', () => droneCard(c, drone, lockedDrone: true, lockedPilot: false, tracking: true));
      },
      'MAPSHEETS': () async {
        await r.sheet('map-credit', () => MapCredit.sheet(c, layerById(r.s.tileLayer)));
        await r.open('MAP');
        await r.word('MORE');
        await r.opens('map-layer', () => r.word('LAYER'));
      },
      'PROBEHUNT': () async {
        await r.sheet('probe-hunt', () => pickProbeHunt(c));
        await r.sheet('probe-name', () => askProbeName(c), typed: true);
      },
      'ARRAY': () async {
        RadarArrays.I.put(const [RadarArray(name: 'Ranch', radars: [ArrayRadar('A2C404', 0), ArrayRadar('A2C402', 120)])]);
        await r.sheet('array-radars', () => showArrayRadars(c, RadarArrays.I.all.first, index: 0));
        await r.push(const RadarArrayEditPage(index: 0));
        await r.opens('array-facing', () => r.tap(find.textContaining('°', skipOffstage: false)), typed: true);
      },
      'WDSHEETS': () async {
        await r.sheet('wd-settings', () => wdRecordingSettings(c));
        await r.sheet('wd-device', () => wardriveDeviceSheet(c, w.inScope().first), cut: {'…'});
      },
      'SIGS': () async {
        await r.sheet('sig-add', () => addRule(c), typed: true);
        await r.sheet('sig-install', () => install(c));
        await r.push(const NodeFiltersView(id: 'A2C402'));
      },
      'TXFAIL': () => r.sheet('tx-fail', () => txFailSheet(c, live: m, home: () => {'tx_ok': 4210, 'tx_fail': 31, 'up': 5400, 'mesh': 1})),
      'SOUNDKEY': () async {
        await r.sheet('sound-key-give', () => showSoundKey(c, b, give: true));
        await r.sheet('sound-key-take', () => showSoundKey(c, b, give: false));
      },
      'GROVE': () async {
        final port = b.ctl.sensors;
        await r.sheet('grove-mode', () => pickGrovePortMode(c, port));
        await r.sheet('grove-cam', () => pickGroveCam(c, port));
        await r.sheet('midi-instrument', () => pickMidiInstrument(c, port));
        await r.sheet('midi-reverb', () => pickMidiReverb(c, port));
      },
      'CAPS': () => r.sheet('cap-menu', () => capMenu(c, b, CapFile('cap-0006.pcapng', 18220544), ringTitle: 'PCAP')),
      'NETSHEET': () => r.sheet('open-net', () => showOpenNet(c, NetFinder.I.nets.values.first)),
      'CHATS': () async {
        await r.open('CHAT');
        await r.opens('chat-new', () => r.tap(r.key('chat-new')));
        final g = TalkChat.I.ordered.firstWhere((x) => x.group);
        await r.opens('chat-sheet', () => r.hold(r.key('chat-conv-${g.id}')));
        await r.word('North lot');
        await r.opens('chat-picture', () => r.tap(r.key('chat-pic')));
        await r.opens('chat-message', () => r.hold(find.descendant(of: find.byType(ChatThreadView), matching: find.text('North ridge'))));
      },
      'SDRSHEETS': () async {
        await r.open('SDR');
        boardSdr();
        await r.settle();
        await r.opens('sdr-shortcuts', () => r.word('SHORTCUTS'));
        await r.opens('sdr-options', () => r.word('OPTIONS'));
        await r.opens('sdr-tune', () => r.word('TUNE'), typed: true);
      },
      'FPVSHEETS': () async {
        await r.open('FPV');
        await r.opens('fpv-options', () => upright ? r.tap(find.byIcon(Ph.slidersHorizontal)) : r.word('OPTIONS'));
      },
      'SEARCHSHEET': () async {
        await r.open('FEED');
        await r.tap(r.key('car-search'));
        await r.t.enterText(find.byType(TextField).first, 'cam');
        await r.settle();
        await r.look('search-typed', typed: true);
        await r.opens('search-all', () => r.words(RegExp(r'^EVERYTHING \d+$')));
      },
      'PLAN': () async {
        await r.push(const FleetControlView());
        await r.opens('channel-plan', () => r.words(RegExp('channel plan', caseSensitive: false)));
      },
      'MTRADIO': () async {
        await r.push(const MeshtasticView());
        await r.opens('mt-radio', () async {
          await r.words(RegExp('find a radio', caseSensitive: false));
          await r.settle(80); // (the scan's six seconds)
        });
      },
      'MCPSHEETS': () async {
        await r.push(const McpSettingsView());
        await r.opens('mcp-model', () => r.word('Model'));
      },
      'CHIPS': () async {
        await r.open('FEED');
        for (final w in const ['SOURCE', 'RADIO', 'NODE', 'SORT', 'GROUP', 'CAUGHT BY']) {
          await r.opens('feed-${w.toLowerCase().replaceAll(' ', '-')}', () => r.word(w));
        }
      },
      'TXCHIPS': () async {
        await r.open('SDR');
        await r.word('TX');
        boardSiggen();
        await r.settle();
        await r.look('tx-wifi');
        for (final w in const ['WI-FI CH', 'BLE CH', 'PRESETS']) {
          await r.opens('tx-${w.toLowerCase().replaceAll(' ', '-')}', () => r.word(w));
        }
        boardSiggen('ble');
        await r.settle();
        await r.look('tx-ble');
        await r.opens('tx-channel', () => r.words(RegExp(r'^2402')));
        await r.word('RX');
      },
      'CHATPHOTO': () async {
        await r.open('CHAT');
        await r.t.runAsync(() async => boardPicture());
        await r.settle();
        await r.word('Fleet');
        await r.settle();
        await r.look('chat-photo');
        await r.opens('chat-photo-open', () => r.tap(find.descendant(of: find.byType(ChatThreadView), matching: find.byType(Image))));
        await r.push(ChatPhotoCropView(boardPhoto()));
        await r.look('chat-photo-crop');
      },
      'DRONEPART': () async {
        await r.push(const DeviceDetail(mac: _cam));
        await r.opens('part-of', () => r.word('ADD TO A DRONE'));
      },
      'NODEKEYS': () async {
        await r.push(const NodeDetail(id: 'A2C402'));
        await r.opens('node-hue', () => r.word('Color'));
        // its list still being read: what would change it waits
        await r.push(const NodeFiltersView(id: 'A2C402'));
        await r.look('node-sigs-reading');
        await r.word('SAME AS');
        await r.look('node-sigs-same-reading');
        await r.home();
        // read, some time ago
        App.I.usb!.store.filters['A2C402'] = [
          {'t': 'OUI', 'id': '0025DF', 'd': 'Axon'},
          {'t': 'SVC', 'id': 'FE6B', 'd': 'Axon body cam'},
          {'t': 'MFR', 'id': '004C:12', 'd': 'AirTag, away from its owner'},
        ];
        await r.push(const NodeFiltersView(id: 'A2C402'));
        await r.look('node-sigs');
        await r.word('SAME AS');
        await r.look('node-sigs-same');
        await r.opens('node-sigs-which', () => r.word('Another node'));
      },
      'MAPKEYS': () async {
        await r.open('MAP');
        await r.opens('map-save', () => r.tap(find.byIcon(Ph.downloadSimple)));
        final st = App.I.usb!.store, t0 = m.now - 7200;
        st.droneReports[st.droneHome(drone.mac)] = [
          for (final (go, n) in const [(0.0, 40), (1800.0, 25)])
            for (var i = 0; i < n; i++) {'ts': t0 + go + i * 10, 'node': townRecon, 'lat': la + i * 1e-4, 'lon': lo + i * 5e-5, 'alt': 120 + i, 'hagl': 60.0 + i, 'spd': 9.0, 'plat': la, 'plon': lo},
        ];
        // a drone's card, its past flights
        await r.opens('map-drone', () => r.words(RegExp('^${drone.label}')), then: () async {
          await r.words(RegExp('flights', caseSensitive: false));
          await r.look('map-flights');
        });
      },
      'MCPTIME': () async {
        await r.t.runAsync(boardMcp);
        await r.settle();
        await r.open('MCP');
        await r.word('REPORTS');
        await r.opens('mcp-time', () => r.word('DAILY'));
        await r.t.runAsync(boardMcpOff);
        await r.settle();
      },
      'ROTORROW': () async {
        boardRotor();
        RotorMic.I.dets.add(RotorDet(m.now - 300, m.now - 240, 182, 7, 21, lat: la, lon: lo));
        await r.open('DRONES');
        await r.word('ROTOR MIC');
        await r.settle();
        await r.look('rotor-heard');
        await r.opens('rotor-menu', () => r.hold(find.byType(RotorDetRow, skipOffstage: false)));
        await r.word('EVERYTHING');
      },
      'DETNODE': () async {
        await r.open('DETECT');
        await r.word('MAP');
        // (what the node itself caught, counted by its place: a pin of its own stands half over the count)
        final count = find.descendant(of: find.byType(DetectMap), matching: find.textContaining(RegExp(r'^\d+$')));
        await r.opens('det-node', () async {
          await r.t.tapAt(r.t.getRect(count.first).topRight + const Offset(1, -1));
          await r.settle();
        });
        await r.word('DETECTIONS');
      },
      'WDEXPORT': () async {
        final d = w.inScope().firstWhere((d) => d.kind == 'wifi');
        await r.sheet('wd-device-export', () => exportWdDeviceSheet(c, d));
        await r.opens(
          'wd-device-nodes',
          () async {
            unawaited(wardriveDeviceSheet(c, d));
            await r.settle();
            await r.word('ON');
          },
          cut: {'…'},
        );
      },
      'BOARDKEYS': () async {
        await r.push(const BoardView());
        await r.opens('board-key', () => r.word('Fleet key'));
      },
      'FOLLOWCHIPS': () async {
        await r.push(const SettingsView());
        await r.opens('follow-tell', () => r.tap(find.byType(PickChip<int>, skipOffstage: false)));
      },
      'BTPICK': () async {
        await r.push(const SettingsView());
        await r.opens('bt-boards', () async {
          await r.word('Board over Bluetooth');
          await r.settle(80);
        });
      },
    });
  });
}
