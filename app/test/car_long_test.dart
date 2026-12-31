// The app's long pages on a car's screen (car_harness.dart), gone down to their ends a screen at a time:
// nothing cut short or run over further down either.
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/credits.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:ouispy_mesh/views/firmware_view.dart';
import 'package:ouispy_mesh/views/fleet_control_view.dart';
import 'package:ouispy_mesh/views/fleet_view.dart';
import 'package:ouispy_mesh/views/mcp_settings_view.dart';
import 'package:ouispy_mesh/views/mesh_sensor_page.dart';
import 'package:ouispy_mesh/views/mesh_status_view.dart';
import 'package:ouispy_mesh/views/meshtastic_view.dart';
import 'package:ouispy_mesh/views/metrics_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';
import 'package:ouispy_mesh/views/saved_maps_view.dart';
import 'package:ouispy_mesh/views/sound_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every long page to its end', (r) async {
    Future<void> tab(String key) async {
      await r.open(key);
      await r.down('long-${key.toLowerCase()}');
    }

    Future<void> page(String name, Widget w, {Set<String> cut = const {}}) async {
      await r.push(w);
      await r.down('long-$name', cut: cut);
    }

    await r.each({
      'SETTINGS': () => tab('SETTINGS'),
      'SENSORS': () async {
        await r.open('SENSORS');
        boardGrove();
        await r.settle(2);
        await r.down('long-sensors');
      },
      for (final key in const ['WARDRIVE', 'HUNT', 'DETECT', 'DRONES', 'FEED', 'FPV', 'SDR', 'TALK', 'PCAP', 'PROBES', 'FLEET', 'ALERTS', 'FREEDRIVER']) key: () => tab(key),
      'DEVICE': () => page('device', const DeviceDetail(mac: '02:7A:62:0C:44:19')),
      'DRONE': () => page('drone', DroneDetail(mac: r.m.drones.keys.first)),
      'NODE': () => page('node', const NodeDetail(id: 'A2C402')),
      'RECON': () => page('recon', const NodeDetail(id: townRecon)),
      'SIGS': () => page('node-signatures', const NodeFiltersView(id: 'A2C402')),
      'BOARD': () => page('board', const BoardView(), cut: {'{"'}), // (what it says, word for word: no words to break between)
      'CONTROL': () => page('control', const FleetControlView()),
      'MESH': () => page('mesh', const MeshStatusView()),
      'FIRMWARE': () => page('firmware', const FirmwareView()),
      'METRICS': () => page('metrics', const MetricsView()),
      'MESHSENSOR': () => page('mesh-sensor', const MeshSensorPage(node: 'A2C404')),
      'MCPSET': () => page('mcp-settings', const McpSettingsView()),
      'SOUND': () => page('sound', const SoundView()),
      'MESHTASTIC': () => page('meshtastic', const MeshtasticView()),
      'SAVEDMAPS': () => page('saved-maps', const SavedMapsView()),
      'CREDITS': () => page('credits', const CreditsView()),
    });
  });
}
