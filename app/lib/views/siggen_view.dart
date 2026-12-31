// SIGGEN: the Recon's C5 as a test signal generator (siggen.dart: what it sends, and how the phone
// drives it). The page is the SDR's TX (sdr_module.dart), the Recon's SIGGEN module from the phone:
// at its top what is on the air (a red ON AIR bar naming what the C5 says it sends, an amber
// STARTING, or OFF) with START and STOP, then what to send (the kind), where (a big frequency
// readout stepped 1, 10 or 100 MHz at a time straight across the gap between the SDR's two ranges,
// a frequency typed in, a Wi-Fi or a BLE channel, the presets), the power, and the kind's own
// settings (the carrier's waveform; Wi-Fi packets' rate and gap; BT packets' rate and pattern).
// Every change is one `siggen` verb and what shows is what the Recon says back: the first change
// opens SIGGEN on the Recon's own screen (at the least power), and its C5 sends only while SIGGEN
// is the module on that screen.
//
// Leaving the page (the SDR's RX, another of the Devices tab's modules, another tab, the app out of
// sight) while the Recon wants to send stops it: nothing goes on sending from a pocket. START sends
// at once, with no question first.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/app_front.dart';
import '../data/blue_modes.dart';
import '../data/siggen.dart';
import '../data/usb_link.dart' show boardLinks;
import '../icons.dart' show labelMark;
import '../theme.dart';
import 'common.dart';
import 'feed_view.dart';
import 'shown.dart';
import '../data/desk.dart' show thisMachine;

/// No SIGGEN line this long after the page asked (`siggen`): the board has no SIGGEN.
const siggenSilentAfter = Duration(seconds: 4);

/// The +/- taps on the frequency within this of each other go to the Recon as one retune.
const siggenStepWait = Duration(milliseconds: 350);

class SiggenView extends StatefulWidget {
  const SiggenView({super.key, this.board, this.lead = const []});

  /// What stands over START on a car's low, wide screen (sdr_module.dart: RX | TX).
  final List<Widget> lead;

  /// The board to drive (tests); the app's board when null.
  final Board? board;

  @override
  State<SiggenView> createState() => _SiggenViewState();
}

class _SiggenViewState extends State<SiggenView> {
  Board get b => widget.board ?? Board.I;
  SiggenState get s => b.ctl.siggen;

  bool _shown = false;
  bool _attached = false;

  // the frequency stepped to and not sent yet, or sent with no word from the Recon since
  int? _mhz;
  int _mhzLines = 0, _mhzReplies = 0;
  Timer? _deb;

  // the power while the slider is held, and once let go until the Recon's word
  double? _att;
  int _attLines = 0, _attReplies = 0;

  // the Recon's replies when the page's newest verb went: an ERR after it is shown
  int _sentReplies = 0;

  // asked (`siggen`) with no SIGGEN line since: a board without SIGGEN
  int _askedLines = -1;
  bool _silent = false;
  Timer? _silentT;

  @override
  void initState() {
    super.initState();
    AppFront.I.addListener(_front);
    b.addListener(_board);
    _attached = b.attached;
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    final v = pageShown(context);
    if (v == _shown) return;
    _shown = v;
    if (v) {
      Future.microtask(_ask);
    } else {
      _letGo();
    }
  }

  @override
  void dispose() {
    AppFront.I.removeListener(_front);
    b.removeListener(_board);
    _letGo();
    _deb?.cancel();
    _silentT?.cancel();
    super.dispose();
  }

  /// The app out of sight with the page on view: it lets go as leaving the page does.
  void _front() {
    if (!AppFront.I.value && _shown) _letGo();
  }

  /// A board linked while the page is on view: its state asked for.
  void _board() {
    final a = b.attached;
    if (a == _attached) return;
    _attached = a;
    if (a && _shown) Future.microtask(_ask);
  }

  /// The page left: a SIGGEN the Recon wants to send is stopped.
  void _letGo() {
    if (s.want || s.onAir || s.starting) b.send(SiggenCmd.stop);
  }

  /// The state asked for; no SIGGEN line back within [siggenSilentAfter]: a board without SIGGEN.
  void _ask() {
    if (!mounted || !b.attached) return;
    _askedLines = s.count;
    _silent = false;
    b.send(SiggenCmd.status);
    _silentT?.cancel();
    _silentT = Timer(siggenSilentAfter, () {
      if (mounted && s.count == _askedLines) setState(() => _silent = true);
    });
  }

  void _send(String line) {
    _sentReplies = s.replies;
    b.send(line);
    if (mounted) setState(() {});
  }

  void _say(String t) => showToast(context, SnackBar(content: Text(t), duration: const Duration(seconds: 3)));

  // ------------------------------------------------------------ start, stop

  /// START: on the air at once, no question first (the user: the popup was "annoying"); the
  /// red ON AIR bar and its STOP say what is sending for as long as it is.
  void _start() => _send(SiggenCmd.start);

  // ------------------------------------------------------------ where

  /// The frequency +/- [d] MHz, across the gap between the ranges: the taps add up on the page and
  /// go to the Recon as one retune.
  void _bump(int d) {
    final base = _mhz ?? s.mhz;
    if (base <= 0) return;
    setState(() => _mhz = siggenStep(base, d));
    _deb?.cancel();
    _deb = Timer(siggenStepWait, () {
      final m = _mhz;
      if (m == null || !mounted) return;
      _mhzLines = s.count;
      _mhzReplies = s.replies;
      _send(SiggenCmd.mhz(m));
    });
  }

  /// The next (or the previous) BLE channel, in frequency order (the Bluetooth kinds).
  void _bleStep(int d) {
    final i = siggenBleCh.indexOf(s.ch);
    if (i < 0) return;
    final j = (i + d).clamp(0, siggenBleCh.length - 1);
    if (j != i) _send(SiggenCmd.ch(siggenBleCh[j]));
  }

  Future<void> _typeMhz() async {
    final v = await askText(context, 'Frequency, MHz', '${_mhz ?? s.mhz}', hint: '2095 to 2715, or 4730 to 6000');
    if (v == null || v.isEmpty || !mounted) return;
    final m = int.tryParse(v.replaceAll(RegExp(r'\s*mhz\s*$', caseSensitive: false), '').trim());
    if (m == null || !siggenMhzOk(m)) {
      _say("$v MHz: SIGGEN sends inside the SDR's ranges, 2095 to 2715 and 4730 to 6000 MHz");
      return;
    }
    _deb?.cancel();
    _mhz = null;
    _send(SiggenCmd.mhz(m));
  }

  // ------------------------------------------------------------ the page

  @override
  Widget build(BuildContext context) {
    if (widget.board == null && !Board.I.attached) {
      return carLead(
        context,
        widget.lead,
        linkEmpty(
          context,
          'No Recon on $thisMachine',
          "Connect the Recon over $boardLinks: SIGGEN, its C5 as a signal generator, runs from here.",
          icon: Ph.waveSine,
        ),
      );
    }
    // built again with the board's lines, only while on screen (a hidden page holds still)
    return ShownBuilder(
      listenable: b,
      builder: (context, _) {
        // what the page held for the Recon, let go once it has answered
        if (_mhz != null && !(_deb?.isActive ?? false) && (s.count > _mhzLines || s.replies > _mhzReplies)) _mhz = null;
        if (_att != null && _attLines >= 0 && (s.count > _attLines || s.replies > _attReplies)) _att = null;
        if (_silent && s.count == _askedLines) return carLead(context, widget.lead, _none());
        final kind = s.kind;
        final kinds = Seg<String>(
          items: siggenKinds,
          value: kind,
          onChanged: (k) {
            if (k != s.kind) _send(SiggenCmd.kind(k));
          },
        );
        // a car's low, wide screen: what is sent, START or STOP beside its settings
        if (CarSplit.of(context)) {
          return CarSplit(
            side: [...widget.lead, _head(car: true), kinds],
            child: ListView(
              padding: const EdgeInsets.only(bottom: 16),
              children: [
                ..._notes(),
                _freq(),
                _channels(),
                _power(),
                if (kind == 'carrier') ..._carrier(),
                if (kind == 'wifi') ..._wifi(),
                if (kind == 'ble') ..._ble(),
              ],
            ),
          );
        }
        // the head (what is on the air, START or STOP) stays at the top, whatever is scrolled under it
        return Align(
          alignment: Alignment.topCenter,
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 720),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _head(),
                Expanded(
                  child: ListView(
                    padding: const EdgeInsets.only(bottom: 20),
                    children: [
                      ..._notes(),
                      Padding(
                        padding: const EdgeInsets.fromLTRB(16, 4, 16, 0),
                        child: kinds,
                      ),
                      _freq(),
                      _channels(),
                      _power(),
                      if (kind == 'carrier') ..._carrier(),
                      if (kind == 'wifi') ..._wifi(),
                      if (kind == 'ble') ..._ble(),
                    ],
                  ),
                ),
              ],
            ),
          ),
        );
      },
    );
  }

  /// The head, as the SDR's RX has one: TX's mark, what the Recon says is on the air (red; amber
  /// while it starts), its state, and a small START or STOP. A line under it only when there is
  /// something to say: why it stopped, the C5 restarting into SIGGEN, a moving waveform's retunes.
  Widget _head({bool car = false}) {
    final on = s.onAir, starting = s.starting, stopping = s.stopping;
    final failed = !on && !starting && !stopping && s.failWhy.isNotEmpty;
    final c = on ? C.red : (starting || stopping ? C.amber : (failed ? C.red : C.silk));
    final state = on ? 'ON AIR' : (starting ? 'STARTING' : (stopping ? 'STOPPING' : 'OFF'));
    // what is on the air, its MHZ left to the readout under it
    final what = on || starting || stopping ? s.onAirText.replaceFirst(RegExp(r' MHZ$'), '') : '';
    final stop = s.want || on || starting;
    final String? sub = failed
        ? s.failWhy
        : (starting ? 'The C5 restarts into SIGGEN' : (on && s.c5Rt > 0 && siggenWaveMoves(s.c5Wave) ? 'Retunes take up to ${_us(s.c5Rt)}' : null));
    if (car) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Dot(c, size: 7),
              const SizedBox(width: 6),
              Text(state, key: const ValueKey('siggen-state'), style: T.silk.copyWith(color: c)),
              const SizedBox(width: 8),
              Expanded(
                child: FittedBox(
                  fit: BoxFit.scaleDown,
                  alignment: Alignment.centerRight,
                  child: Text(what, key: const ValueKey('siggen-what'), maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: on ? C.red : C.amber)),
                ),
              ),
            ],
          ),
          if (sub != null) Padding(padding: const EdgeInsets.only(top: 3), child: Text(sub, style: T.meta.copyWith(fontSize: 11.5, color: failed ? C.red : C.muted))),
          const SizedBox(height: 8),
          _go(stop: stop, busy: stopping && !stop, wide: true),
        ],
      );
    }
    return Padding(
      padding: const EdgeInsets.fromLTRB(18, 12, 12, 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              labelMark('tx', 16, on ? C.red : C.accent)!, // the sine, TX's mark (the RX | TX switch above names it)
              const SizedBox(width: 9),
              // what is on the air keeps its size in what the state and the button leave; a long
              // one fades at its end, the rule after it always shows
              Expanded(
                child: LayoutBuilder(
                  builder: (context, box) => Row(
                    children: [
                      if (what.isNotEmpty) ...[
                        ConstrainedBox(
                          constraints: BoxConstraints(maxWidth: (box.maxWidth - 16).clamp(0.0, double.infinity)),
                          child: Text(
                            what,
                            key: const ValueKey('siggen-what'),
                            maxLines: 1,
                            overflow: TextOverflow.fade,
                            softWrap: false,
                            style: TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w700, letterSpacing: 1, color: on ? C.red : C.amber),
                          ),
                        ),
                        const SizedBox(width: 8),
                      ],
                      Expanded(child: Container(height: 1, color: C.silkLine)),
                    ],
                  ),
                ),
              ),
              const SizedBox(width: 8),
              Dot(c, size: 7),
              const SizedBox(width: 6),
              Text(state, key: const ValueKey('siggen-state'), style: T.silk.copyWith(color: c)),
              const SizedBox(width: 8),
              _go(stop: stop, busy: stopping && !stop),
            ],
          ),
          if (sub != null)
            Padding(
              padding: const EdgeInsets.only(top: 3),
              child: Text(sub, style: T.meta.copyWith(fontSize: 11.5, color: failed ? C.red : C.muted)),
            ),
        ],
      ),
    );
  }

  /// START, or STOP (red) while it sends or starts: small, in the head.
  Widget _go({required bool stop, required bool busy, bool wide = false}) {
    final c = busy ? C.faint : (stop ? C.red : C.accent);
    final VoidCallback? f = busy ? null : (stop ? () => _send(SiggenCmd.stop) : _start);
    return Material(
      color: c,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3)),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: f,
        child: Padding(
          padding: wide ? const EdgeInsets.symmetric(vertical: 13) : const EdgeInsets.symmetric(horizontal: 10, vertical: 7),
          child: Row(
            mainAxisSize: wide ? MainAxisSize.max : MainAxisSize.min,
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Icon(stop ? PhF.stop : PhF.play, size: 13, color: C.bg),
              const SizedBox(width: 5),
              Text(
                stop ? 'STOP' : 'START',
                style: const TextStyle(fontFamily: mono, fontSize: 12, fontWeight: FontWeight.w800, letterSpacing: 1.2, color: C.bg),
              ),
            ],
          ),
        ),
      ),
    );
  }

  /// The Recon's newest ERR to the page's verbs, and a C5 without SIGGEN.
  List<Widget> _notes() => [
    if (s.replyErr && s.replies > _sentReplies) _line(s.reply, C.red),
    if (s.c5Sg == 0) _line("The Recon's C5 has no SIGGEN yet: update the C5's firmware.", C.amber),
  ];

  Widget _line(String t, Color c) => Padding(
    padding: const EdgeInsets.fromLTRB(18, 6, 18, 0),
    child: Text(t, style: T.meta.copyWith(color: c, fontSize: 12, height: 1.35)),
  );

  /// A setting's silk label over its control.
  Widget _row(String label, Widget child) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(label.toUpperCase(), style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
        const SizedBox(height: 5),
        child,
      ],
    ),
  );

  /// The frequency: its readout (a tap types one in; the Bluetooth kinds pick a channel) with
  /// what it is on beside it, and the steps.
  Widget _freq() {
    final bt = siggenBt(s.kind);
    final pending = _mhz != null;
    final f = _mhz ?? s.mhz;
    return Panel(
      edge: s.onAir ? C.red : null,
      margin: const EdgeInsets.fromLTRB(16, 10, 16, 0),
      padding: const EdgeInsets.fromLTRB(14, 8, 12, 10),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          InkWell(
            onTap: bt ? _pickBle : _typeMhz,
            child: Row(
              children: [
                Text(
                  f > 0 ? '$f' : '----',
                  key: const ValueKey('siggen-mhz'),
                  style: TextStyle(
                    fontFamily: mono,
                    fontSize: 32,
                    fontWeight: FontWeight.w700,
                    letterSpacing: -0.5,
                    height: 1.1,
                    color: pending ? C.amber : (s.onAir ? C.red : C.text),
                    fontFeatures: const [FontFeature.tabularFigures()],
                  ),
                ),
                const SizedBox(width: 6),
                const Text('MHZ', style: T.label),
                const SizedBox(width: 10),
                Expanded(
                  child: Wrap(
                    alignment: WrapAlignment.end,
                    spacing: 6,
                    runSpacing: 4,
                    // a tag longer than the room beside the readout shrinks to it
                    children: [for (final (t, c) in _onWhat(f, bt)) FittedBox(fit: BoxFit.scaleDown, child: Tag(t, color: c))],
                  ),
                ),
                const SizedBox(width: 8),
                Icon(bt ? Ph.caretDown : Ph.pencilSimple, size: 16, color: C.silk),
              ],
            ),
          ),
          const SizedBox(height: 8),
          if (bt)
            _strip([('CH -', () => _bleStep(-1)), ('CH +', () => _bleStep(1))])
          else
            _strip([
              for (final d in const [-100, -10, -1, 1, 10, 100]) (d > 0 ? '+$d' : '$d', () => _bump(d)),
            ]),
        ],
      ),
    );
  }

  /// What [f] is on: its Wi-Fi channel, its BLE channel, the presets there.
  List<(String, Color)> _onWhat(int f, bool bt) {
    if (f <= 0) return const [];
    final wifi = bt ? null : siggenWifiChAt(f), ble = siggenBleChAt(f);
    final out = <(String, Color)>[
      if (wifi != null) ('Wi-Fi ch $wifi', C.sky),
      if (ble != null) ('BLE $ble${ble >= 37 ? ' adv' : ''}', C.violet),
      // the presets there, but for one that only names the channel already said
      for (final (n, m) in siggenPresetsFor(s.kind))
        if (m == f && !(ble != null && n.startsWith('BLE ')) && !(wifi != null && RegExp(r'^WI-FI \d+$').hasMatch(n))) (n, C.accent),
    ];
    if (out.isEmpty) out.add(('Off the grids', C.silk));
    return out;
  }

  /// A row of steps as one printed strip.
  Widget _strip(List<(String, VoidCallback?)> cells) => Container(
    decoration: BoxDecoration(
      color: C.bg.withValues(alpha: 0.72),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.silkLine),
    ),
    child: IntrinsicHeight(
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final (i, (l, f)) in cells.indexed) ...[
            if (i > 0) Container(width: 1, color: C.silkLine),
            Expanded(
              child: InkWell(
                onTap: f,
                child: Padding(
                  padding: const EdgeInsets.symmetric(vertical: 10, horizontal: 2),
                  child: Center(
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Text(
                        l,
                        maxLines: 1,
                        style: TextStyle(fontFamily: mono, fontSize: 14, fontWeight: FontWeight.w700, color: f == null ? C.faint : C.text),
                      ),
                    ),
                  ),
                ),
              ),
            ),
          ],
        ],
      ),
    ),
  );

  /// The pickers in one row: a Wi-Fi channel (the carrier and Wi-Fi packets), a BLE channel, and
  /// the presets (the Bluetooth kinds: those on a BLE channel).
  Widget _channels() {
    final bt = siggenBt(s.kind);
    final f = _mhz ?? s.mhz;
    final wifi = siggenWifiChAt(f), ble = siggenBleChAt(f);
    return ChipRow(
      padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
      children: [
        if (!bt)
          PickChip<int>(
            label: 'Wi-Fi ch',
            value: wifi ?? 0,
            lit: wifi != null,
            text: (c) => wifi == null ? '' : '$c',
            items: [for (final c in siggenWifiCh) (c, '$c  ${siggenWifiMhz(c)}')],
            onChanged: (c) => _send(SiggenCmd.ch(c)),
          ),
        PickChip<int>(
          label: 'BLE ch',
          value: ble ?? -1,
          lit: ble != null,
          text: (n) => ble == null ? '' : '$n',
          items: [for (final n in siggenBleCh) (n, '$n  ${siggenBleMhz(n)}')],
          // the carrier and Wi-Fi packets take a BLE channel by its MHz (their own channel numbers are Wi-Fi's)
          onChanged: (n) => _send(bt ? SiggenCmd.ch(n) : SiggenCmd.mhz(siggenBleMhz(n))),
        ),
        PickChip<String>(
          key: const ValueKey('siggen-presets'),
          label: 'Presets',
          value: '',
          lit: false,
          items: [for (final (n, m) in siggenPresetsFor(s.kind)) (n, '$n  $m')],
          onChanged: (n) => _send(SiggenCmd.preset(n)),
        ),
      ],
    );
  }

  /// The BLE channel picker as a sheet (the Bluetooth kinds' readout).
  Future<void> _pickBle() async {
    final n = await showSheet<int>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            for (final n in siggenBleCh)
              ListTile(
                dense: true,
                title: Text('BLE $n${n >= 37 ? '  ADVERTISING' : ''}', style: T.item.copyWith(color: n == s.ch ? C.accent : null)),
                trailing: Text('${siggenBleMhz(n)} MHZ', style: T.code),
                onTap: () => Navigator.pop(c, n),
              ),
          ],
        ),
      ),
    );
    if (n != null && mounted && n != s.ch) _send(SiggenCmd.ch(n));
  }

  /// The power in one row: the kind's least at the left (where every open and every kind change
  /// starts, on the Recon), MAX at the right; BT packets say their dBm.
  Widget _power() {
    final most = s.attMax;
    if (most <= 0) return const SizedBox.shrink();
    final st = siggenAttStep(s.kind);
    final att = (_att ?? s.att.toDouble()).clamp(0.0, most.toDouble());
    final a = att.round();
    final dbm = siggenBleDbm(a);
    return Padding(
      padding: const EdgeInsets.fromLTRB(18, 6, 16, 0),
      child: Row(
        children: [
          Text('POWER', style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
          Expanded(
            child: SliderTheme(
              data: SliderTheme.of(context).copyWith(
                trackHeight: 3,
                activeTrackColor: C.accent,
                inactiveTrackColor: C.silkLine,
                thumbColor: C.accent,
                overlayColor: C.accent.withValues(alpha: 0.1),
                thumbShape: const RoundSliderThumbShape(enabledThumbRadius: 8),
              ),
              child: Slider(
                key: const ValueKey('siggen-power'),
                value: most - att,
                min: 0,
                max: most.toDouble(),
                divisions: most ~/ st,
                onChanged: (v) => setState(() {
                  _att = most - v;
                  _attLines = -1; // held: the Recon's lines do not move it
                }),
                onChangeEnd: (v) {
                  final n = (most - v).round();
                  _attLines = s.count;
                  _attReplies = s.replies;
                  if (n != s.att) {
                    _send(SiggenCmd.power(n));
                  } else {
                    setState(() => _att = null);
                  }
                },
              ),
            ),
          ),
          Text(
            s.kind == 'ble' ? '${dbm > 0 ? '+' : ''}$dbm DBM' : siggenAttText(a),
            style: TextStyle(fontFamily: mono, fontSize: 13, fontWeight: FontWeight.w700, color: a == 0 ? C.amber : C.text),
          ),
        ],
      ),
    );
  }

  /// The carrier's waveform: WAVE and a line on what it does, then WIDTH (the moving ones), DUTY
  /// (pulse) and PERIOD (all but steady), each one row.
  List<Widget> _carrier() {
    final w = s.wave.isEmpty ? 'steady' : s.wave;
    final what = siggenWaveText(w, mhz: s.mhz, lo: s.lo, hi: s.hi, width: s.width, period: s.period, duty: s.duty);
    return [
      _row('Wave', _rows<String>([siggenWaves.sublist(0, 4), siggenWaves.sublist(4)], w, (v) => _send(SiggenCmd.wave(v)))),
      if (s.heard) _line(what, C.soft),
      if (siggenWaveMoves(w))
        _row(
          'Width, MHz',
          Seg<int>(
            items: [for (final m in siggenWidths) (m, '$m')],
            value: s.width,
            onChanged: (v) {
              if (v != s.width) _send(SiggenCmd.width(v));
            },
          ),
        ),
      if (w == 'pulse')
        _row(
          'Duty, the part on',
          Seg<int>(
            items: [for (final d in siggenDuties) (d, '$d%')],
            value: s.duty,
            onChanged: (v) {
              if (v != s.duty) _send(SiggenCmd.duty(v));
            },
          ),
        ),
      if (w != 'steady')
        _row(
          w == 'hop' ? 'Period, on each frequency' : 'Period, a whole cycle',
          _rows<int>(
            [
              for (final half in [siggenPeriods.sublist(0, 4), siggenPeriods.sublist(4)]) [for (final p in half) (p, siggenPeriodText(p))],
            ],
            s.period,
            (v) => _send(SiggenCmd.period(v)),
          ),
        ),
    ];
  }

  /// Choices too many for one row on a phone (their labels shrinking past reading) as [rows]
  /// segmented rows, one chosen among them all; the chosen one is not sent again.
  Widget _rows<V>(List<List<(V, String)>> rows, V value, void Function(V) pick) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      for (final (i, r) in rows.indexed) ...[
        if (i > 0) const SizedBox(height: 6),
        Seg<V>(
          items: r,
          value: value,
          onChanged: (v) {
            if (v != value) pick(v);
          },
        ),
      ],
    ],
  );

  /// Microseconds as the page says them: 850 µs, 1.2 ms.
  static String _us(int us) => us < 1000 ? '$us µs' : '${(us / 1000).toStringAsFixed(1)} ms';

  /// Wi-Fi packets: the rate (those the frequency takes) and the gap between frames.
  List<Widget> _wifi() {
    final f = _mhz ?? s.mhz;
    final rates = siggenWifiRatesAt(f, s.ch);
    return [
      ChipRow(
        padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
        children: [
          PickChip<String>(
            key: const ValueKey('siggen-rate'),
            label: 'Rate',
            value: s.rateId,
            lit: true,
            items: [for (final r in rates) (r, r)],
            onChanged: (r) {
              if (r != s.rateId) _send(SiggenCmd.rate(r));
            },
          ),
        ],
      ),
      _row(
        'Gap between frames',
        Seg<String>(
          items: siggenGaps,
          value: s.gap,
          onChanged: (v) {
            if (v != s.gap) _send(SiggenCmd.gap(v));
          },
        ),
      ),
    ];
  }

  /// BT packets: the rate and the payload's pattern.
  List<Widget> _ble() => [
    _row(
      'Rate',
      Seg<String>(
        items: siggenBleRates,
        value: s.rateId,
        onChanged: (v) {
          if (v != s.rateId) _send(SiggenCmd.rate(v));
        },
      ),
    ),
    _row(
      'Pattern',
      Seg<String>(
        items: siggenPatterns,
        value: s.pattern.isEmpty ? 'prbs9' : s.pattern,
        onChanged: (v) {
          if (v != s.pattern) _send(SiggenCmd.pattern(v));
        },
      ),
    ),
  ];

  /// The board answered nothing SIGGEN's.
  Widget _none() => Empty(
    'No SIGGEN on this board',
    body: "It did not answer `siggen`. SIGGEN needs an OUI-SPY Recon connected, with firmware that has it: update the Recon's firmware.",
    icon: Ph.waveSine,
    color: C.amber,
    action: Btn('Ask again', icon: Ph.arrowClockwise, onTap: () => setState(_ask)),
  );
}
