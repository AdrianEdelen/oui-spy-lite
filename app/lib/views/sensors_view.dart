// The Sensors tab: three views picked at its top.
//   GROVE  the Recon's Grove port: the sensor unit plugged into it and its readings, live. The
//          Recon's C5 finds the unit by itself (M5Stack or Seeed I2C units, either wiring) and
//          reads it every couple of seconds; the lines come here over Bluetooth (SENSOR {...}).
//          A board with no C5 (an OUI SPY) has no Grove port: GROVE is greyed out there.
//          A serial unit on the port (M5Stack's Unit C6L running Meshtastic's serial module in
//          TEXTMSG mode, above all) is its messages and ours instead, newest at the bottom, and a
//          line to send (the Recon's `grove send`: the unit sends it to its mesh).
//          M5Stack's Unit Synth and Unit MIDI are keys, drum pads and their sound, played from here
//          as from the Recon (grove_midi.dart).
//          The radar kit (Seeed's MR60BHA2, grove_radar.dart) is the motion tracker first
//          (motion_tracker.dart), with its sound, then what the mesh radars show: someone there,
//          heart rate, breathing, distance, people, light. It makes no alert or notification.
//   MESH   the fleet's mesh sensors, a row each opening its own page, and the people they caught
//          (mesh_sensors_view.dart), through any board.
//   BLUETOOTH  the devices linked to the phone or computer itself, with or without a board, a row
//          each opening its own page (bt_sensors_view.dart): the Radiacode 110 radiation detector.
//   USB    the sensors on the phone's or computer's own USB port (usb_sensors_view.dart): a LiDAR.
//          Greyed out on an iPhone (iOS lets no app open a USB serial port).
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:url_launcher/url_launcher.dart';

import '../data/blue_modes.dart';
import '../data/grove_radar.dart';
import '../data/steady.dart';
import '../data/temp_unit.dart' show tempFahrenheit;
import '../data/usb_link.dart' show boardLinks, usbHere;
import '../icons.dart';
import '../main.dart';
import '../theme.dart';
import 'bt_sensors_view.dart';
import 'feed_view.dart';
import 'grove_units.dart';
import 'mesh_sensors_view.dart';
import 'motion_tracker.dart';
import 'sense_max.dart';
import 'shown.dart';
import 'usb_sensors_view.dart';
import '../data/desk.dart' show thisMachine;

/// Which is on view: 0 GROVE, 1 MESH, 2 BLUETOOTH, 3 USB.
final sensorsTab = ValueNotifier<int>(0);

class SensorsView extends StatelessWidget {
  const SensorsView({super.key});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([sensorsTab, C5Gate.I]),
    builder: (context, _) {
      // no Grove port on this board: GROVE greyed out (never hidden), MESH in its place
      final grove = C5Gate.I.value;
      final usb = usbHere;
      final tab = !grove && sensorsTab.value == 0 ? 1 : (!usb && sensorsTab.value == 3 ? 1 : sensorsTab.value);
      final pick = Seg<int>(
        items: const [(0, 'Grove'), (1, 'Mesh'), (2, 'Bluetooth'), (3, 'USB')],
        value: tab,
        off: {if (!grove) 0, if (!usb) 3},
        onChanged: (v) => sensorsTab.value = v,
      );
      // a car's low, wide screen: it stands at the top of the column beside each
      if (CarSplit.of(context)) {
        return switch (tab) {
          0 => GroveView(lead: [pick]),
          1 => CarSplit(side: [pick], child: const MeshSensorsPane()),
          3 => CarSplit(side: [pick], child: const UsbSensorsPane()),
          _ => CarSplit(side: [pick], child: const BluetoothSensorsPane()),
        };
      }
      return Column(
        children: [
          Padding(padding: const EdgeInsets.fromLTRB(16, 10, 16, 0), child: pick),
          Expanded(
            child: switch (tab) {
              0 => const GroveView(),
              1 => const MeshSensorsPane(),
              3 => const UsbSensorsPane(),
              _ => const BluetoothSensorsPane(),
            },
          ),
        ],
      );
    },
  );
}

/// A reading as shown: label, number, unit (and the chip it came from).
class SensorValue {
  const SensorValue(this.key, this.label, this.value, this.unit, this.chip, {this.swatch});
  final String key, label, value, unit, chip;
  final Color? swatch;
}

const _labels = <String, (String, String, int)>{
  // key: label, unit, decimals
  't': ('Temperature', '°C', 1),
  'h': ('Humidity', '%', 0),
  'p': ('Pressure', 'hPa', 1),
  'co2': ('CO2', 'ppm', 0),
  'eco2': ('eCO2', 'ppm', 0),
  'tvoc': ('TVOC', 'ppb', 0),
  'lux': ('Light', 'lx', 0),
  'obj': ('Object', '°C', 1),
  'amb': ('Ambient', '°C', 1),
  'hdg': ('Heading', '°', 0),
  'ax': ('Accel X', 'g', 2),
  'ay': ('Accel Y', 'g', 2),
  'az': ('Accel Z', 'g', 2),
  'mm': ('Distance', 'mm', 0),
  'jx': ('Stick X', '', 0),
  'jy': ('Stick Y', '', 0),
  'btn': ('Button', '', 0),
  'v': ('Voltage', 'V', 3),
  'i': ('Current', 'A', 3),
  'adc': ('ADC', '', 0),
  'tmax': ('Hottest', '°C', 1),
  'tmin': ('Coldest', '°C', 1),
  'tc': ('Center', '°C', 1),
  'wt': ('Weight', 'g', 1),
  'tp': ('Probe', '°C', 1),
  'pres': ('Presence', '', 0),
  'mot': ('Motion', '', 0),
  'pm1': ('PM1.0', 'µg/m³', 0),
  'pm25': ('PM2.5', 'µg/m³', 0),
  'pm10': ('PM10', 'µg/m³', 0),
  'vo': ('Output', 'V', 2),
  'vo2': ('Output 2', 'V', 2),
  's1': ('Servo 1', '°', 0),
  's2': ('Servo 2', '°', 0),
  's3': ('Servo 3', '°', 0),
  's4': ('Servo 4', '°', 0),
  's5': ('Servo 5', '°', 0),
  's6': ('Servo 6', '°', 0),
  's7': ('Servo 7', '°', 0),
  's8': ('Servo 8', '°', 0),
  'rpm': ('Speed', 'rpm', 0),
  'pos': ('Position', '°', 1),
  'vin': ('Supply', 'V', 1),
  'on': ('Motor', '', 0),
};

/// Readings that are text as they come: the RTC unit's clock ("NOT SET" until it is).
const _textLabels = <String, String>{'time': 'Time', 'date': 'Date', 'sn': 'Serial number', 'mode': 'Mode', 'cmd': 'Heard', 'txt': 'Shows'};

/// The readings of every chip, one per kind: a kind two chips both report (the ENV units'
/// temperature, from the humidity chip and the pressure chip) is shown once, from the chip
/// that has it first in the unit's list.
List<SensorValue> sensorValues(SensorPort s, {int ch = -1, Set<String> skip = const {}}) {
  final out = <SensorValue>[];
  final seen = <String>{...skip};
  final order = (ch < 0 ? s.list : s.hubLists[ch]).split(',').map((e) => e.split('@').first).toList();
  final chips = s.chipsOn(ch).toList()
    ..sort((a, b) {
      final ia = order.indexOf(a.chip), ib = order.indexOf(b.chip);
      return (ia < 0 ? 99 : ia).compareTo(ib < 0 ? 99 : ib);
    });
  for (final c in chips) {
    for (final e in c.vals.entries) {
      if (seen.contains(e.key)) continue;
      if (e.key == 'rgb') {
        final hex = '${e.value}';
        final v = int.tryParse(hex, radix: 16);
        seen.add('rgb');
        out.add(SensorValue('rgb', 'Color', '#$hex', '', c.chip, swatch: v == null ? null : Color(0xFF000000 | v)));
        continue;
      }
      final tl = _textLabels[e.key];
      if (tl != null) {
        seen.add(e.key);
        out.add(SensorValue(e.key, tl, '${e.value}', '', c.chip));
        continue;
      }
      final l = _labels[e.key];
      if (l == null || e.value is! num) continue;
      seen.add(e.key);
      final g = groveValue(e.key, e.value as num);
      out.add(SensorValue(e.key, l.$1, g?.$1 ?? (e.value as num).toStringAsFixed(l.$3), g?.$2 ?? l.$2, c.chip));
    }
  }
  return out;
}

/// What the GROVE view is drawn from: the board's lines, and °F or °C (data/temp_unit.dart).
final _groveShown = Listenable.merge([Board.I, tempFahrenheit]);

/// The Recon's Grove port (the GROVE view).
class GroveView extends StatelessWidget {
  const GroveView({super.key, this.lead = const []});

  /// What stands at the top of the column on a car's low, wide screen (Grove | Mesh | Bluetooth).
  final List<Widget> lead;

  @override
  Widget build(BuildContext context) {
    // a car's screen: [w] beside the column, with what else belongs in it
    final car = CarSplit.of(context);
    Widget split(Widget w, [List<Widget> more = const []]) => car ? CarSplit(side: [...lead, ...more], child: w) : w;
    if (App.I.board == null) {
      return split(
        linkEmpty(
          context,
          'No Recon on $thisMachine',
          'Connect the Recon over $boardLinks: a sensor unit on its Grove port shows up here by itself.',
          art: artFor('sensors'), // the owl, Sensors' mark
        ),
      );
    }
    return ShownBuilder(
      listenable: _groveShown,
      builder: (context, _) {
        final s = Board.I.ctl.sensors;
        final r = s.radar;
        if (r != null) return GroveRadarView(r, port: _port(s), lead: lead);
        if (!s.heard || s.unit.isEmpty) return split(_empty(s, car: car), [if (s.heard && !car) GrovePortMode(s)]); // (a car's screen: the port on AUTO, no picking)
        // (these lay themselves out on a car's screen: what goes with them is in the column too)
        if (s.camOn) return GroveCamView(s, port: _port(s), lead: lead);
        if (s.midi) return GroveMidiView(s, lead: lead);
        if (s.serial && !s.serialReads) return GroveSerialView(s, lead: lead);
        // a unit with nothing the C5 reads (an EEPROM, ENV PRO): named only, once its first
        // readings would have come
        final named = timeNow().difference(s.unitAt) > const Duration(seconds: 15);
        final hubbed = [for (var ch = 0; ch < SensorPort.hubChs; ch++) if (s.hubUnits[ch].isNotEmpty) ch];
        final list = ListView(
          padding: const EdgeInsets.only(bottom: 16),
          children: [
            SectionHead(s.unit, mark: 'sensors', trailing: const Tag('LIVE', color: C.green)),
            if (s.hub) ...[
              // M5Stack's PaHub: each channel's unit on its own, as if it were on the port
              if (hubbed.isEmpty)
                const Panel(child: Text('No unit on its channels yet: plug one into any of its six.', style: T.body)),
              for (final ch in hubbed) ...[
                SectionHead('Channel $ch: ${s.hubUnits[ch]}', icon: Ph.plugs),
                ..._unit(s, s.hubUnits[ch], ch, named),
              ],
              if (s.chipsOn(-1).any((c) => c.vals.isNotEmpty)) ...[
                const SectionHead('On the port beside it', icon: Ph.plug),
                ..._unit(s, '', -1, named),
              ],
            ] else
              ..._unit(s, s.unit, -1, named),
            if (!car) ...[const SectionHead('On the port', icon: Ph.plug), _port(s)],
          ],
        );
        return split(list, [_port(s)]);
      },
    );
  }

  /// A unit's own panel (a thermal camera's picture, a distance, a weight ...), then its other
  /// readings as tiles.
  List<Widget> _unit(SensorPort s, String unit, int ch, bool named) {
    final panel = groveUnitPanel(s, unit, ch);
    final vals = sensorValues(s, ch: ch, skip: groveUnitKeys(unit));
    return [
      ?panel,
      if (vals.isNotEmpty)
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 12),
          child: LayoutBuilder(
            builder: (context, box) {
              final w = (box.maxWidth - 8) / 2;
              return Wrap(
                spacing: 0,
                runSpacing: 0,
                children: [for (final v in vals) SizedBox(width: w + 4, child: _tile(v))],
              );
            },
          ),
        )
      else if (panel == null)
        Panel(
          child: Text(
            named ? 'Named only: the Recon knows this unit by its chips, and takes no readings from it.' : 'Reading...',
            style: T.body,
          ),
        ),
    ];
  }

  /// The chips on the port, every one the unit has (named only, or read), when each was last
  /// read, and the wiring.
  Widget _port(SensorPort s) {
    final never = DateTime.fromMillisecondsSinceEpoch(0);
    final rows = <(String, int, DateTime)>[];
    final listed = <String>{};
    for (final e in s.list.split(',')) {
      final p = e.split('@');
      if (p.length != 2 || p[0].isEmpty) continue;
      final a = int.tryParse(p[1], radix: 16) ?? 0;
      listed.add('${p[0]}@$a');
      rows.add((p[0], a, s.chips['${p[0]}@$a']?.at ?? never));
    }
    for (final e in s.chips.entries) {
      final c = e.value;
      if (!listed.contains(e.key)) rows.add((c.ch >= 0 ? '${c.chip} (ch ${c.ch})' : c.chip, c.addr, c.at));
    }
    return Panel(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          for (final (chip, addr, at) in rows)
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 3),
              child: Row(
                children: [
                  // (in a car's narrow column its address goes under a long name, which never breaks in two)
                  Expanded(
                    child: Wrap(
                      spacing: 8,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(chip.toUpperCase(), style: T.row)),
                        Text('0x${addr.toRadixString(16).padLeft(2, '0').toUpperCase()}', style: T.code),
                      ],
                    ),
                  ),
                  const SizedBox(width: 8),
                  Text(_ago(at), style: T.meta),
                ],
              ),
            ),
          const SizedBox(height: 6),
          Text(groveWiring(s), style: T.meta),
        ],
      ),
    );
  }

  Widget _tile(SensorValue v) => Panel(
    margin: const EdgeInsets.all(4),
    padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(v.label.toUpperCase(), style: T.label),
        const SizedBox(height: 6),
        Row(
          crossAxisAlignment: CrossAxisAlignment.baseline,
          textBaseline: TextBaseline.alphabetic,
          children: [
            if (v.swatch != null) ...[
              Container(width: 18, height: 18, decoration: BoxDecoration(color: v.swatch, borderRadius: BorderRadius.circular(3))),
              const SizedBox(width: 8),
            ],
            Flexible(child: Text(v.value, style: T.num, overflow: TextOverflow.ellipsis)),
            if (v.unit.isNotEmpty) ...[const SizedBox(width: 4), Text(v.unit, style: T.meta)],
          ],
        ),
      ],
    ),
  );

  Widget _empty(SensorPort s, {bool car = false}) => ListView(
    padding: const EdgeInsets.only(bottom: 16),
    children: [
      SectionHead('Grove port', icon: Ph.plug, trailing: Tag(s.heard ? 'NOTHING PLUGGED IN' : 'LOOKING', color: s.heard ? C.silk : C.amber)),
      Panel(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(s.heard ? 'No sensor on the Grove port' : 'Waiting for the Recon', style: T.h2),
            const SizedBox(height: 8),
            Text(
              s.heard
                  ? 'Plug an M5Stack or Seeed unit into the Recon\'s Grove port: it is found by itself, either wiring, and its readings show up here.'
                  : 'The Recon\'s C5 reads the Grove port while it scans (not during FPV video).',
              style: T.body,
            ),
            const SizedBox(height: 12),
            const Text('Which units work is listed on GitHub:', style: T.meta),
            const SizedBox(height: 4),
            Builder(
              builder: (context) => InkWell(
                onTap: () => launchUrl(Uri.parse(groveUnitsUrl), mode: LaunchMode.externalApplication),
                child: Text('github.com/colonelpanichacks/oui-spy-recon', style: T.meta.copyWith(color: C.accent)),
              ),
            ),
          ],
        ),
      ),
      if (s.heard && !car) GrovePortMode(s),
    ],
  );

  static String _ago(DateTime t) {
    final d = timeNow().difference(t);
    if (t.millisecondsSinceEpoch == 0) return 'named only';
    if (d.inSeconds < 5) return 'now';
    if (d.inMinutes < 1) return '${d.inSeconds} s ago';
    return '${d.inMinutes} min ago';
  }
}

/// The radar kit on the Grove port: its motion tracker first, as wide as the view, then what it
/// reads as the mesh radars show it, then the port ([port]).
class GroveRadarView extends StatefulWidget {
  const GroveRadarView(this.radar, {super.key, required this.port, this.lead = const []});
  final GroveRadar radar;
  final Widget port;

  /// What stands at the top of the column on a car's low, wide screen.
  final List<Widget> lead;
  @override
  State<GroveRadarView> createState() => _GroveRadarViewState();
}

class _GroveRadarViewState extends State<GroveRadarView> {
  Timer? _tick;
  bool _shown = true;

  @override
  void initState() {
    super.initState();
    // its readings' age moves on while none comes
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted && _shown) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final r = widget.radar, now = Board.I.now;
    final Tag state;
    if (r.last == 0) {
      state = const Tag('Waiting', color: C.amber);
    } else if (r.freshAt(now)) {
      state = const Tag('Live', color: C.green);
    } else {
      state = Tag('No reading ${senseAgo(now - r.last)}', color: C.amber);
    }
    final vr = r.vitalsRange;
    final car = CarSplit.of(context);
    final head = SectionHead(
      groveRadarUnit,
      icon: senseIcon,
      top: car ? 8 : 20,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          state,
          const SizedBox(width: 10),
          SenseMaxButton(
            () => openSenseMax(
              context,
              get: () => Board.I.ctl.sensors.radar,
              listen: Board.I,
              clock: () => Board.I.now,
              title: groveRadarUnit,
            ),
          ),
        ],
      ),
    );
    final readings = SenseRadarReadings(r, now: now);
    final rest = [
      Padding(
        padding: const EdgeInsets.fromLTRB(18, 8, 16, 0),
        child: Text(
          'Seeed\'s 60 GHz radar on the Grove port: its ${r.fov.round()}° cone out to ${_m(r.range)} m'
          '${vr != null ? ', heart rate and breathing within ${_m(vr)} m' : ''}.'
          '${r.node.isNotEmpty ? ' Node ${r.node}.' : ''} Nothing it reads makes an alert.',
          style: T.meta,
        ),
      ),
      const SectionHead('On the port', icon: Ph.plug),
      widget.port,
    ];
    // a car's low, wide screen: its readings beside the tracker
    if (car) {
      return CarSplit(
        side: [...widget.lead, readings],
        child: LayoutBuilder(
          // the tracker whole under its head (the button's 44 and 8 over and under it), no taller than the room left
          builder: (context, box) => ListView(
            padding: const EdgeInsets.only(bottom: 16),
            children: [head, MotionTracker(r, maxHeight: math.max(160.0, box.maxHeight - 60)), ...rest],
          ),
        ),
      );
    }
    return ListView(
      padding: const EdgeInsets.only(bottom: 16),
      children: [MotionTracker(r), head, readings, ...rest],
    );
  }

  static String _m(double v) => v.toStringAsFixed(v % 1 == 0 ? 0 : 1);
}

/// The C6L's settings for the Grove port, once over its own USB (Meshtastic's CLI): the serial
/// module in TEXTMSG mode on its Grove pins, 38400 baud.
const c6lSetup = 'meshtastic --set position.gps_mode NOT_PRESENT --set serial.enabled true --set serial.mode TEXTMSG '
    '--set serial.rxd 4 --set serial.txd 5 --set serial.baud BAUD_38400';

/// Keeps a field to [max] bytes of UTF-8, as the firmware counts them.
class _Utf8Limit extends TextInputFormatter {
  const _Utf8Limit(this.max);
  final int max;
  @override
  TextEditingValue formatEditUpdate(TextEditingValue oldValue, TextEditingValue newValue) =>
      utf8.encode(newValue.text).length <= max ? newValue : oldValue;
}

/// A serial unit on the Grove port (M5Stack's Unit C6L running Meshtastic's serial module in
/// TEXTMSG mode, above all): its messages and the ones sent to it from the Recon or here, newest
/// at the bottom, live; and a line to send (the Recon's `grove send`: the unit sends it to its
/// mesh as it reads it). Each message whole, however long.
class GroveSerialView extends StatefulWidget {
  const GroveSerialView(this.port, {super.key, this.lead = const []});
  final SensorPort port;

  /// What stands at the top of the column on a car's low, wide screen.
  final List<Widget> lead;
  @override
  State<GroveSerialView> createState() => _GroveSerialViewState();
}

class _GroveSerialViewState extends State<GroveSerialView> {
  final _field = TextEditingController();
  Timer? _tick;
  bool _shown = true;
  String _err = ''; // the app's own reason: not linked, too long

  @override
  void initState() {
    super.initState();
    // the messages' ages move on, and one of ours with no answer becomes NOT SENT
    _tick = Timer.periodic(const Duration(seconds: 10), (_) {
      if (mounted && _shown) setState(() {});
    });
    _field.addListener(_typed);
  }

  void _typed() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    _tick?.cancel();
    _field.removeListener(_typed);
    _field.dispose();
    super.dispose();
  }

  Future<void> _send() async {
    final t = _field.text.trim();
    if (t.isEmpty) return;
    if (utf8.encode(t).length > groveSendMax) {
      setState(() => _err = 'at most $groveSendMax bytes');
      return;
    }
    widget.port.sendErr = '';
    final ok = await Board.I.send('grove send $t');
    if (!mounted) return;
    setState(() {
      _err = ok ? '' : 'the Recon is not linked';
      if (ok) _field.clear();
    });
  }

  static String _ago(DateTime t) {
    final d = timeNow().difference(t);
    if (d.inSeconds < 10) return 'now';
    if (d.inMinutes < 1) return '${d.inSeconds} s ago';
    if (d.inHours < 1) return '${d.inMinutes} min ago';
    return '${d.inHours} h ago';
  }

  Widget _msg(GroveMsg m, SensorPort s) {
    final Widget? state = !m.mine
        ? null
        : m.sent == true
        ? const Tag('SENT', color: C.green)
        : m.sent == false || m.lost
        ? const Tag('NOT SENT', color: C.red)
        : const Tag('SENDING', color: C.amber);
    final who = m.mine ? 'YOU' : m.from.isNotEmpty ? m.from : (s.mesh ? 'MESH' : 'THE UNIT');
    return Panel(
      margin: const EdgeInsets.symmetric(horizontal: 16, vertical: 4),
      padding: const EdgeInsets.fromLTRB(14, 10, 14, 12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Expanded(child: Text(who, style: T.label.copyWith(color: m.mine ? C.soft : C.accent))),
              if (state != null) ...[state, const SizedBox(width: 8)],
              Text(_ago(m.at), style: T.meta),
            ],
          ),
          const SizedBox(height: 6),
          SelectableText(m.text, style: T.body.copyWith(color: C.text)),
          if (m.sent == false && m.err.isNotEmpty)
            Padding(padding: const EdgeInsets.only(top: 4), child: Text(m.err, style: T.meta.copyWith(color: C.red))),
        ],
      ),
    );
  }

  Widget _none(SensorPort s) => ListView(
    padding: const EdgeInsets.only(bottom: 8),
    children: [
      Panel(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text('No messages yet', style: T.h2),
            const SizedBox(height: 8),
            Text(
              s.mesh
                  ? 'Text messages on its mesh show here as they come, and what you send goes out to it.'
                  : 'A serial unit is on the port. A Meshtastic node (M5Stack Unit C6L) in TEXTMSG mode shows its '
                        'mesh\'s text messages here as they come, and sends what you type to its mesh.',
              style: T.body,
            ),
            const SizedBox(height: 10),
            const Text('Set the C6L up once, over its own USB, with Meshtastic\'s CLI:', style: T.meta),
            const SizedBox(height: 4),
            const SelectableText(c6lSetup, style: T.code),
            const SizedBox(height: 8),
            const Text(
              'Three wires to the Recon\'s Grove port: GND, yellow (its TX), white (its RX). Leave the red one out: '
              'the Recon\'s red pin is 3.3 V, and the C6L runs on its own USB.',
              style: T.meta,
            ),
          ],
        ),
      ),
    ],
  );

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final s = widget.port;
    final msgs = s.msgs;
    final err = _err.isNotEmpty ? _err : s.sendErr;
    final bytes = utf8.encode(_field.text).length;
    final car = CarSplit.of(context);
    final page = Column(
      children: [
        SectionHead(
          s.mesh ? 'Meshtastic' : (s.c6lCandidate ? 'C6L?' : 'Serial unit'),
          mark: 'sensors',
          trailing: const Tag('LIVE', color: C.green),
        ),
        Expanded(
          child: msgs.isEmpty
              ? _none(s)
              : ListView.builder(
                  reverse: true, // the newest at the bottom, by the field
                  padding: const EdgeInsets.only(bottom: 4),
                  itemCount: msgs.length,
                  itemBuilder: (context, i) => _msg(msgs[msgs.length - 1 - i], s),
                ),
        ),
        // M5Stack's Unit MIDI is a serial unit too, until a note is played into it
        if (msgs.isEmpty && !s.mesh && !car)
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 4, 16, 4),
            child: Row(
              children: [
                const Expanded(child: Text('A Unit MIDI? Play a note into it, or pick MIDI as the port\'s mode.', style: T.meta)),
                const SizedBox(width: 10),
                Btn('Port mode', icon: Ph.plug, onTap: () => pickGrovePortMode(context, s)),
              ],
            ),
          ),
        if (err.isNotEmpty)
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 4, 16, 0),
            child: Align(
              alignment: Alignment.centerLeft,
              child: Text('Not sent: $err', style: T.meta.copyWith(color: C.red)),
            ),
          ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 6, 16, 2),
          child: Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _field,
                  style: T.row,
                  inputFormatters: const [_Utf8Limit(groveSendMax)],
                  textInputAction: TextInputAction.send,
                  onSubmitted: (_) => _send(),
                  decoration: InputDecoration(
                    hintText: car ? 'Message' : (s.mesh ? 'Message to the mesh' : 'Text to the unit'),
                    suffixText: '$bytes/$groveSendMax',
                  ),
                ),
              ),
              const SizedBox(width: 10),
              Btn('Send', icon: Ph.paperPlaneRight, onTap: _field.text.trim().isEmpty ? null : _send),
            ],
          ),
        ),
        if (car)
          const SizedBox(height: 8)
        else
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 4, 16, 10),
            child: Align(alignment: Alignment.centerLeft, child: Text(groveWiring(s), style: T.meta)),
          ),
      ],
    );
    if (!car) return page;
    return CarSplit(
      side: [
        ...widget.lead,
        Text(groveWiring(s), style: T.meta), // (no port mode on a car's screen: AUTO finds the unit by itself)
      ],
      child: page,
    );
  }
}
