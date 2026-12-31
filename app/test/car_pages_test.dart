// Every page of the app on a car's screen, opened as a driver opens it, by MENU's keys, at the sizes
// car radios have, with what a Recon on the radio's USB says in each (car_harness.dart): nothing runs
// over, nothing is cut short, the keys stand in the same places.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/theme.dart' show Ph;

import 'car_board.dart';
import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest("every page by MENU's keys", drive: (r) async {
    if (want('DRIVE')) await r.look('drive');
    if (want('STYLE')) {
      await r.tap(r.key('car-style'));
      await r.look('drive-style');
      await r.tap(r.key('car-layers-back'));
    }
    if (want('MENU')) {
      await r.menu();
      await r.look('menu');
    }
  }, (r) async {
    Future<void> page(String key, String name) async {
      await r.open(key);
      await r.look(name);
    }

    await r.each({
      'MAP': () => page('MAP', 'map'),
      'DRONES': () async {
        await page('DRONES', 'drones');
        await r.tap(find.text('DJI Mavic 3'));
        await r.look('drone');
      },
      'HUNT': () async {
        await page('HUNT', 'hunt');
        await r.t.runAsync(boardHunt);
        await r.settle();
        await r.look('hunt-on');
      },
      'DETECT': () async {
        await page('DETECT', 'detect');
        await r.tap(find.text('Axon body cam'));
        await r.look('device');
        await r.back();
        await r.tap(find.text('MAP'));
        await r.look('detect-map');
      },
      'FEED': () => page('FEED', 'feed'),
      'WARDRIVE': () => page('WARDRIVE', 'wardrive'),
      'FREEDRIVER': () async {
        await page('FREEDRIVER', 'freedriver');
        final title = r.t.getRect(find.text('FREEDRIVER'));
        final caption = r.t.getRect(find.text('Drive Slow Homie'));
        expect(caption.left, greaterThan(title.right));
        expect(caption.center.dy, closeTo(title.center.dy, 1));
        await r.look('freedriver-check', say: boardNetCheck);
      },
      'FPV': () async {
        await r.open('FPV');
        await r.look('fpv', say: boardFpv);
      },
      'SDR': () async {
        await r.open('SDR');
        boardSdr();
        await r.settle();
        await r.look('sdr');
      },
      'SENSORS': () async {
        await r.open('SENSORS');
        await r.look('sensors', say: boardGrove);
        await r.tap(find.text('MESH'));
        await r.look('sensors-mesh');
        await r.tap(find.text('BLUETOOTH'));
        await r.look('sensors-bt', say: boardRadiacode);
      },
      'PCAP': () => page('PCAP', 'pcap'),
      'PROBES': () => page('PROBES', 'probes'),
      'TALK': () => page('TALK', 'talk'),
      'CHAT': () => page('CHAT', 'chat'),
      'FLEET': () async {
        await page('FLEET', 'fleet');
        await r.tap(find.text('Rover'));
        await r.look('node');
      },
      'ALERTS': () => page('ALERTS', 'alerts'),
      'SETTINGS': () => page('SETTINGS', 'settings'),
      'MCP': () async {
        await r.t.runAsync(boardMcp);
        await r.settle();
        await page('MCP', 'mcp-ask');
        await r.typing('mcp-ask-typed', find.byType(TextField));
        await r.word('REPORTS');
        await r.look('mcp-reports');
        await r.word('INTEL');
        await r.look('mcp-intel');
        await r.word('ASK');
        await r.tap(find.byIcon(Ph.broom, skipOffstage: false));
        await r.look('mcp-new');
        await r.menu();
        await r.look('mcp-menu'); // (a key more than the others')
        await r.t.runAsync(boardMcpOff);
        await r.settle();
      },
    });
  });
}
