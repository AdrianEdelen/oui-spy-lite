// The pages behind the pages, on a car's screen (car_harness.dart): what a device, a drone, a node, a
// sensor, a wardrive, a conversation opens, the maps' own pages, the full-screen views, Settings' pages.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/cap_files.dart';
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/chat_info_view.dart';
import 'package:ouispy_mesh/views/console_view.dart';
import 'package:ouispy_mesh/views/credits.dart';
import 'package:ouispy_mesh/views/dronescout_view.dart';
import 'package:ouispy_mesh/views/firmware_view.dart';
import 'package:ouispy_mesh/views/fleet_control_view.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fpv_detail.dart';
import 'package:ouispy_mesh/views/map_maker_view.dart';
import 'package:ouispy_mesh/views/mcp_settings_view.dart';
import 'package:ouispy_mesh/views/mesh_sensor_page.dart';
import 'package:ouispy_mesh/views/mesh_status_view.dart';
import 'package:ouispy_mesh/views/meshtastic_view.dart';
import 'package:ouispy_mesh/views/metrics_view.dart';
import 'package:ouispy_mesh/views/node_dets_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';
import 'package:ouispy_mesh/views/place_node_page.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/radar_array_view.dart';
import 'package:ouispy_mesh/views/radiacode_view.dart';
import 'package:ouispy_mesh/views/saved_maps_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:ouispy_mesh/views/sound_view.dart';
import 'package:ouispy_mesh/views/talk_chat_view.dart';
import 'package:ouispy_mesh/views/tri_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';
import 'fpv_fixtures.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the pages behind the pages', (r) async {
    Future<void> page(String name, Widget w, {void Function()? say}) async {
      await r.push(w);
      await r.look(name, say: say);
    }

    final (lat, lon) = townAt(0, 0);
    await r.each({
      'LAYERS': () async {
        await r.open('DRIVE');
        await r.tap(r.key('car-layers'));
        await r.look('layers');
      },
      'SEARCH': () async {
        CarNav.search(r.shell);
        await r.settle();
        searchQuery.value = 'cam';
        await r.settle();
        await r.look('search');
        searchQuery.value = '';
        pocketSearch.value = false;
      },
      'SIGNATURES': () async {
        await r.open('DETECT');
        await r.word('SIGNATURES');
        await r.look('signatures');
      },
      'WDALL': () async {
        await r.open('WARDRIVE');
        await r.word('EVERYTHING');
        await r.look('wardrive-all');
        if (upright) return; // (one page: its map first, the past wardrives under it)
        await r.tap(find.textContaining('PAST WARDRIVES'));
        await r.look('wardrive-past');
        await r.word('MAP');
        await r.look('wardrive-map');
      },
      'FIND': () async {
        await r.t.runAsync(boardHunt);
        await page('find', const ProximityView(mac: '02:7A:62:0C:44:19', title: 'Axon body cam'));
      },
      'HUNTMAP': () async {
        await r.t.runAsync(boardHunt);
        await page('huntmap', const FoxHuntMapPage(mac: '02:7A:62:0C:44:19', title: 'Axon body cam'));
      },
      'TX': () async {
        await r.open('SDR');
        await r.word('TX');
        await r.look('sdr-tx');
        await r.word('RX');
      },
      'SDRFULL': () async {
        await r.open('SDR');
        await r.word('RX');
        boardSdr();
        await r.settle();
        await r.full();
        await r.look('sdr-full');
      },
      'FPVFULL': () async {
        await r.open('FPV');
        await r.t.runAsync(boardFpv);
        await r.settle(2);
        await r.full();
        await r.look('fpv-full', say: boardFpv);
      },
      'FPVDET': () => page('fpv-det', FpvDetail(channel: fpvCh('A1'))),
      for (final u in const ['thermal', 'env', 'synth'])
        u.toUpperCase(): () async {
          await r.open('SENSORS');
          await r.word('GROVE');
          await r.look('sensors-$u', say: () => boardGrove(u));
        },
      'SENSEMAX': () async {
        await r.open('SENSORS');
        await r.word('GROVE');
        boardGrove();
        await r.settle(2);
        await r.tap(r.key('senseMax'));
        await r.look('sense-max', say: boardGrove);
      },
      'MESHSENSOR': () => page('mesh-sensor', const MeshSensorPage(node: 'A2C404'), say: () => boardMeshSensor(r.m)),
      'ARRAYEDIT': () => page('array-edit', const RadarArrayEditPage(index: 0)),
      'RADIACODE': () async {
        await page('radiacode', const ReconPage(title: 'Bluetooth sensor', body: RadiacodePane()), say: boardRadiacode);
        await r.word('SPECTRUM');
        await r.look('radiacode-spectrum', say: boardRadiacode);
        await r.tap(find.descendant(of: find.byType(RadiacodePane), matching: find.text('SETTINGS')));
        await r.look('radiacode-settings', say: boardRadiacode);
        await r.tap(find.descendant(of: find.byType(RadiacodePane), matching: find.text('LIVE')));
      },
      'DRONESCOUT': () async {
        await page('dronescout', const ReconPage(title: 'Bluetooth sensor', body: DroneScoutPane()));
        await r.look('dronescout-on', say: () => boardDroneScout(r.m.drones.keys.first));
        DroneScout.reset();
      },
      'PCAPFILES': () async {
        await r.open('PCAP');
        await r.to(find.byType(CapFileRow, skipOffstage: false));
        await r.look('pcap-files');
      },
      'NEWGROUP': () => page('chat-new-group', const ChatNewGroup()),
      'CHATINFO': () => page('chat-info', ChatInfoView(TalkChat.I.ordered.firstWhere((c) => c.group).id)),
      'CHATDM': () async {
        await r.open('CHAT');
        await r.word('North ridge');
        await r.look('chat-dm');
        final box = r.key('chat-text');
        await r.typing('chat-typed', box);
        // an alert meanwhile: none over the page while it is typed into, then clear of the box
        await r.typing(
          'chat-typed-alert',
          box,
          then: () async {
            boardAlert(r.m);
            await r.settle(4);
            expect(r.key('car-alert'), findsNothing);
          },
        );
        expect(r.t.getRect(r.key('car-alert').hitTestable()).bottom, lessThan(r.t.getRect(r.on(box).first).top), reason: 'the box is free');
        await r.look('chat-alert');
        await r.tap(r.key('car-alert-off'));
        await r.tap(r.key('chat-emoji'));
        await r.settle(10);
        await r.look('chat-emoji');
        await r.tap(find.descendant(of: r.key('chat-emoji-panel'), matching: find.byIcon(Icons.search)));
        final look = find.descendant(of: r.key('chat-emoji-panel'), matching: find.byType(TextField));
        await r.t.enterText(look, 'car');
        await r.settle(10);
        await r.look('chat-emoji-search', typed: true);
        await r.tap(find.descendant(of: r.key('chat-emoji-panel'), matching: find.byIcon(Icons.arrow_back)));
        await r.settle(10);
        await r.tap(r.key('chat-emoji'));
        FocusManager.instance.primaryFocus?.unfocus();
        await r.settle();
      },
      'CONTROL': () => page('fleet-control', const FleetControlView()),
      'MESH': () => page('fleet-mesh', const MeshStatusView()),
      'FIRMWARE': () => page('fleet-firmware', const FirmwareView()),
      'METRICS': () => page('fleet-metrics', const MetricsView()),
      'BOARD': () => page('fleet-board', const BoardView()),
      'CONSOLE': () async {
        await page('fleet-console', const ConsoleView());
        await r.typing('console-typed', find.byType(TextField).last);
        await r.typing('console-filter', find.byType(TextField).first);
      },
      'NODESIGS': () async {
        // its list as it was read off the node
        final st = App.I.usb!.store;
        st.filters['A2C402'] = [
          {'t': 'MFR', 'id': '004C:121910/FFFF18', 'd': 'AirTag'},
          {'t': 'OUI', 'id': '0025DF', 'd': 'Axon body camera'},
          {'t': 'NAME', 'id': 'PlateCam', 'd': 'Plate camera'},
          {'t': 'UUID', 'id': 'FD5A', 'd': 'Samsung SmartTag'},
          {'t': 'PROBE', 'id': 'A2C409', 'd': 'Falcon camera'},
        ];
        await page('node-signatures', const NodeFiltersView(id: 'A2C402'));
        for (final (word, name) in const [('PRESETS', 'presets'), ('ADD', 'add'), ('SAME AS', 'same')]) {
          await r.word(word);
          await r.look('node-signatures-$name');
        }
      },
      'NODEDETS': () => page('node-detections', const NodeDetsView(id: townRecon)),
      'PLACE': () => page('node-place', const PlaceNodePage(node: 'A2C402')),
      'TRI': () => page('tri', const TriView()),
      'MCP': () => page('mcp-settings', const McpSettingsView()),
      'SOUND': () => page('sound', const SoundView()),
      'MESHTASTIC': () => page('meshtastic', const MeshtasticView()),
      'CREDITS': () => page('credits', const CreditsView()),
      'MAPMAKER': () => page('map-maker', MapMakerView(at: LatLng(lat, lon), zoom: 14)),
      'SAVEDMAPS': () => page('saved-maps', const SavedMapsView()),
    });
  });
}
