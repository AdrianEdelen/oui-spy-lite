// Settings > Connections on a computer: every board on its USB (each Espressif port the app sees:
// a Recon's S3 and its C5, OUI SPY boards, mesh sensor nodes, any other), each by its fleet name
// or alias with what it runs and its MAC, the one the app uses now, and which to use: automatic,
// or one picked (kept, and taken at once). The board in use can be let go of, its port then free
// for a flash or the oui-spy-recon MCP bridge, and taken back afterwards (mac_serial.dart). Only
// while Board on USB is on; a phone has none of it.
import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../data/firmware.dart' show fwNames;
import '../data/mac_serial.dart';
import '../data/store.dart';
import '../main.dart';
import '../theme.dart';
import 'shown.dart' show SelectBuilder;

/// What a port's status line says it runs, in words; '' not yet known.
String usbKindName(String kind) => switch (kind) {
  '' => '',
  'fpv58' => 'Recon C5 (FPV receiver)',
  _ => fwNames[kind] ?? kind,
};

/// What the fleet says the node with [id] runs (its build stamp), '' when it does not know.
String _fleetKind(String id) {
  final n = App.I.m.nodes[id];
  if (n == null || (n.fw.isEmpty && !n.sensed)) return '';
  return switch (n.kind) {
    'recon' => 'OUI SPY Recon',
    'OUI SPY' => 'OUI SPY',
    'sensor' => 'Mesh sensor',
    'sky-spy' => 'Sky-Spy',
    'wardriver' => 'Wardriver',
    'wardriver gps' => 'GPS wardriver',
    'gps' => 'GPS node',
    'mesh link' => 'Mesh link',
    _ => 'OUI SPY detector',
  };
}

/// [p]'s own name here: its fleet name, else the name given its MAC; '' none.
String usbAlias(UsbPortSeen p) {
  final m = App.I.m, id = p.id;
  if (id.isNotEmpty) {
    final a = m.nodes[id]?.alias ?? '';
    if (a.isNotEmpty) return a;
    final s = '${MeshStore.I.nodes[id]?['alias'] ?? ''}';
    if (s.isNotEmpty) return s;
  }
  return p.mac.isEmpty ? '' : m.aliasOf(p.mac);
}

/// [p] by the name it has here ([usbAlias]), else what it is and its node id.
String usbPortName(UsbPortSeen p) {
  final a = usbAlias(p), id = p.id;
  if (a.isNotEmpty) return a;
  final what = switch (p.kind) {
    'reconblue' => 'Recon',
    'sensor' => 'Mesh sensor',
    'fpv58' => 'Recon C5',
    final k when MacUsb.boardKinds.contains(k) => 'OUI SPY',
    '' => switch (_fleetKind(id)) {
      'OUI SPY Recon' => 'Recon',
      '' => 'Board',
      final f => f,
    },
    _ => 'Board',
  };
  return id.isEmpty ? what : '$what $id';
}

/// The board on USB in use now, as the header and Settings name it beside what it is: its own
/// name, else its node id ('' none).
String usbInUseName() {
  final f = MacUsb.I, b = f?.board;
  if (f == null || b == null) return '';
  final p = UsbPortSeen(b.key, UsbPortState.inUse, info: b.info, kind: f.kinds[b.key] ?? '', id: f.idOf(b.key));
  final a = usbAlias(p);
  return a.isNotEmpty ? a : p.id;
}

/// What the group shows: it is drawn again when this changes.
String usbBoardsSig() {
  final f = MacUsb.I;
  if (f == null) return '';
  return [
    f.pick,
    f.letGone,
    f.letGoKey,
    App.I.usb?.c.up ?? false,
    for (final p in f.seen) '${p.key}:${p.state.name}:${p.kind}:${p.path}:${p.why}:${usbPortName(p)}',
  ].join('|');
}

IconData _icon(UsbPortSeen p) {
  final k = p.kind.isNotEmpty ? p.kind : _fleetKind(p.id);
  return switch (k) {
    'reconblue' || 'OUI SPY Recon' => Ph.monitor,
    'sensor' || 'Mesh sensor' => Ph.person,
    'fpv58' => Ph.videoCamera,
    'skyspy' || 'Sky-Spy' => Ph.drone,
    'wardrive' || 'gpswd' || 'Wardriver' || 'GPS wardriver' => Ph.mapPin,
    'gps' || 'GPS node' => Ph.gpsFix,
    '' => Ph.usb,
    _ => Ph.broadcast,
  };
}

/// Settings > Connections: the boards on USB and which one the app uses (a computer, Board on
/// USB on).
class UsbBoards extends StatelessWidget {
  const UsbBoards({super.key});

  // drawn again when what it shows changes, not with every line a board sends (and not only when
  // Settings is: it is a const child there)
  @override
  Widget build(BuildContext context) => SelectBuilder<String>(listenable: App.I.m, select: usbBoardsSig, builder: _group);

  Widget _group(BuildContext context) {
    final f = MacUsb.I;
    if (f == null) return const SizedBox.shrink();
    final seen = f.seen;
    return Group(
      title: 'Boards on USB',
      trailing: Text(f.letGone ? 'Let go' : (f.pick.isEmpty ? 'Automatic' : 'Picked'), style: T.meta.copyWith(color: f.letGone ? C.amber : C.muted)),
      children: [
        _Choice(
          key: const ValueKey('usb-auto'),
          icon: Ph.magicWand,
          color: C.accent,
          title: 'Automatic',
          lines: const ['The board in use stays; else the one used last, then a Recon, then an OUI SPY. A port not known yet is listened to (nothing written) while no board is in use.'],
          picked: f.pick.isEmpty,
          onTap: () => App.I.pickUsb(''),
        ),
        for (final p in seen) _row(f, p),
        if (seen.isEmpty)
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
            child: Text('Nothing on USB: plug a Recon or an OUI SPY into $thisMachine.', style: T.meta),
          ),
      ],
    );
  }

  Widget _row(MacUsb f, UsbPortSeen p) {
    final up = App.I.usb?.c.up ?? false;
    final (String tag, Color tc) = switch (p.state) {
      UsbPortState.inUse => up ? ('In use', C.green) : ('Opening', C.amber),
      UsbPortState.letGo => ('Let go', C.amber),
      UsbPortState.away => ('Not plugged in', C.amber),
      UsbPortState.board => ('Ready', C.accent),
      UsbPortState.listening => ('Listening', C.amber),
      UsbPortState.busy => (p.why.contains('busy') ? 'Busy' : 'Not opened', C.amber),
      UsbPortState.silent => ('Silent', C.silk),
      UsbPortState.unknown => ('Not yet known', C.silk),
      UsbPortState.notBoard => ('Not a board', C.silk),
    };
    final kind = usbKindName(p.kind);
    final fleet = kind.isEmpty ? _fleetKind(p.id) : '';
    final what = kind.isNotEmpty ? kind : (fleet.isNotEmpty ? '$fleet in the fleet; not yet heard on USB' : 'Kind not yet known');
    final note = switch (p.state) {
      UsbPortState.inUse => up ? 'The app uses this board now.' : 'The app is opening its port.',
      UsbPortState.letGo => 'Let go of: its port is free for a flash or the MCP bridge until you take it back.',
      UsbPortState.away => 'Picked. Not plugged in: used as soon as it is.',
      UsbPortState.board => f.pick == p.key ? 'Picked.' : '',
      UsbPortState.listening => 'Listening for its status line; nothing is written to it.',
      UsbPortState.busy => 'Could not open it: ${p.why}. Tried again shortly.',
      UsbPortState.silent => 'Said nothing yet: a board prints its status line while its mesh is on or a phone is linked.',
      UsbPortState.unknown => 'Listened to before it is used; nothing is written to it.',
      UsbPortState.notBoard => 'The app never writes to it.',
    };
    final macLine = [p.mac.isEmpty ? 'MAC not yet known' : p.mac, if (p.here) p.path.split('/').last];
    final picked = f.pick == p.key;
    final Widget? action = switch (p.state) {
      UsbPortState.inUse => Btn('Let go', key: ValueKey('usb-letgo-${p.key}'), icon: Ph.eject, color: C.amber, onTap: App.I.letGoUsb),
      UsbPortState.letGo => Btn('Take back', key: ValueKey('usb-takeback-${p.key}'), icon: Ph.plugsConnected, onTap: App.I.takeBackUsb),
      _ => null,
    };
    return _Choice(
      key: ValueKey('usb-port-${p.key}'),
      icon: _icon(p),
      color: switch (p.state) {
        UsbPortState.inUse => up ? C.green : C.amber,
        UsbPortState.letGo || UsbPortState.away => C.amber,
        UsbPortState.board => C.accent,
        _ => C.silk,
      },
      title: usbPortName(p),
      tag: (tag, tc),
      lines: [what, if (note.isNotEmpty) note],
      code: macLine.join('  ·  '),
      picked: picked,
      // a pick mark for what can be picked; the board in use and the one let go have their button
      showMark: action == null && p.pickable,
      action: action,
      off: !p.pickable,
      onTap: switch (p.state) {
        UsbPortState.notBoard => null,
        UsbPortState.away => null,
        UsbPortState.letGo => () => f.pick.isEmpty || picked ? App.I.takeBackUsb() : App.I.pickUsb(p.key),
        UsbPortState.inUse => picked ? null : () => App.I.pickUsb(p.key),
        _ => () => App.I.pickUsb(p.key),
      },
    );
  }
}

/// One row: its icon, name and state, what it is, its MAC and port, and its pick mark or button.
class _Choice extends StatelessWidget {
  const _Choice({
    super.key,
    required this.icon,
    required this.color,
    required this.title,
    required this.lines,
    required this.picked,
    this.tag,
    this.code = '',
    this.showMark = true,
    this.action,
    this.off = false,
    this.onTap,
  });
  final IconData icon;
  final Color color;
  final String title, code;
  final (String, Color)? tag;
  final List<String> lines;
  final bool picked, showMark, off;
  final Widget? action;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final row = InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 10, 12, 10),
        child: Row(
          children: [
            IconTile(icon, color),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // the tag after the name, or under it when they don't fit; nothing cut short
                  Wrap(
                    spacing: 8,
                    runSpacing: 4,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(title, style: T.row),
                      if (tag case (final t, final c)) Tag(t, color: c),
                    ],
                  ),
                  for (final l in lines) ...[const SizedBox(height: 2), Text(l, style: T.meta)],
                  if (code.isNotEmpty) ...[const SizedBox(height: 3), Text(code, style: T.code)],
                ],
              ),
            ),
            if (action != null) ...[const SizedBox(width: 10), action!],
            if (showMark) ...[
              const SizedBox(width: 10),
              Icon(picked ? PhF.radioButton : Ph.circle, size: 20, color: picked ? C.accent : C.silkMark),
            ],
          ],
        ),
      ),
    );
    // what can never be used: greyed, and it takes no taps
    return off ? IgnorePointer(child: Opacity(opacity: 0.38, child: row)) : row;
  }
}
