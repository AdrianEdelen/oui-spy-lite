// The board on the other end of the console: what it is (family, firmware, the Unified Blue
// mode, its mesh) and the live panel of the mode it runs, with that mode's controls.
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/fleet_key.dart';
import '../data/local_mesh.dart' show selfChannel;
import '../data/net_finder.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'node_filters_view.dart' show openSignatures;
import 'freedriver_view.dart' show FdLink, fdFamily, freedriverState, freedriverText, openFreedriver;
import 'map_maker_view.dart' show MapMakerTile;
import 'recon_card_tile.dart';
import 'recon_ctl_view.dart';
import 'sound_key_view.dart';
import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show theMachine, thisMachine;
import '../data/steady.dart';

class BoardView extends StatelessWidget {
  const BoardView({super.key});

  @override
  Widget build(BuildContext context) => const ReconPage(title: 'BOARD', body: BoardBody());
}

/// The screen's content on its own (the tests render it without the app's header).
class BoardBody extends StatelessWidget {
  const BoardBody({super.key});

  @override
  Widget build(BuildContext context) {
    final b = Board.I;
    return ListenableBuilder(
      listenable: b,
      builder: (context, _) {
        final id = _IdCard(b), rest = [if (b.unified) ..._recon(context, b), ..._modePanel(context, b)];
        // a car's low, wide screen: what the board is beside what can be set on it
        if (CarSplit.of(context)) {
          return CarSplit(
            side: [id.head(), id.again()],
            child: ListView(padding: const EdgeInsets.only(bottom: 16), children: [id.facts(), ...rest]),
          );
        }
        return ListView(padding: const EdgeInsets.only(bottom: 30), children: [id, ...rest]);
      },
    );
  }

  List<Widget> _modePanel(BuildContext context, Board b) {
    final out = <Widget>[
      // a Recon (or the OUI SPY build of its firmware) runs every mode with no AP: its controls
      // come first (recon_ctl_view.dart)
      if (b.unified)
        ...switch (b.modeId) {
          'foxhunter' => [ReconFoxCtl(b, key: const ValueKey('rfox'))],
          'detector' => [ReconDetCtl(b, key: const ValueKey('rdet'))],
          'pcap' => [ReconCapCtl(b, 'pcap', key: const ValueKey('rpcap'))],
          'blesniff' => [ReconCapCtl(b, 'sniff', key: const ValueKey('rsniff'))],
          _ => const <Widget>[],
        },
      ...switch (b.modeId) {
        'foxhunter' => [_Fox(b)],
        'pcap' => [_Pcap(b)],
        'blesniff' => [_BleSniff(b)],
        'flock-wifi' => [_Flock(b)],
        'detector' => [_Detector(b)],
        'axeoff' => _axeoff(context, b),
        'skyspy' => _skyspy(context, b),
        _ => const <Widget>[],
      },
    ];
    if (b.meshDets.isNotEmpty || b.family == BoardFamily.ouispy || b.modeId == 'mesh') out.addAll(_meshFeed(context, b));
    if (!b.recognised || b.modeId == 'selector' || out.isEmpty) out.add(_Unknown(b));
    return out;
  }
}

// ------------------------------------------------------------------ shared bits

// Console times are this phone's clock (or the dashboard's), so no model offset is needed.
String _ago(double ts) {
  if (ts <= 0) return '-';
  final s = (clockNow() - ts).round();
  if (s < 5) return 'just now';
  if (s < 60) return '${s}s ago';
  if (s < 3600) return '${s ~/ 60}m ago';
  return '${s ~/ 3600}h ${(s % 3600) ~/ 60}m ago';
}

class _Row extends StatelessWidget {
  const _Row({required this.title, this.sub = '', this.rssi, this.ts = 0, this.onTap, this.color = C.muted, this.icon});
  final String title, sub;
  final int? rssi;
  final double ts;
  final VoidCallback? onTap;
  final Color color;
  final IconData? icon;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap,
    child: Padding(
      padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
      child: Row(
        children: [
          if (icon != null) ...[IconTile(icon!, color, size: 32), const SizedBox(width: 12)],
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                // (on a car's screen the whole of it)
                Text(title, maxLines: CarScreen.I.on ? null : 1, overflow: CarScreen.I.on ? null : TextOverflow.ellipsis, style: T.row.copyWith(fontSize: 14)),
                if (sub.isNotEmpty) ...[
                  const SizedBox(height: 3),
                  Text(sub, maxLines: CarScreen.I.on ? null : 2, overflow: CarScreen.I.on ? null : TextOverflow.ellipsis, style: T.code.copyWith(fontSize: 11.5)),
                ],
              ],
            ),
          ),
          const SizedBox(width: 8),
          Column(
            crossAxisAlignment: CrossAxisAlignment.end,
            children: [
              if (ts > 0) Text(clock(ts), style: T.code.copyWith(fontSize: 11)),
              if (rssi != null) ...[
                const SizedBox(height: 4),
                Row(
                  children: [
                    Text(
                      '$rssi',
                      style: T.code.copyWith(color: C.rssi(rssi), fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(width: 4),
                    RssiBar(rssi),
                  ],
                ),
              ],
            ],
          ),
        ],
      ),
    ),
  );
}

Widget _empty(String title, String body) => Panel(child: Text('$title. $body', style: T.meta.copyWith(fontSize: 13, height: 1.45)));

Widget _countWrap(Map<Object, int> m, {Color color = C.silk}) {
  final e = m.entries.toList()..sort((a, b) => b.value.compareTo(a.value));
  return Padding(
    padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
    child: Wrap(spacing: 6, runSpacing: 6, children: [for (final x in e) Tag('${x.key}  ${x.value}', color: color)]),
  );
}

Future<int?> _askInt(BuildContext context, String title, int? cur, String hint) async {
  final v = await askText(context, title, cur == null ? '' : '$cur', hint: hint);
  return v == null ? null : int.tryParse(v);
}

Widget _btns(List<Widget> bs) => Padding(
  padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
  child: Wrap(spacing: 8, runSpacing: 8, children: bs),
);

// ------------------------------------------------------------------ identity

class _IdCard extends StatelessWidget {
  const _IdCard(this.b);
  final Board b;
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 0), child: head()),
      facts(),
      _btns([again()]),
    ],
  );

  Widget again() => Btn('Identify again', icon: Ph.magnifyingGlass, onTap: b.attached && !b.probing ? b.probe : null);

  /// What it is and whether it is heard.
  Widget head() => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(b.recognised ? b.summary : 'Not recognised yet', style: T.title.copyWith(fontSize: 22)),
      const SizedBox(height: 4),
      Text(
        !b.attached
            ? 'No console attached.'
            : b.lineCount == 0
            ? 'Nothing heard on the console yet.'
            : '${b.lineCount} lines, last ${_ago(b.lastLine)}.',
        style: T.meta.copyWith(fontSize: 13),
      ),
      const SizedBox(height: 10),
      Wrap(
        spacing: 6,
        runSpacing: 6,
        children: [
          Tag(familyName(b.family), color: b.recognised ? C.accent : C.muted),
          if (b.chip.isNotEmpty) Tag(b.chip),
          if (b.modeId.isNotEmpty) Tag(b.modeLabel, color: C.cyan),
          if (b.pendingMode.isNotEmpty) Tag('Rebooting into ${modeName(b.pendingMode)}', color: C.amber),
        ],
      ),
    ],
  );

  Widget facts() {
    final mesh = b.meshOn == null
        ? 'unknown'
        : b.meshOn!
        ? [
            'on',
            if (b.meshRole.isNotEmpty) b.meshRole,
            if (b.meshCh != null) 'ch ${b.meshCh}',
            if (b.meshRate.isNotEmpty && b.meshRate != 'off') b.meshRate,
            // no fleet key: the mesh never runs in the clear, so it stays off until one is set
            if (b.meshState.isNotEmpty) b.meshState == 'nokey' ? 'off until a fleet key is set' : b.meshState,
          ].join(' · ')
        : 'off';
    return Group(
      title: 'Identity',
      trailing: b.probing ? const SizedBox(width: 12, height: 12, child: CircularProgressIndicator(strokeWidth: 1.5)) : null,
      children: [
        KV('Firmware', b.firmware.isEmpty ? '-' : b.firmware, monoValue: true),
        if (b.version.isNotEmpty) KV('Mode version', b.version, monoValue: true),
        KV('Mode', b.idleOuispy ? 'Idle' : b.modeId.isEmpty ? '-' : '${b.modeLabel}  (${b.modeId})'),
        if (b.fwKind == ouispyBlueKind && b.ctl.wdOn != null)
          KV('Wardriving', b.ctl.wdOn! ? 'On' : 'Off'),
        if (b.family == BoardFamily.ouispy) KV('Build kind', ouispyKindName(b.fwKind)),
        if (b.nodeId.isNotEmpty) KV('Node', b.nodeId, monoValue: true),
        KV('Mesh', mesh, color: b.meshOn == true ? C.green : C.text),
      ],
    );
  }
}

// ------------------------------------------------------------------ Recon

List<Widget> _recon(BuildContext context, Board b) => [
  // what the board on the link does when it catches something: the same switches as its page in
  // Fleet, here where a lone board is looked after
  if (b.nodeId.isNotEmpty && App.ready) _alertGroup(b),
  // a board with no screen joins the fleet from here (the Recon has its own screen for it); the
  // Recon, the fleet's home, takes its fleet key from here too, and nothing else of its mesh
  if (b.ouiSpy) _meshGroup(context, b) else if (b.family == BoardFamily.recon) _reconMeshGroup(context, b),
  if (b.meshOn == false)
    Panel(
      edge: C.amber,
      margin: const EdgeInsets.fromLTRB(16, 8, 16, 4),
      child: Text(
        'The mesh is off on this board. Detections reach the app only when USB FEED is turned on in the board\'s settings, or when the mesh is on.',
        style: T.body.copyWith(fontSize: 13.5),
      ),
    ),
  Group(
    title: 'Web pages',
    children: [
      Tile(
        title: 'Modes\' own Wi-Fi AP and web page',
        subtitle: Text(
          b.ctl.webui == true
              ? 'On: each mode brings up its AP again at its next start.'
              : b.family == BoardFamily.recon
              ? 'Off: every mode runs from the Recon\'s screen and this app, no AP, no IP address.'
              : 'Off: every mode runs from this app, no AP, no IP address.',
          style: T.meta,
        ),
        trailing: Switch(value: b.ctl.webui == true, onChanged: (v) => b.setWebui(v)),
      ),
    ],
  ),
  // the Recon's own Wi-Fi: an OUI SPY has none, so with one it is there greyed out and takes no taps
  Group(
    title: 'Wi-Fi',
    children: [
      Tile(
        off: b.family != BoardFamily.recon,
        title: 'Recon joins its Wi-Fi',
        subtitle: Text(
          b.ctl.wifiOn == false
              ? 'Off: the Recon never joins a network. FAA records it already has (on its card, or from $thisMachine) still show.'
              : 'On: the Recon joins its network for FAA lookups, in short bursts.',
          style: T.meta,
        ),
        trailing: Switch(value: b.family == BoardFamily.recon && b.ctl.wifiOn != false, onChanged: (v) => b.setWifiOn(v)),
      ),
      Tile(
        off: b.family != BoardFamily.recon,
        title: 'Recon Wi-Fi',
        subtitle: Text(
          b.ctl.wifiErr.isNotEmpty
              ? b.ctl.wifiErr
              : b.ctl.wifiSsid == null
              ? 'Asking the Recon...'
              : b.ctl.wifiSsid!.isEmpty
              ? 'No network saved. Set one so the Recon can look drones up in the FAA registry by itself.'
              : '${b.ctl.wifiSsid}  ·  ${b.ctl.wifiPass ? 'password saved' : 'open network'}${b.ctl.wifiTiles.isEmpty ? '' : '  ·  tiles from ${b.ctl.wifiTiles}'}',
          style: T.meta.copyWith(color: b.ctl.wifiErr.isNotEmpty ? C.red : null),
        ),
        trailing: const Icon(Ph.caretRight, size: 15, color: C.silkMark),
        onTap: () => reconWifiSheet(context, b),
      ),
    ],
  ),
  // maps for its card, made here; and the card in its slot: what is in it, formatted by the Recon
  Group(
    title: 'SD card',
    children: [
      const MapMakerTile(card: true),
      ReconCardTile(board: b),
    ],
  ),
  // FREEDRIVER: CHECK (off at every start of the Recon), what it does now, and its networks (a tap)
  Group(
    title: 'FREEDRIVER',
    children: [
      ListenableBuilder(
        listenable: NetFinder.I,
        builder: (context, _) {
          final f = NetFinder.I, link = fdFamily(b), recon = link == FdLink.recon;
          return Tile(
            key: const ValueKey('board-freedriver'),
            off: !recon,
            title: 'Check open networks',
            subtitle: Text(link == FdLink.ouispy || recon && (f.known || f.missing) ? freedriverState(f, link) : freedriverText, style: T.meta),
            trailing: Switch(value: recon && f.on, onChanged: recon && f.canCheck ? (v) => f.setOn(v, b.send) : null),
            onTap: () => openFreedriver(context),
            onLongPress: () => openFreedriver(context), // (its switch held, too)
          );
        },
      ),
    ],
  ),
  // what it looks for: one page with the Detector's signatures and presets, the same page its
  // node opens in Fleet (node_filters_view.dart); Flock-You's prefixes are in Flock-You's panel
  Group(
    title: 'Signatures',
    children: [
      Tile(
        key: const ValueKey('boardSigs'),
        icon: Ph.fingerprint,
        color: C.violet,
        title: '${b.named == 'board' ? 'Board' : b.named} signatures',
        subtitle: Text('What its Detector looks for: single signatures and presets', style: T.meta),
        off: b.nodeId.isEmpty,
        onTap: () => openSignatures(context, b.nodeId),
      ),
    ],
  ),
  Group(
    title: 'Switch mode',
    children: [
      for (final (id, name, what) in blueModes)
        Tile(
          title: name,
          subtitle: Text(what, style: T.meta),
          titleColor: id == b.modeId ? C.accent : null,
          trailing: id == b.modeId ? Tag('Running', color: C.accent) : const Icon(Ph.caretRight, size: 15, color: C.silkMark),
          onTap: id == b.modeId
              ? null
              : () async {
                  final ok = await confirm(
                    context,
                    'Switch to $name?',
                    '${b.whoCap} stops the running mode and starts this one in place: no restart, the phone link and the mesh stay up.${b.family == BoardFamily.recon ? ' (Older firmware restarts for it.)' : ''}',
                    yes: 'Switch',
                    color: C.accent,
                  );
                  if (ok) await b.switchMode(id);
                },
        ),
    ],
  ),
];

/// On a detection: the board on the link beeps and flashes its LED, or stays quiet and still
/// sends what it catches. One Buzzer switch for every detection beep it makes (its firmware sets
/// the Detector's own beep with it), showing what the board says it does (its status, asked for
/// again after each change). The user: "make it sane, and easy to understand".
Widget _alertGroup(Board b) => ListenableBuilder(
  listenable: App.I.m,
  builder: (context, _) {
    final me = App.I.m.nodes[b.nodeId];
    final known = me != null && me.buzzer != null;
    final beep = me?.buzzer == 1, flash = known && me.led != 0;
    Future<void> set({bool? beepOn, bool? flashOn}) async {
      await b.send('audio ${(beepOn ?? beep) ? 1 : 0} ${(flashOn ?? flash) ? 1 : 0}');
      await b.send('status'); // its RST says what it does now
    }

    return Group(
      title: 'On a detection',
      children: [
        Tile(
          off: !known,
          icon: Ph.speakerHigh,
          color: beep ? C.accent : C.muted,
          title: 'Buzzer',
          subtitle: Text(
            !known ? 'Waiting for the ${b.named} to say' : (beep ? 'Beeps each time it detects something' : 'Off: it stays quiet, and still sends what it detects'),
            style: T.meta,
          ),
          trailing: Switch(value: beep, onChanged: known ? (v) => set(beepOn: v) : null),
        ),
        Tile(
          off: !known,
          icon: Ph.lightbulb,
          color: flash ? C.accent : C.muted,
          title: 'Alert LED',
          subtitle: Text(!known ? 'Waiting for the ${b.named} to say' : 'Its LED flashes each time it detects something', style: T.meta),
          trailing: Switch(value: flash, onChanged: known ? (v) => set(flashOn: v) : null),
        ),
      ],
    );
  },
);

/// The OUI SPY's mesh, set from the phone (it has no screen): on or off, its channel, and the
/// fleet key ([_fleetKeyTile]). On joins the fleet as a remote (the Recon is the fleet's home); a
/// change restarts the board to take it, and the phone links again by itself.
Widget _meshGroup(BuildContext context, Board b) {
  final on = b.meshOn == true;
  // its channel: as it answered `mesh`, else as its telemetry says it is on, else (it has said
  // neither yet) the firmware's default, never a guess of the app's own
  final ch = b.meshCh ?? selfChannel(App.I.m.nodes.values, b.nodeId, App.I.m.home) ?? meshDefaultChannel;
  Future<void> apply(bool on, int ch) async {
    await b.send(BlueCmd.mesh(on, 'remote', ch));
    await Future<void>.delayed(const Duration(milliseconds: 400));
    await b.send('reboot');
    App.I.m.toast('${b.named} restarting to ${on ? 'join the mesh on channel $ch' : 'leave the mesh'}: $theMachine links again by itself');
  }

  return Group(
    title: 'Mesh',
    children: [
      Tile(
        icon: Ph.graph,
        color: on ? C.accent : C.muted,
        title: 'On the fleet\'s mesh',
        subtitle: Text(
          on ? '${b.meshRole == 'home' ? 'Home' : 'Remote'} on channel $ch. The Recon is the fleet\'s home.' : 'Off: this board talks to $thisMachine only.',
          style: T.meta,
        ),
        trailing: Switch(value: on, onChanged: (v) => apply(v, ch)),
      ),
      Tile(
        off: !on,
        icon: Ph.broadcast,
        color: on ? C.accent : C.muted,
        title: 'Channel',
        subtitle: Text('Channel $ch: the same as the fleet\'s home', style: T.meta),
        onTap: () async {
          final c = await askOne<int>(context, 'Mesh channel', [for (var i = 1; i <= 11; i++) (i, 'Channel $i', null)], now: ch);
          if (c != null && c != ch) await apply(true, c);
        },
      ),
      _fleetKeyTile(context, b),
    ],
  );
}

/// The Recon's mesh from the phone: its fleet key, and nothing else. The Recon is the fleet's
/// home: its mesh, role and channel are its own screen's (MESH), never set from here. A key comes
/// into use at once, no restart: a mesh that was off for want of one comes up with it (rb_mesh.cpp
/// rbmesh_set_key), and a new one seals the next frame (mesh.cpp meshSetKey).
Widget _reconMeshGroup(BuildContext context, Board b) => Group(title: 'Mesh', children: [_fleetKeyTile(context, b)]);

/// The fleet key, the OUI SPY's and the Recon's alike: whether the board has one, as its status
/// says (key, kfp, kweak), and a new random key or one typed into a masked field. The key goes to
/// the board quietly (never into the console's history, never logged), and the app keeps no copy.
/// The board takes it at once, with no restart. Or by sound (sound_key_view.dart): the board's own
/// key given to the Recon held next to it (a Recon, or the OUI SPY build), or a Recon taking one from
/// the board held next to it; the key goes board to board, never through the app.
Widget _fleetKeyTile(BuildContext context, Board b) {
  final me = App.ready ? App.I.m.nodes[b.nodeId] : null;
  final key = me?.cfg['key'];
  final kfp = '${me?.cfg['kfp'] ?? ''}';
  final weak = me?.cfg['kweak'] == 1;
  final soundGive = key == 1 && b.unified;
  final soundTake = b.family == BoardFamily.recon;
  return Tile(
    icon: Ph.key,
    color: key == 1 ? (weak ? C.amber : C.green) : C.amber,
    title: 'Fleet key',
    subtitle: Text(
      key == 1
          ? weak
                ? 'Set${kfp.isNotEmpty && kfp != 'null' ? ' (fingerprint $kfp)' : ''}, weak: a typed key can be guessed from recorded radio. A new random key cannot'
                : 'Set${kfp.isNotEmpty && kfp != 'null' ? ' (fingerprint $kfp)' : ''}: the same as every node\'s, or it hears nothing'
          : key == 0
          ? 'None: the fleet\'s frames cannot be read without it'
          : 'Asking the board...',
      style: T.meta,
    ),
    onTap: () async {
      final how = await askOne<int>(context, 'Fleet key', [
        (0, 'New random key', null),
        (1, 'Type a key', null),
        if (soundGive) (2, 'Give it by sound', 'To the Recon held next to this ${b.named}'),
        if (soundTake) (3, 'Take one by sound', 'From the Recon or OUI SPY held next to this one'),
      ]);
      if (how == null || !context.mounted) return;
      if (how >= 2) {
        await showSoundKey(context, b, give: how == 2);
        return;
      }
      final String? k;
      if (how == 0) {
        k = await askNewFleetKey(context, b.named);
      } else {
        k = await askText(context, 'Fleet key', '', hint: 'the same key as every node (8-63 characters)', secret: true);
      }
      if (k == null || k.isEmpty) return;
      if (k.length < 8 || k.length > 63 || k.contains(' ')) {
        App.I.m.toast('A fleet key is 8 to 63 characters, no spaces');
        return;
      }
      // a quiet line goes only over this phone's own link (USB or Bluetooth): through the
      // dashboard nothing goes, and the key is never said to be set
      if (!await b.sendQuiet('meshkey $k')) {
        App.I.m.toast('Fleet key not sent: ${b.who} is not linked to $thisMachine by USB or Bluetooth');
        return;
      }
      if (fleetKeyWeak(k)) App.I.m.toast('Fleet key set. It is weak: a random one cannot be guessed');
      await Future<void>.delayed(const Duration(milliseconds: 500));
      await b.send('status'); // its RST says the key is set, with the fingerprint (and kweak)
    },
  );
}

// ------------------------------------------------------------------ Foxhunter

class _Fox extends StatelessWidget {
  const _Fox(this.b);
  final Board b;

  static String hint(int? r) {
    if (r == null) return 'No signal';
    if (r >= -50) return 'Very close';
    if (r >= -65) return 'Close';
    if (r >= -80) return 'Nearby';
    return 'Far';
  }

  @override
  Widget build(BuildContext context) {
    final f = b.fox;
    final live = f.state == 'tracking' && f.rssi != null;
    final sc = switch (f.state) {
      'tracking' => C.green,
      'lost' => C.red,
      'config' => C.amber,
      _ => C.muted,
    };
    final pts = f.history.oldestFirst;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('Foxhunter', trailing: Tag(f.state.isEmpty ? 'waiting' : f.state, color: sc)),
        Panel(
          edge: live ? C.rssi(f.rssi) : null,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text('TARGET', style: T.silk),
              const SizedBox(height: 4),
              // a probe hunt's target is the network the device asks for (probe_hunt.dart)
              b.ctl.foxTarget.isEmpty && b.ctl.foxProbe.isNotEmpty
                  ? Text('Any device probing for ${b.ctl.foxProbeName}', style: T.row.copyWith(fontSize: 14, color: C.soft))
                  : Text(f.target.isEmpty ? (b.unified ? 'None yet: pick one under Hunt setup' : 'Not known (set it on the board\'s AP)') : f.target, style: T.code.copyWith(fontSize: 13.5, color: C.soft)),
              // the name you gave it (Hunt setup's Rename changes it)
              if (f.target.isNotEmpty && b.ctl.foxProbe.isEmpty && App.ready && App.I.m.aliasOf(f.target).isNotEmpty) ...[
                const SizedBox(height: 2),
                Text(App.I.m.aliasOf(f.target), style: T.row.copyWith(fontSize: 14, color: C.accent)),
              ],
              const SizedBox(height: 14),
              Row(
                crossAxisAlignment: CrossAxisAlignment.end,
                children: [
                  Text(live ? '${f.rssi}' : '--', style: T.num.copyWith(fontSize: 64, color: live ? C.rssi(f.rssi) : C.faint, height: 1)),
                  const SizedBox(width: 6),
                  Padding(
                    padding: const EdgeInsets.only(bottom: 8),
                    child: Text('dBm', style: T.meta),
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.end,
                      children: [
                        Text(
                          live ? hint(f.rssi) : (f.state == 'lost' ? 'Target lost' : 'Searching'),
                          textAlign: TextAlign.end,
                          style: T.h2.copyWith(color: live ? C.rssi(f.rssi) : C.muted),
                        ),
                        if (f.last > 0) Text(_ago(f.last), maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta),
                      ],
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 14),
              SizedBox(
                height: 90,
                child: CustomPaint(painter: _Spark(pts.length > 150 ? pts.sublist(pts.length - 150) : pts), size: Size.infinite),
              ),
            ],
          ),
        ),
        if (f.events.isNotEmpty)
          Group(
            title: 'Events',
            children: [
              for (final e in f.events.items.take(10))
                _Row(
                  title: switch (e.what) {
                    'acquired' => 'Target acquired',
                    'reacquired' => 'Target reacquired',
                    _ => 'Target lost',
                  },
                  ts: e.ts,
                  icon: e.what == 'lost' ? Ph.eyeSlash : Ph.crosshair,
                  color: e.what == 'lost' ? C.red : C.green,
                ),
            ],
          ),
      ],
    );
  }
}

/// RSSI over time as bars, -100 dBm at the floor, -30 at the top.
class _Spark extends CustomPainter {
  _Spark(this.pts);
  final List<RssiPoint> pts;
  @override
  void paint(Canvas canvas, Size s) {
    final grid = Paint()
      ..color = C.silkLine
      ..strokeWidth = 1;
    for (final db in [-90, -70, -50]) {
      final y = s.height * (1 - (db + 100) / 70);
      canvas.drawLine(Offset(0, y), Offset(s.width, y), grid);
    }
    if (pts.isEmpty) return;
    const n = 150;
    final w = s.width / n;
    final start = n - pts.length;
    for (final (i, p) in pts.indexed) {
      final v = ((p.rssi + 100) / 70).clamp(0.02, 1.0);
      final h = s.height * v;
      final x = (start + i) * w;
      canvas.drawRect(Rect.fromLTWH(x, s.height - h, math.max(1, w - 1), h), Paint()..color = C.rssi(p.rssi).withValues(alpha: 0.85));
    }
  }

  @override
  bool shouldRepaint(_Spark o) => true;
}

// ------------------------------------------------------------------ PCAP

class _Pcap extends StatefulWidget {
  const _Pcap(this.b);
  final Board b;
  @override
  State<_Pcap> createState() => _PcapState();
}

class _PcapState extends State<_Pcap> {
  Set<int>? pick;

  @override
  Widget build(BuildContext context) {
    final b = widget.b;
    final p = b.pcap;
    final sel = pick ?? (p.hopMask == null ? <int>{} : BlueCmd.channelsOf(p.hopMask!));
    final st = p.status;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('PCAP', trailing: Text('${p.total} frames', style: T.code)),
        if (st.isNotEmpty)
          Group(
            children: [
              KV('Radio', p.hopping ? 'Hopping, now ch ${st['chan']}' : 'Locked on ch ${st['chan']}'),
              KV('Hop mask', '${st['hopmask']}  (${BlueCmd.channelsOf(p.hopMask ?? 0).join(', ')})', monoValue: true),
              KV('Dwell', '${st['dwell']} ms'),
              KV('Frames', '${st['total']}  ·  ${st['pps']}/s  ·  dropped ${st['drop_pcap']}'),
            ],
          ),
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 8, 16, 6),
          child: Text('HOP CHANNELS', style: T.silk),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
          child: Wrap(
            spacing: 6,
            runSpacing: 6,
            children: [
              for (var c = 1; c <= 13; c++)
                Chip2(
                  '$c',
                  on: sel.contains(c),
                  onTap: () => setState(() {
                    final n = {...sel};
                    n.contains(c) ? n.remove(c) : n.add(c);
                    pick = n;
                  }),
                ),
            ],
          ),
        ),
        _btns([
          Btn(
            'Hop ${sel.length} ch  (0x${BlueCmd.hopMaskOf(sel).toRadixString(16).padLeft(4, '0')})',
            icon: Ph.shuffle,
            onTap: sel.isEmpty ? null : () => b.pcapHop(sel).then((_) => b.modeStatus()),
          ),
          Btn(
            'Lock channel',
            icon: Ph.lock,
            kind: BtnKind.ghost,
            onTap: () async {
              final ch = await _askInt(context, 'Lock on channel', p.channel, '1-14');
              if (ch != null) await b.pcapChannel(ch).then((_) => b.modeStatus());
            },
          ),
          Btn(
            'Dwell',
            icon: Ph.timer,
            kind: BtnKind.ghost,
            onTap: () async {
              final ms = await _askInt(context, 'Dwell per channel (ms)', p.dwell, '100-2000');
              if (ms != null) await b.pcapDwell(ms).then((_) => b.modeStatus());
            },
          ),
          Btn('Status', icon: Ph.info, kind: BtnKind.ghost, onTap: b.modeStatus),
        ]),
        if (p.byType.isNotEmpty) ...[const SectionHead('By type'), _countWrap(p.byKind, color: C.sky)],
        if (p.byChan.isNotEmpty) ...[
          const SectionHead('By channel'),
          _countWrap({for (final e in p.byChan.entries) 'ch ${e.key}': e.value}),
        ],
        const SectionHead('Frames'),
        if (p.frames.isEmpty)
          _empty('No frames yet', 'The board prints a line for each frame it captures.')
        else
          Panel(
            padding: const EdgeInsets.fromLTRB(12, 10, 12, 10),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                for (final f in p.frames.items.take(80))
                  Padding(
                    padding: const EdgeInsets.symmetric(vertical: 2.5),
                    child: Text.rich(
                      TextSpan(
                        children: [
                          TextSpan(
                            text: '${clock(f.ts)} ',
                            style: const TextStyle(color: C.faint),
                          ),
                          TextSpan(
                            text: 'ch${f.ch.toString().padRight(3)}',
                            style: const TextStyle(color: C.silk),
                          ),
                          TextSpan(
                            text: '${f.rssi} ',
                            style: TextStyle(color: C.rssi(f.rssi)),
                          ),
                          TextSpan(
                            text: f.kind,
                            style: const TextStyle(color: C.sky),
                          ),
                          if (f.src.isNotEmpty)
                            TextSpan(
                              text: '  ${f.src} > ${f.dst}',
                              style: const TextStyle(color: C.soft),
                            ),
                          TextSpan(text: '  ${f.len}B'),
                          if (f.ssid.isNotEmpty)
                            TextSpan(
                              text: '  "${f.ssid}"',
                              style: const TextStyle(color: C.text),
                            ),
                        ],
                      ),
                      style: T.code.copyWith(fontSize: 11),
                    ),
                  ),
              ],
            ),
          ),
      ],
    );
  }
}

// ------------------------------------------------------------------ BLE Sniff

class _BleSniff extends StatelessWidget {
  const _BleSniff(this.b);
  final Board b;
  @override
  Widget build(BuildContext context) {
    final s = b.ble;
    final st = s.status;
    final devs = s.byLast;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('BLE Sniff', trailing: Text('${s.total} adverts', style: T.code)),
        if (st.isNotEmpty)
          Group(
            children: [
              KV('Scan', 'window ${st['scan_win']} ms  ·  interval ${st['scan_int']} ms'),
              KV('Adverts', '${st['total']}  ·  ${st['pps']}/s  ·  dropped ${st['drop_pcap']}'),
              if (st['state'] != null) KV('Session', '${st['state']}  ·  ${st['session_bytes']} bytes'),
            ],
          ),
        _btns([
          Btn(
            'Window',
            icon: Ph.timer,
            kind: BtnKind.ghost,
            onTap: () async {
              final v = await _askInt(context, 'Scan window (ms)', s.window, '10-2000');
              if (v != null) await b.bleWindow(v).then((_) => b.modeStatus());
            },
          ),
          Btn(
            'Interval',
            icon: Ph.clockClockwise,
            kind: BtnKind.ghost,
            onTap: () async {
              final v = await _askInt(context, 'Scan interval (ms)', s.interval, '20-4000');
              if (v != null) await b.bleInterval(v).then((_) => b.modeStatus());
            },
          ),
          Btn('Status', icon: Ph.info, kind: BtnKind.ghost, onTap: b.modeStatus),
        ]),
        SectionHead('Devices', trailing: Text('${devs.length}', style: T.code)),
        if (devs.isEmpty)
          _empty('No adverts yet', 'Each advert the board hears shows up here, grouped by address.')
        else
          Group(
            children: [
              for (final d in devs.take(40))
                _Row(
                  title: d.name.isNotEmpty ? d.name : (d.mfrName.isNotEmpty ? d.mfrName : d.mac),
                  sub: '${d.mac}  ${d.addrType}  ×${d.count}  best ${d.best}${d.svc.isNotEmpty ? '  svc ${d.svc}' : ''}',
                  rssi: d.rssi,
                  ts: d.last,
                  icon: Ph.bluetooth,
                  color: C.violet,
                  onTap: () => openDevice(context, d.mac),
                ),
            ],
          ),
        if (s.adverts.isNotEmpty) ...[
          const SectionHead('Adverts'),
          Panel(
            padding: const EdgeInsets.fromLTRB(12, 10, 12, 10),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                for (final a in s.adverts.items.take(60))
                  Padding(
                    padding: const EdgeInsets.symmetric(vertical: 2.5),
                    child: Text.rich(
                      TextSpan(
                        children: [
                          TextSpan(
                            text: '${clock(a.ts)} ',
                            style: const TextStyle(color: C.faint),
                          ),
                          TextSpan(
                            text: 'ch${a.ch ?? '?'} ',
                            style: const TextStyle(color: C.silk),
                          ),
                          TextSpan(
                            text: '${a.rssi} ',
                            style: TextStyle(color: C.rssi(a.rssi)),
                          ),
                          TextSpan(
                            text: a.pdu,
                            style: const TextStyle(color: C.violet),
                          ),
                          TextSpan(
                            text: '  ${a.mac}',
                            style: const TextStyle(color: C.soft),
                          ),
                          if (a.name.isNotEmpty)
                            TextSpan(
                              text: '  "${a.name}"',
                              style: const TextStyle(color: C.text),
                            ),
                          if (a.mfrName.isNotEmpty) TextSpan(text: '  ${a.mfrName}'),
                        ],
                      ),
                      style: T.code.copyWith(fontSize: 11),
                    ),
                  ),
              ],
            ),
          ),
        ],
      ],
    );
  }
}

// ------------------------------------------------------------------ Flock-You

class _Flock extends StatelessWidget {
  const _Flock(this.b);
  final Board b;
  @override
  Widget build(BuildContext context) {
    final f = b.flock;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('Flock-You', trailing: Text('${f.dets.length} detections', style: T.code)),
        Group(
          title: 'Beep per tier',
          trailing: HeadKey(
            onTap: b.flockConfig,
            child: Text('READ', style: T.silk.copyWith(color: C.accent)),
          ),
          children: [
            if (f.beepMask == null)
              Padding(
                padding: const EdgeInsets.all(16),
                child: Text('Tap READ to load the board\'s beep settings.', style: T.meta),
              ),
            if (f.beepMask != null)
              for (var t = 0; t < flockTierNames.length; t++)
                SwitchListTile(
                  dense: true,
                  title: Text('Tier $t · ${flockTierNames[t]}', style: T.item.copyWith(fontSize: 14)),
                  subtitle: Text(f.tiers.where((x) => x.tier == t).firstOrNull?.method ?? '', style: T.code.copyWith(fontSize: 11)),
                  value: f.tierBeeps(t),
                  onChanged: (v) => b.flockSetBeep(t, v),
                ),
          ],
        ),
        // its maker prefixes, each on or off (recon_ctl_view.dart): the Recon's firmware, on a
        // Recon or the OUI SPY build of it
        if (b.unified) FlockPrefixes(b, key: const ValueKey('flockPanelPrefixes')),
        const SectionHead('Detections'),
        if (f.dets.isEmpty)
          _empty('Nothing yet', 'Flock cameras and their kin show up here as the board hears them.')
        else
          Group(
            children: [
              for (final d in f.dets.items.take(60))
                _Row(
                  title: d.ssid.isNotEmpty ? d.ssid : (d.name.isNotEmpty ? d.name : d.mac),
                  sub: '${d.mac}  ${d.method}  tier ${d.tier ?? '-'}${d.ble ? '' : '  ch ${d.channel}'}',
                  rssi: d.rssi,
                  ts: d.ts,
                  icon: d.ble ? Ph.bluetooth : Ph.wifiHigh,
                  color: d.ble ? C.violet : C.sky,
                  onTap: () => openDevice(context, d.mac),
                ),
            ],
          ),
      ],
    );
  }
}

// ------------------------------------------------------------------ Detector

class _Detector extends StatelessWidget {
  const _Detector(this.b);
  final Board b;

  Widget _det(BuildContext context, DetectorDet d) => _Row(
    title: d.alias.isNotEmpty ? d.alias : (d.name.isNotEmpty ? d.name : d.mac),
    sub: [d.mac, if (d.method.isNotEmpty) d.method, if (d.signature.isNotEmpty) d.signature, if (d.hits != null) '×${d.hits}'].join('  '),
    rssi: d.rssi,
    ts: d.ts,
    icon: Ph.bluetooth,
    color: C.violet,
    onTap: () => openDevice(context, d.mac),
  );

  @override
  Widget build(BuildContext context) {
    final s = b.det;
    final st = s.status;
    Future<void> clear(bool prev) async {
      final ok = await confirm(
        context,
        prev ? 'Clear the previous session?' : 'Clear live detections?',
        prev ? 'The board deletes the saved previous session from its flash.' : 'The board forgets the detections of this session.',
        yes: 'Clear',
      );
      if (ok) await b.detClear(prev: prev);
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('Detector', trailing: s.dumping.isNotEmpty ? Tag('Dumping ${s.dumping}', color: C.amber) : null),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: ActionStrip([
            ('Dump live', Ph.downloadSimple, C.accent, () => b.detDump()),
            ('Dump prev', Ph.clockCounterClockwise, C.accent, () => b.detDump(prev: true)),
            ('Clear live', Ph.trash, C.red, () => clear(false)),
            ('Clear prev', Ph.trash, C.red, () => clear(true)),
            ('Status', Ph.info, C.text, b.modeStatus),
          ]),
        ),
        if (st.isNotEmpty)
          Group(
            children: [
              KV('Live', '${st['live_count']} devices'),
              KV('Previous', st['prev_exists'] == true ? '${st['prev_bytes']} bytes saved' : 'none'),
              if (st['uptime_s'] != null) KV('Up', dur(st['uptime_s'] as num)),
            ],
          ),
        const SectionHead('Live'),
        if (s.live.isEmpty)
          _empty('No detections yet', 'The board prints a line the first time it sees a device on its list.')
        else
          Group(children: [for (final d in s.live.items.take(60)) _det(context, d)]),
        if (s.dumpLive.isNotEmpty) Group(title: 'Dump · live · ${clock(s.dumpLiveTs)}', children: [for (final d in s.dumpLive.take(100)) _det(context, d)]),
        if (s.dumpPrev.isNotEmpty) Group(title: 'Dump · previous · ${clock(s.dumpPrevTs)}', children: [for (final d in s.dumpPrev.take(100)) _det(context, d)]),
      ],
    );
  }
}

// ------------------------------------------------------------------ AXEOFF, Sky Spy, the feed

List<Widget> _axeoff(BuildContext context, Board b) {
  final a = b.axe;
  return [
    SectionHead('AXEOFF', trailing: Tag(a.state.isEmpty ? 'idle' : a.state, color: a.state == 'TRACKING' ? C.red : C.muted)),
    if (a.dets.isEmpty)
      _empty('No Axon gear heard', 'Body cams, tasers and in-car units show up here.')
    else
      Group(
        children: [
          for (final d in a.dets.items.take(60))
            _Row(
              title: d.note.isNotEmpty ? d.note : d.type,
              sub: '${d.mac}  ${d.type}  ${d.match}',
              rssi: d.rssi,
              ts: d.ts,
              icon: d.ble ? Ph.bluetooth : Ph.wifiHigh,
              color: C.red,
              onTap: () => openDevice(context, d.mac),
            ),
        ],
      ),
  ];
}

List<Widget> _skyspy(BuildContext context, Board b) {
  final s = b.sky;
  final drones = s.byLast;
  return [
    SectionHead('Sky Spy', trailing: s.statusTs > 0 ? Text('${s.status['status'] ?? ''} · ${_ago(s.statusTs)}', style: T.code) : null),
    if (drones.isEmpty)
      _empty('No drones', 'Remote ID broadcasts show up here.')
    else
      Group(
        children: [
          for (final d in drones.take(40))
            _Row(
              title: d.basicId.isNotEmpty ? d.basicId : d.mac,
              sub: [
                d.mac,
                if (d.band.isNotEmpty) '${d.band}${d.channel != null ? ' ch ${d.channel}' : ''}',
                if (d.hasPos) '${d.lat!.toStringAsFixed(5)}, ${d.lon!.toStringAsFixed(5)}',
                if (d.alt != null) '${d.alt} m',
                '×${d.count}',
              ].join('  '),
              rssi: d.rssi,
              ts: d.last,
              icon: Ph.drone,
              color: C.hot,
              onTap: () => openDevice(context, d.mac, drone: true),
            ),
        ],
      ),
  ];
}

List<Widget> _meshFeed(BuildContext context, Board b) => [
  SectionHead(b.family == BoardFamily.ouispy ? 'Detections' : 'Detections on the feed', trailing: Text('${b.meshDets.length}', style: T.code)),
  if (b.meshDets.isEmpty)
    _empty('Nothing yet', 'Detections this board prints show up here.')
  else
    Group(
      children: [
        for (final d in b.meshDets.items.take(60))
          _Row(
            title: d.desc.isNotEmpty ? d.desc : d.mac,
            sub: '${d.mac}  ${d.type}  ${d.node}',
            rssi: d.rssi,
            ts: d.ts,
            icon: d.dom == 'wifi' ? Ph.wifiHigh : Ph.bluetooth,
            color: C.dom(d.dom),
            onTap: () => openDevice(context, d.mac),
          ),
      ],
    ),
];

class _Unknown extends StatelessWidget {
  const _Unknown(this.b);
  final Board b;
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(20, 12, 20, 0),
        child: Text(
          b.modeId == 'selector'
              ? 'The board is in its mode selector. Join its Wi-Fi and pick a mode there; this board has no serial mode switch.'
              : 'Tap Identify again to ask the board what it is. Quiet modes (Foxhunter, Sky Spy, AXEOFF) are recognised once they print a detection.',
          style: T.body.copyWith(fontSize: 13.5),
        ),
      ),
      const SectionHead('Console'),
      if (b.lines.isEmpty)
        _empty('Silent', 'No lines from the board yet.')
      else
        Panel(
          padding: const EdgeInsets.fromLTRB(12, 10, 12, 10),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              for (final l in b.lines.items.take(50))
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 2),
                  child: Text('${clock(l.ts)}  ${l.line}', style: T.code.copyWith(fontSize: 11)),
                ),
            ],
          ),
        ),
    ],
  );
}


/// The Recon's own Wi-Fi network: type its name and password here and the Recon saves it.
/// The password goes to the Recon only; it is never read back or shown.
Future<void> reconWifiSheet(BuildContext context, Board b) async {
  final ssid = TextEditingController(text: b.ctl.wifiSsid ?? '');
  final pass = TextEditingController();
  var show = false;
  String err = '';
  final r = await showDialog<String>(
    context: context,
    builder: (c) => StatefulBuilder(
      builder: (c, set) => AskBox(
        title: const Text('Recon Wi-Fi'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text('The Recon joins this network for FAA lookups.', style: T.meta),
            const SizedBox(height: 10),
            TextField(controller: ssid, autofocus: ssid.text.isEmpty, style: T.row, decoration: const InputDecoration(labelText: 'Network name')),
            TextField(
              controller: pass,
              obscureText: !show,
              autocorrect: false,
              enableSuggestions: false,
              style: T.row,
              decoration: InputDecoration(
                label: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(b.ctl.wifiPass ? 'Password (type it again to change)' : 'Password (blank: open network)')),
                suffixIcon: IconButton(icon: Icon(show ? Ph.eyeSlash : Ph.eye, size: 18), onPressed: () => set(() => show = !show)),
              ),
            ),
            if (err.isNotEmpty) Padding(padding: const EdgeInsets.only(top: 8), child: Text(err, style: T.meta.copyWith(color: C.red))),
          ],
        ),
        actions: [
          if ((b.ctl.wifiSsid ?? '').isNotEmpty) TextButton(onPressed: () => Navigator.pop(c, 'forget'), child: const Text('Forget')),
          TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
          TextButton(
            onPressed: () {
              final n = ssid.text.trim(), p = pass.text;
              final e = n.isEmpty
                  ? 'Type the network name.'
                  : n.contains('"')
                  ? 'The name cannot contain a quote mark.'
                  : n.length > 32
                  ? 'Network names are 32 characters at most.'
                  : p.isNotEmpty && (p.length < 8 || p.length > 64)
                  ? 'Wi-Fi passwords are 8 to 64 characters.'
                  : p != p.trim()
                  ? 'The password cannot start or end with a space.'
                  : '';
              if (e.isNotEmpty) return set(() => err = e);
              Navigator.pop(c, 'save');
            },
            child: const Text('Save'),
          ),
        ],
      ),
    ),
  );
  // (the fields are still on the closing box: nothing to dispose of yet, and nothing holds them after it)
  final n = ssid.text.trim(), p = pass.text;
  if (r == 'forget') {
    await b.wifiForget();
  } else if (r == 'save') {
    await b.wifiSet(n, p);
  }
}
