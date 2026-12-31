// PCAP: the Recon's every radio at once (data/capture.dart), as a live packet list in the
// manner of Wireshark: newest on top, one row a packet (time, radio and channel, signal,
// frame type, from and to, SSID or name, length), narrowed by radio and the shared search.
// Every packet whole is on the Recon's card as a .pcapng: Files on the card lists them, each to
// download to the phone or share (to Wireshark, or anywhere), and a hold renames or deletes one
// (cap_files.dart).
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:intl/intl.dart';

import '../data/blue_modes.dart';
import '../data/capture.dart';
import '../data/probe_intel.dart';
import '../data/usb_link.dart' show boardLinks;
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'cap_files.dart';
import 'feed_view.dart';
import 'probes_view.dart';
import 'search_view.dart';
import 'shown.dart';
import '../data/desk.dart' show machineName, thisMachine;

const _rname = {'w2': '2.4 GHz', 'w5': '5 GHz', 'zb': 'Zigbee', 'ble': 'BLE'};
const _rshort = {'w2': '2.4', 'w5': '5G', 'zb': 'ZB', 'ble': 'BLE'};
const _rates = [10, 20, 50, 100];
Color _rcolor(String r) => switch (r) {
  'w2' => C.cyan,
  'w5' => C.violet,
  'zb' => C.lime,
  'ble' => C.hot,
  _ => C.muted,
};
IconData _ricon(String r) => switch (r) {
  'ble' => Ph.bluetooth,
  'zb' => Ph.hexagon,
  _ => Ph.wifiHigh,
};

class CaptureView extends StatefulWidget {
  const CaptureView({super.key});
  @override
  State<CaptureView> createState() => _CaptureViewState();
}

class _CaptureViewState extends State<CaptureView> {
  final show = {...Capture.radios}; // the radios listed
  bool probesOnly = false; // the packet list: probe requests alone
  int view = 0; // 0 packets, 1 probes (the saved probe database)
  String q = '';
  int _cap = 200;
  // when the phone had it: packets come over the link in bursts, so to the second
  static final _t = DateFormat('HH:mm:ss');

  void _shared() => setState(() => q = searchQuery.value.trim().toLowerCase());

  @override
  void initState() {
    super.initState();
    q = searchQuery.value.trim().toLowerCase();
    searchQuery.addListener(_shared);
    // what the Recon is doing now, and the files on its card
    WidgetsBinding.instance.addPostFrameCallback((_) {
      Board.I.send('cap status');
      Board.I.capFiles();
    });
  }

  @override
  void dispose() {
    searchQuery.removeListener(_shared);
    super.dispose();
  }

  bool get _board => App.I.board != null;

  bool _match(Pkt p) {
    if (!show.contains(p.radio)) return false;
    if (probesOnly && p.type != 'probe-req') return false;
    if (q.isEmpty) return true;
    return '${p.type} ${p.sa} ${p.da} ${p.bss} ${p.name} ${p.ch}'.toLowerCase().contains(q);
  }

  @override
  Widget build(BuildContext context) {
    if (!_board) {
      return linkEmpty(
        context,
        'No board on $thisMachine',
        'Connect a Recon or an OUI SPY over $boardLinks: the capture runs on it (a Recon every radio at once, an OUI SPY 2.4 GHz Wi-Fi and Bluetooth).',
        icon: Ph.broadcast,
      );
    }
    return ShownBuilder(
      listenable: Capture.I,
      builder: (context, _) {
        final c = Capture.I;
        final list = c.pkts.where(_match).toList();
        final car = CarSplit.of(context); // a car's low, wide screen: the capture's controls beside the list
        final pick = Seg<int>(items: const [(0, 'Packets'), (1, 'Probes')], value: view, onChanged: (v) => setState(() => view = v));
        if (car && view == 1) return ProbesView(q: q, know: probeKnown, mapped: _probeMapped, lead: [pick]);
        final strip = ReadoutStrip([
          for (final r in Capture.radios) (_rshort[r]!, '${c.perSec[r]}/s', _rcolor(r)),
          ('Shown', '${c.shownSec}/s', C.green),
          ('Kept', captureKept(c), C.amber),
        ]);
        final deck = _Deck(
          c,
          show: show,
          probesOnly: probesOnly,
          onRadio: (r) => setState(() => show.contains(r) ? show.remove(r) : show.add(r)),
          onProbes: () => setState(() => probesOnly = !probesOnly),
        );
        final page = ListView(
          padding: const EdgeInsets.only(bottom: 16),
          children: [
            if (!car) Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 6), child: pick),
            if (view == 1) ProbesView(q: q, know: probeKnown, mapped: _probeMapped) else ...[
            if (!car) ...[strip, deck],
            SectionHead(
              'Packets',
              top: car ? firstHeadTop : 20,
              icon: Ph.rows,
              trailing: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (c.live && !c.paused) ...[const Dot(C.green, size: 7), const SizedBox(width: 6)],
                  Text(c.paused ? 'PAUSED  ·  ${list.length}' : '${list.length}', style: T.silk),
                ],
              ),
            ),
            if (list.isEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 0, 20, 8),
                child: Text(c.live ? 'Nothing matches yet.' : captureStartText(), style: T.meta),
              ),
            for (final (i, p) in list.take(_cap).indexed) ...[if (i > 0) const Divider(indent: 16), _PktRow(p, _t)],
            if (list.length > _cap)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 10, 16, 4),
                child: Btn('Show more (${list.length - _cap} left)', kind: BtnKind.ghost, onTap: () => setState(() => _cap += 300)),
              ),
            // the card's capture files and the capture's copy in the Recon's memory (no card
            // needed), redrawn with the board's list (a refresh, a delete). An OUI SPY has no card:
            // the card's section greyed, saying so (grey out, never hide); a capture's copy in its
            // memory still lists under it (listed again at each stop). The file being written,
            // and the copy in memory while it runs, wait for the stop.
            ListenableBuilder(
              listenable: Board.I,
              builder: (context, _) {
                final files = Board.I.ctl.files.where((f) => f.name == 'ring:cap' || (!f.ring && f.name.startsWith('cap-'))).toList();
                return Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    if (Board.I.ouiSpy) ...[
                      const Opacity(opacity: 0.38, child: SectionHead('Files on the card', icon: Ph.fileArchive)),
                      Padding(
                        padding: const EdgeInsets.fromLTRB(20, 0, 20, 8),
                        child: Opacity(opacity: 0.38, child: Text(captureNoFilesText(c.noCard), style: T.meta)),
                      ),
                    ] else ...[
                      SectionHead(
                        'Files on the card',
                        icon: Ph.fileArchive,
                        trailing: IconButton(icon: const Icon(Ph.arrowClockwise, size: 18), onPressed: Board.I.capFiles),
                      ),
                      if (files.isEmpty)
                        Padding(
                          padding: const EdgeInsets.fromLTRB(20, 0, 20, 8),
                          child: Text(captureNoFilesText(c.noCard), style: T.meta),
                        ),
                    ],
                    if (files.isNotEmpty)
                      Panel(
                        padding: EdgeInsets.zero,
                        margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                        child: Column(
                          children: [
                            for (final (i, f) in files.indexed) ...[
                              if (i > 0) const Divider(height: 1, indent: 14, endIndent: 14, color: C.silkLine),
                              CapFileRow(Board.I, f, ringTitle: captureMemoryName(), recording: c.live && (f.name == c.file || f.ring)),
                            ],
                          ],
                        ),
                      ),
                  ],
                );
              },
            ),
            ],
          ],
        );
        return car ? CarSplit(side: [pick, deck, strip], child: page) : page;
      },
    );
  }
}

String _bytes(int n) => n < 1024 ? '$n B' : n < 1 << 20 ? '${(n / 1024).toStringAsFixed(1)} KB' : '${(n / (1 << 20)).toStringAsFixed(1)} MB';

/// The capture's controls in one printed panel under the readouts, in rows of equal cells split
/// by silk rules, the way the readouts are: the capture on the Recon (start or stop it), the
/// list held still or cleared; the radios the list shows, each lit in its own color with its
/// count, and probe requests alone; how many packets a second the Recon sends the phone. While
/// it runs, one line under them: what the air carries, and where every packet is kept.
class _Deck extends StatelessWidget {
  const _Deck(this.c, {required this.show, required this.probesOnly, required this.onRadio, required this.onProbes});
  final Capture c;
  final Set<String> show;
  final bool probesOnly;
  final ValueChanged<String> onRadio;
  final VoidCallback onProbes;

  static final _n = NumberFormat.decimalPattern();

  static Future<void> _stop() async {
    await Board.I.send('cap off');
    Future.delayed(const Duration(seconds: 2), Board.I.capFiles);
  }

  /// In the column beside the list on a car's screen: the same, each a key.
  Widget _keys(int air) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      c.live ? Btn('Stop the capture', icon: Ph.stop, color: C.amber, onTap: _stop) : Btn('Capture', icon: Ph.record, color: C.red, onTap: () => Board.I.send('cap on')),
      if (c.live)
        Padding(
          padding: const EdgeInsets.fromLTRB(2, 8, 2, 0),
          child: Text('${_n.format(air)}/S IN THE AIR  ·  ${captureKeptWhere(c)}', style: T.silk.copyWith(height: 1.35, letterSpacing: 0.4)),
        ),
      const SizedBox(height: 8),
      CarWrap(
        children: [
          Chip2(c.paused ? 'Resume list' : 'Pause list', icon: c.paused ? Ph.play : Ph.pause, on: c.paused, onTap: () => c.setPaused(!c.paused)),
          Chip2('Clear list', icon: Ph.broom, onTap: c.clear),
          for (final r in Capture.radios)
            Chip2(_rname[r]!, icon: _ricon(r), color: _rcolor(r), on: show.contains(r), count: c.total[r] ?? 0, off: !C5Gate.I.value && (r == 'w5' || r == 'zb'), onTap: () => onRadio(r)),
          Chip2('Probes only', icon: Ph.magnifyingGlass, color: C.amber, on: probesOnly, onTap: onProbes),
        ],
      ),
      const SizedBox(height: 8),
      Text('A SECOND, TO THE SCREEN', style: T.silk.copyWith(letterSpacing: 0.4)),
      const SizedBox(height: 5),
      Seg<int>(items: [for (final n in _rates) (n, '$n')], value: c.rate, onChanged: (n) => Board.I.send('cap rate $n')),
    ],
  );

  @override
  Widget build(BuildContext context) {
    final air = c.perSec.values.fold(0, (a, b) => a + b);
    if (CarSide.of(context)) return _keys(air);
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 8, 16, 0),
      padding: EdgeInsets.zero,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _cells([
            if (c.live)
              _Act('Stop', Ph.stop, C.amber, _stop)
            else
              _Act('Capture', Ph.record, C.red, () => Board.I.send('cap on')),
            _Act(c.paused ? 'Resume list' : 'Pause list', c.paused ? Ph.play : Ph.pause, C.accent, () => c.setPaused(!c.paused), lit: c.paused),
            _Act('Clear list', Ph.broom, C.accent, c.clear),
          ]),
          _rule,
          _cells([
            for (final r in Capture.radios)
              _Toggle(_rname[r]!, _ricon(r), _rcolor(r), on: show.contains(r), sub: _n.format(c.total[r] ?? 0), onTap: () => onRadio(r),
                  // 5 GHz and 802.15.4 come from the Recon's C5: greyed out with a board that has none
                  off: !C5Gate.I.value && (r == 'w5' || r == 'zb')),
            _Toggle('Probes', Ph.magnifyingGlass, C.amber, on: probesOnly, sub: 'ONLY', onTap: onProbes),
          ]),
          _rule,
          _cells([
            Center(child: Text(machineName == 'phone' ? 'TO PHONE' : 'TO APP', maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.9))),
            for (final n in _rates) _Cell(color: C.accent, lit: c.rate == n, onTap: () => Board.I.send('cap rate $n'), child: Text('$n/S', style: _label.copyWith(color: c.rate == n ? C.accent : C.silk))),
          ]),
          if (c.live) ...[
            _rule,
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Text.rich(
                  TextSpan(
                    children: [
                      TextSpan(text: '${_n.format(air)}/S', style: const TextStyle(color: C.text)),
                      TextSpan(text: ' IN THE AIR  ·  ${captureKeptWhere(c)}'),
                    ],
                  ),
                  maxLines: 1,
                  style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.9),
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }

  static const _rule = Divider(height: 1, thickness: 1, color: C.silkLine);

  /// Cells side by side at equal widths, split by silk rules, as tall as the tallest.
  static Widget _cells(List<Widget> cells) => IntrinsicHeight(
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        for (final (i, w) in cells.indexed) ...[if (i > 0) Container(width: 1, color: C.silkLine), Expanded(child: w)],
      ],
    ),
  );
}

const _label = TextStyle(fontFamily: mono, fontSize: 11.5, fontWeight: FontWeight.w600, letterSpacing: 1, height: 1.2);

/// A cell of the deck: a tap, lit in [color] (a tint and a rule under it, as a segment of a
/// switch is) while [lit]; what it says shrinks to fit rather than run out of it.
class _Cell extends StatelessWidget {
  const _Cell({required this.child, required this.color, required this.onTap, this.lit = false});
  final Widget child;
  final Color color;
  final VoidCallback onTap;
  final bool lit;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap,
    child: AnimatedContainer(
      duration: const Duration(milliseconds: 160),
      padding: const EdgeInsets.fromLTRB(6, 11, 6, 9),
      decoration: BoxDecoration(
        color: lit ? color.withValues(alpha: 0.08) : Colors.transparent,
        border: Border(bottom: BorderSide(color: lit ? color : Colors.transparent, width: 2)),
      ),
      alignment: Alignment.center,
      child: FittedBox(fit: BoxFit.scaleDown, child: child),
    ),
  );
}

/// An action: its icon and name in its color.
class _Act extends StatelessWidget {
  const _Act(this.label, this.icon, this.color, this.onTap, {this.lit = false});
  final String label;
  final IconData icon;
  final Color color;
  final VoidCallback onTap;
  final bool lit;
  @override
  Widget build(BuildContext context) => _Cell(
    color: color,
    lit: lit,
    onTap: onTap,
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Icon(icon, size: 16, color: color),
        const SizedBox(width: 7),
        Text(label.toUpperCase(), maxLines: 1, softWrap: false, style: _label.copyWith(color: color)),
      ],
    ),
  );
}

/// What the list shows, on or off: its icon and name, and under them [sub] (a count).
class _Toggle extends StatelessWidget {
  const _Toggle(this.label, this.icon, this.color, {required this.on, required this.sub, required this.onTap, this.off = false});
  final String label, sub;
  final IconData icon;
  final Color color;
  final bool on;
  final VoidCallback onTap;
  final bool off; // greyed out, no taps: the board on the phone has not got that radio
  @override
  Widget build(BuildContext context) => off ? IgnorePointer(child: Opacity(opacity: 0.38, child: _cell())) : _cell();

  Widget _cell() => _Cell(
    color: color,
    lit: on,
    onTap: onTap,
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(icon, size: 13, color: on ? color : C.silk),
            const SizedBox(width: 5),
            Text(label.toUpperCase(), maxLines: 1, softWrap: false, style: _label.copyWith(fontSize: 10.5, letterSpacing: 0.6, color: on ? color : C.silk)),
          ],
        ),
        const SizedBox(height: 3),
        Text(sub, maxLines: 1, softWrap: false, style: TextStyle(fontFamily: mono, fontSize: 11.5, height: 1.2, fontWeight: FontWeight.w500, color: on ? C.soft : C.faint)),
      ],
    ),
  );
}

/// A packet, every one the same height, in two lines on one grid: its radio, its kind, the name
/// it carries (a network's, a device's; a probe request with none asks for any network) and
/// when the phone had it; its channel, from and to (whole addresses, a broadcast said as one;
/// Zigbee's network and short addresses), its signal and length. A tap opens the sender.
class _PktRow extends StatelessWidget {
  const _PktRow(this.p, this.t);
  final Pkt p;
  final DateFormat t;

  static final _mac = RegExp(r'^([0-9A-F]{2}:){5}[0-9A-F]{2}$');
  static String _end(String a) => a == 'FF:FF:FF:FF:FF:FF' ? 'BROADCAST' : a;

  /// From and to, as one line.
  String get _route {
    if (p.radio == 'zb') {
      final ends = p.sa.isNotEmpty && p.da.isNotEmpty
          ? '${p.sa} \u2192 ${p.da}'
          : p.da.isNotEmpty
          ? '\u2192 ${p.da}'
          : p.sa;
      final parts = [if (p.pan.isNotEmpty) 'PAN ${p.pan}', if (ends.isNotEmpty) ends];
      // an acknowledgement carries only its sequence number
      return parts.isNotEmpty ? parts.join('  ') : (p.seq != null ? 'SEQ ${p.seq}' : '-');
    }
    if (p.radio == 'ble') return p.sa.isNotEmpty ? p.sa : '-';
    if (p.sa.isNotEmpty && p.da.isNotEmpty) return '${p.sa} \u2192 ${_end(p.da)}';
    if (p.da.isNotEmpty) return '\u2192 ${_end(p.da)}'; // an ACK or a CTS names only who it is for
    return p.sa.isNotEmpty ? p.sa : '-';
  }

  @override
  Widget build(BuildContext context) {
    final ts = MediaQuery.textScalerOf(context);
    final h1 = (ts.scale(13.5) * 1.3).ceilToDouble(), h2 = (ts.scale(11) * 1.35).ceilToDouble();
    // the columns: radio and channel; the kind; the signal and the length, at the right
    // (as much wider as the small print in them: a car's screen grows that more than a big number)
    final k = ts.scale(10.5) / 10.5;
    final wRadio = 48 * k, wKind = 78 * k, wRssi = 54 * k, wLen = 44 * k;
    final any = p.name.isEmpty && p.type == 'probe-req';
    final name = any ? 'any network' : p.name;
    // a car's list is narrow: who to whom on a line of its own there, at its full size
    final car = CarList.of(context);
    const random = TextStyle(color: C.violet, fontSize: 9.5, fontWeight: FontWeight.w600, letterSpacing: 0.8);
    final route = FittedBox(
      fit: BoxFit.scaleDown,
      alignment: Alignment.centerLeft,
      child: Text.rich(
        TextSpan(
          children: [
            TextSpan(text: _route),
            if (p.random && !car) const TextSpan(text: '  RANDOM', style: random),
          ],
        ),
        maxLines: 1,
        softWrap: false,
        style: T.code.copyWith(fontSize: 11, color: C.soft),
      ),
    );
    return InkWell(
      onTap: _mac.hasMatch(p.sa) ? () => openDevice(context, p.sa) : null,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 9),
        child: Column(
          children: [
            SizedBox(
              height: h1,
              child: Row(
                children: [
                  SizedBox(
                    width: wRadio,
                    child: Text(_rshort[p.radio] ?? p.radio, maxLines: 1, style: T.silk.copyWith(color: _rcolor(p.radio), fontSize: 10.5, fontWeight: FontWeight.w600)),
                  ),
                  SizedBox(
                    width: wKind,
                    // the longest kinds (REASSOC-RESP) shrink to fit their column
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Text(p.type.toUpperCase(), maxLines: 1, softWrap: false, style: T.silk.copyWith(color: C.text, fontSize: 10.5)),
                    ),
                  ),
                  const SizedBox(width: 6),
                  Expanded(
                    child: name.isEmpty
                        ? const SizedBox.shrink()
                        : FittedBox(
                            fit: BoxFit.scaleDown,
                            alignment: Alignment.centerLeft,
                            child: Text(name, maxLines: 1, softWrap: false, style: T.row.copyWith(fontSize: 13.5, height: 1.2, color: any ? C.muted : C.text)),
                          ),
                  ),
                  const SizedBox(width: 8),
                  Text(t.format(DateTime.fromMillisecondsSinceEpoch((p.ts * 1000).round())), maxLines: 1, style: T.code.copyWith(fontSize: 10.5)),
                ],
              ),
            ),
            const SizedBox(height: 3),
            SizedBox(
              height: h2,
              child: Row(
                children: [
                  SizedBox(width: wRadio, child: Text('ch ${p.ch}', maxLines: 1, style: T.code.copyWith(fontSize: 10.5))),
                  Expanded(child: car ? (p.random ? Text('RANDOM', maxLines: 1, style: T.code.merge(random)) : const SizedBox.shrink()) : route),
                  const SizedBox(width: 6),
                  SizedBox(
                    width: wRssi,
                    child: Text('${p.rssi} dBm', maxLines: 1, textAlign: TextAlign.right, style: T.code.copyWith(fontSize: 10.5, color: C.rssi(p.rssi))),
                  ),
                  SizedBox(
                    width: wLen,
                    child: Text('${p.len} B', maxLines: 1, textAlign: TextAlign.right, style: T.code.copyWith(fontSize: 10.5)),
                  ),
                ],
              ),
            ),
            if (car) ...[const SizedBox(height: 3), SizedBox(height: h2, width: double.infinity, child: route)],
          ],
        ),
      ),
    );
  }
}

/// The capture's words for the board on the phone ([Board.named]: a Recon or an OUI SPY): what a
/// capture takes in, the files with no card ([noCard]: a Recon says so only while it captures;
/// an OUI SPY has no card slot, and keeps the start of each capture in its memory, up to 4 MB:
/// rb_capture.cpp RAM_MAX), and the copy in its memory.
String captureStartText() => 'Start a capture: every packet the ${Board.I.named} hears, on every radio it has, lands here.';
String captureNoFilesText(bool noCard) => Board.I.ouiSpy
    ? 'No card on an OUI SPY: a capture stays in its memory, up to 4 MB.'
    : noCard
    ? 'No card in the Recon: put a microSD in to keep every packet.'
    : 'No capture files yet.';
String captureMemoryName() => "Capture in the ${Board.I.named}'s memory";

/// Where a running capture's packets go, under the controls: the card, or with none the board's
/// memory (an OUI SPY up to 4 MB, a Recon its first 1 MB: rb_capture.cpp RAM_MAX).
String captureKeptWhere(Capture c) => !c.noCard
    ? 'EVERY ONE KEPT ON THE CARD'
    : Board.I.ouiSpy
    ? 'NO CARD: UP TO 4 MB KEPT IN MEMORY'
    : 'NO CARD: THE FIRST 1 MB KEPT IN MEMORY';

/// The Kept readout: the card's file on a Recon; on an OUI SPY, which has no card slot, the
/// capture's copy in its memory, FULL once it keeps no more.
String captureKept(Capture c) {
  if (Board.I.ouiSpy) return c.ramFull ? 'FULL' : (c.ramBytes > 0 ? _bytes(c.ramBytes) : '-');
  return c.file.isEmpty ? (c.noCard ? 'NO CARD' : '-') : _bytes(c.fileBytes);
}

/// The access points on the wardrives carrying the names devices asked for (every wardrive
/// on this phone).
final _probeMapped = ProbeMapped((names) => Wardrive.I.wifiNamed(names));
