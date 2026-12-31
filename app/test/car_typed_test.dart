// Every box the app's pages have to type in, on a car's screen with the radio's keyboard up
// (car_harness.dart): the box is seen above it, whole, and nothing runs over in the half that is left.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/home_assistant.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/chat_info_view.dart';
import 'package:ouispy_mesh/views/home_assistant_view.dart';
import 'package:ouispy_mesh/views/mcp_settings_view.dart';
import 'package:ouispy_mesh/views/node_dets_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';
import 'package:ouispy_mesh/views/place_array_page.dart';
import 'package:ouispy_mesh/views/radar_array_view.dart';
import 'package:ouispy_mesh/views/talk_chat_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every box with the keyboard up', (r) async {
    Future<void> page(String name, Widget w) async {
      await r.push(w);
      await r.boxes('typed-$name');
    }

    await r.each({
      'SETTINGS': () async {
        await r.open('SETTINGS');
        await r.boxes('typed-settings');
      },
      'HOMEASSISTANT': () async {
        HomeAssistant.I.on = true; // (its boxes are there while it is on)
        await page('home-assistant', ReconPage(title: 'Settings', body: ListView(children: const [HomeAssistantSettings()])));
        HomeAssistant.I.on = false;
      },
      'MCPSET': () => page('mcp-settings', const McpSettingsView()),
      'NODEDETS': () async {
        for (var i = 0; i < NodeDetsView.filterFrom + 2; i++) {
          boardAlert(r.m); // (a search from that many on)
        }
        await page('node-dets', const NodeDetsView(id: townRecon));
      },
      'SIGADD': () async {
        await r.push(const NodeFiltersView(id: 'A2C402'));
        await r.word('ADD');
        await r.boxes('typed-sig-add');
      },
      'CHATINFO': () => page('chat-info', ChatInfoView(TalkChat.I.ordered.firstWhere((c) => c.group).id)),
      'NEWGROUP': () => page('chat-new-group', const ChatNewGroup()),
      'PLACEARRAY': () => page('place-array', const PlaceArrayPage()),
      'ARRAYEDIT': () => page('array-edit', const RadarArrayEditPage()),
      'SERIAL': () async {
        await r.open('SENSORS');
        await r.word('GROVE');
        Board.I.feed('SENSOR {"port":"uart","rx":8,"tx":9,"baud":115200,"unit":"UART"}');
        await r.settle(2);
        await r.boxes('typed-serial');
        boardGrove();
        await r.settle(2);
      },
    });
  });
}
