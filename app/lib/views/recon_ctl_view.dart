// The OUI-SPY Recon's modes, run from the app with no AP: the Foxhunter's target, the
// Detector's devices and names (its signatures and presets on their own page), PCAP / BLE
// Sniff sessions, settings and their capture files. Driven by the Recon's console verbs
// (data/recon_ctl.dart), over USB or Bluetooth; the board's own screen has the same controls.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/fox_meter.dart' show foxAgeText;
import '../data/steady.dart';
import '../main.dart' show App;
import '../theme.dart';
import 'cap_files.dart';
import 'common.dart';
import 'fox_hunt_map.dart' show openFoxHuntMap;
import 'hunt_stop.dart';
import 'node_filters_view.dart' show openSignatures;
import 'probe_hunt.dart';

/// Polls the running mode's state while its panel is on screen.
mixin _Poll<W extends StatefulWidget> on State<W> {
  Timer? _t;
  Duration get every => const Duration(seconds: 3);
  void poll();
  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) => poll());
    _t = Timer.periodic(every, (_) => poll());
  }

  @override
  void dispose() {
    _t?.cancel();
    super.dispose();
  }
}

String _bytes(int b) {
  if (b < 1024) return '$b B';
  if (b < 1024 * 1024) return '${(b / 1024).toStringAsFixed(0)} KB';
  return '${(b / (1024 * 1024)).toStringAsFixed(1)} MB';
}

String _agoMs(int ms) {
  final s = ms ~/ 1000;
  if (s < 60) return '${s}s ago';
  if (s < 3600) return '${s ~/ 60}m ago';
  return '${s ~/ 3600}h ago';
}

Widget _btns(List<Widget> bs) => Padding(
  padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
  child: Wrap(spacing: 8, runSpacing: 8, children: bs),
);

Widget _hint(String t) => Padding(
  padding: const EdgeInsets.fromLTRB(18, 2, 18, 8),
  child: Text(t, style: T.meta.copyWith(fontSize: 12.5, height: 1.4)),
);

/// The last OK / ERR the board gave a mode verb, shown under the controls.
class ReconReply extends StatelessWidget {
  const ReconReply(this.b, {super.key});
  final Board b;
  @override
  Widget build(BuildContext context) {
    final r = b.ctl.lastReply;
    if (r.isEmpty) return const SizedBox.shrink();
    final err = r.startsWith('ERR');
    return Padding(
      padding: const EdgeInsets.fromLTRB(18, 0, 18, 8),
      child: Text(r, style: T.code.copyWith(fontSize: 11.5, color: err ? C.red : C.muted)),
    );
  }
}

// ------------------------------------------------------------------ Foxhunter

class ReconFoxCtl extends StatefulWidget {
  const ReconFoxCtl(this.b, {super.key});
  final Board b;
  @override
  State<ReconFoxCtl> createState() => _FoxCtlState();
}

class _FoxCtlState extends State<ReconFoxCtl> with _Poll {
  @override
  void poll() => widget.b.foxStatus();

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) => widget.b.foxNearby());
  }

  /// The name you gave [mac] ('' none, or a panel drawn on its own).
  static String _alias(String mac) => App.ready ? App.I.m.aliasOf(mac) : '';

  /// Names the device hunted, or names it again, as its page does (common.dart): the panel, its
  /// rows, FIND IT and the Recon's screen have it at once.
  Future<void> _rename(String mac) async {
    if (await askRenameDevice(context, mac) && mounted) setState(() {});
  }

  /// A nearby device hunted, at once and never asked (hunt_stop.dart huntStart): the hunt it runs
  /// now gives way, a toast saying so.
  Future<void> _set(String mac) => huntStart(widget.b, huntWho(mac.toUpperCase()), () => widget.b.foxHunt(mac));

  @override
  Widget build(BuildContext context) {
    final b = widget.b, c = b.ctl;
    // a probe hunt (probe_hunt.dart): the device asking for a network, its target that name
    final probe = c.foxTarget.isEmpty ? c.foxProbeName : '';
    final hunting = c.foxTarget.isNotEmpty || probe.isNotEmpty;
    final ph = c.probeHunt, heard = probe.isNotEmpty && probeSame(probe, ph.ssid) ? ph.newest : null;
    final now = clockNow(); // (the console's lines are stamped by it)
    final lately = heard != null && now - heard.$1 < foxProbeHoldS;
    final refused = probeRefusalText(b);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'Hunt setup',
          trailing: probe.isNotEmpty
              ? Tag(lately ? 'Heard' : 'Listening', color: lately ? C.green : C.muted)
              : Tag(c.foxTarget.isEmpty ? 'No target' : (c.foxTracking ? 'Tracking' : 'Searching'), color: c.foxTarget.isEmpty ? C.amber : (c.foxTracking ? C.green : C.muted)),
        ),
        Group(
          children: [
            if (probe.isNotEmpty) ...[
              KV('Target', 'Any device probing for $probe', color: C.text),
              KV('Signal', heard == null ? 'no probe heard' : '${heard.$2} dBm, ${foxAgeText(now - heard.$1)} ago', color: lately ? C.rssi(heard.$2) : C.muted),
              if (c.foxPmac.isNotEmpty) KV('Last probe', '${c.foxPmac}, ${c.foxPagoMs < 0 ? 'never' : _agoMs(c.foxPagoMs)}', monoValue: true),
            ] else ...[
              KV('Target', c.foxTarget.isEmpty ? 'none' : c.foxTarget, monoValue: true, color: c.foxTarget.isEmpty ? C.amber : C.text),
              // the name you gave it, changed from here (Rename below)
              if (c.foxTarget.isNotEmpty && _alias(c.foxTarget).isNotEmpty) KV('Name', _alias(c.foxTarget), color: C.accent),
              KV('Signal', c.foxRssi == 0 ? 'not heard' : '${c.foxRssi} dBm, ${_agoMs(c.foxAgoMs)}', color: c.foxTracking ? C.rssi(c.foxRssi) : C.muted),
            ],
          ],
        ),
        _btns([
          Btn(
            'Type a MAC',
            icon: Ph.keyboard,
            onTap: () async {
              final v = await askText(context, 'Target MAC', c.foxTarget, hint: 'aa:bb:cc:dd:ee:ff');
              if (v != null && v.trim().isNotEmpty) await huntStart(b, huntWho(v.trim().toUpperCase()), () => b.foxHunt(v));
            },
          ),
          // the device hunted by its MAC: named, or named again, as on its page
          if (c.foxTarget.isNotEmpty) Btn(_alias(c.foxTarget).isEmpty ? 'Name it' : 'Rename', icon: Ph.pencilSimple, kind: BtnKind.ghost, onTap: () => _rename(c.foxTarget)),
          // the device asking for a network: one heard asked for, or typed (greyed on a board
          // that refused probe hunts)
          Btn('Hunt a network', icon: Ph.wifiHigh, onTap: refused.isNotEmpty ? null : () => pickProbeHunt(context, open: false)),
          Btn('Refresh nearby', icon: Ph.arrowsClockwise, kind: BtnKind.ghost, onTap: () => b.foxNearby()),
          // the hunt on a map of its own, the whole screen (fox_hunt_map.dart)
          Btn('Foxhunt map', icon: Ph.mapTrifold, kind: BtnKind.ghost, onTap: () => openFoxHuntMap(context)),
          // one tap, as everywhere the hunt shows (hunt_stop.dart): the toast can hunt it again
          if (hunting) Btn('Stop hunting', icon: Ph.stop, color: C.red, onTap: () => stopHunt()),
        ]),
        if (refused.isNotEmpty)
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 18, 8),
            child: Text(refused, key: const ValueKey('probeRefused'), style: T.meta.copyWith(fontSize: 12.5, height: 1.4, color: C.amber)),
          ),
        if (probe.isNotEmpty) ...[
          _hint(probeHuntHint(probe)),
          SectionHead('Heard probing for it', icon: Ph.broadcast, trailing: Text('${ph.total} MAC${ph.total == 1 ? '' : 'S'}', style: T.code)),
          ProbeMacList(ph, now: now),
        ],
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
          child: Wrap(
            spacing: 6,
            runSpacing: 6,
            children: [
              Chip2('Buzzer', icon: Ph.speakerHigh, on: c.foxBuzzer, onTap: () => b.foxSetBuzzer(!c.foxBuzzer)),
              Chip2('LED', icon: Ph.lightbulb, on: c.foxLed, onTap: () => b.foxSetLed(!c.foxLed)),
              // the Recon's live sweep: CONTINUOUS (off) or ONE TURN (on); only from a Recon that says
              if (c.foxSweepMode.isNotEmpty)
                // the spin sweep turns with the Recon's IMU: greyed out on a board that has none
                Chip2('Sweep one turn', icon: Ph.arrowsClockwise, on: c.foxSweepMode == 'once', off: b.family != BoardFamily.recon, onTap: () => b.foxSetSweepMode(c.foxSweepMode != 'once')),
            ],
          ),
        ),
        ReconReply(b),
        SectionHead('Heard nearby', trailing: Text(c.nearTs > 0 ? '${c.near.length} in 30 s' : '', style: T.code)),
        if (c.near.isEmpty)
          _hint('Devices ${b.who} hears show here, strongest first. Tap one to hunt it.')
        else
          Group(
            children: [
              for (final n in c.near.take(30))
                Tile(
                  icon: Ph.bluetooth,
                  art: n.mac == c.foxTarget ? huntArt : null,
                  color: n.mac == c.foxTarget ? C.green : C.violet,
                  // the name you gave it first (as soon as it is given), else the board's
                  title: _alias(n.mac).isNotEmpty ? _alias(n.mac) : (n.name.isEmpty ? n.mac : n.name),
                  titleColor: n.mac == c.foxTarget ? C.green : null,
                  subtitle: Text('${_alias(n.mac).isEmpty && n.name.isEmpty ? '' : '${n.mac}  '}${_agoMs(n.agoMs)}', style: T.code.copyWith(fontSize: 11.5)),
                  trailing: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Text('${n.rssi}', style: T.code.copyWith(color: C.rssi(n.rssi), fontWeight: FontWeight.w600)),
                      const SizedBox(width: 4),
                      RssiBar(n.rssi),
                    ],
                  ),
                  onTap: n.mac == c.foxTarget ? null : () => _set(n.mac),
                ),
            ],
          ),
      ],
    );
  }
}

// ------------------------------------------------------------------ Detector

class ReconDetCtl extends StatefulWidget {
  const ReconDetCtl(this.b, {super.key});
  final Board b;
  @override
  State<ReconDetCtl> createState() => _DetCtlState();
}

class _DetCtlState extends State<ReconDetCtl> with _Poll {
  @override
  Duration get every => const Duration(seconds: 10);
  @override
  void poll() {
    widget.b.detStatus();
    widget.b.detDevices();
  }

  Future<void> _clear(String what, String body, String cmd) async {
    if (await confirm(context, what, body, yes: 'Clear')) await widget.b.detCtl(cmd);
  }

  @override
  Widget build(BuildContext context) {
    final b = widget.b, c = b.ctl;
    final d = c.det;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('Detector setup', trailing: Text(d.isEmpty ? '' : '${c.detFilters} signatures', style: T.code)),
        if (d.isNotEmpty)
          Group(
            children: [
              KV('Devices seen', '${d['devices'] ?? 0}'),
              KV('Session log', '${d['live'] ?? 0} live${d['prev'] == true ? ', previous ${_bytes((d['prev_bytes'] as num?)?.toInt() ?? 0)}' : ''}'),
            ],
          ),
        // what it looks for: its signatures and presets, on their own page (node_filters_view.dart)
        Group(
          children: [
            Tile(
              key: const ValueKey('detSigs'),
              icon: Ph.fingerprint,
              color: C.violet,
              title: d.isEmpty ? 'Signatures' : '${c.detFilters} signature${c.detFilters == 1 ? '' : 's'}',
              titleColor: d.isNotEmpty && c.detFilters == 0 ? C.amber : null,
              subtitle: Text(
                () {
                  final on = [
                    for (final (id, name) in detPresets)
                      if (c.presetOn(id)) name,
                  ];
                  return on.isEmpty ? 'Presets and single signatures: what it looks for' : '${on.join(', ')} on';
                }(),
                style: T.meta,
              ),
              off: b.nodeId.isEmpty,
              onTap: () => openSignatures(context, b.nodeId, tab: 'presets'),
            ),
          ],
        ),
        ReconReply(b),
        SectionHead('Devices', trailing: Text('${c.devices.length}', style: T.code)),
        if (c.devices.isEmpty)
          _hint('Devices that matched a signature show here, newest first. Tap one to name it.')
        else
          Group(
            children: [
              for (final v in c.devices)
                Tile(
                  icon: Ph.bellRinging,
                  color: v.agoMs < 60000 ? C.red : C.muted,
                  title: v.alias.isNotEmpty ? v.alias : v.mac,
                  subtitle: Text('${v.alias.isNotEmpty ? '${v.mac}  ' : ''}${v.filter}  ${_agoMs(v.agoMs)}', maxLines: 2, overflow: TextOverflow.ellipsis, style: T.code.copyWith(fontSize: 11.5)),
                  trailing: Text('${v.rssi}', style: T.code.copyWith(color: C.rssi(v.rssi), fontWeight: FontWeight.w600)),
                  onTap: () async {
                    final n = await askText(context, 'Name ${v.mac}', v.alias, hint: 'up to 32 characters, empty clears');
                    if (n != null) await b.detSetAlias(v.mac, n);
                  },
                ),
            ],
          ),
        _btns([
          Btn('Refresh', icon: Ph.arrowsClockwise, kind: BtnKind.ghost, onTap: poll),
          Btn('Clear devices', icon: Ph.broom, kind: BtnKind.ghost, color: C.amber, onTap: () => _clear('Clear the device list?', '${b.whoCap} forgets every device it matched.', ReconCmd.detClearDevices)),
          Btn('Clear live log', icon: Ph.eraser, kind: BtnKind.ghost, onTap: () => _clear('Clear the live session log?', 'The detections logged since boot go.', ReconCmd.detClearLive)),
          Btn('Clear previous', icon: Ph.eraser, kind: BtnKind.ghost, onTap: () => _clear('Clear the previous session?', 'The session saved on the board\'s flash goes.', ReconCmd.detClearPrev)),
        ]),
      ],
    );
  }
}

// ------------------------------------------------------------------ PCAP and BLE Sniff

class ReconCapCtl extends StatefulWidget {
  const ReconCapCtl(this.b, this.mode, {super.key});
  final Board b;
  final String mode; // pcap | sniff
  @override
  State<ReconCapCtl> createState() => _CapCtlState();
}

class _CapCtlState extends State<ReconCapCtl> with _Poll {
  @override
  Duration get every => const Duration(seconds: 2);
  @override
  void poll() {
    if (widget.b.ctl.dl == null) widget.b.capStatus(widget.mode);
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) => widget.b.capFiles());
  }

  Future<int?> _askInt(String title, Object? cur, String hint) async {
    final v = await askText(context, title, cur == null ? '' : '$cur', hint: hint);
    return v == null ? null : int.tryParse(v.trim());
  }

  @override
  Widget build(BuildContext context) {
    final b = widget.b, m = widget.mode, c = b.ctl, s = c.cap(m);
    final cfg = s.cfg;
    final stColor = switch (s.state) {
      'recording' => C.red,
      'paused' => C.amber,
      'stopped' => C.accent,
      _ => C.muted,
    };
    final dl = c.dl;
    final files = c.files.where((f) => f.mode == m || (m == 'pcap' && f.mode == 'pcap154')).toList();
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(m == 'pcap' ? 'Capture session' : 'Advert capture', trailing: Tag(s.state.isEmpty ? 'waiting' : s.state, color: stColor)),
        if (s.j.isNotEmpty)
          Group(
            children: [
              KV('Session', '${_bytes(s.bytes)} of ${_bytes(s.cap)}'),
              KV(m == 'pcap' ? 'Frames' : 'Adverts', '${s.total}  ·  ${s.pps}/s  ·  dropped ${s.dropped}'),
              KV('Card', s.sd.isEmpty ? '-' : s.sd, color: s.sd == 'NO CARD' ? C.amber : C.text),
              if (s.saved.isNotEmpty) KV('Last saved', s.saved, monoValue: true),
            ],
          ),
        _btns([
          if (!s.live)
            Btn(
              'Record',
              icon: Ph.record,
              color: C.red,
              onTap: () async {
                if (s.state == 'stopped' && !await confirm(context, 'Start a new session?', 'The stopped session is replaced (it is already on the card if one is in).', yes: 'Record')) return;
                await b.capOp(m, 'record');
              },
            ),
          if (s.state == 'recording') Btn('Pause', icon: Ph.pause, kind: BtnKind.ghost, onTap: () => b.capOp(m, 'pause')),
          if (s.state == 'paused') Btn('Resume', icon: Ph.play, kind: BtnKind.ghost, onTap: () => b.capOp(m, 'resume')),
          if (s.live) Btn('Stop and save', icon: Ph.stop, color: C.amber, onTap: () => b.capOp(m, 'stop').then((_) => Future.delayed(const Duration(seconds: 2), b.capFiles))),
          Btn('Clear table', icon: Ph.broom, kind: BtnKind.ghost, onTap: () => b.capOp(m, 'clear')),
        ]),
        ReconReply(b),
        Padding(padding: const EdgeInsets.fromLTRB(18, 8, 16, 6), child: Text('SETTINGS', style: T.silk)),
        if (m == 'pcap') ...[
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
            child: Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                Chip2('Hop', icon: Ph.shuffle, on: cfg['mode'] == 'hop', onTap: () => b.capSet(m, 'mode', 'hop')),
                Chip2('Lock ch ${cfg['chan'] ?? '-'}', icon: Ph.lock, on: cfg['mode'] == 'lock', onTap: () => b.capSet(m, 'mode', 'lock')),
                for (final (bit, name) in const [(1, 'Mgmt'), (2, 'Ctrl'), (4, 'Data')])
                  Chip2(
                    name,
                    on: ((cfg['ftmask'] as num?)?.toInt() ?? 7) & bit != 0,
                    onTap: () {
                      final cur = (cfg['ftmask'] as num?)?.toInt() ?? 7;
                      final n = cur ^ bit;
                      if (n != 0) b.capSet(m, 'ftmask', '$n');
                    },
                  ),
              ],
            ),
          ),
          _btns([
            Btn(
              'Channel',
              icon: Ph.lock,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await _askInt('Lock on channel', cfg['chan'], '1-14');
                if (v != null) await b.capSet(m, 'chan', '$v');
              },
            ),
            Btn(
              'Dwell ${cfg['dwell'] ?? ''} ms',
              icon: Ph.timer,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await _askInt('Dwell per channel (ms)', cfg['dwell'], '100-2000');
                if (v != null) await b.capSet(m, 'dwell', '$v');
              },
            ),
            Btn(
              'BSSIDs',
              icon: Ph.wifiHigh,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await askText(context, 'Only these BSSIDs', '${cfg['bssids'] ?? ''}', hint: 'aa:bb:cc:dd:ee:ff, comma separated; empty = all');
                if (v != null) await b.capSet(m, 'bssids', v);
              },
            ),
            Btn(
              'OUIs',
              icon: Ph.factory,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await askText(context, 'Only these OUIs', '${cfg['ouis'] ?? ''}', hint: 'aa:bb:cc or AABBCC, comma separated; empty = all');
                if (v != null) await b.capSet(m, 'ouis', v);
              },
            ),
          ]),
          _hint(b.hasC5
              ? 'The Recon\'s C5 captures 2.4 and 5 GHz Wi-Fi and 802.15.4; the 802.15.4 frames go in their own file.'
              : 'The board captures 2.4 GHz Wi-Fi on its own radio, taking turns with the mesh and the phone\'s link.'),
        ] else
          _btns([
            Btn(
              'Window ${cfg['window'] ?? ''} ms',
              icon: Ph.timer,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await _askInt('Scan window (ms)', cfg['window'], '10-2000');
                if (v != null) await b.capSet(m, 'window', '$v');
              },
            ),
            Btn(
              'Interval ${cfg['interval'] ?? ''} ms',
              icon: Ph.timer,
              kind: BtnKind.ghost,
              onTap: () async {
                final v = await _askInt('Scan interval (ms)', cfg['interval'], '20-4000');
                if (v != null) await b.capSet(m, 'interval', '$v');
              },
            ),
          ]),
        _btns([
          Btn(
            'Reset settings',
            icon: Ph.arrowCounterClockwise,
            kind: BtnKind.ghost,
            color: C.amber,
            onTap: () async {
              if (await confirm(context, 'Reset the capture settings?', 'Back to the defaults.', yes: 'Reset')) await b.capOp(m, 'reset');
            },
          ),
        ]),
        SectionHead('Capture files', trailing: Text(c.filesTs > 0 ? (c.card ? 'card' : 'no card') : '', style: T.code)),
        if (dl != null)
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 18, 8),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text('Downloading ${dl.name}: ${_bytes(dl.got)} of ${_bytes(dl.size)}', style: T.meta),
                const SizedBox(height: 6),
                LinearProgressIndicator(value: dl.size == 0 ? null : dl.progress, color: C.accent, backgroundColor: C.line),
              ],
            ),
          ),
        if (files.isEmpty)
          _hint(b.family == BoardFamily.recon
              ? 'A session saves itself to the Recon\'s microSD card when it stops. With no card, the stopped session itself is listed here to download.'
              : 'This board has no card: a stopped session is listed here to download.')
        else
          // each file to download or share, a hold to rename or delete it (cap_files.dart)
          Group(
            children: [
              for (final f in files.reversed) CapFileRow(b, f, ringTitle: 'Stopped session (${f.mode})', color: C.sky),
            ],
          ),
        _btns([Btn('Refresh files', icon: Ph.arrowsClockwise, kind: BtnKind.ghost, onTap: b.capFiles)]),
        _hint('Files come over this connection (USB is fast; Bluetooth is slow, about a minute per megabyte).'),
      ],
    );
  }
}

// ------------------------------------------------------------------ Flock-You's prefixes

/// Flock-You's maker prefixes on the board (the Recon's firmware), each on or switched off (kept
/// on it through reboots and mode switches), the noisiest first: in the Flock-You panel of the
/// Board page while Flock-You runs (board_view.dart). Not on the Signatures page, which is the
/// Detector's list alone: the Detector catches Flock cameras with signatures of its own.
class FlockPrefixes extends StatefulWidget {
  const FlockPrefixes(this.b, {super.key});
  final Board b;
  @override
  State<FlockPrefixes> createState() => _FlockPrefixesState();
}

class _FlockPrefixesState extends State<FlockPrefixes> with _Poll {
  @override
  Duration get every => const Duration(seconds: 15);
  bool allOuis = false;

  @override
  void poll() => widget.b.flockOuis();

  Future<void> _flock(FlockOui o, bool on) async {
    if (!on &&
        !await confirm(
          context,
          'Switch off ${o.oui}?',
          'Flock-You stops flagging devices with this maker prefix (kept on ${widget.b.who} through reboots and mode switches), and its catches leave the running session. You can switch it back on here.',
          yes: 'Switch off',
        )) {
      return;
    }
    await widget.b.flockOuiSet(o.oui, on);
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.b,
    builder: (context, _) {
      final b = widget.b, c = b.ctl;
      // the noisiest on top: the one that keeps flagging is the one to switch off
      final ouis = [...c.flockOuis]..sort((x, y) => y.hits != x.hits ? y.hits.compareTo(x.hits) : x.i.compareTo(y.i));
      final off = ouis.where((o) => !o.on).length;
      final shownOuis = allOuis ? ouis : ouis.take(10).toList();
      final listed = c.flockOuisErr.isEmpty && c.flockOuisTs != 0;
      return Column(
        key: const ValueKey('flockPrefixes'),
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Group(
            title: 'Maker prefixes',
            trailing: listed ? Text('${ouis.length - off} on, $off off', style: T.code) : null,
            children: [
              if (!listed)
                Padding(
                  padding: const EdgeInsets.all(16),
                  child: Text(
                    c.flockOuisErr.isNotEmpty ? '${b.whoCap} did not list them (${c.flockOuisErr}). Its firmware may need the update with the prefix list.' : 'Asking ${b.who}...',
                    style: T.meta,
                  ),
                )
              else
                for (final o in shownOuis)
                  Tile(
                    title: o.oui,
                    titleColor: o.on ? null : C.muted,
                    subtitle: Text(o.hits == 0 ? 'no hits since boot' : '${o.hits} hit${o.hits == 1 ? '' : 's'} since boot', style: T.meta.copyWith(color: o.hits > 0 && o.on ? C.amber : C.muted)),
                    trailing: Switch(value: o.on, activeThumbColor: C.accent, onChanged: (v) => _flock(o, v)),
                  ),
            ],
          ),
          if (listed) ...[
            _hint('The maker prefixes Flock-You flags, most hits since boot first. Switch off one that keeps flagging the wrong devices; it stays off through reboots.'),
            // (Switch all back on shows whenever one is off, the long list or not)
            if (ouis.length > 10 || off > 0)
              _btns([
                if (ouis.length > 10) Btn(allOuis ? 'Show the top 10' : 'Show all ${ouis.length}', icon: allOuis ? Ph.caretUp : Ph.caretDown, kind: BtnKind.ghost, onTap: () => setState(() => allOuis = !allOuis)),
                if (off > 0) Btn('Switch all back on', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, onTap: () => b.flockOuiSet('all', true)),
              ]),
          ],
          ReconReply(b),
        ],
      );
    },
  );
}
