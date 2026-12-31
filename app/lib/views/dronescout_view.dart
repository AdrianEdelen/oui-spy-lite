// The DroneScout ds110 (BlueMark's DroneScout Bridge) in the app: its row in Sensors > BLUETOOTH
// (bt_sensors_view.dart) and its own page from that row. The bridge is listened for, never linked
// (data/dronescout.dart): its page switches listening on and off, says whether the bridge is heard
// and how loud, lists the drones it relays now (each opening its drone's page, as in the Drones
// tab), and, while none come, how to set the bridge up. What it relays is on the maps, the Drones
// tab and its alerts like any drone.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../data/drone_links.dart' show radioName;
import '../data/dronescout.dart';
import '../data/steady.dart';
import '../main.dart' show App, ReconPage;
import '../theme.dart';
import 'drones_view.dart' show DroneDetail;

void openDroneScout(BuildContext context) => Navigator.of(context).push(
  MaterialPageRoute<void>(builder: (_) => const ReconPage(title: 'Bluetooth sensor', body: DroneScoutPane())),
);

/// "2 drones", "1 drone".
String dronesText(int n) => '$n drone${n == 1 ? '' : 's'}';

/// How the bridge stands, in a word: its row and its page's head. Null while listening is off.
Tag? droneScoutTag(DroneScout ds, DateTime t) {
  if (!ds.on) return const Tag('Off');
  if (ds.error.isNotEmpty) return const Tag('Not listening', color: C.amber);
  final n = ds.dronesAt(t).length;
  if (n > 0) return Tag(dronesText(n), color: C.hot);
  if (ds.bridgeOnAt(t)) return const Tag('Bridge on', color: C.green);
  return const Tag('Listening');
}

/// What it says now, in a line: off, why it can't listen, the drones it relays, the bridge heard.
String droneScoutLine(DroneScout ds, DateTime t) {
  if (!ds.on) return 'Off: open it to listen for the bridge';
  if (ds.error.isNotEmpty) return ds.error;
  final n = ds.dronesAt(t).length;
  final here = ds.bridgeOnAt(t) && ds.bridgeRssi != null ? '${ds.bridgeRssi} dBm here' : '';
  if (n > 0) return [dronesText(n), if (here.isNotEmpty) 'bridge $here'].join(' · ');
  if (ds.bridgeOnAt(t)) return ['Bridge on', if (here.isNotEmpty) here].join(' · ');
  return 'Listening, nothing relayed yet';
}

/// Its row in Sensors > BLUETOOTH: what it is ([about]: a line saying what it does), how it
/// stands and what it hears now ([now]: that line and its tag; left out where the list has no
/// room: its name, in its ring's colour, on one line). A tap opens its page.
class DroneScoutRow extends StatelessWidget {
  const DroneScoutRow({super.key, this.about = true, this.now = true});
  final bool about, now;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: DroneScout.I,
    builder: (context, _) {
      final ds = DroneScout.I, t = timeNow();
      final n = ds.on ? ds.dronesAt(t).length : 0;
      final tag = droneScoutTag(ds, t);
      return Tile(
        icon: Ph.drone,
        color: n > 0 ? C.hot : (ds.on && ds.bridgeOnAt(t) ? C.green : C.muted),
        title: 'DroneScout ds110',
        subtitle: about || now
            ? Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  if (about) const Text('Remote ID bridge: drones on Wi-Fi and Bluetooth, relayed', style: T.meta),
                  if (about && now) const SizedBox(height: 3),
                  if (now) Text(droneScoutLine(ds, t), style: T.code.copyWith(color: n > 0 ? C.hot : null)),
                ],
              )
            : null,
        trailing: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (now && tag != null) ...[tag, const SizedBox(width: 8)],
            const Icon(Ph.caretRight, size: 15, color: C.silkMark),
          ],
        ),
        onTap: () => openDroneScout(context),
      );
    },
  );
}

/// "4 s ago", "2 min ago".
String _ago(DateTime then, DateTime t) {
  final s = t.difference(then).inSeconds;
  return s < 2 ? 'now' : (s < 60 ? '$s s ago' : '${s ~/ 60} min ago');
}

class DroneScoutPane extends StatefulWidget {
  const DroneScoutPane({super.key});
  @override
  State<DroneScoutPane> createState() => _DroneScoutPaneState();
}

class _DroneScoutPaneState extends State<DroneScoutPane> {
  Timer? _tick;

  @override
  void initState() {
    super.initState();
    unawaited(DroneScout.I.open());
    // how long ago, as it goes
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: DroneScout.I,
    builder: (context, _) {
      final ds = DroneScout.I, t = timeNow();
      final drones = ds.on ? ds.dronesAt(t) : const <DsDrone>[];
      // a car's low, wide screen: listening and the bridge beside the drones it relays
      if (CarSplit.of(context)) {
        final tag = droneScoutTag(ds, t);
        return CarSplit(
          side: [
            CarSwitch(
              'DRONESCOUT DS110',
              state: !ds.on ? 'OFF' : (ds.error.isNotEmpty ? 'NOT LISTENING' : (ds.bridgeOnAt(t) ? 'BRIDGE ON' : 'LISTENING')),
              color: !ds.on ? C.silk : (tag?.color ?? C.accent),
              on: ds.on,
              onChanged: (v) => unawaited(DroneScout.I.setOn(v)),
            ),
            if (ds.on) Panel(margin: EdgeInsets.zero, padding: EdgeInsets.zero, child: _Bridge(ds, t)),
            const Text('Remote ID bridge: the drones it hears on Wi-Fi and Bluetooth, relayed here over Bluetooth.', style: T.meta),
          ],
          child: ListView(
            padding: const EdgeInsets.only(bottom: 16),
            children: [
              if (drones.isNotEmpty)
                Group(title: 'Relayed now', icon: Ph.drone, top: 4, trailing: Text('${drones.length}', style: T.code), children: [for (final d in drones) _DroneRow(d, t)])
              else
                const _Setup(),
            ],
          ),
        );
      }
      // heights counted in text lines (larger text, fewer): the setting-up notes while no drone
      // comes, where there is room for them, never a page to scroll
      final line = 18 * MediaQuery.textScalerOf(context).scale(14) / 14;
      return LayoutBuilder(
        builder: (context, box) {
          final lines = box.maxHeight / line;
          return ListView(
            padding: const EdgeInsets.only(bottom: 16),
            children: [
              Group(
                title: 'DroneScout ds110',
                icon: Ph.drone,
                top: 4,
                trailing: droneScoutTag(ds, t),
                children: [
                  Tile(
                    title: 'Listen for it',
                    subtitle: lines < 18
                        ? null
                        : Text(ds.on ? 'Over Bluetooth, while the app is open' : 'Remote ID it relays: Wi-Fi beacon and NAN, Bluetooth 4 and 5', style: T.meta),
                    trailing: Switch(value: ds.on, onChanged: (v) => unawaited(DroneScout.I.setOn(v))),
                  ),
                  // (short of room with drones listed: its head alone, the drones say it is on)
                  if (ds.on) _Bridge(ds, t, brief: lines < 18 && drones.isNotEmpty),
                ],
              ),
              if (ds.on && drones.isNotEmpty)
                Group(
                  title: 'Relayed now',
                  icon: Ph.drone,
                  top: lines < 18 ? 8 : 20,
                  trailing: Text('${drones.length}', style: T.code),
                  children: [for (final d in drones) _DroneRow(d, t)],
                ),
              if (drones.isEmpty && lines >= 20) const _Setup(),
            ],
          );
        },
      );
    },
  );
}

/// The bridge: heard or not, how loud here, its label; or why the app can't listen.
class _Bridge extends StatelessWidget {
  const _Bridge(this.ds, this.t, {this.brief = false});
  final DroneScout ds;
  final DateTime t;

  /// Its head alone, no line under it.
  final bool brief;

  @override
  Widget build(BuildContext context) {
    final at = ds.bridgeAt;
    final on = ds.bridgeOnAt(t);
    final String head, line;
    if (ds.error.isNotEmpty) {
      head = 'Not listening';
      line = ds.error;
    } else if (at == null) {
      head = ds.listening ? 'Listening' : 'Starting';
      line = 'The bridge is not heard yet: its relay ping or a drone it relays shows it';
    } else {
      head = on ? 'Bridge heard' : 'Bridge not heard lately';
      line = [
        if (ds.bridgeLabel.isNotEmpty) ds.bridgeLabel,
        _ago(at, t),
        if (ds.bridgeRssi != null) '${ds.bridgeRssi} dBm here',
      ].join(' · ');
    }
    return Tile(
      icon: ds.error.isNotEmpty ? Ph.warning : Ph.broadcast,
      color: ds.error.isNotEmpty ? C.amber : (on ? C.green : C.muted),
      title: head,
      subtitle: brief ? null : Text(line, style: ds.error.isNotEmpty ? T.meta.copyWith(color: C.amber) : T.meta),
    );
  }
}

/// A drone it relays: the app's name for it, how the bridge heard it, how high and fast, how long
/// ago; a tap opens its page.
class _DroneRow extends StatelessWidget {
  const _DroneRow(this.d, this.t);
  final DsDrone d;
  final DateTime t;

  @override
  Widget build(BuildContext context) {
    final drone = App.I.m.drones[d.home];
    final note = d.note;
    final how = [
      if (note != null && note.radio.isNotEmpty) radioName(note.radio),
      if (note?.rssi != null) '${note!.rssi} dBm at the bridge',
      if (note?.kind == 'addon') 'add-on',
      if (note?.kind == 'grounded') 'grounded',
      if (note?.errors != null) '${note!.errors} errors',
      if (note == null) '${d.rssi} dBm here',
    ].join(' · ');
    final h = drone?.hagl ?? drone?.alt;
    final fly = [
      if (h != null) '${h.round()} m up',
      if (drone?.spd != null) '${drone!.spd!.toStringAsFixed(1)} m/s',
      if (drone != null && !drone.hasPos) 'no position yet',
      _ago(d.lastAt, t),
    ].join(' · ');
    return Tile(
      icon: Ph.drone,
      art: 'assets/art/marker-mavic.png',
      color: C.hot,
      title: drone?.label ?? d.label,
      subtitle: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (how.isNotEmpty) ...[Text(how, style: T.meta), const SizedBox(height: 3)],
          Text(fly, style: T.code),
        ],
      ),
      onTap: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => DroneDetail(mac: d.home))),
    );
  }
}

/// Setting the bridge up, from BlueMark's manual: what the app needs of it.
class _Setup extends StatelessWidget {
  const _Setup();

  @override
  Widget build(BuildContext context) => Group(
    title: 'Setting it up',
    icon: Ph.info,
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 14),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('Power it over USB. It starts in wireless relay mode, its blue light on.', style: T.meta),
            const SizedBox(height: 6),
            Text('Keep it within about 25 m of $thisMachine: its relay is quiet (-24 dBm), louder on its page.', style: T.meta),
            const SizedBox(height: 6),
            const Text(
              'Its page: its button, then 192.168.50.1 on its Wi-Fi. Relay ping shows the bridge here while it is on; Insert self ID message adds how it heard each drone and how loud.',
              style: T.meta,
            ),
          ],
        ),
      ),
    ],
  );
}
