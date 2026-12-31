// The app on a car's screen before there is anything to show: no Recon in the radio's USB yet, then one
// just plugged in that has heard nothing. Every page of MENU's opens, says why it is empty, whole, and
// keeps its own keys: from each half of a page there is a way to the others.
import 'package:flutter_test/flutter_test.dart';

import 'car_harness.dart';

/// What each page has to switch between, in the order tried; the first is where it starts.
const _halves = {
  'DRONES': ['EVERYTHING', 'REMOTE ID', '5.8 GHZ FPV', 'ROTOR MIC'],
  'HUNT': ['DETECTIONS', 'WARDRIVE', 'PROBES'],
  'DETECT': ['DETECTIONS', 'MAP', 'SIGNATURES'],
  'WARDRIVE': ['HEARD NOW', 'EVERYTHING', 'PAST WARDRIVES', 'MAP'],
  'SDR': ['RX', 'TX'],
  'SENSORS': ['GROVE', 'MESH', 'BLUETOOTH'],
  'PCAP': ['PACKETS', 'PROBES'],
  'TALK': ['VOICE', 'CHAT'],
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('nothing plugged in, then a Recon that has heard nothing', bare: true, (r) async {
    for (final there in [false, true]) {
      final state = there ? 'new' : 'none';
      if (there) await r.plugIn();
      await r.each({
        for (final page in const ['DRIVE', 'MAP', 'DRONES', 'HUNT', 'DETECT', 'FEED', 'WARDRIVE', 'FREEDRIVER', 'FPV', 'SDR', 'SENSORS', 'PCAP', 'PROBES', 'TALK', 'CHAT', 'FLEET', 'ALERTS', 'SETTINGS'])
          page: () async {
            await r.open(page);
            final halves = !there && page == 'PCAP'
                ? const <String>[] // (no board, no capture: said on the whole page)
                : upright && page == 'WARDRIVE'
                ? const ['HEARD NOW', 'EVERYTHING'] // (its map first, the rest under it)
                : _halves[page] ?? const <String>[];
            if (halves.isEmpty) return r.look('$state-${page.toLowerCase()}');
            for (final h in halves) {
              // a key of the page's own a finger can reach, wherever it was left
              final key = r.on(find.text(h)).hitTestable();
              if (key.evaluate().isEmpty && !upright) {
                r.bad.add('$state $page: no way to $h');
                continue;
              }
              await r.tap(find.text(h));
              await r.settle(there && h == 'TX' ? 60 : 2); // (a Recon that does not answer: the page says so after 4 s)
              await r.look('$state-${page.toLowerCase()}-${h.toLowerCase().replaceAll(RegExp('[ .]+'), '-')}');
            }
            await r.tap(find.text(halves.first));
          },
      });
    }
  });
}
