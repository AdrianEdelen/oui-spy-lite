// A drone's kit on its page (its parts, the suggestions with their reasons, adding one) and on a
// device's page (the drone it is, the kits it is part of, adding it to one). drone_kits.dart says
// what a part is and what a suggestion rests on; nothing here adds a part without a person's tap.
import 'package:flutter/material.dart';

import '../data/drone_kits.dart';
import '../data/drone_links.dart';
import '../data/lookup.dart';
import '../data/model.dart';
import '../data/store.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'lite_device_view.dart';
import 'drones_view.dart';

IconData kitRoleIcon(KitRole r) => switch (r.id) {
  'controller' => Ph.gameController,
  'goggles' => Ph.goggles,
  'dock' => Ph.garage,
  'rid' => Ph.broadcast,
  'dronewifi' => Ph.wifiHigh,
  'phone' => Ph.deviceMobile,
  _ => Ph.puzzlePiece,
};

Color kitRoleColor(KitRole r) => switch (r.id) {
  'controller' => C.teal,
  'goggles' => C.violet,
  'dock' => C.amber,
  'rid' => C.hot,
  'dronewifi' => C.sky,
  'phone' => C.green,
  _ => C.orange,
};

/// The role a person picks for a part ([current] marked); null when they close the sheet.
Future<KitRole?> pickKitRole(BuildContext context, {KitRole? current, String title = 'What is it?', KitRole? guess}) =>
    showSheet<KitRole>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            SectionHead(title),
            for (final r in KitRole.all)
              ListTile(
                leading: Icon(kitRoleIcon(r), color: kitRoleColor(r)),
                title: Text(r.label),
                trailing: r == current
                    ? Icon(PhF.checkCircle, color: C.accent)
                    : (r == guess ? Text('SUGGESTED', style: T.silk.copyWith(color: kitRoleColor(r))) : null),
                onTap: () => Navigator.pop(c, r),
              ),
          ],
        ),
      ),
    );

/// What to call a device in a kit: the person's name for it, else what it calls itself, else
/// its maker.
String kitDeviceLabel(String mac, {String fallback = ''}) {
  final m = App.I.m;
  final a = m.aliasOf(mac);
  if (a.isNotEmpty) return a;
  final n = m.nameOf(mac);
  if (n.isNotEmpty && n != mac) return n;
  if (fallback.isNotEmpty) return fallback;
  final v = Lookup.I.vendor(mac);
  return v != null && v.isNotEmpty ? v : 'Unknown device';
}

/// What [mac]'s own broadcast says it is, when a documented signature names it (drone_kits.dart
/// kitSigns): its name as the phone has it, a network name for a Wi-Fi device.
KitSign? kitSignOf(String mac) {
  final m = App.I.m;
  final k = mac.toUpperCase();
  final n = m.nameOf(k);
  if (n.isEmpty) return null;
  final dom = m.targets[k]?.dom ?? '';
  return kitSignature(KitDevice(k, names: dom == 'wifi' ? const [] : [n], ssids: dom == 'ble' ? const [] : [n]));
}

/// Opens a device's own page (its detections and signals), even an address a drone sends from.
void openDevicePage(BuildContext context, String mac) =>
    Navigator.of(context).push(MaterialPageRoute(builder: (_) => LiteDeviceView(mac: mac.toUpperCase())));

void _changed() => App.I.m.changed();

/// The phone's store the board on it keeps (one store in the app; a test's own in a test).
MeshStore kitStore() => App.I.local?.store ?? MeshStore.I;

// ------------------------------------------------------------------ the drone's page

/// The drone's kit on its page: its parts, then the devices suggested for it, then adding one.
class DroneKitSection extends StatefulWidget {
  const DroneKitSection({super.key, required this.drone});
  final Drone drone;
  @override
  State<DroneKitSection> createState() => _DroneKitSectionState();
}

class _DroneKitSectionState extends State<DroneKitSection> {
  Future<List<KitSuggestion>>? _sugg;
  int _gen = -1;

  MeshStore get st => kitStore();

  void _refresh() {
    setState(() {
      _sugg = KitSuggest.forDrone(widget.drone, App.I.m, store: st);
    });
    _changed();
  }

  Future<void> _add(String mac, {KitRole? guess, String by = 'you'}) async {
    final r = await pickKitRole(context, title: 'Part of ${widget.drone.label} as', guess: guess);
    if (r == null) return;
    st.kitAdd(widget.drone.mac, mac, r.id, by: by);
    App.I.m.toast('${kitDeviceLabel(mac)}: ${r.label.toLowerCase()} of ${widget.drone.label}');
    _refresh();
  }

  Future<void> _part(Map<String, dynamic> p) async {
    final mac = '${p['mac']}';
    final role = KitRole.of('${p['role']}');
    final pick = await showSheet<String>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            SectionHead(kitDeviceLabel(mac)),
            ListTile(leading: Icon(Ph.arrowSquareOut, color: C.accent), title: const Text('Open its page'), onTap: () => Navigator.pop(c, 'open')),
            ListTile(leading: Icon(kitRoleIcon(role), color: kitRoleColor(role)), title: const Text('Change what it is'), onTap: () => Navigator.pop(c, 'role')),
            ListTile(
              leading: const Icon(Ph.minusCircle, color: C.red),
              title: const Text('Take out of the kit', style: TextStyle(color: C.red)),
              onTap: () => Navigator.pop(c, 'out'),
            ),
          ],
        ),
      ),
    );
    if (!mounted || pick == null) return;
    if (pick == 'open') return openDevicePage(context, mac);
    if (pick == 'role') {
      final r = await pickKitRole(context, current: role);
      if (r == null) return;
      st.kitAdd(widget.drone.mac, mac, r.id);
    } else {
      st.kitRemove(widget.drone.mac, mac);
    }
    _refresh();
  }

  /// A device to add by hand: the devices heard lately, newest first, found by name or address.
  Future<void> _addByHand() async {
    final m = App.I.m;
    final skip = {widget.drone.mac, for (final (l, _) in widget.drone.links) l, for (final p in st.kitParts(widget.drone.mac)) '${p['mac']}'};
    final all = [
      for (final t in m.targets.values)
        if (!skip.contains(t.mac) && m.droneOf(t.mac) == null) t,
    ]..sort((a, b) => b.last.compareTo(a.last));
    var q = '';
    final mac = await showSheet<String>(
      context: context,
      isScrollControlled: true,
      builder: (c) => StatefulBuilder(
        builder: (c, set) {
          final ql = q.toLowerCase();
          final shown = [
            for (final t in all)
              if (ql.isEmpty || t.mac.toLowerCase().contains(ql) || kitDeviceLabel(t.mac, fallback: t.descr).toLowerCase().contains(ql)) t,
          ].take(80).toList();
          return SafeArea(
            child: SizedBox(
              height: sheetHeight(c, 0.75),
              child: Column(
                children: [
                  const SectionHead('Add a part', top: 12),
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                    child: TextField(
                      autofocus: false,
                      decoration: const InputDecoration(hintText: 'Name, maker or address', prefixIcon: Icon(Ph.magnifyingGlass, size: 18)),
                      onChanged: (v) => set(() => q = v),
                    ),
                  ),
                  Expanded(
                    child: shown.isEmpty
                        ? const Empty('Nothing heard lately', body: 'A device the boards hear shows up here to add.', icon: Ph.devices)
                        : ListView(
                            children: [
                              for (final t in shown)
                                ListTile(
                                  leading: Icon(domIcon(t.dom), color: C.dom(t.dom)),
                                  title: Text(kitDeviceLabel(t.mac, fallback: t.descr), maxLines: 1, overflow: TextOverflow.ellipsis),
                                  subtitle: Text('${t.mac}  ·  ${ago(t.last)}', style: T.code),
                                  onTap: () => Navigator.pop(c, t.mac),
                                ),
                            ],
                          ),
                  ),
                ],
              ),
            ),
          );
        },
      ),
    );
    if (mac != null && mounted) await _add(mac);
  }

  @override
  Widget build(BuildContext context) {
    final d = widget.drone;
    final parts = st.kitParts(d.mac);
    // the suggestions again when the drone has been heard since (a new flight, new devices)
    final gen = d.reports;
    if (_sugg == null || gen ~/ 50 != _gen ~/ 50) {
      _gen = gen;
      _sugg = KitSuggest.forDrone(d, App.I.m, store: st);
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'Kit',
          icon: Ph.puzzlePiece,
          trailing: HeadKey(
            onTap: _addByHand,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(Ph.plus, size: 13, color: C.accent),
                const SizedBox(width: 5),
                Text('ADD PART', style: T.silk.copyWith(color: C.accent)),
              ],
            ),
          ),
        ),
        if (parts.isEmpty)
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            child: Text(
              'No parts yet. Its controller, goggles, dock or Remote ID module go here: add one, take a suggestion, or add it from the device\'s own page.',
              style: T.meta.copyWith(fontSize: 13, color: C.soft),
            ),
          )
        else
          Panel(
            padding: EdgeInsets.zero,
            margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            child: Column(
              children: [
                for (final (i, p) in parts.indexed) ...[
                  if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                  _PartRow(p, onTap: () => _part(p)),
                ],
              ],
            ),
          ),
        FutureBuilder<List<KitSuggestion>>(
          future: _sugg,
          builder: (context, snap) {
            final l = snap.data ?? const <KitSuggestion>[];
            if (l.isEmpty) return const SizedBox.shrink();
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                SectionHead('Suggested parts', icon: Ph.lightbulb, trailing: Text('${l.length}', style: T.silk)),
                for (final s in l)
                  _SuggestionCard(
                    s,
                    onAdd: () => _add(s.mac, guess: s.role, by: 'suggested'),
                    onNo: () {
                      st.kitNo(d.mac, s.mac);
                      _refresh();
                    },
                    onOpen: () => openDevicePage(context, s.mac),
                  ),
              ],
            );
          },
        ),
      ],
    );
  }
}

class _PartRow extends StatelessWidget {
  const _PartRow(this.p, {required this.onTap});
  final Map<String, dynamic> p;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final mac = '${p['mac']}';
    final role = KitRole.of('${p['role']}');
    final t = m.targets[mac];
    final live = t != null && m.now - t.last < 60;
    return InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
        child: Row(
          children: [
            Icon(kitRoleIcon(role), color: kitRoleColor(role), size: 22),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(role.label.toUpperCase(), style: T.silk.copyWith(color: kitRoleColor(role))),
                  const SizedBox(height: 2),
                  Text(kitDeviceLabel(mac, fallback: t?.descr ?? ''), style: T.row.copyWith(fontSize: 14.5)),
                  const SizedBox(height: 2),
                  Text('$mac${t != null ? '  ·  ${live ? 'heard now' : ago(t.last)}' : ''}', style: T.code),
                ],
              ),
            ),
            if (p['by'] == 'suggested') ...[Text('SUGGESTED', style: T.silk), const SizedBox(width: 8)],
            const Icon(Ph.caretRight, size: 14, color: C.silkMark),
          ],
        ),
      ),
    );
  }
}

class _SuggestionCard extends StatelessWidget {
  const _SuggestionCard(this.s, {required this.onAdd, required this.onNo, required this.onOpen});
  final KitSuggestion s;
  final VoidCallback onAdd, onNo, onOpen;
  @override
  Widget build(BuildContext context) {
    final role = s.role;
    final c = role == null ? C.teal : kitRoleColor(role);
    return Panel(
      edge: c,
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      padding: const EdgeInsets.fromLTRB(14, 12, 14, 10),
      onTap: onOpen,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(role == null ? Ph.lightbulb : kitRoleIcon(role), color: c, size: 20),
              const SizedBox(width: 10),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(kitDeviceLabel(s.mac, fallback: s.label.isNotEmpty ? s.label : s.maker), style: T.row.copyWith(fontSize: 14.5)),
                    const SizedBox(height: 2),
                    Text(s.mac, style: T.code),
                  ],
                ),
              ),
              if (role != null) Tag(role.label, color: c),
            ],
          ),
          const SizedBox(height: 8),
          for (final w in s.why)
            Padding(
              padding: const EdgeInsets.only(bottom: 3),
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Padding(padding: const EdgeInsets.only(top: 6, right: 8), child: Dot(c, size: 4)),
                  Expanded(child: Text(w, style: T.meta.copyWith(fontSize: 13, color: C.soft))),
                ],
              ),
            ),
          const SizedBox(height: 6),
          Row(
            children: [
              Expanded(child: Btn('Add to kit', icon: Ph.plus, color: c, expand: true, onTap: onAdd)),
              const SizedBox(width: 8),
              Expanded(child: Btn('Not part of it', icon: Ph.x, color: C.red, expand: true, onTap: onNo)),
            ],
          ),
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ a device's page

/// On a device's page: the drone it is (an address a drone's Remote ID came from: the Detector
/// catching the drone itself), and the kits it is part of, with adding it to one.
class DeviceKitSection extends StatelessWidget {
  const DeviceKitSection({super.key, required this.mac});
  final String mac;

  Future<void> _addTo(BuildContext context) async {
    final m = App.I.m;
    final st = kitStore();
    final drones = m.drones.values.toList()..sort((a, b) => b.last.compareTo(a.last));
    if (drones.isEmpty) {
      m.toast('no drone heard in this window to add it to');
      return;
    }
    final d = await showSheet<Drone>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            const SectionHead('Part of which drone?'),
            for (final d in drones.take(40))
              ListTile(
                leading: const Icon(Ph.drone, color: C.hot),
                title: Text(d.label),
                subtitle: Text('${d.serial.isNotEmpty ? d.serial : d.mac}  ·  ${ago(d.last)}', style: T.code),
                onTap: () => Navigator.pop(c, d),
              ),
          ],
        ),
      ),
    );
    if (d == null || !context.mounted) return;
    final r = await pickKitRole(context, title: 'Part of ${d.label} as', guess: kitSignOf(mac)?.role);
    if (r == null) return;
    st.kitAdd(d.mac, mac, r.id);
    m.toast('${kitDeviceLabel(mac)}: ${r.label.toLowerCase()} of ${d.label}');
    _changed();
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final st = kitStore();
    final k = mac.toUpperCase();
    final drone = m.droneOf(k);
    final kits = st.kitsOf(k);
    final sign = drone == null ? kitSignOf(k) : null;
    String radioOf(Drone d) {
      if (d.mac == k) return radioName(d.src);
      for (final (l, s) in d.links) {
        if (l == k) return radioName(s);
      }
      return '';
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (drone != null)
          Group(
            title: 'Drone',
            edge: C.hot,
            children: [
              InkWell(
                onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: drone.mac))),
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                  child: Row(
                    children: [
                      const Icon(Ph.drone, color: C.hot, size: 22),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(drone.label, style: T.row.copyWith(fontSize: 14.5)),
                            const SizedBox(height: 2),
                            Text(
                              [
                                if (radioOf(drone).isNotEmpty) 'its ${radioOf(drone)}',
                                if (drone.mac != k) 'kept under ${drone.mac}',
                              ].join('  ·  ').ifEmpty('this address is the drone'),
                              style: T.meta.copyWith(fontSize: 12.5, color: C.soft),
                            ),
                          ],
                        ),
                      ),
                      const Icon(Ph.caretRight, size: 14, color: C.silkMark),
                    ],
                  ),
                ),
              ),
            ],
          ),
        if (drone == null) ...[
          // what its own broadcast names it (a documented signature), before any kit
          if (sign != null)
            Group(
              title: 'What it is',
              edge: sign.role == null ? null : kitRoleColor(sign.role!),
              children: [
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                  child: Row(
                    children: [
                      Icon(sign.role == null ? Ph.info : kitRoleIcon(sign.role!), color: sign.role == null ? C.amber : kitRoleColor(sign.role!), size: 22),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            if (sign.role != null) ...[Text(sign.role!.label.toUpperCase(), style: T.silk.copyWith(color: kitRoleColor(sign.role!))), const SizedBox(height: 2)],
                            Text(sign.why[0].toUpperCase() + sign.why.substring(1), style: T.row.copyWith(fontSize: 14)),
                          ],
                        ),
                      ),
                    ],
                  ),
                ),
              ],
            ),
          SectionHead(
            'Drone kit',
            icon: Ph.puzzlePiece,
            trailing: HeadKey(
              onTap: () => _addTo(context),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(Ph.plus, size: 13, color: C.accent),
                  const SizedBox(width: 5),
                  Text('ADD TO A DRONE', style: T.silk.copyWith(color: C.accent)),
                ],
              ),
            ),
          ),
          if (kits.isEmpty)
            Panel(
              margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Text('Not part of a drone\'s kit. A controller, goggles or a dock can be added to the drone it flies with.', style: T.meta.copyWith(fontSize: 13, color: C.soft)),
            )
          else
            Panel(
              padding: EdgeInsets.zero,
              margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Column(
                children: [
                  for (final (i, (dm, rid)) in kits.indexed) ...[
                    if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                    InkWell(
                      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: dm))),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                        child: Row(
                          children: [
                            Icon(kitRoleIcon(KitRole.of(rid)), color: kitRoleColor(KitRole.of(rid)), size: 22),
                            const SizedBox(width: 12),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(KitRole.of(rid).label.toUpperCase(), style: T.silk.copyWith(color: kitRoleColor(KitRole.of(rid)))),
                                  const SizedBox(height: 2),
                                  Text('of ${m.droneOf(dm)?.label ?? loggedDrone(dm)?.label ?? dm}', style: T.row.copyWith(fontSize: 14.5)),
                                ],
                              ),
                            ),
                            IconButton(
                              visualDensity: VisualDensity.compact,
                              tooltip: 'Take out of the kit',
                              icon: const Icon(Ph.minusCircle, size: 18, color: C.red),
                              onPressed: () {
                                st.kitRemove(dm, k);
                                _changed();
                              },
                            ),
                          ],
                        ),
                      ),
                    ),
                  ],
                ],
              ),
            ),
        ],
      ],
    );
  }
}

extension on String {
  String ifEmpty(String other) => isEmpty ? other : this;
}
