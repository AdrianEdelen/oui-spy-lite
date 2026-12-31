// Sensors > BLUETOOTH: the devices the app links to by itself over Bluetooth, from this phone or
// computer, with or without a board. A list, one row for each kind: what it is, how it stands, and
// what it reads now; a tap opens its own page. Never a view the tab opens straight into (the user:
// "radiacode needs to be an option in sensors, not just goes directly to it in the app, we will
// have others listed too"; "so in bluetooth, we will have radiacode 110 and Dronescout"). The
// Radiacode 110 radiation detector (radiacode_view.dart) and the DroneScout ds110 Remote ID bridge
// (dronescout_view.dart).
import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../data/dronescout.dart';
import '../data/radiacode.dart';
import '../theme.dart';
import 'dronescout_view.dart';
import 'radiacode_view.dart';

class BluetoothSensorsPane extends StatefulWidget {
  const BluetoothSensorsPane({super.key});
  @override
  State<BluetoothSensorsPane> createState() => _BluetoothSensorsPaneState();
}

class _BluetoothSensorsPaneState extends State<BluetoothSensorsPane> {
  @override
  void initState() {
    super.initState();
    // the remembered detector is linked as the tab opens, as it was when the tab was its screen:
    // its reading on its row, and on its page the moment that opens; the bridge listened for as it
    // was left
    Radiacode.I.open();
    DroneScout.I.open();
  }

  @override
  Widget build(BuildContext context) {
    // heights counted in text lines, larger text fewer: a short pane (a small phone, large text)
    // shows the rows with less on them and no head, never a list to scroll for two devices
    final line = 18 * MediaQuery.textScalerOf(context).scale(14) / 14;
    return LayoutBuilder(
      builder: (context, box) {
        final lines = box.maxHeight / line;
        final head = lines >= 11, about = lines >= 15, now = lines >= 8, foot = lines >= 18;
        return ListView(
          padding: EdgeInsets.only(top: head ? 0 : 10, bottom: 16),
          children: [
            Group(
              title: head ? 'Bluetooth sensors' : null,
              icon: Ph.bluetooth,
              children: [RadiacodeRow(about: about, now: now), DroneScoutRow(about: about, now: now)],
            ),
            if (foot)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 0, 20, 0),
                child: Text('Each works with $thisMachine itself, with a board or without one.', style: T.meta),
              ),
          ],
        );
      },
    );
  }
}
