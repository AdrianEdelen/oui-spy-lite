import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:intl/intl.dart';

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen;
import '../data/dashboard.dart';
import '../data/drone_log.dart';
import '../data/export.dart';
import '../data/filter_undo.dart';
import '../data/fleet_key.dart';
import '../data/fpv.dart';
import '../data/local_mesh.dart';
import '../data/lookup.dart';
import '../data/det_kinds.dart';
import '../data/mesh_sensors.dart' show senseDesc, senseFacts, senseNodeOf;
import '../data/model.dart';
import '../data/odid.dart' show dsPing;
import '../data/store.dart';
import '../data/macdb.dart';
import '../data/wardrive.dart';
import '../data/watch.dart' show Watch, matchWdRules;
import 'heard_here.dart' show droneDescr;
import 'wd_flag.dart' show wdFlag;
import '../main.dart';
import '../theme.dart';
import 'det_menu.dart';
import 'fpv_detail.dart' show fpvKeyChannel, openFpv;
import 'lite_device_view.dart';
import 'drones_view.dart' show DroneDetail;
import 'hunt_stop.dart';
import 'mesh_sensor_page.dart' show openMeshSensor;
import '../data/desk.dart' show thisMachine;

String ago(double ts) {
  if (ts <= 0) return '-';
  final s = (App.I.m.now - ts).round();
  if (s < 5) return 'now';
  if (s < 60) return '${s}s';
  if (s < 3600) return '${s ~/ 60}m';
  if (s < 86400) return '${s ~/ 3600}h ${(s % 3600) ~/ 60}m';
  return '${s ~/ 86400}d';
}

/// "12s ago", or "just now".
String agoText(double ts) {
  final a = ago(ts);
  return a == 'now' ? 'just now' : '$a ago';
}

String clock(double ts, {bool date = false}) {
  if (ts <= 0) return '-';
  final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
  return DateFormat(date ? 'MMM d HH:mm' : 'HH:mm:ss').format(t);
}

String dur(num s) {
  final v = s.round();
  if (v < 60) return '${v}s';
  if (v < 3600) return '${v ~/ 60}m ${v % 60}s';
  if (v < 86400) return '${v ~/ 3600}h ${(v % 3600) ~/ 60}m';
  return '${v ~/ 86400}d ${(v % 86400) ~/ 3600}h';
}

/// A device's page; a Remote ID drone's is its drone page, whichever list it was tapped in
/// (the Feed's or the Devices' Drones, a map, the wardrive sheet): the device page knows
/// Bluetooth and Wi-Fi devices and had nothing for a drone but "Unknown device". An FPV
/// detection ("FPV B8": no MAC) opens its transmitter's page (fpv_detail.dart), where the
/// device page had nothing but dashes. Someone a mesh sensor caught opens that sensor's page
/// (mesh_sensor_page.dart): a person has no radio, and the device page is all radio.
void openDevice(BuildContext context, String mac, {bool drone = false}) {
  final k = mac.toUpperCase();
  final fpv = fpvKeyChannel(k);
  if (fpv >= 0) return openFpv(context, fpv);
  final sensor = senseNodeOf(k);
  if (sensor != null) return openMeshSensor(context, sensor);
  Navigator.of(context).push(MaterialPageRoute(builder: (_) => drone || knownDrone(k) ? DroneDetail(mac: k) : LiteDeviceView(mac: k)));
}

/// A Remote ID drone the phone knows by this MAC: in the drones window, heard as a drone in
/// the feed, or in the phone's drone log (heard before the window).
bool knownDrone(String mac) {
  final m = App.I.m;
  final k = mac.toUpperCase();
  return m.droneOf(k) != null || m.dets.any((d) => d.mac.toUpperCase() == k && isDrone(d)) || loggedDrone(k) != null;
}

/// A drone from the phone's drone log (its last report, its name, tag and notes), for its
/// page when the drones window does not hold it; null when the phone kept nothing of it.
Drone? loggedDrone(String mac) {
  final l = App.I.link;
  final r = l is LocalMesh ? l.droneRecord(mac) : null;
  return r == null ? null : Drone(r);
}

final _macRe = RegExp(r'^([0-9A-Fa-f]{2}[:-]?){5}[0-9A-Fa-f]{2}$');

/// A device's title in a list: its name or what it says it is, without the "DRONE " the
/// icon already shows; never just its MAC again (that is on the line under it). A detection is
/// what it is ([detectionWhat]); any other device its maker, or "Random address" / "Unknown
/// device".
String deviceTitle(String mac, [String descr = '']) {
  final m = App.I.m;
  // someone a mesh sensor saw: a person, at the sensor that saw them (its node's name)
  final sn = senseNodeOf(mac);
  if (sn != null) {
    final named = m.aliasOf(mac).trim();
    if (named.isNotEmpty) return named;
    final k = kindOf('SENSE', m.targets[mac.toUpperCase()]?.match ?? 'radar');
    return '${k?.what ?? 'Presence detected'} · ${m.nodeName(sn)}';
  }
  final l = m.labelOf(mac, whatOf(descr)).trim();
  if (l.isNotEmpty && !_macRe.hasMatch(l) && l.toUpperCase() != mac.toUpperCase()) return l;
  final vendor = Lookup.I.vendor(mac);
  return detectionWhat(mac, maker: vendor ?? '') ?? vendor ?? (Lookup.randomMac(mac) ? 'Random address' : 'Unknown device');
}

/// What a detection is when [mac] is one, never "Unknown device" (the user: "if we get a
/// detection, it shouldn't just say unknown device as the name but shoudl show what it is"): a
/// drone's name, else why it was caught: its target's description or a Watch rule's (what the
/// rule says it is), and with [deep] (one device's page) the feed's detections of it and a
/// wardrive flag's reason (a rule that goes by its advertised name or services); a drone maker's
/// catch is called a drone. Null for a device nothing caught.
String? detectionWhat(String mac, {String name = '', String maker = '', bool deep = false}) {
  final m = App.I.m;
  final k = mac.toUpperCase();
  final dr = m.droneOf(k);
  if (dr != null) return dr.label.toUpperCase() == dr.mac ? 'Drone' : dr.label;
  String? why = m.targets[k]?.descr;
  if (why == null || why.trim().isEmpty) {
    why = null;
    if (deep) {
      why = m.dets.where((x) => x.mac.toUpperCase() == k && x.descr.trim().isNotEmpty).firstOrNull?.descr;
      if (why == null) {
        for (final w in Wardrive.I.devices.values) {
          if (w.mac.toUpperCase() != k) continue;
          why = wdFlag(w);
          if (why != null) break;
        }
      }
    }
    final rules = Watch.I.rules;
    if (why == null && rules.isNotEmpty) why = matchWdRules(rules, mac: k, name: name, maker: maker);
  }
  if (why == null || why.trim().isEmpty) return null;
  final w = whatOf(why);
  return w.isEmpty ? null : w;
}

/// A reason as a title: a Remote ID drone's name without the "DRONE " in front, no mesh tag; a
/// drone maker's catch named a drone ("Drone · DJI OUI").
String whatOf(String why) {
  final w = why.replaceFirst(RegExp(r'^DRONE\s+'), '').replaceFirst(RegExp(r'\s*\[mesh [0-9A-Fa-f]{6}\]$'), '').trim();
  if (why.trimLeft().toUpperCase().startsWith('DRONE')) return w.isEmpty ? (why.trim().isEmpty ? '' : 'Drone') : w;
  return w.isNotEmpty && droneDescr(why) ? 'Drone · $w' : w;
}

// (a DroneScout bridge, even one an app from before listed as a drone, is the bridge: odid.dart)
bool isDrone(Det d) => (d.type.toUpperCase() == 'RID' || d.descr.startsWith('DRONE')) && !dsPing(d.descr);

/// A tracker pink with a tag, a Meshtastic node green with a radio (the Recon's LIVE feed tags
/// them TRK and LORA), a person a mesh radar sees electric purple with a person in focus: their kind's own
/// colour and mark wherever a detection is listed.
Color kindColor(KindOf k) => kindColorOf(k.kind);
Color kindColorOf(DetKind k) => switch (k) {
  DetKind.flock => C.amber,
  DetKind.police => C.red,
  DetKind.glasses => C.cyan,
  DetKind.drone => C.orange,
  DetKind.tracker => C.pink,
  DetKind.meshtastic => C.green,
  DetKind.person || DetKind.sensor => C.person,
};
IconData kindIcon(KindOf k) => kindIconOf(k.kind);
IconData kindIconOf(DetKind k) => switch (k) {
  DetKind.flock => Ph.camera,
  DetKind.police => Ph.shieldWarning,
  DetKind.glasses => Ph.eyeglasses,
  DetKind.drone => Ph.drone,
  DetKind.tracker => Ph.tag,
  DetKind.meshtastic => Ph.radio,
  DetKind.person => senseIcon,
  DetKind.sensor => Ph.thermometer,
};
String kindLabel(DetKind k) => switch (k) {
  DetKind.flock => 'Flock / ALPR',
  DetKind.police => 'Police / Cam',
  DetKind.glasses => 'Glasses',
  DetKind.drone => 'Drone',
  DetKind.tracker => 'Tracker',
  DetKind.meshtastic => 'Meshtastic',
  DetKind.person => 'Presence',
  DetKind.sensor => 'Sensor',
};

/// The kind's name for a filter chip, many of it.
String kindPlural(DetKind k) => switch (k) {
  DetKind.flock => 'Flock',
  DetKind.police => 'Police',
  DetKind.glasses => 'Glasses',
  DetKind.drone => 'Drones',
  DetKind.tracker => 'Trackers',
  DetKind.meshtastic => 'Meshtastic',
  DetKind.person => 'Presence',
  DetKind.sensor => 'Sensors',
};

Color typeColor(Det d) {
  if (isDrone(d)) return C.hot;
  final k = detKind(d);
  return k != null ? kindColor(k) : C.dom(d.dom);
}

IconData domIcon(String dom, {bool drone = false}) => drone
    ? Ph.drone
    : (dom == 'ble' ? Ph.bluetooth : (dom == 'fpv' ? Ph.videoCamera : (dom == 'sense' ? senseIcon : Ph.wifiHigh)));

/// The kinds a list can narrow to ('' every detection): trackers, Meshtastic nodes.
bool kindPasses(Det d, String kind) => kind.isEmpty || detKind(d)?.kind.name == kind;

/// Chips that narrow a list of detections to one kind, each with how many of [dets] are that
/// kind; one that has none is left out (unless it is the one picked).
class KindChips extends StatelessWidget {
  const KindChips({super.key, required this.dets, required this.value, required this.onChanged, this.padding = const EdgeInsets.fromLTRB(16, 2, 16, 6)});
  final Iterable<Det> dets;
  final String value;
  final ValueChanged<String> onChanged;
  final EdgeInsets padding;
  @override
  Widget build(BuildContext context) {
    final n = <DetKind, Set<String>>{};
    for (final d in dets) {
      final k = detKind(d);
      if (k != null) n.putIfAbsent(k.kind, () => {}).add(d.mac);
    }
    final shown = [for (final k in DetKind.values) if ((n[k]?.isNotEmpty ?? false) || value == k.name) k];
    if (shown.isEmpty) return const SizedBox.shrink();
    return ChipRow(
      padding: padding,
      children: [
        for (final k in shown)
          Chip2(
            kindPlural(k),
            icon: kindIconOf(k),
            color: kindColorOf(k),
            count: n[k]?.length ?? 0,
            on: value == k.name,
            onTap: () => onChanged(value == k.name ? '' : k.name),
          ),
      ],
    );
  }
}

/// One detection: what it is (its name wraps, never cut short), its MAC (whole, on one line) and
/// who heard it, when and how loud. A tap opens it (its page hunts it: device_detail.dart); a
/// long press (a right click on a desktop) offers to delete it (det_menu.dart), and [onDeleted]
/// runs once it went (a list that holds still drops it at once).
class DetRow extends StatelessWidget {
  const DetRow(this.d, {super.key, this.alert = false, this.following = false, this.staying = false, this.onDeleted});
  final Det d;
  final bool alert;

  /// An alert that it began following us, or stayed around as long as its time says (follow.dart):
  /// tagged so.
  final bool following, staying;
  final VoidCallback? onDeleted;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final kind = isDrone(d) ? null : detKind(d);
    final tc = typeColor(d);
    final label = deviceTitle(d.mac, d.descr);
    final group = m.groupOf[d.mac] ?? d.group;
    // a wardrive's detection (a flagged device) goes off the detections; an FPV detection (one
    // a channel) takes every find on its channel; a node's catch, a drone, every detection of it
    final fpv = fpvKeyChannel(d.mac);
    void menu() => fpv >= 0
        ? fpvDetMenu(context, FpvDet(ts: d.ts, mhz: fpvMhz[fpv], channel: fpv, level: (d.rssi ?? 0) / 100), channel: true, deleted: onDeleted)
        : d.source == 'wardrive'
        ? wardriveDetMenu(context, d.mac, title: label, deleted: onDeleted)
        : deviceDetMenu(context, d.mac, title: label, drone: isDrone(d), deleted: onDeleted);
    return InkWell(
      onTap: () => openDevice(context, d.mac, drone: isDrone(d)),
      onLongPress: menu,
      onSecondaryTap: menu,
      child: Container(
        color: alert ? C.hot.withValues(alpha: 0.06) : null,
        padding: const EdgeInsets.fromLTRB(16, 11, 16, 11),
        child: Row(
          children: [
            IconTile(kind != null ? kindIcon(kind) : domIcon(d.dom, drone: isDrone(d)), tc, art: kind?.kind == DetKind.person ? senseArt : null),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // its name wraps, never cut short; its tags beside it, or under it with no room
                  Wrap(
                    spacing: 6,
                    runSpacing: 3,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(label, style: T.row),
                      if (following) const Tag('Following', color: C.red),
                      if (staying) const Tag('Staying', color: C.amber),
                      if (kind != null) Tag(kindLabel(kind.kind), color: kindColor(kind)),
                      if (d.isNew) const Tag('New', color: C.green),
                      if (group.isNotEmpty) Tag(group, color: C.orange),
                    ],
                  ),
                  const SizedBox(height: 3),
                  // its MAC whole on one line (it shrinks to fit rather than break between its
                  // bytes), who heard it beside it or under it; someone a mesh sensor caught, what
                  // the sensor read of them in place of an address no radio has
                  Wrap(
                    spacing: 8,
                    runSpacing: 2,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      if (isSensed(d.type))
                        Text(
                          senseFacts(d.descr, dist: false).isEmpty ? 'someone there' : senseFacts(d.descr, dist: false).join('  ·  '),
                          style: T.meta.copyWith(color: C.person),
                        )
                      else
                        FittedBox(
                          fit: BoxFit.scaleDown,
                          alignment: Alignment.centerLeft,
                          child: Text(d.mac, maxLines: 1, softWrap: false, style: T.code),
                        ),
                      Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Dot(C.hue(m.nodes[d.node]?.hue), size: 6),
                          const SizedBox(width: 5),
                          Flexible(child: Text(m.nodeName(d.node), style: T.meta)),
                        ],
                      ),
                    ],
                  ),
                  HuntMark(d.mac, name: label), // the Recon hunting it: STOP, from the alert or any list
                ],
              ),
            ),
            const SizedBox(width: 8),
            Column(
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                Text(clock(d.ts), style: T.code.copyWith(fontSize: 11.5)),
                const SizedBox(height: 5),
                // a sensed person has no signal: how far from its sensor (their readings are
                // under their name)
                if (isSensed(d.type))
                  Text(
                    '${senseDesc(d.descr).dist?.toStringAsFixed(1) ?? '-'} m',
                    style: T.code.copyWith(color: C.person, fontWeight: FontWeight.w600),
                  )
                else
                  Row(
                    children: [
                      Text(
                        '${d.rssi ?? '-'}',
                        style: T.code.copyWith(color: C.rssi(d.rssi), fontWeight: FontWeight.w600),
                      ),
                      const SizedBox(width: 4),
                      RssiBar(d.rssi),
                    ],
                  ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

/// Chips in a scrolling row.
class ChipRow extends StatelessWidget {
  const ChipRow({super.key, required this.children, this.padding = const EdgeInsets.fromLTRB(16, 8, 16, 8)});
  final List<Widget> children;
  final EdgeInsets padding;
  @override
  Widget build(BuildContext context) => CarSide.of(context) ? CarWrap(children: children) : _row();

  Widget _row() => SingleChildScrollView(
    scrollDirection: Axis.horizontal,
    padding: padding,
    child: Row(
      children: [
        for (final (i, c) in children.indexed)
          Padding(
            padding: EdgeInsets.only(left: i == 0 ? 0 : 8),
            child: c,
          ),
      ],
    ),
  );
}

/// A text controller owned by the widget tree: made with [initial], disposed when the
/// widget goes (a dialog's controller must outlive its closing animation).
class WithController extends StatefulWidget {
  const WithController({super.key, this.initial = '', required this.builder});
  final String initial;
  final Widget Function(BuildContext context, TextEditingController ctl) builder;
  @override
  State<WithController> createState() => _WithControllerState();
}

class _WithControllerState extends State<WithController> {
  late final ctl = TextEditingController(text: widget.initial);
  @override
  void dispose() {
    ctl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.builder(context, ctl);
}

/// [secret]: typed into a masked field (a fleet key), never suggested or remembered by the keyboard.
/// A new fleet key made at random (fleet_key.dart), shown to be copied or typed into the other
/// nodes: Set returns it (for the caller to send to [where]), Cancel null. Digits in the accent, as
/// the Recon's keyboard draws them: a 0 never reads as an O.
Future<String?> askNewFleetKey(BuildContext context, String where) {
  final k = makeFleetKey();
  return showDialog<String>(
    context: context,
    builder: (c) => AskBox(
      title: const Text('New fleet key'),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          SelectableText.rich(
            TextSpan(
              children: [
                for (final ch in k.split(''))
                  TextSpan(
                    text: ch,
                    style: T.code.copyWith(
                      fontSize: 18,
                      height: 1.5,
                      letterSpacing: 1,
                      color: ch == '-' ? C.muted : (ch.codeUnitAt(0) < 0x3A ? C.accent : C.text),
                    ),
                  ),
              ],
            ),
          ),
          const SizedBox(height: 12),
          Text('250 random bits. Set the same key on every node of the fleet; until then, the ones with the old key cannot hear $where.', style: T.meta),
        ],
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(c),
          child: const Text('Cancel', style: TextStyle(color: C.muted)),
        ),
        TextButton(
          onPressed: () {
            unawaited(Clipboard.setData(ClipboardData(text: k)));
            App.I.m.toast('Fleet key copied');
          },
          child: Text('Copy', style: TextStyle(color: C.accent)),
        ),
        TextButton(
          onPressed: () => Navigator.pop(c, k),
          child: Text(
            'Set',
            style: TextStyle(color: C.accent, fontWeight: FontWeight.w600),
          ),
        ),
      ],
    ),
  );
}

Future<String?> askText(BuildContext context, String title, String initial, {String hint = '', int maxLines = 1, bool secret = false}) {
  return showDialog<String>(
    context: context,
    builder: (c) => WithController(
      initial: initial,
      builder: (c, ctl) => AskBox(
        title: Text(title),
        content: TextField(
          controller: ctl,
          autofocus: true,
          maxLines: secret ? 1 : maxLines,
          obscureText: secret,
          autocorrect: !secret,
          enableSuggestions: !secret,
          style: T.row,
          decoration: maxLines == 1 && hint.isNotEmpty ? InputDecoration(hint: wholeHint(hint)) : InputDecoration(hintText: hint),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(c),
            child: const Text('Cancel', style: TextStyle(color: C.muted)),
          ),
          TextButton(
            onPressed: () => Navigator.pop(c, ctl.text.trim()),
            child: Text(
              'Save',
              style: TextStyle(color: C.accent, fontWeight: FontWeight.w600),
            ),
          ),
        ],
      ),
    ),
  );
}

/// Names the device [mac], or names it again, wherever it shows: its page's Name, and the hunt's
/// (the Probes rows, FIND IT's target and the MACs heard probing for its network, the Foxhunter
/// panel's target, the live probe list's rows). Asked as the device page asks, then
/// [renameDevice]: here, and on a linked Recon through its `alias` verb, so its screen has it
/// too. Blank clears it. True when it was named or cleared, false when let be.
Future<bool> askRenameDevice(BuildContext context, String mac) async {
  final v = await askText(context, 'Name this device', App.I.m.aliasOf(mac), hint: 'blank clears it');
  if (v == null) return false;
  final res = await renameDevice(mac, v);
  if (Board.I.attached && Board.I.unified) {
    App.I.m.toast(res.ok ? 'Renamed (confirmed)' : 'Saved on phone; board did not confirm: ${res.error}');
  } else {
    App.I.m.toast('Saved on phone');
  }
  return true;
}

/// The pencil that names a device ([askRenameDevice]) beside its name or in its row: always
/// there to see, never only behind a long press. [named]: it has a name (Rename), else Name.
class RenamePencil extends StatelessWidget {
  const RenamePencil({super.key, required this.onTap, this.named = false, this.size = 15, this.color = C.silk});
  final VoidCallback onTap;
  final bool named;
  final double size;
  final Color color;
  @override
  Widget build(BuildContext context) => Tooltip(
    message: named ? 'Rename' : 'Name',
    child: Semantics(
      button: true,
      label: named ? 'Rename' : 'Name',
      child: InkWell(
        onTap: onTap,
        borderRadius: BorderRadius.circular(3),
        child: CarScreen.I.on
            ? SizedBox.square(dimension: carKeyH, child: Icon(Ph.pencilSimple, size: math.max(size, 19), color: color))
            : Padding(
                padding: const EdgeInsets.all(4),
                child: Icon(Ph.pencilSimple, size: size, color: color),
              ),
      ),
    ),
  );
}

/// Asks, then deletes detections: every one, or one node's. They go from the feed,
/// the alerts and the map too; names, notes, groups and drones stay.
Future<void> clearDetsAsk(BuildContext context, {String? node}) async {
  final m = App.I.m;
  final dash = App.I.link is Dashboard;
  final who = node == null ? 'every detection' : "${m.nodeName(node)}'s detections";
  if (!await confirm(
    context,
    'Clear $who?',
    'They are deleted ${dash ? 'on the dashboard' : 'from $thisMachine'} for good, and go from the alerts and the map. '
        'Names, notes, groups and drones stay.',
    yes: 'Clear',
  )) {
    return;
  }
  final n = await clearDetections(App.I.link, m, node: node);
  m.toast(n == null ? "didn't clear" : '$n detection${n == 1 ? '' : 's'} cleared');
}

/// Clears everything this phone collected: every detection, all wardriving (every
/// session and device), drone sightings and their history, and FPV finds. Names stay:
/// drone aliases, tags and notes, device aliases and node names.
Future<void> clearAllDataAsk(BuildContext context) async {
  if (!await confirm(
    context,
    'Clear all data?',
    'Every detection, all wardriving (every session and device), drone sightings and FPV finds are deleted from $thisMachine for good. '
        'Drone names, tags and notes stay, and so do device aliases and node names.',
    yes: 'Clear all',
  )) {
    return;
  }
  final m = App.I.m, s = MeshStore.I;
  await s.load();
  final n = await s.clearDetsEverywhere(); // the database's too
  s.droneLast.clear();
  s.droneReports.clear();
  await s.flush();
  await s.dropDroneLogs(); // each drone's log file, one this start could not read as well
  App.I.local?.tri.clear();
  m.ingestCleared({'node': '', 'mac': ''});
  m.drones.clear();
  Wardrive.I.clear();
  await MacDb.I?.clearMacs();
  Fpv.I.dets.clear();
  Fpv.I.contacts.clear();
  try {
    final d = await DroneLog.I.dir();
    if (await d.exists()) await d.delete(recursive: true);
  } catch (_) {}
  m.changed();
  m.toast('cleared: $n detections, wardriving, drones, FPV');
}

/// Clears the map's devices (markers and position fixes) but keeps every detection;
/// a device comes back on the map when it is heard again.
void clearMapTargets() {
  final link = App.I.link;
  if (link is LocalMesh) link.tri.clear();
  App.I.m.clearMapTargets();
  App.I.m.toast('map cleared');
}

Future<bool> confirm(BuildContext context, String title, String body, {String yes = 'Yes', Color color = C.red}) async =>
    await showDialog<bool>(
      context: context,
      builder: (c) => AskBox(
        title: Text(title),
        content: Text(body, style: T.body),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(c, false),
            child: const Text('Cancel', style: TextStyle(color: C.muted)),
          ),
          TextButton(
            onPressed: () => Navigator.pop(c, true),
            child: Text(
              yes,
              style: TextStyle(color: color, fontWeight: FontWeight.w600),
            ),
          ),
        ],
      ),
    ) ??
    false;

// ------------------------------------------------------------ node / kind filters

/// The node picker's kinds: the dashboard's (`node=kind:detector|skyspy|wardrive`), then
/// the GPS nodes and the Recons, which the app sorts out itself.
const nodeKinds = [('detector', 'Detectors'), ('skyspy', 'Sky-Spy'), ('wardrive', 'Wardrivers'), ('gps', 'GPS nodes'), ('recon', 'Recons')];

/// A node's kind key: detector, skyspy, wardrive, gps or recon.
String nodeKindKey(FleetNode? n) {
  final k = n?.kind ?? 'detector';
  if (k.startsWith('wardriver')) return 'wardrive';
  if (k == 'sky-spy') return 'skyspy';
  if (k == 'gps' || k == 'recon') return k;
  return 'detector';
}

/// A node filter: '' every node, `kind:detector` (etc.) every node of a kind, else one node id.
bool nodePasses(String id, String filter) {
  if (filter.isEmpty) return true;
  if (filter.startsWith('kind:')) return nodeKindKey(App.I.m.nodes[id]) == filter.substring(5);
  return id == filter;
}

/// Any of [ids] passes the node filter.
bool nodesPass(Iterable<String> ids, String filter) => filter.isEmpty || ids.any((i) => nodePasses(i, filter));

String nodeFilterLabel(String f) {
  if (f.isEmpty) return 'All nodes';
  if (f.startsWith('kind:')) return nodeKinds.where((k) => k.$1 == f.substring(5)).firstOrNull?.$2 ?? f.substring(5);
  return App.I.m.nodeName(f);
}

/// The node picker's choices: every node, each kind, each node (by name).
List<(String, String)> nodeFilterItems() {
  final m = App.I.m;
  final ns = m.nodes.values.toList()..sort((a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()));
  return [('', 'All nodes'), for (final (k, l) in nodeKinds) ('kind:$k', l), for (final n in ns) (n.id, n.label)];
}

/// A compact drop-down in a printed box: "SORT  LAST", lit when it is not the default. On a car's screen its
/// choices are keys in the panel at the side ([askOne]), each whole.
class PickChip<V> extends StatelessWidget {
  const PickChip({super.key, required this.label, required this.value, required this.items, required this.onChanged, this.icon, this.lit, this.dots, this.text});
  final String label;
  final V value;
  final List<(V, String)> items;
  final ValueChanged<V> onChanged;
  final IconData? icon;

  /// Lit (accent) when true; by default when [value] is not the first item's.
  final bool? lit;

  /// A color dot per item (a node's hue).
  final Color? Function(V v)? dots;

  /// What the chip itself shows for [value], when shorter than its item's label in the menu (a
  /// channel's number, its MHz only in the menu); by default that label.
  final String Function(V v)? text;

  @override
  Widget build(BuildContext context) {
    final on = lit ?? (items.isNotEmpty && value != items.first.$1);
    final cur = text?.call(value) ?? items.where((i) => i.$1 == value).firstOrNull?.$2 ?? '';
    if (CarSplit.ofPage(Navigator.of(context).context)) {
      return Semantics(
        button: true,
        child: Material(
          type: MaterialType.transparency,
          child: InkWell(
            onTap: () async {
              final v = await askOne<V>(context, label, [for (final (v, l) in items) (v, l, null)], now: value, dots: dots);
              if (v != null) onChanged(v);
            },
            child: _face(context, on, cur),
          ),
        ),
      );
    }
    return PopupMenuButton<V>(
      tooltip: label,
      color: C.panel,
      position: PopupMenuPosition.under,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(4),
        side: const BorderSide(color: C.silkLine),
      ),
      onSelected: onChanged,
      itemBuilder: (_) => [
        for (final (v, l) in items)
          PopupMenuItem<V>(
            value: v,
            height: CarScreen.I.on ? carKeyH : 40, // (a car's screen built upright)
            child: Row(
              children: [
                if (dots?.call(v) case final c?) ...[Dot(c, size: 7), const SizedBox(width: 9)],
                Expanded(
                  child: Text(
                    l,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: T.item.copyWith(fontSize: 14, color: v == value ? C.accent : null),
                  ),
                ),
                if (v == value) Icon(Ph.check, size: 15, color: C.accent),
              ],
            ),
          ),
      ],
      child: _face(context, on, cur),
    );
  }

  Widget _face(BuildContext context, bool on, String cur) => CarSide.of(context)
      ? _pickKey(label, icon, on, cur)
      : Container(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 7),
          decoration: BoxDecoration(
            color: on ? C.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72),
            borderRadius: BorderRadius.circular(3),
            border: Border.all(color: on ? C.accent.withValues(alpha: 0.75) : C.silkLine),
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (icon != null) ...[Icon(icon, size: 13, color: on ? C.accent : C.silk), const SizedBox(width: 5)],
              Text(
                label.toUpperCase(),
                style: const TextStyle(fontFamily: mono, color: C.silk, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 1),
              ),
              const SizedBox(width: 6),
              ConstrainedBox(
                constraints: BoxConstraints(maxWidth: CarScreen.I.on ? 260 : 120), // (whole on a car's screen built upright)
                child: Text(
                  cur.toUpperCase(),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: TextStyle(fontFamily: mono, color: on ? C.accent : C.soft, fontSize: 11, fontWeight: FontWeight.w600, letterSpacing: 0.8),
                ),
              ),
              const SizedBox(width: 3),
              Icon(Ph.caretDown, size: 11, color: on ? C.accent : C.silk),
            ],
          ),
        );
}

/// [PickChip]'s look in the column beside a list on a car's screen: what it picks over what is picked,
/// both whole.
Widget _pickKey(String label, IconData? icon, bool on, String cur) => Container(
  padding: const EdgeInsets.fromLTRB(9, 6, 7, 6),
  decoration: BoxDecoration(
    color: on ? C.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72),
    borderRadius: BorderRadius.circular(3),
    border: Border.all(color: on ? C.accent.withValues(alpha: 0.75) : C.silkLine),
  ),
  child: Row(
    children: [
      Expanded(
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                if (icon != null) ...[Icon(icon, size: 13, color: on ? C.accent : C.silk), const SizedBox(width: 5)],
                Text(label.toUpperCase(), maxLines: 1, softWrap: false, style: T.silk.copyWith(letterSpacing: 0.4)),
              ],
            ),
            const SizedBox(height: 2),
            FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.centerLeft,
              child: Text(cur.toUpperCase(), maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: on ? C.accent : C.text)),
            ),
          ],
        ),
      ),
      const SizedBox(width: 4),
      Icon(Ph.caretDown, size: 14, color: on ? C.accent : C.silk),
    ],
  ),
);

/// The node picker as a [PickChip]: all, a kind, or one node, dotted in its color.
class NodePick extends StatelessWidget {
  const NodePick({super.key, required this.value, required this.onChanged});
  final String value;
  final ValueChanged<String> onChanged;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final items = nodeFilterItems();
    return PickChip<String>(
      label: 'Node',
      icon: Ph.graph,
      value: items.any((i) => i.$1 == value) ? value : '',
      items: items,
      dots: (v) => v.isEmpty || v.startsWith('kind:') ? null : C.hue(m.nodes[v]?.hue),
      onChanged: onChanged,
    );
  }
}

/// The groups the devices are in, as picker items: any, none, then each name.
List<(String, String)> groupFilterItems() {
  final names = App.I.m.groupOf.values.where((g) => g.isNotEmpty).toSet().toList()..sort();
  return [('', 'Any'), ('none', 'No group'), for (final g in names) (g, g)];
}

bool groupPasses(String mac, String filter) {
  if (filter.isEmpty) return true;
  final g = App.I.m.groupOf[mac.toUpperCase()] ?? '';
  return filter == 'none' ? g.isEmpty : g == filter;
}

/// Writes a path where the user can find it: a dialog with the path and a copy button.
Future<void> showPath(BuildContext context, String title, String path) => showDialog<void>(
  context: context,
  builder: (c) => AskBox(
    mainFirst: true,
    title: Text(title),
    content: SelectableText(path, style: T.code.copyWith(color: C.soft)),
    actions: [
      TextButton(
        onPressed: () {
          Clipboard.setData(ClipboardData(text: path));
          Navigator.pop(c);
          showToast(context, const SnackBar(content: Text('path copied')));
        },
        child: Text(
          'Copy path',
          style: TextStyle(color: C.accent, fontWeight: FontWeight.w600),
        ),
      ),
      TextButton(
        onPressed: () => Navigator.pop(c),
        child: const Text('Close', style: TextStyle(color: C.muted)),
      ),
    ],
  ),
);

/// The last filter add this phone made, with one tap to take it back off (hidden when
/// there is none, or when [node] is given and that add didn't touch it).
class UndoLastAdd extends StatelessWidget {
  final String? node;
  const UndoLastAdd({super.key, this.node});

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: FilterUndo.I,
    builder: (context, _) {
      final a = FilterUndo.I.last;
      if (a == null || (node != null && !a.nodes.contains(node))) return const SizedBox.shrink();
      final what = Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text('LAST ADD', style: T.silk.copyWith(color: C.amber)),
          const SizedBox(height: 2),
          Text(a.label, style: T.meta.copyWith(color: C.text)),
          Text(agoText(a.ts), style: T.meta),
        ],
      );
      final undo = Btn(FilterUndo.I.busy ? 'Undoing' : 'Undo', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, color: C.amber, onTap: FilterUndo.I.busy ? null : FilterUndo.I.undo);
      if (CarSide.of(context)) {
        return Panel(
          margin: EdgeInsets.zero,
          padding: const EdgeInsets.all(9),
          child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [what, const SizedBox(height: 8), undo]),
        );
      }
      return Panel(child: Row(children: [Expanded(child: what), const SizedBox(width: 8), undo]));
    },
  );
}

/// Every detection the mesh has, each device once at its newest: the targets the mesh tracks
/// (what any node's filters caught), the boards' detection events, the wardrive finds a
/// signature or watch rule matches (Axon, hidden Axon networks, Flock ... as the map marks
/// them), each Remote ID drone heard, and each FPV video find (by channel). Newest first. The Detect list and map and the Hunt
/// tab read the same list. A wardrive find that matches nothing is not a detection.
/// [since]: only those heard then or later (a car's list of the live ones, looked through every second).
List<Det> allDetections(Model m, {double since = double.negativeInfinity}) {
  final out = <String, Det>{};
  void put(Det d) {
    final k = d.mac.toUpperCase();
    if (k.isEmpty) return;
    final had = out[k];
    if (had == null || d.ts > had.ts) out[k] = d;
  }
  for (final t in m.targets.values) {
    if (t.last < since) continue;
    put(Det.fromJson({
      'ts': t.last,
      'mac': t.mac,
      'descr': t.descr,
      'name': t.name,
      'type': t.type,
      'match': t.match,
      'dom': t.dom,
      // who heard it last; someone a mesh sensor caught, that sensor (no node heard them on the air)
      'node': senseNodeOf(t.mac) ?? (t.seen.isEmpty ? '' : t.seen.first.node),
      'rssi': t.best,
      'source': 'target',
    }));
  }
  for (final d in m.dets) {
    if (d.ts >= since) put(d);
  }
  // the wardrive's detections: the devices heard lately, and every flagged one however old
  for (final d in Wardrive.I.withFlagged) {
    if (d.last < since) continue;
    final why = wdFlag(d);
    if (why == null) continue;
    put(Det.fromJson({
      'ts': d.last,
      'mac': d.mac,
      'descr': why,
      'name': d.name,
      'type': 'WD',
      'dom': d.isWifi ? 'wifi' : 'ble',
      'node': d.node,
      'rssi': d.rssi,
      'source': 'wardrive',
    }));
  }
  for (final r in m.drones.values) {
    if (r.last < since || out.containsKey(r.mac.toUpperCase())) continue;
    put(Det.fromJson({
      'ts': r.last,
      'mac': r.mac,
      'descr': 'Remote ID drone${r.label.isNotEmpty && r.label != r.mac ? ' ${r.label}' : ''}',
      'name': r.serial,
      'type': 'RID',
      'dom': 'wifi',
      'node': r.raw['node'] ?? '',
      'rssi': r.rssi,
      'source': 'rid',
    }));
  }
  // FPV video finds: no MAC, one entry per channel (its newest), marked source fpv
  for (final f in Fpv.I.dets) {
    if (f.ts < since) continue;
    final k = 'FPV ${f.name}';
    final had = out[k];
    if (had != null && had.ts >= f.ts) continue;
    out[k] = Det.fromJson({
      'ts': f.ts,
      'mac': k,
      'descr': 'FPV video ${f.name} ${f.mhz} MHz',
      'type': 'FPV',
      'dom': 'fpv',
      'node': f.node,
      'rssi': (f.level * 100).round(),
      'source': 'fpv',
    });
  }
  return [for (final d in out.values) radioRight(d)]..sort((a, b) => b.ts.compareTo(a.ts));
}

/// The radio a MAC was really heard on: 'ble' or 'wifi' from the wardriver's own record of
/// it (one radio only), else [dom] as reported.
String radioOf(String mac, String dom) {
  final k = mac.toUpperCase();
  final w = Wardrive.I;
  final ble = w.devices.containsKey('ble|$k') || w.flagged.containsKey('ble|$k'), wifi = w.devices.containsKey('wifi|$k') || w.flagged.containsKey('wifi|$k');
  if (ble && !wifi) return 'ble';
  if (wifi && !ble) return 'wifi';
  return dom;
}

final _wifiWords = RegExp(r'\s*[(\[]?\b(hidden\s+(wi-?fi\s+)?network|hidden\s+wi-?fi|hidden\s+ssid|wi-?fi\s+network|access\s+point|ssid)\b[)\]]?', caseSensitive: false);
final _bleWords = RegExp(r'\s*[(\[]?\b(bluetooth|ble)\b[)\]]?', caseSensitive: false);

/// [descr] with the words that belong to the other radio taken out (a rule written for an
/// Axon network matches the same maker's Bluetooth gear too): a Bluetooth device is never
/// called a network, a Wi-Fi one never Bluetooth.
String descrFor(String descr, String dom) {
  final re = dom == 'ble' ? _wifiWords : (dom == 'wifi' ? _bleWords : null);
  if (re == null) return descr;
  final t = descr.replaceAll(re, '').replaceAll(RegExp(r'\(\s*\)|\[\s*\]'), '').replaceAll(RegExp(r'\s{2,}'), ' ').replaceAll(RegExp(r'[\s,;:/-]+$'), '').trim();
  return t.isEmpty ? descr : t;
}

/// [d] with its radio set from how it was really heard and its description to match.
Det radioRight(Det d) {
  if (d.dom == 'fpv' || isDrone(d)) return d;
  final dom = radioOf(d.mac, d.dom);
  final descr = descrFor(d.descr, dom);
  if (dom == d.dom && descr == d.descr) return d;
  return Det.fromJson({
    'id': d.id,
    'ts': d.ts,
    'node': d.node,
    'mac': d.mac,
    'descr': descr,
    'alias': d.alias,
    'type': d.type,
    'match': d.match, // what matched says a tracker or a Meshtastic node (det_kinds.dart): kept
    'dom': dom,
    'closest': d.closest,
    'name': d.name,
    'group': d.group,
    'source': d.source,
    'rssi': d.rssi,
    'is_new': d.isNew,
    'seen_by': [for (final x in d.seen) [x.node, x.rssi, x.age]],
  });
}

/// Detections heard within this long are Live (the Detect and Hunt lists' Live tab).
const detLiveS = 300.0;

/// A device heard within this long is here now: its dot is green, it counts in NOW and LIVE.
/// A Recon re-reports a device still around every 10 s, so a minute of silence means gone.
const nowS = 60.0;

/// A list that holds still while scrolled down: rows do not move under the finger as the feed
/// comes in; back at the top it follows the feed again. [show] gives the rows to draw and how
/// many are new since it held. Give [sc] to the list, [listen] once with the State's setState.
class ScrollHold<R> {
  final sc = ScrollController();
  List<R>? _held;
  bool _was = false;
  bool get scrolled => sc.hasClients && sc.offset > 24;

  void listen(VoidCallback rebuild) => sc.addListener(() {
    final now = scrolled;
    if (now != _was) {
      _was = now;
      rebuild();
    }
  });

  (List<R>, int) show(List<R> live) {
    if (!scrolled) {
      _held = null;
      return (live, 0);
    }
    final h = _held ??= List.of(live);
    return (h, math.max(0, live.length - h.length));
  }

  /// Rows deleted (a long press, det_menu.dart): out of what it holds as well, so a list held
  /// still loses them at once rather than when it is back at the top.
  void drop(bool Function(R r) gone) => _held?.removeWhere(gone);

  /// Hold now whatever the scroll (a list sharing another's controller says when).
  (List<R>, int) holdNow(List<R> live) {
    final h = _held ??= List.of(live);
    return (h, math.max(0, live.length - h.length));
  }

  /// Back to the top (the "+N new" tag): the list follows the feed again.
  void top() {
    if (sc.hasClients) sc.animateTo(0, duration: const Duration(milliseconds: 250), curve: Curves.easeOut);
  }

  void dispose() => sc.dispose();
}

/// A list in a panel of its own height inside a page that scrolls: at either end of the list
/// the drag goes on to the page, and a fling that runs into an end carries on in the page, so
/// the page never stops dead at the panel. The list's own stretch at an end shows only when
/// the page cannot move that way either. The list takes ClampingScrollPhysics (an end is an
/// end, as on Android).
class ScrollChain extends StatelessWidget {
  const ScrollChain({super.key, required this.child});
  final Widget child;

  @override
  Widget build(BuildContext context) {
    final page = Scrollable.maybeOf(context, axis: Axis.vertical);
    ScrollPosition? pos() => page != null && page.mounted ? page.position : null;
    return NotificationListener<OverscrollIndicatorNotification>(
      onNotification: (n) {
        final p = pos();
        if (n.depth == 0 && p != null && p.hasContentDimensions && (n.leading ? p.pixels > p.minScrollExtent : p.pixels < p.maxScrollExtent)) {
          n.disallowIndicator();
        }
        return false;
      },
      child: NotificationListener<ScrollNotification>(
        onNotification: (n) {
          final p = pos();
          if (n.depth != 0 || p == null || !p.hasContentDimensions) return false;
          if (n is OverscrollNotification) {
            if (n.dragDetails != null) {
              p.pointerScroll(n.overscroll); // the finger pushing past an end moves the page
            } else if (n.velocity != 0) {
              _fling(p, n.velocity); // a fling that ran into an end carries on
            }
          } else if (n is ScrollEndNotification && n.dragDetails != null) {
            // let go at an end while flicking on past it: the page takes the fling
            final v = -(n.dragDetails!.primaryVelocity ?? 0);
            final m = n.metrics;
            if ((v > 0 && m.pixels >= m.maxScrollExtent) || (v < 0 && m.pixels <= m.minScrollExtent)) _fling(p, v);
          }
          return false;
        },
        child: child,
      ),
    );
  }

  static void _fling(ScrollPosition p, double v) {
    if (p is ScrollPositionWithSingleContext) p.goBallistic(v);
  }
}

/// The tag a held list shows while new rows wait above: tap to go back to the top.
Widget newRowsTag(int n, VoidCallback onTap) => n <= 0
    ? const SizedBox.shrink()
    : Padding(
        padding: const EdgeInsets.fromLTRB(16, 0, 16, 6),
        child: GestureDetector(
          onTap: onTap,
          child: Container(
            padding: const EdgeInsets.symmetric(vertical: 6),
            alignment: Alignment.center,
            decoration: BoxDecoration(color: C.accent.withValues(alpha: 0.12), border: Border.all(color: C.accent), borderRadius: BorderRadius.circular(3)),
            child: Text('+$n NEW  \u00b7  TAP FOR THE TOP', style: T.code.copyWith(color: C.accent, fontSize: 11, fontWeight: FontWeight.w700)),
          ),
        ),
      );
