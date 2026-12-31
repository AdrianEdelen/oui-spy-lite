// Hunting whatever device probes for a Wi-Fi network by name (a probe hunt, data/fox_probe.dart):
// a phone changes the MAC it probes from, not the networks it asks for, so the hunt follows the
// name. Started from the picker alone, never from a device's row (a row is its own device, hunted
// by its MAC): the hunt's ANY DEVICE PROBING FOR A NETWORK and the Foxhunter panel's Hunt a
// network (the networks heard asked for, the most recent first, or one typed by hand), and FIND
// IT on a network once open. Each the way a device's hunt starts, at once and never asked: the
// board switched to Foxhunter if it runs another mode, a running hunt giving way (the board hunts
// one at a time), a toast saying what happened (hunt_stop.dart huntStart), then the foxhunt map on
// it.
// While it runs, its target reads "Any device probing for <name>" wherever a device's would, with
// the MACs heard probing for it ([ProbeMacList]), and no device row is marked HUNTING. A board
// that refused probe hunts (an OUI SPY: they need a Recon's C5; firmware from before them) has
// these actions greyed, never hidden, and says why.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/fox_meter.dart' show foxAgeText;
import '../data/lookup.dart';
import '../data/probes.dart';
import '../data/steady.dart';
import '../main.dart' show App;
import '../theme.dart';
import 'common.dart';
import 'fox_hunt_map.dart' show FoxHuntMapPage;
import 'hunt_stop.dart' show huntArt, huntStart;
import 'proximity_view.dart';

/// The board on this phone hunts the device asking for the network [ssid] (Foxhunter, a probe
/// hunt of that name: as the board printed it, or as the app asked for it).
bool reconHuntsProbe(String ssid) {
  final b = Board.I;
  final p = b.ctl.foxProbe;
  return ssid.isNotEmpty && p.isNotEmpty && b.unified && b.modeId == 'foxhunter' && b.ctl.foxTarget.isEmpty && (probeSame(ssid, p) || probeSame(ssid, b.ctl.foxProbeName));
}

/// Why the board on this phone cannot hunt by network, in a line ('' it has not said it cannot).
String probeRefusalText([Board? board]) {
  final b = board ?? Board.I;
  final r = b.probeRefusal;
  return r.isEmpty ? '' : "${b.whoCap} can't hunt by network: $r.";
}

/// The honest word on a probe hunt of [ssid]: its readings come in bursts, and a common name is
/// asked for by many devices (and a name as the board heard it may hide letters it cannot print).
String probeHuntHint(String ssid) =>
    'Phones probe in bursts, every so often and more often with the screen on: the signal holds its '
    'last reading, with its age, till the next. A common name is probed for by many devices: the MACs '
    'heard probing for it are listed.'
    '${probeMayHideBytes(ssid) ? ' A dot or question mark in the name may stand for a letter the board could not print: if no probe comes, type the name as the phone has it.' : ''}';

/// FIND IT on the device asking for the network [ssid].
void openProbeHunt(BuildContext context, String ssid) {
  if (ssid.isEmpty) return;
  Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => ProximityView(probe: ssid, title: ssid)));
}

/// Hunts any device probing for the network [ssid] (a network picked in the picker, or typed; never
/// from a device's row): on the board on this phone, at once and never asked (hunt_stop.dart
/// huntStart), switching it to Foxhunter as a device's hunt does, a hunt it runs now giving way
/// (one hunt at a time), a toast saying what happened; then, unless [open] is false, the foxhunt
/// map on it (with no board that hunts, FIND IT on the network: what the phone hears of it, and how
/// to hunt it). A board that refused probe hunts is not asked again (the actions are greyed).
/// Returns whether the board was asked.
Future<bool> startProbeHunt(BuildContext context, String ssid, {bool open = true}) async {
  final b = Board.I;
  if (!probeNameOk(ssid)) {
    App.I.m.toast(ssid.isEmpty ? 'No network name to hunt' : 'A network name is $foxProbeMaxBytes bytes at most: that one is ${probeBytes(ssid)}');
    return false;
  }
  var asked = false;
  if (b.unified && b.probeRefusal.isEmpty && !reconHuntsProbe(ssid)) {
    asked = await huntStart(b, 'any device probing for $ssid', () => b.foxHuntProbe(ssid));
    if (!context.mounted) return asked;
  }
  if (open) {
    if (b.unified && b.probeRefusal.isEmpty) {
      unawaited(Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const FoxHuntMapPage())));
    } else {
      openProbeHunt(context, ssid);
    }
  }
  return asked;
}

/// A network's name typed by hand, exactly (capitals and spaces kept: the board matches it byte
/// for byte), with how many of its 32 bytes it takes; null when let be.
Future<String?> askProbeName(BuildContext context, {String initial = ''}) =>
    showDialog<String>(context: context, builder: (_) => _ProbeNameDialog(initial));

class _ProbeNameDialog extends StatefulWidget {
  const _ProbeNameDialog(this.initial);
  final String initial;
  @override
  State<_ProbeNameDialog> createState() => _ProbeNameDialogState();
}

class _ProbeNameDialogState extends State<_ProbeNameDialog> {
  late final ctl = TextEditingController(text: widget.initial)..addListener(_typed);

  void _typed() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    ctl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final name = ctl.text, n = probeBytes(name), ok = probeNameOk(name);
    final notes = [
      '$n of $foxProbeMaxBytes bytes',
      if (n > foxProbeMaxBytes) 'longer than a network name can be',
      if (name.isNotEmpty && name.trim() != name) 'the space at its start or end is kept',
      if (ok && !probePlain(name)) 'it goes to the board as hex',
    ];
    return AskBox(
      title: const Text('Hunt a network'),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text('The device probing for this Wi-Fi network. Type its name as the phone has it: capitals and spaces count.', style: T.meta.copyWith(fontSize: 13, height: 1.4)),
          const SizedBox(height: 12),
          TextField(
            key: const ValueKey('probeName'),
            controller: ctl,
            autofocus: true,
            // a keyboard's suggestion adds a space after the word, which the name has not
            autocorrect: false,
            enableSuggestions: false,
            style: T.row,
            decoration: const InputDecoration(hintText: 'Network name'),
            onSubmitted: (_) {
              if (ok) Navigator.pop(context, name);
            },
          ),
          const SizedBox(height: 8),
          Text(notes.join('  \u00b7  '), style: T.meta.copyWith(fontSize: 12, color: n > foxProbeMaxBytes ? C.red : C.muted)),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel', style: TextStyle(color: C.muted))),
        TextButton(
          onPressed: ok ? () => Navigator.pop(context, name) : null,
          child: Text('Hunt', style: TextStyle(color: ok ? C.accent : C.faint, fontWeight: FontWeight.w600)),
        ),
      ],
    );
  }
}

/// The picker: a network typed by hand, or one of those heard asked for (the most recent first);
/// either hunted at once ([startProbeHunt]; FIND IT on it unless [open] is false). Greyed, with
/// why, on a board that refused probe hunts.
Future<void> pickProbeHunt(BuildContext context, {bool open = true, Probes? probes}) {
  final p = probes ?? Probes.I;
  return showSheet<void>(
    context: context,
    backgroundColor: C.panel,
    isScrollControlled: true,
    builder: (sheet) => ListenableBuilder(
      listenable: Listenable.merge([p, Board.I]),
      builder: (sheet, _) {
        final nets = p.recentNetworks();
        final refused = probeRefusalText();
        final off = refused.isNotEmpty;
        final now = clockNow();
        Future<void> hunt(String name) async {
          Navigator.of(sheet).pop();
          if (context.mounted) await startProbeHunt(context, name, open: open);
        }

        return SafeArea(
          top: false,
          child: SizedBox(
            height: sheetHeight(sheet, 0.75),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 4, 20, 4),
                  child: Text('HUNT A NETWORK', style: T.label),
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 4, 20, 8),
                  child: Text(
                    'The device probing for a Wi-Fi network: a phone changes the MAC it probes from, not the networks it looks for.',
                    style: T.meta.copyWith(fontSize: 13, height: 1.4),
                  ),
                ),
                if (off)
                  Padding(
                    padding: const EdgeInsets.fromLTRB(20, 0, 20, 8),
                    child: Text(refused, style: T.meta.copyWith(fontSize: 13, height: 1.4, color: C.amber)),
                  ),
                Tile(
                  icon: Ph.keyboard,
                  color: C.accent,
                  title: 'Type a network name',
                  off: off,
                  onTap: () async {
                    final n = await askProbeName(sheet);
                    if (n != null) await hunt(n);
                  },
                ),
                SectionHead('Heard asked for', icon: Ph.broadcast, top: 8, trailing: Text('${nets.length}', style: T.code)),
                Expanded(
                  child: nets.isEmpty
                      ? Padding(
                          padding: const EdgeInsets.fromLTRB(20, 4, 20, 8),
                          child: Text('No network asked for by name yet. The ones phones nearby ask for land here, the most recent first.', style: T.meta),
                        )
                      : ListView.builder(
                          padding: EdgeInsets.zero,
                          itemCount: nets.length,
                          itemBuilder: (_, i) => ProbeNetTile(nets[i], now: now, off: off, onTap: () => hunt(nets[i].name)),
                        ),
                ),
              ],
            ),
          ),
        );
      },
    ),
  );
}

/// One network heard asked for: its name (whole), how many devices asked for it and when last;
/// green while the board hunts it. A tap hunts it; greyed ([off]) it takes none.
class ProbeNetTile extends StatelessWidget {
  const ProbeNetTile(this.n, {super.key, required this.now, required this.onTap, this.off = false});
  final ({String name, double last, int devices}) n;
  final double now;
  final VoidCallback onTap;
  final bool off;
  @override
  Widget build(BuildContext context) {
    final on = reconHuntsProbe(n.name);
    return Tile(
      icon: Ph.wifiHigh,
      art: on ? huntArt : null,
      color: on ? C.green : C.amber,
      title: n.name,
      titleColor: on ? C.green : null,
      subtitle: Text(
        '${n.devices} device${n.devices == 1 ? '' : 's'} asked  \u00b7  ${foxAgeText(now - n.last)} ago${on ? '  \u00b7  HUNTING' : ''}',
        style: T.code.copyWith(fontSize: 11.5, color: on ? C.green : null),
      ),
      off: off,
      onTap: onTap,
    );
  }
}

/// The MACs heard asking for the network a probe hunt hunts ([p]), the newest first: each whole
/// (one line, shrunk to fit rather than cut; RANDOM for a random address), the name you gave it,
/// its last signal and when, and its pencil to name it (as its page does); how many in all when
/// more were heard than are listed. A tap opens the device. A name given anywhere shows at once.
class ProbeMacList extends StatelessWidget {
  const ProbeMacList(this.p, {super.key, required this.now});
  final FoxProbes p;
  final double now;
  @override
  Widget build(BuildContext context) {
    if (p.macs.isEmpty) {
      return Padding(
        padding: const EdgeInsets.fromLTRB(18, 0, 18, 8),
        child: Text('No probe for it heard yet. Each MAC heard probing for it goes here, the newest first.', style: T.meta.copyWith(fontSize: 12.5, height: 1.4)),
      );
    }
    // (the names you gave them, drawn again as they change; none in a screen drawn on its own)
    if (!App.ready) return _list('');
    return ListenableBuilder(listenable: App.I.m, builder: (context, _) => _list(null));
  }

  Widget _list(String? alias) => Group(
        children: [
          for (final m in p.macs) _MacRow(m, now: now, alias: alias ?? App.I.m.aliasOf(m.mac)),
          if (p.total > p.macs.length)
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
              child: Text('${p.total} MACs asked for it during the hunt: the newest ${p.macs.length} are listed.', style: T.meta.copyWith(fontSize: 12.5)),
            ),
        ],
      );
}

class _MacRow extends StatelessWidget {
  const _MacRow(this.m, {required this.now, required this.alias});
  final ProbeMac m;
  final double now;
  final String alias;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: () => openDevice(context, m.mac),
    child: Padding(
      padding: const EdgeInsets.fromLTRB(16, 8, 10, 8),
      child: Row(
        children: [
          Expanded(
            child: Wrap(
              spacing: 7,
              runSpacing: 3,
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                // one line, whole: with no room it shrinks to fit, never breaks between its bytes
                FittedBox(
                  fit: BoxFit.scaleDown,
                  alignment: Alignment.centerLeft,
                  child: Text(m.mac, maxLines: 1, softWrap: false, style: T.code.copyWith(color: C.text, fontSize: 13, height: 1.25)),
                ),
                if (Lookup.randomMac(m.mac)) const Tag('Random', color: C.violet),
                // the name you gave it (it wraps, never cut short)
                if (alias.isNotEmpty) Text(alias, style: T.row.copyWith(fontSize: 13, height: 1.25, color: C.accent)),
              ],
            ),
          ),
          const SizedBox(width: 10),
          Text(m.rssi == null ? '- dBm' : '${m.rssi} dBm', style: T.code.copyWith(color: C.rssi(m.rssi), fontSize: 12.5, fontWeight: FontWeight.w600)),
          const SizedBox(width: 3),
          RssiBar(m.rssi),
          const SizedBox(width: 10),
          Text(now - m.ts < 5 ? 'now' : foxAgeText(now - m.ts), style: T.code.copyWith(fontSize: 11.5, color: now - m.ts < 60 ? C.green : C.muted)),
          const SizedBox(width: 2),
          RenamePencil(onTap: () => askRenameDevice(context, m.mac), named: alias.isNotEmpty),
        ],
      ),
    ),
  );
}
