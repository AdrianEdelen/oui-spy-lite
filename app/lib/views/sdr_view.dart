// SDR: ESP-SDR on the Recon's C5 as a spectrum analyser over what the C5 really receives (2095
// to 2715 and 4730 to 6000 MHz, measured), or a PlutoSDR on the Recon's display USB-C (70 to 6000
// MHz, or what the unit says), like Gqrx and like the Recon's own SDR tile. SOURCE, the OFF card's
// and OPTIONS' first row, picks one, from a Recon whose firmware has both (SdrSession.setSource);
// the view is the same on either, its range, spans, bands and places the receiver's (SdrRecv). On
// the Pluto no signal is named (no flags, so no WATCH), the C5 goes on scanning, and SCAN FPV's
// place in the strip is SWEEP: its whole range in three, Prev and Next from one to the next. The title
// names the view (the band, or the channel it zoomed in on); the pane is a strip (where it is
// tuned and how, the flags), the spectrum (the newest line, the phone's peak hold, a 10 dB grid,
// the channels of the band in view and the cellular bands on a ruler under it, the flags) and
// the waterfall, which keeps the last few minutes, each row drawn where it was tuned.
//
// Drag sideways to scroll along the spectrum: the picture follows the finger from its first move
// and the C5 is retuned as it goes (`sdr freq`, every 40 ms at most and for a 1 MHz move or more,
// once the finger is past 8 px: short of that it may still be a tap or a long press, and goes back
// where it was), a fast drag going on by itself and easing out; the waterfall's history moves
// with the frequency. A scroll goes straight across the gap between the C5's two ranges, as the
// Recon's does (2715 and 4730 meet), and stops at 2095 and 6000. On a sweep (the 5.8 FPV scan, a
// cellular band, a whole range) a drag leaves it, as the Recon's does: from the sweep's centre, its
// first retune at once (tuning by hand ends a sweep), the view at the live span from then on, so
// the picture follows the finger as on any live view. Two fingers spread or pinch the span; a long
// press puts a marker; drag the waterfall up to go back (LIVE brings the newest back). No swipe
// opens anything: the strip under the plots has the actions. SHORTCUTS jumps to a place on the
// spectrum (tuned there by hand at 80 MHz, on the Pluto at the place's own span: a place, never a
// mode), OPTIONS has the rest, SCAN FPV
// starts the 5.8 FPV scan and goes back from it (the FPV scan's hop is in OPTIONS while it runs).
// On a sweep a scan line goes through the range with the Recon's scan: where its lines say the
// step being taken is, moved on between them at the pass's pace.
//
// Flags: a possible FPV video transmitter is a red line through the spectrum and the waterfall,
// its chip (its channel and WATCH) in the lane along the spectrum's top, where the marks' labels
// live and the trace never reaches (and the app's alert, the drone sound and notification, once a
// channel a minute at most: no popup, the chip has WATCH); a cell carrier is a bracket over its
// measured width, named by its band; a busy Wi-Fi channel a bracket over the channel, a busy BLE
// channel a tick on it, in the lane too. WATCH sends `sdr watch <ch>`: the
// Recon's C5 goes to its FPV receiver on that channel and shows the video over the paused
// spectrum, the app's FPV view opens, and RESUME (`sdr on`) brings the SDR back.
//
// The phone's session (SdrSession, sdr.dart): on from the OFF card's Turn on (or SCAN FPV), off
// from OPTIONS' Turn the SDR off or by leaving the SDR; no switch in the title. The C5 runs the
// SDR or FPV, one at a time: turning the SDR on turns FPV off, and FPV turned on (even while this
// page is out of sight) turns the SDR off, the OFF card then saying so. A WATCH is the SDR's own,
// and leaves it on. Out of sight the session is kept, so coming back is instant, but its spectra
// are not asked for.
//
// On a wide window (a desktop) the controls sit beside the plots, which get the room. The S3's
// radio is not an SDR: it carries this phone's Bluetooth link.
//
// Full screen (the title's toggle, as the wardrive map's): the view again, pushed over the app,
// the plots on the whole screen with the status bar, the navigation bar and a cutout kept clear,
// every control as it is here; on a phone on its side the actions go down the right, so the
// plots have the height. It is on view and the one under it is not, so the session's spectra go
// on as they were; closed, the view under it is on view again, the session still on.
import 'dart:async';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart' show Ticker;
import 'package:flutter/services.dart' show FilteringTextInputFormatter, LengthLimitingTextInputFormatter;

import '../data/blue_modes.dart';
import '../data/car_screen.dart' show CarScreen;
import '../data/fpv.dart';
import '../data/sdr.dart';
import '../data/usb_link.dart' show boardLinks;
import '../icons.dart' show artFor, labelMark;
import '../theme.dart';
import 'feed_view.dart';
import 'fpv_view.dart';
import 'shown.dart';
import '../data/desk.dart' show thisMachine;

/// From this width the SDR puts its controls beside the plots (a desktop's window).
const sdrWideFrom = 900.0;

/// A full screen wider than tall and less tall than this (a phone on its side) has the actions
/// down the right of the plots instead of under them, so the plots have the height.
const sdrFullSideBelow = 520.0;

/// The shortcuts: places on the spectrum to jump to, in sections, none of them a mode. A tap
/// tunes the Recon there by hand at the 80 MHz span ([sdrPlaceMsps]), whatever it was doing (a
/// band's view, a channel, a sweep), and a drag goes on from there. RANGES are the C5's two, at
/// their middles (2095 to 2715, 4730 to 6000).
const sdrPlaces = <(String, List<(String, int)>)>[
  ('BLUETOOTH', [('BLE 37+38', 2414), ('BLE 39', 2470), ('BLUETOOTH', 2441)]),
  ('WI-FI 2.4', [('WI-FI 1', 2412), ('WI-FI 6', 2437), ('WI-FI 11', 2462)]),
  ('WI-FI 5', [('UNII-1', 5210), ('UNII-2A', 5290), ('UNII-2C', 5610), ('UNII-3', 5775), ('UNII-4', 5865), ('WI-FI 6E', 5975)]),
  ('CELL', [('B1 / B66', 2155), ('B40', 2350), ('n41 LOW', 2545), ('n41 HIGH', 2640), ('n79', 4865)]),
  ('FPV', [('FPV 5.8', 5800), ('FPV LOW', 5690), ('FPV HIGH', 5880), ('FPV L', 5490)]),
  ('OTHER', [('4.9 SAFETY', 4965), ('C-V2X', 5910)]),
  ('RANGES', [('2.4 RANGE', 2405), ('5 RANGE', 5365)]),
];

/// A place's span on the C5: 80 MS/s (`sdr rate 80`, rate code 0), 80 MHz.
const sdrPlaceMsps = 80;

/// The PlutoSDR's own places, what the C5 does not hear, as the Recon's screen has them, with the
/// span each is best seen at (MHz; 0: as wide as the unit goes), in the sections they go in.
const sdrPlutoPlaces = <(String, List<(String, int, int)>)>[
  ('RADIO', [('FM RADIO', 98, 20), ('AIRBAND', 127, 20), ('VHF', 155, 40), ('UHF', 481, 0)]),
  ('SAFETY', [('700 SAFETY', 772, 10), ('800 SAFETY', 860, 20)]),
  ('REMOTES', [('KEYFOBS', 315, 3), ('ISM 433', 434, 5), ('ISM 868', 866, 10), ('ISM 915', 915, 40)]),
  ('SKY', [('ADS-B', 1090, 5), ('GPS L1', 1575, 10)]),
  ('CELL', [('CELL 600', 635, 40), ('CELL 900', 942, 40), ('CELL 1.8', 1842, 0), ('CELL 1.9', 1962, 0), ('CELL 3.5', 3500, 0), ('CELL 3.7', 3740, 0)]),
  ('FPV', [('FPV 1.2', 1240, 0), ('FPV 1.3', 1300, 0), ('FPV 3.3', 3320, 0)]),
];

/// The PlutoSDR's places turn from one page of SHORTCUTS to the next where SWEEP's ranges do
/// ([sdrWideSweeps]): under 1 GHz, 1 to 3, over 3. The page [mhz] is on.
const sdrPlacePages = ['Under 1 GHz', '1 to 3 GHz', 'Over 3 GHz'];
int sdrPlacePage(num mhz) => math.min(sdrWideSweeps.where((s) => mhz >= s.$2).length, sdrPlacePages.length - 1);

/// A receiver's places, by page (SHORTCUTS has one for the C5, three for the PlutoSDR, whose are too
/// many for one screen), each in its sections, with its span (MHz; 0: as wide as it goes). The
/// Pluto's: its own with those the C5 hears too (not the C5's ranges), only what the unit hears,
/// a section's by frequency.
List<List<(String, List<(String, int, int)>)>> sdrPlacesOf(SdrRecv recv) {
  if (!recv.pluto) {
    return [
      [for (final (section, places) in sdrPlaces) (section, [for (final (name, mhz) in places) (name, mhz, sdrPlaceMsps)])],
    ];
  }
  final all = <String, List<(String, int, int)>>{for (final (section, places) in sdrPlutoPlaces) section: [...places]};
  for (final (section, places) in sdrPlaces) {
    if (section != 'RANGES') (all[section] ??= []).addAll([for (final (name, mhz) in places) (name, mhz, 0)]);
  }
  return [
    for (var page = 0; page < sdrPlacePages.length; page++)
      [
        for (final MapEntry(key: section, value: places) in all.entries)
          if ([for (final p in places) if (recv.hears(p.$2) && sdrPlacePage(p.$2) == page) p] case final here when here.isNotEmpty)
            (section, here..sort((a, b) => a.$2.compareTo(b.$2))),
      ],
  ];
}

/// The place whose span holds [mhz] (on the C5 80 MHz: its centre 40 MHz or less from it), the
/// nearest; the first of two as near; null when none does.
String? sdrPlaceAt(double mhz, {SdrRecv recv = SdrRecv.c5}) {
  String? best;
  var d = double.infinity;
  for (final page in sdrPlacesOf(recv)) {
    for (final (_, places) in page) {
      for (final (name, c, span) in places) {
        final x = (c - mhz).abs();
        if (x < d && x <= recv.spanNear(span > 0 ? span : recv.spans.first) / 2 + 1e-9) {
          d = x;
          best = name;
        }
      }
    }
  }
  return best;
}

/// A WATCH asked for (an FPV flag's chip, or the side panel's): the shell opens the FPV view
/// (main.dart, [sdrOpenFpv]).
final sdrWatchOpen = ValueNotifier<SdrFlag?>(null);

/// WATCH on an FPV flag: `sdr watch <channel>` (the Recon's C5 leaves the SDR for its FPV
/// receiver on that channel and shows the video over the paused spectrum), and the app's FPV
/// view, fed over the link, opens.
void sdrWatch(Board b, SdrFlag f) {
  b.send(SdrCmd.watch(f.label));
  sdrWatchOpen.value = f;
}

/// The FPV view for a WATCH, FPV switched on while it is open (and back off after, if it was).
/// The WATCH is the SDR's own: FPV on for it leaves the SDR on.
Future<void> sdrOpenFpv(BuildContext context) async {
  final f = Fpv.I, was = f.enabled;
  f.setEnabled(true, watch: true);
  await Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const FpvView(targeted: true)));
  if (!was) f.setEnabled(false);
}

class SdrView extends StatefulWidget {
  const SdrView({super.key, this.board, this.full = false, this.legacySources = true, this.lead = const []});

  /// What stands over its keys on a car's low, wide screen (sdr_module.dart: RX | TX).
  final List<Widget> lead;

  /// The board to drive (tests); the app's board when null.
  final Board? board;

  /// Full screen: the view pushed over the app by its title's toggle (Close on it), on the same
  /// board and the same session as the view under it.
  final bool full;
  // Older standalone views can still interpret the board’s USB receiver.
  final bool legacySources;

  @override
  State<SdrView> createState() => _SdrViewState();
}

/// What a touch on the plots is doing: down and not moved yet, a long press, along the spectrum,
/// up or down the waterfall's history, two fingers, or nothing it can do.
enum _G { none, maybeTap, held, tune, scroll, pinch, ignore }

class _SdrViewState extends State<SdrView> with TickerProviderStateMixin {
  Board get b => widget.board ?? Board.I;
  SdrState get s => b.ctl.sdr;

  /// The phone's session (on, the C5 leaves its scanning for it), its keepalive and the
  /// spectra's speed, kept by the board (sdr.dart).
  SdrSession get session => b.sdrSession;

  /// The board's lines and the session: the view (and its sheets) built again for either.
  late final Listenable _listen = Listenable.merge([b, session]);

  /// A marker on the spectrum, at a frequency (MHz): it stays there as the view scrolls.
  double? marker;

  // ---- the view's centre while the phone leads it: a scroll, its glide, and until the spectra
  // come from where it went (null: where the Recon's spectra are from)
  final _view = ValueNotifier<double?>(null);

  /// A scroll that took the view off a sweep: the span (Hz) it scrolls and is drawn at, the live
  /// one the Recon tunes at off it ([SdrState.rateHz]), until the spectra come from where it went
  /// (null: the newest spectrum's span).
  final _offSweep = ValueNotifier<int?>(null);
  double _axisFrom = 0; // where the scroll started, on the receiver's axis (SdrRecv.axis: a gap skipped)
  int? _sent; // the last frequency the scroll sent
  final _sentAll = <int>{}; // every frequency it sent, until the view is the Recon's again
  int _scrollBase = 0; // where the Recon was when the scroll began
  Timer? _cool; // the retunes' 120 ms
  Timer? _letGo; // the view back to the Recon's when its spectra do not come from where it went
  Timer? _wheelEnd;
  late final AnimationController _glide;
  double _glideFrom = 0, _glideBy = 0;
  VelocityTracker? _vt;

  // ---- a touch on the plots (raw pointers, so nothing holds a drag back to settle who has it: a
  // sideways drag scrolls from its first move, two fingers pinch, a drag up or down the waterfall
  // goes through its history, a long press puts the marker)
  final _ptrs = <int, Offset>{};
  _G _g = _G.none;
  Offset _start = Offset.zero; // where the finger went down
  bool _onWf = false;
  bool _far = false; // the finger went further than [_stillPx]: a drag, no tap or long press
  double? _viewAtDown; // the view and the waterfall's place when the finger went down
  double _wfAtDown = 0;
  Timer? _hold;
  double _plotW = 0, _specH = 0;
  double _pinchD = 0; // a pinch: the fingers' distance at the last step ...
  int _pinchSpan = 0; // ... and the span it last asked for, MHz
  double _scroll0 = 0; // a trackpad's start on the waterfall's history
  double _panScale = 1; // a trackpad's pinch, at its last step

  /// The waterfall scrolled back this far (px from the newest row), kept on the same rows as new
  /// ones come in.
  double wfScroll = 0;
  double _wfMax = 0;
  int _wfCount = 0, _wfEpoch = 0;
  final _rowImages = SdrRowImages();

  // ---- the scan line: where a sweep's scan is (its lines' at: the LO of the step being taken),
  // moved on between them at the pass's pace (pms) and back to the range's start at its end
  final _scan = ValueNotifier<double?>(null);
  late final Ticker _scanTick;
  int _scanFrom = -1; // the place it moves on from ([SdrState.scanSeq])

  static const _pinchPx = 48.0; // the fingers' distance change for one span step

  /// A finger no further than this (px) from where it went down is still a tap or a long press:
  /// the picture follows it from its first move all the same, but nothing is sent, and it goes
  /// back where it was if the finger lifts there. (Flutter's touch slop, 18, held a drag still
  /// until it was past it, and the scroll felt stuck.)
  static const _stillPx = 8.0;
  static const _retuneMs = 40;
  static const _flingMs = 600;
  static const _flingMinV = 300.0; // px a second: a scroll let go faster than this goes on

  @override
  void initState() {
    super.initState();
    _glide = AnimationController(vsync: this)
      ..addListener(_glideTick)
      ..addStatusListener((st) {
        if (st == AnimationStatus.completed) _settle();
      });
    _scanTick = createTicker(_scanMove);
    b.addListener(_maybeLetGo);
    b.addListener(_scanLine);
    _scanLine();
    if (widget.full) return; // the view under it asked already
    Future.microtask(() {
      if (!mounted || !b.attached) return;
      b.send(SdrCmd.status);
      if (s.bands.isEmpty) b.send(SdrCmd.bands);
    });
  }

  /// On screen, or not (another tab, a page pushed over it): the session asks for the spectra
  /// only while the view is on screen, and keeps the C5 either way. Visibility and TickerMode are
  /// dependencies (shown.dart), so this runs again whenever that changes. The full screen says so
  /// for itself as the view under it does: it is on view as soon as it is pushed, and the one
  /// under it is not once it is covered, so the session always has one on view between the two.
  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    session.show(this, pageShown(context));
  }

  @override
  void dispose() {
    b.removeListener(_maybeLetGo);
    b.removeListener(_scanLine);
    for (final t in [_hold, _cool, _letGo, _wheelEnd]) {
      t?.cancel();
    }
    _glide.dispose();
    _scanTick.dispose();
    _scan.dispose();
    _view.dispose();
    _offSweep.dispose();
    _rowImages.dispose();
    // the view gone (another of the Devices tab's modules picked): the session goes with it. Not
    // the full screen's: closed, the view under it is on view again, and holds the session still
    if (!widget.full) session.setOn(false);
    session.show(this, false);
    super.dispose();
  }

  void _send(String l) {
    b.send(l);
    if (mounted) setState(() => marker = null);
  }

  /// Another view: [band] (SCAN FPV's scan), and the spectra asked for again.
  Future<void> _pick(String band) async {
    _forget();
    if (mounted) setState(() => marker = null);
    await b.send(SdrCmd.band(band));
    if (session.on) await b.send(SdrCmd.stream(session.spectraHz));
  }

  /// A place (a shortcut): the Recon tuned there by hand at the 80 MHz span, whatever it was
  /// doing: `sdr freq` (its MANUAL band there: tuning by hand ends a band's view, a channel's and
  /// a sweep), `sdr rate 80` (80 MS/s, rate code 0), and the spectra asked for again. No mode: a
  /// drag goes on from there. On the PlutoSDR at the place's own [span] (0: the widest), in one
  /// verb, so the picture is drawn once.
  Future<void> _goTo(int mhz, int span) async {
    final go = _recv.pluto
        ? [SdrCmd.goTo(_recv.clamp(mhz), span > 0 ? _recv.spanNear(span) : 0)]
        : [SdrCmd.freq(_recv.clamp(mhz)), SdrCmd.rate(sdrPlaceMsps)];
    _forget();
    if (mounted) setState(() => marker = null);
    for (final v in go) {
      await b.send(v);
    }
    if (session.on) await b.send(SdrCmd.stream(session.spectraHz));
  }

  void _watch(SdrFlag f) => sdrWatch(b, f);

  bool get _live => s.running && s.spec != null && (session.on || s.streamHz > 0);

  /// Where the Recon's spectra come from (MHz), and the view's span (Hz): theirs, or the live one
  /// a scroll off a sweep goes at ([_offSweep]).
  double get _baseMhz => (s.specMhz > 0 ? s.specMhz : s.mhz).toDouble();
  int get _rate => _offSweep.value ?? (s.specRate > 0 ? s.specRate : s.rateHz);
  double get _centre => _view.value ?? _baseMhz;

  /// Pixels a MHz across the plot.
  double get _ppm => _rate <= 0 || _plotW <= 0 ? 0 : _plotW / (_rate / 1e6);

  /// A sweep (the 5.8 FPV scan, a cellular band, a whole range): stitched from tunings across a
  /// fixed range; [_sweepShown] while the view shows it as one (not on its way off it).
  bool get _onSweep => s.sweep || s.sweepBand;
  bool get _sweepShown => s.sweep && _offSweep.value == null;

  /// A pinch or the wheel steps the span of a live view; a sweep's span is its range.
  bool get _canSpan => !_onSweep && _rate > 0;

  /// A drag (the wheel, a trackpad sideways) scrolls a live view, and a sweep too: it leaves it
  /// for the live span the Recon tunes at ([_leaveSweep]).
  bool get _canScroll => _onSweep ? s.rateHz > 0 : _rate > 0;

  /// A scroll on a sweep leaves it, as the Recon's screen does: from the sweep's centre (where
  /// the view is), the view at the span the Recon tunes at off it from then on (the state's rate;
  /// the sweep's own is its range), so the finger moves it as on a live view; and the first
  /// retune goes at once (`sdr freq` tunes by hand, which ends the sweep). False when on no
  /// sweep, or on the way off it already.
  bool _leaveSweep() {
    if (!_onSweep || _offSweep.value != null || s.rateHz <= 0) return false;
    _offSweep.value = s.rateHz;
    _sent = null;
    return true;
  }

  Future<void> _tune() async {
    final c = TextEditingController(text: s.mhz > 0 ? '${s.mhz}' : '');
    final v = await showDialog<int>(
      context: context,
      builder: (ctx) => AskBox(
        title: const Text('Tune'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            TextField(
              controller: c,
              autofocus: true,
              keyboardType: TextInputType.number,   // the phone's number pad, never the full keyboard
              inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(4)],
              decoration: InputDecoration(labelText: 'MHz', hintText: _recv.pluto ? '433' : '2437'),
              onSubmitted: (t) => Navigator.of(ctx).pop(int.tryParse(t.trim())),
            ),
            const SizedBox(height: 10),
            Text('The ${_recv.pluto ? 'Pluto' : 'C5'} receives ${_recv.words}. A frequency outside ${_recv.pluto ? 'that' : 'them'} is tuned to the nearest edge.', style: T.meta),
          ],
        ),
        actions: [
          TextButton(onPressed: () => Navigator.of(ctx).pop(), child: const Text('Cancel')),
          TextButton(onPressed: () => Navigator.of(ctx).pop(int.tryParse(c.text.trim())), child: const Text('Tune')),
        ],
      ),
    );
    if (v != null && v >= (_recv.pluto ? 1 : 100) && v <= 6000) {
      _forget();
      _send(SdrCmd.freq(_recv.clamp(v)));
    }
  }

  // ---------------------------------------------------------------- scrolling along the spectrum

  /// What hears now: the C5, or the PlutoSDR.
  SdrRecv get _recv => s.recv;

  /// The view to [axis] on the receiver's axis (a scroll, its glide, a wheel: [SdrRecv.axis], the
  /// gap between the C5's ranges skipped, from one end to the other), retuned as it goes.
  void _scrollTo(double axis) {
    _letGo?.cancel();
    _view.value = _recv.fromAxis(axis);
    _retune();
  }

  /// A drag's or a trackpad's [dx] px from where it started, along the axis. At either end the
  /// view stays put, and the start moves with the finger, so the view comes back off the end as
  /// soon as the finger turns. [send] false: the picture alone (a touch not a drag yet).
  void _dragTo(double dx, {bool send = true}) {
    final a = _axisFrom - dx / _ppm, at = a.clamp(_recv.axisLo, _recv.axisHi);
    _axisFrom += at - a;
    if (send) {
      _scrollTo(at);
    } else {
      _view.value = _recv.fromAxis(at);
    }
  }

  /// The C5 to where the view is: at once, then every 40 ms at most while it moves on, and
  /// only for a move of 1 MHz or more.
  void _retune() {
    final v = _view.value;
    if (v == null || _cool != null) return;
    final to = v.round();
    if (_sent != null && (to - _sent!).abs() < 1) return;
    _sent = to;
    _sentAll.add(to);
    b.send(SdrCmd.freq(to));
    _cool = Timer(const Duration(milliseconds: _retuneMs), () {
      _cool = null;
      _retune(); // where it went meanwhile
      _maybeLetGo();
    });
  }

  /// A scroll let go at [v] px a second: a fast one goes on, easing out over 600 ms (along the
  /// axis: across the gap, and no further than either end); either way it comes to rest on a
  /// whole MHz (the axis and the frequency are a whole number of MHz apart).
  void _release(double v) {
    final from = _recv.axis(_view.value ?? _centre);
    final fling = v.abs() >= _flingMinV && _ppm > 0;
    // an ease-out cubic leaving at the finger's speed covers v * T / 3
    final by = fling ? -(v * _flingMs / 1000 / 3) / _ppm : 0.0;
    _glideFrom = from;
    _glideBy = (from + by).roundToDouble().clamp(_recv.axisLo, _recv.axisHi) - from;
    _glide.duration = Duration(milliseconds: fling ? _flingMs : 140);
    _glide.forward(from: 0);
  }

  void _glideTick() {
    if (!_glide.isAnimating) return;
    _scrollTo(_glideFrom + _glideBy * Curves.easeOutCubic.transform(_glide.value));
  }

  /// The view at rest: the C5 sent there (now, or at the end of the 40 ms), and the view the
  /// Recon's again once its spectra come from there (3 s at most).
  void _settle() {
    final v = _view.value;
    if (v == null) return;
    _view.value = v.roundToDouble();
    _retune();
    _letGo?.cancel();
    _letGo = Timer(const Duration(seconds: 3), _forget);
    _maybeLetGo();
  }

  void _maybeLetGo() {
    final v = _view.value;
    if (v == null || _g == _G.tune || _glide.isAnimating || _cool != null || _wheelEnd != null) return;
    final to = v.round();
    // there: the spectra come from where the view went (live ones: a sweep's centre is no tuning)
    if (s.specMhz == to && !s.sweep && v == v.roundToDouble()) return _forget();
    // gone elsewhere by itself (a view picked on the Recon, a channel step): the Recon's view
    if (s.heard && s.mhz != to && s.mhz != _scrollBase && !_sentAll.contains(s.mhz)) _forget();
  }

  void _forget() {
    _letGo?.cancel();
    _letGo = null;
    if (_glide.isAnimating) _glide.stop();
    _view.value = null;
    _offSweep.value = null;
    _sent = null;
    _sentAll.clear();
  }

  /// A scroll (a drag, a wheel, a trackpad) begins from where the view is now ([fresh]: it was
  /// the Recon's when it began; by default, whether it is now).
  void _scrollStart([bool? fresh]) {
    if (fresh ?? _view.value == null) _scrollBase = _baseMhz.round();
    _sent ??= _baseMhz.round();
  }

  // ---------------------------------------------------------------- touches on the plots

  void _down(PointerDownEvent e) {
    _ptrs[e.pointer] = e.localPosition;
    if (_ptrs.length == 1) {
      if (_glide.isAnimating) _glide.stop(); // a finger catches the glide where it is
      _g = _G.maybeTap;
      _far = false;
      _start = e.localPosition;
      _onWf = e.localPosition.dy > _specH;
      _viewAtDown = _view.value;
      _wfAtDown = wfScroll;
      _axisFrom = _recv.axis(_centre);
      _vt = VelocityTracker.withKind(e.kind)..addPosition(e.timeStamp, e.localPosition); // (the plot's own pixels: a car's are larger)
      _hold?.cancel();
      _hold = Timer(const Duration(milliseconds: 500), _held);
    } else if (_ptrs.length == 2) {
      // two fingers: a pinch, never a scroll or a tap (a drag lets go, a touch goes back)
      _hold?.cancel();
      if (_g == _G.tune && _far) {
        _release(0);
      } else {
        _undo();
      }
      _g = _G.pinch;
      _pinchD = _spread();
      _pinchSpan = s.tuneSpan;
    }
  }

  /// A touch that went nowhere (no further than [_stillPx]): what it moved goes back where it
  /// was when the finger went down, nothing having been sent.
  void _undo() {
    if (_far) return;
    if (_g == _G.tune) {
      _view.value = _viewAtDown;
      _axisFrom = _recv.axis(_centre);
    } else if (_g == _G.scroll && wfScroll != _wfAtDown) {
      setState(() => wfScroll = _wfAtDown);
    }
  }

  /// A touch, before it is a drag: the picture follows it from its first move, the way it mostly
  /// goes: along the spectrum, or up and down the waterfall's history; nothing is sent. Past
  /// [_stillPx] it is a drag that way, from where the finger went down (the picture never jumps):
  /// along the spectrum the retunes go from there on (off a sweep first, at the live span, the
  /// view worked out again at it). Up or down the spectrum it is nothing (no panel opens).
  void _follow(Offset d) {
    if (d == Offset.zero) return;
    final along = d.dx.abs() >= d.dy.abs();
    final far = d.distance > _stillPx;
    if (along && _canScroll && _ppm > 0) {
      if (_g == _G.scroll) _undo(); // it went up or down the waterfall first
      _g = _G.tune;
      if (far) {
        _scrollStart(_viewAtDown == null);
        _leaveSweep();
        _far = true;
        _hold?.cancel();
      }
      _dragTo(d.dx, send: far);
    } else if (!along && _onWf) {
      if (_g == _G.tune) _undo(); // it went along the spectrum first
      _g = _G.scroll;
      _scrollWf(_wfAtDown - d.dy);
      if (far) {
        _far = true;
        _hold?.cancel();
      }
    } else {
      // up or down the spectrum, or nothing to scroll along: nothing, what it moved goes back
      _undo();
      _g = _G.maybeTap;
      if (far) {
        _far = true;
        _hold?.cancel();
        _g = _G.ignore;
      }
    }
  }

  double _spread() {
    final p = _ptrs.values.take(2).toList();
    return p.length < 2 ? 0 : (p[0] - p[1]).distance;
  }

  void _move(PointerMoveEvent e) {
    if (!_ptrs.containsKey(e.pointer)) return;
    _ptrs[e.pointer] = e.localPosition;
    if (_ptrs.length == 1) _vt?.addPosition(e.timeStamp, e.localPosition);
    final d = e.localPosition - _start;
    switch (_g) {
      case _G.maybeTap || _G.tune || _G.scroll when !_far:
        _follow(d);
      case _G.tune:
        _dragTo(d.dx);
      case _G.scroll:
        _scrollWf(_wfAtDown - d.dy);
      case _G.pinch:
        if (_ptrs.length < 2) return;
        final spread = _spread();
        if ((spread - _pinchD).abs() < _pinchPx) return;
        final narrower = spread > _pinchD;
        _pinchD = spread;
        final to = _recv.step(_pinchSpan, narrower);
        if (to == null || !_canSpan) return;
        _pinchSpan = to;
        _send(SdrCmd.rate(to));
      default:
    }
  }

  void _up(PointerEvent e, {bool cancel = false}) {
    if (_ptrs.remove(e.pointer) == null || _ptrs.isNotEmpty) return;
    _hold?.cancel();
    _undo(); // a touch that went nowhere: back where it was, nothing sent
    final g = _g;
    _g = _G.none;
    if (g == _G.tune && _far) {
      _release(cancel ? 0 : (_vt?.getVelocity().pixelsPerSecond.dx ?? 0));
    } else if (_view.value != null && !_glide.isAnimating) {
      _settle(); // a glide caught by a finger and let go
    }
    _vt = null;
  }

  /// A long press (the finger still where it went down): a marker there, or none when it was on
  /// the marker; what the touch moved goes back first.
  void _held() {
    if (_far || _g == _G.pinch || _g == _G.ignore || _g == _G.held || !mounted || _ppm <= 0) return;
    _undo();
    _g = _G.held;
    final at = _centre - _rate / 2e6 + (_start.dx - SdrPlot.left) / _ppm;
    final m = marker;
    setState(() => marker = m != null && ((m - at) * _ppm).abs() < 24 ? null : at);
  }

  /// A mouse wheel: up and down over the spectrum a step of span, over the waterfall its
  /// history; sideways (a trackpad, shift and the wheel) it scrolls along the spectrum.
  void _wheel(PointerSignalEvent e) {
    if (e is! PointerScrollEvent) return;
    GestureBinding.instance.pointerSignalResolver.register(e, (ev) {
      final w = ev as PointerScrollEvent;
      final d = w.scrollDelta;
      if (d.dx.abs() > d.dy.abs()) {
        if (!_canScroll || _ppm <= 0) return;
        _scrollStart();
        _leaveSweep();
        _scrollTo(_recv.axis(_centre) + d.dx / _ppm);
        _wheelEnd?.cancel();
        _wheelEnd = Timer(const Duration(milliseconds: 160), () {
          _wheelEnd = null;
          _settle();
        });
        return;
      }
      if (w.localPosition.dy > _specH) {
        _scrollWf(wfScroll + d.dy);
        return;
      }
      final to = _recv.step(s.tuneSpan, d.dy < 0);
      if (to != null && _canSpan) _send(SdrCmd.rate(to));
    });
  }

  // a trackpad (desktop): two fingers sideways scroll along the spectrum, up and down the
  // waterfall's history, a pinch the span
  void _panStart(PointerPanZoomStartEvent e) {
    if (_glide.isAnimating) _glide.stop();
    _axisFrom = _recv.axis(_centre);
    _scroll0 = wfScroll;
    _panScale = 1;
    _onWf = e.localPosition.dy > _specH;
    _scrollStart();
  }

  void _panUpdate(PointerPanZoomUpdateEvent e) {
    if ((e.scale / _panScale - 1).abs() > 0.25) {
      final narrower = e.scale > _panScale;
      _panScale = e.scale;
      final to = _recv.step(s.tuneSpan, narrower);
      if (to != null && _canSpan) _send(SdrCmd.rate(to));
      return;
    }
    if (e.pan.dx.abs() >= e.pan.dy.abs()) {
      if (!_canScroll || _ppm <= 0) return;
      // off a sweep at its first step sideways: from its centre, where the fingers are now
      if (_leaveSweep()) _axisFrom = _recv.axis(_centre) + e.pan.dx / _ppm;
      _dragTo(e.pan.dx);
    } else if (_onWf) {
      _scrollWf(_scroll0 - e.pan.dy);
    }
  }

  void _panEnd(PointerPanZoomEndEvent e) => _settle();

  void _scrollWf(double v) => setState(() => wfScroll = v.clamp(0.0, _wfMax));

  /// New rows push a scrolled-back waterfall down by as much, so it stays on what it shows.
  void _followRows() {
    if (s.rowEpoch != _wfEpoch) {
      _wfEpoch = s.rowEpoch;
      wfScroll = 0;
    } else if (wfScroll > 0 && s.rowCount > _wfCount) {
      final n = math.min(s.rowCount - _wfCount, s.rows.length);
      for (var i = 0; i < n; i++) {
        wfScroll += sdrRowHeight(s.rows[i]);
      }
    }
    _wfCount = s.rowCount;
  }

  /// A sweep's range (MHz), for its scan line: its band's (SDRBAND lo and hi), else what its
  /// spectrum covers (the same range, from its centre and span).
  (double, double) _sweepRange() {
    final band = s.bandById(s.band);
    if (band != null && band.sweep && band.hi > band.lo) return (band.lo.toDouble(), band.hi.toDouble());
    return (s.specMhz - s.specRate / 2e6, s.specMhz + s.specRate / 2e6);
  }

  /// The board said something (a line in, most often): on a sweep whose lines say where its scan
  /// is (at), a new line puts the scan line there, and it moves on from there until the next
  /// ([_scanMove]); with no at (no sweep, a firmware before it), none.
  void _scanLine() {
    if (!s.sweep || s.scanAt <= 0 || s.specRate <= 0) {
      if (_scanTick.isActive) _scanTick.stop();
      _scanFrom = -1;
      _scan.value = null;
      return;
    }
    if (s.scanSeq == _scanFrom) return;
    _scanFrom = s.scanSeq;
    if (_scanTick.isActive) _scanTick.stop();
    _scan.value = s.scanAt.toDouble();
    if (s.scanPassMs > 0) _scanTick.start();
  }

  /// The scan line between a sweep's lines: on from the last one's at, (hi - lo) / pms MHz a ms,
  /// back to lo at the end of the range. A pass on with no line since (the link busy, the
  /// spectra stopped) it stops, where the last one said.
  void _scanMove(Duration elapsed) {
    final at = s.scanAt, pms = s.scanPassMs;
    final (lo, hi) = _sweepRange();
    if (at <= 0 || pms <= 0 || hi <= lo) {
      _scanTick.stop();
      return;
    }
    final ms = math.min(elapsed.inMicroseconds / 1000, pms.toDouble());
    if (ms >= pms) _scanTick.stop();
    _scan.value = lo + (at - lo + ms * (hi - lo) / pms) % (hi - lo);
  }

  // ---------------------------------------------------------------- the view

  @override
  Widget build(BuildContext context) {
    if (widget.board == null && !Board.I.attached) {
      final empty = linkEmpty(
        context,
        'No Recon on $thisMachine',
        'Connect the Recon over $boardLinks: its SDR shows here, 2095 to 2715 and 4730 to 6000 MHz.',
        icon: Ph.waveform,
        art: artFor('sdr'), // the yagis, as SDR's mark everywhere
      );
      if (!widget.full) return carLead(context, widget.lead, empty);
      // full screen with no Recon (it went): Close stays where it was
      return SafeArea(
        child: Stack(
          children: [
            Positioned.fill(child: empty),
            Positioned(top: 8, right: 12, child: _fullBtn()),
          ],
        ),
      );
    }
    // built again with the board's lines and the session's switch, only while on screen (a
    // hidden page holds still: shown.dart)
    return ShownBuilder(
      listenable: _listen,
      builder: (context, _) {
        _followRows();
        // a car's low, wide screen: its keys in a column, the plots with all of the height
        if (!widget.full && CarSplit.of(context)) {
          return CarSplit(
            narrow: true,
            side: [
              ...widget.lead,
              CarSwitch(
                key: const ValueKey('sdr-switch'),
                viewName.isEmpty ? (s.pluto ? 'PLUTO' : 'SDR') : viewName,
                state: _phaseShort,
                color: _phaseColor(),
                on: session.on,
                onChanged: (v) => unawaited(session.setOn(v)),
              ),
              // (those beside each other that fit beside each other)
              CarKeys([..._actions.skip(1), _actions.first, ('Full screen', Ph.arrowsOut, C.text, _maximize)]),
              for (final f in s.flags) _flagRow(f),
            ],
            child: Padding(padding: const EdgeInsets.all(8), child: _pane()),
          );
        }
        final view = LayoutBuilder(
          builder: (context, box) {
            // a full screen wider than tall and short (a phone on its side): the actions down the
            // right of the plots, which have the height
            final side = widget.full && box.maxHeight < sdrFullSideBelow && box.maxWidth > box.maxHeight;
            final wide = !side && box.maxWidth >= sdrWideFrom;
            if (side) {
              return Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  _head(tight: true),
                  Expanded(
                    child: Padding(
                      padding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
                      child: Row(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          Expanded(child: _pane()),
                          const SizedBox(width: 8),
                          _Actions(_actions, down: true),
                        ],
                      ),
                    ),
                  ),
                ],
              );
            }
            if (wide) {
              return Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  _head(),
                  Expanded(
                    child: Padding(
                      padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
                      child: Row(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          Expanded(child: _pane(wide: true)),
                          const SizedBox(width: 14),
                          SizedBox(width: 340, child: _side()),
                        ],
                      ),
                    ),
                  ),
                ],
              );
            }
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _head(),
                Expanded(
                  child: Padding(padding: const EdgeInsets.symmetric(horizontal: 16), child: _pane()),
                ),
                CarFoot(
                  child: Padding(
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 12),
                    child: _Actions(_actions),
                  ),
                ),
              ],
            );
          },
        );
        // full screen: the status bar, the navigation bar and a cutout kept clear (as the map's
        // bar and bottom row are), the plots on the rest
        return widget.full ? Padding(padding: MediaQuery.paddingOf(context), child: view) : view;
      },
    );
  }

  /// The actions under the plots (down their right, full screen on a phone on its side), the 5.8
  /// FPV scan last: a toggle, lit while the Recon's state says the scan ([_scanFpv]). On the
  /// PlutoSDR, which has no FPV receiver to name a channel with, SWEEP is there instead ([_sweep]),
  /// and while it runs Prev and Next go to the range under it and the one over it.
  List<(String, IconData, Color, VoidCallback?)> get _actions {
    final scanning = s.fpvScan;
    final canScan = scanning || s.bands.isEmpty || s.bandById(sdrFpvScan) != null;
    VoidCallback? step(int d) {
      if (!s.heard) return null;
      if (!s.sweepBand) return () => _pickStep(d < 0 ? SdrCmd.prev : SdrCmd.next);
      final to = s.pluto ? _sweepBy(d) : null;
      return to == null ? null : () => _pick(to);
    }

    return [
      ('Shortcuts', Ph.squaresFour, C.accent, _shortcutsSheet),
      ('Prev', Ph.caretLeft, C.text, step(-1)),
      ('Next', Ph.caretRight, C.text, step(1)),
      ('Tune', Ph.crosshair, C.text, s.heard ? _tune : null),
      ('Hold', Ph.chartLineUp, s.hold ? C.hot : C.text, s.heard ? () => _send(SdrCmd.hold(!s.hold)) : null),
      ('Options', Ph.slidersHorizontal, C.accent, _optionsSheet),
      if (s.pluto)
        ('Sweep', Ph.arrowsOutLineHorizontal, s.sweepBand ? C.cyan : C.text, s.sweepBand || s.bands.isNotEmpty ? _sweep : null)
      else
        ('Scan FPV', Ph.drone, scanning ? C.orange : C.text, canScan ? _scanFpv : null),
    ];
  }

  /// The wide sweep [d] on from the one that runs (one of them: [sdrWideSweeps]); null at either
  /// end, and on any other sweep.
  String? _sweepBy(int d) {
    final have = [for (final (id, _) in sdrWideSweeps) if (s.bandById(id) != null) id];
    final i = have.indexOf(s.band), to = i + d;
    return i < 0 || to < 0 || to >= have.length ? null : have[to];
  }

  /// SWEEP, the strip's toggle on the PlutoSDR, on while the Recon's state says a sweep: the
  /// widest there is of where the view is (under 1 GHz, 1 to 3, over 3: [sdrWideSweeps]), and back
  /// to where it was, as SCAN FPV does on the C5.
  Future<void> _sweep() async {
    if (s.sweepBand) return _scanOff();
    final to = sdrSweepAt(_centre, s.bands);
    if (to == null) return;
    session.rememberFpv(SdrPlace.of(s, _centre.round()));
    if (!session.on) await session.setOn(true);
    return _pick(to);
  }

  void _pickStep(String verb) {
    _forget();
    _send(verb);
  }

  /// SCAN FPV, the strip's toggle, on while the Recon's state says the 5.8 FPV scan. Off, a tap
  /// remembers where the SDR is (the session keeps it, for the tab and its full screen alike) and
  /// starts the scan as the band picker does, the SDR turned on first when it is off (`sdr on`,
  /// then `sdr band mon58`: the order any Recon firmware takes). On, a tap goes back there: free
  /// tuning to its centre, span and FFT bins, a band to its view and channel, another sweep to
  /// that band; with nothing to go back to (the scan started on the Recon's own screen, or before
  /// the app, or left and started again since), to Wi-Fi 2.4 at 80 MHz, the Recon's own start.
  /// The spectra are asked for again after, as after any view picked.
  Future<void> _scanFpv() async {
    if (!s.fpvScan) {
      session.rememberFpv(SdrPlace.of(s, _centre.round()));
      if (!session.on) await session.setOn(true);
      return _pick(sdrFpvScan);
    }
    return _scanOff();
  }

  /// SCAN FPV or SWEEP switched off: back to where it was when it started the scan, or to Wi-Fi 2.4
  /// as wide as the receiver goes (80 MHz on the C5).
  Future<void> _scanOff() async {
    final back = session.takeFpvBack();
    _forget();
    if (mounted) setState(() => marker = null);
    for (final v in back?.verbs ?? [SdrCmd.freq(_recv.clamp(2437)), SdrCmd.rate(_recv.spans.first)]) {
      await b.send(v);
    }
    if (session.on) await b.send(SdrCmd.stream(session.spectraHz));
  }

  /// Full screen, as the wardrive map's: this view again, pushed over the app ([SdrView.full]),
  /// on view while this one is covered (each tells the session so itself: [didChangeDependencies]).
  /// This one is put at rest first, a touch on it let go of and a scroll under way finished where
  /// it was going: covered, its glide would hold still, and settle once it was back, retuning the
  /// C5 to where this one had it over what the full screen tuned.
  void _maximize() {
    _hold?.cancel();
    _undo();
    _ptrs.clear();
    _g = _G.none;
    if (_glide.isAnimating) {
      _glide.stop();
      _scrollTo(_glideFrom + _glideBy);
    }
    if (_view.value != null) _settle();
    Navigator.of(context).push(
      MaterialPageRoute<void>(
        builder: (c) => Scaffold(
          resizeToAvoidBottomInset: !CarScreen.I.on, // (a car's keyboard lies over it: the box typed into keeps clear by itself)
          backgroundColor: C.bg,
          body: SdrView(board: widget.board, full: true, legacySources: widget.legacySources),
        ),
      ),
    );
  }

  /// Full screen, and Close on it: the wardrive map's toggle (its words and its icons), narrow, so
  /// the view's name keeps its room.
  Widget _fullBtn() => Tooltip(
    message: widget.full ? 'Close' : 'Full screen',
    child: InkWell(
      key: const ValueKey('sdr-full'),
      customBorder: const CircleBorder(),
      onTap: widget.full ? () => Navigator.of(context).pop() : _maximize,
      child: SizedBox(
        width: CarScreen.I.on ? carKeyH : 30,
        height: CarScreen.I.on ? carKeyH : 40,
        child: Icon(widget.full ? Ph.arrowsIn : Ph.arrowsOut, size: 18, color: C.text),
      ),
    ),
  );

  /// The C5 on its way to ESP-SDR or back (asking it, its switch, finding ESP-SDR, giving it back,
  /// checking it), or the Pluto being set up: no state of its own on screen, the session's switch
  /// says it ([_phaseShort]).
  static const _switching = {'off', 'look', 'boot', 'find', 'leave', 'back', 'probe', 'start'};

  Color _phaseColor() => switch (s.st) {
    'run' => C.green,
    'usb' => C.hot,
    'watch' => C.hot,
    'fail' => C.red,
    'noimage' => C.amber,
    'install' => C.amber,
    'plug' => C.amber,
    _ => session.on ? C.accent : C.text,
  };

  /// The view as the Recon's header says it: WI-FI 2.4, WI-FI 2.4 CH 6, FPV R3, BLE CH 37,
  /// 5.8 MONITOR, MANUAL.
  String get viewName {
    if (s.bandName.isEmpty) return '';
    if (s.band == 'manual') return 'MANUAL';
    if (s.chi == 0) return s.bandName.toUpperCase();
    if (s.band.startsWith('fpv')) return 'FPV ${s.ch}';
    if (RegExp(r'^\d').hasMatch(s.ch)) return '${s.bandName} CH ${s.ch}'.toUpperCase();
    return '${s.bandName} ${s.ch}'.toUpperCase();
  }

  /// What the session is doing, short enough for the title (the pane says the rest). While the C5
  /// switches ([_switching]) it is the session's own state, ON or OFF: no words about the C5.
  String get _phaseShort => !s.heard
      ? (session.on ? 'ON' : 'OFF')
      : switch (s.st) {
          'noimage' => 'NOT INSTALLED',
          'install' => 'INSTALLING',
          'run' => 'RECEIVING',
          'usb' => 'ON USB',
          'watch' => s.watchCh.isEmpty ? 'WATCHING' : 'WATCHING ${s.watchCh}',
          'fail' => 'FAILED',
          'plug' => 'NO PLUTO',
          _ => session.on ? 'ON' : 'OFF',
        };

  /// The title: SDR (PLUTO, when that is what hears) and the view's name, what the session is doing,
  /// the SDR on or off (its
  /// switch, as FPV's on its own screen: the C5 runs one or the other, so switched on here FPV
  /// goes off first; the OFF card and OPTIONS turn it on and off too), full screen; [tight]
  /// (full screen on a phone on its side), closer above and below, for the plots.
  Widget _head({bool tight = false}) {
    final c = _phaseColor(), name = viewName;
    final nameColor = s.sweepBand ? C.cyan : C.accent;
    return Padding(
      padding: EdgeInsets.fromLTRB(18, tight ? 2 : 14, 4, tight ? 0 : 6),
      child: Row(
        children: [
          labelMark('sdr', 16, _live ? C.accent : C.silk)!, // the yagis crossed, SDR's mark
          const SizedBox(width: 7),
          Text(s.pluto ? 'PLUTO' : 'SDR', key: const ValueKey('sdr-who'), style: T.label.copyWith(color: C.text)),
          const SizedBox(width: 10),
          // the view's name keeps its size in what the phase and full screen leave (a sweep's
          // can be as long as 4.9 PUBLIC SAFETY), the line after it; one that fits only without
          // the line has its room too (MANUAL on a small phone), a longer one fades at its end
          Expanded(
            child: LayoutBuilder(
              builder: (context, box) {
                final style = TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w700, letterSpacing: 1, color: nameColor);
                final tp = TextPainter(text: TextSpan(text: name, style: style), textDirection: TextDirection.ltr, textScaler: MediaQuery.textScalerOf(context), maxLines: 1)..layout();
                final w = tp.width.ceilToDouble(), line = w <= box.maxWidth - 26 || w > box.maxWidth;
                tp.dispose();
                return Row(
                  children: [
                    if (name.isNotEmpty) ...[
                      ConstrainedBox(
                        constraints: BoxConstraints(maxWidth: math.max(0.0, box.maxWidth - (line ? 26 : 0))),
                        child: Text(name, key: const ValueKey('sdr-title'), maxLines: 1, overflow: TextOverflow.fade, softWrap: false, style: style),
                      ),
                      if (line) const SizedBox(width: 10),
                    ],
                    if (line) Expanded(child: Container(height: 1, color: C.silkLine)),
                  ],
                );
              },
            ),
          ),
          const SizedBox(width: 10),
          Dot(c, size: 7), // flat: nothing on the SDR glows
          const SizedBox(width: 6),
          Text(_phaseShort, key: const ValueKey('sdr-phase'), style: T.silk.copyWith(color: c)),
          const SizedBox(width: 6),
          Switch(
            key: const ValueKey('sdr-switch'),
            value: session.on,
            onChanged: (v) => unawaited(session.setOn(v)),
            materialTapTargetSize: MaterialTapTargetSize.shrinkWrap,
          ),
          const SizedBox(width: 2),
          _fullBtn(),
        ],
      ),
    );
  }

  Widget _pane({bool wide = false}) {
    final live = _live, watching = s.watching;
    final edge = watching ? C.hot : (live ? C.accent : C.silkLine);
    return Container(
      key: const ValueKey('sdr-pane'),
      decoration: BoxDecoration(
        color: sdrBg,
        borderRadius: BorderRadius.circular(4),
        border: Border.all(color: live || watching ? edge.withValues(alpha: 0.6) : edge),
      ),
      clipBehavior: Clip.antiAlias,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _strip(),
          Container(height: 1, color: C.silkLine),
          Expanded(child: _body(wide)),
        ],
      ),
    );
  }

  /// The strip: where the receiver is tuned (amber while a scroll leads), the flags, the span and gain
  /// and detector, and how many spectra a second come.
  Widget _strip() {
    final small = T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.9);
    int count(SdrFlagKind k) => s.flags.where((f) => f.kind == k).length;
    final fpv = count(SdrFlagKind.fpv), cell = count(SdrFlagKind.cell), wifi = count(SdrFlagKind.wifi), ble = count(SdrFlagKind.ble);
    return Container(
      key: const ValueKey('sdr-strip'),
      color: C.panel,
      padding: const EdgeInsets.fromLTRB(8, 5, 8, 5),
      child: ValueListenableBuilder<double?>(
        valueListenable: _view,
        builder: (context, v, _) {
          final leading = v != null;
          final f = leading ? v.round() : (s.heard ? _baseMhz.round() : 0);
          // a sweep's span is its range; on the way off one, the live span it goes at
          final sweep = _sweepShown;
          final span = s.sweep || _offSweep.value != null ? (_rate / 1e6).round() : (s.j['span'] is num ? s.spanMhz : _rate ~/ 1000000);
          return Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Row(
                children: [
                  Text(
                    f > 0 ? '$f' : '----',
                    key: const ValueKey('sdr-freq'),
                    style: T.num.copyWith(
                      fontSize: 20,
                      color: leading ? C.amber : C.text,
                    ),
                  ),
                  const SizedBox(width: 4),
                  Text('MHZ', style: small),
                  if (sweep && _rate > 0) ...[
                    const SizedBox(width: 8),
                    Flexible(
                      child: Text(
                        '${(_baseMhz - _rate / 2e6).round()} - ${(_baseMhz + _rate / 2e6).round()}',
                        maxLines: 1,
                        overflow: TextOverflow.fade,
                        softWrap: false,
                        style: small.copyWith(color: C.cyan),
                      ),
                    ),
                  ],
                  const Spacer(),
                  if (fpv > 0) _count('FPV $fpv', sdrFlagColor(SdrFlagKind.fpv)),
                  if (cell > 0) _count('CELL $cell', sdrFlagColor(SdrFlagKind.cell)),
                  if (wifi > 0) _count('WIFI $wifi', sdrFlagColor(SdrFlagKind.wifi)),
                  if (ble > 0) _count('BLE $ble', sdrFlagColor(SdrFlagKind.ble)),
                ],
              ),
              const SizedBox(height: 3),
              Row(
                children: [
                  Expanded(
                    child: Text.rich(
                      TextSpan(
                        children: [
                          TextSpan(text: 'SPAN ${span > 0 ? span : '-'} MHZ   ${s.gain < 0 ? 'AGC' : 'GAIN ${s.gain}'}   ${s.detMax ? 'MAX' : 'AVG'}'),
                          if (s.hold) const TextSpan(text: '   HOLD', style: TextStyle(color: C.hot)),
                          if (sweep) const TextSpan(text: '   SWEEP', style: TextStyle(color: C.cyan)),
                        ],
                      ),
                      maxLines: 1,
                      overflow: TextOverflow.fade,
                      softWrap: false,
                      style: small,
                    ),
                  ),
                  if (wfScroll > 0 && _live)
                    GestureDetector(
                      onTap: () => setState(() => wfScroll = 0),
                      child: Container(
                        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 1),
                        decoration: BoxDecoration(border: Border.all(color: C.amber), borderRadius: BorderRadius.circular(2)),
                        child: Text('LIVE', style: small.copyWith(color: C.amber, fontWeight: FontWeight.w700)),
                      ),
                    )
                  else if (s.running)
                    Text('${s.fps}/S', style: small.copyWith(color: _live ? C.green : C.amber)),
                ],
              ),
            ],
          );
        },
      ),
    );
  }

  Widget _count(String t, Color c) => Padding(
    padding: const EdgeInsets.only(left: 8),
    child: Text(
      t,
      style: TextStyle(fontFamily: mono, fontSize: 10.5, fontWeight: FontWeight.w800, letterSpacing: 0.8, color: c),
    ),
  );

  Widget _body(bool wide) {
    if (s.watching) return _watching(wide);
    if (!_live) {
      // the plots went away under a finger: its lift will not come here
      if (_ptrs.isNotEmpty) {
        _ptrs.clear();
        _hold?.cancel();
        _g = _G.none;
      }
      return _state();
    }
    return _plots(wide);
  }

  /// The spectrum over the waterfall, the FPV flags' chips in the spectrum's lane, a sweep's scan
  /// line down both; [interactive] takes touches.
  Widget _plots(bool wide, {bool interactive = true}) => LayoutBuilder(
    builder: (context, box) {
      final specH = (box.maxHeight * (wide ? 0.42 : 0.48)).clamp(120.0, wide ? 420.0 : 320.0);
      final wfH = math.max(0.0, box.maxHeight - specH - 1);
      if (interactive) {
        _specH = specH;
        _plotW = box.maxWidth - SdrPlot.left - SdrPlot.right;
        var total = 0.0;
        for (final r in s.rows) {
          total += sdrRowHeight(r);
        }
        _wfMax = math.max(0.0, total - wfH);
        if (wfScroll > _wfMax) wfScroll = _wfMax;
      }
      final plots = Stack(
        children: [
          Column(
            children: [
              SizedBox(
                key: const ValueKey('sdr-spectrum'),
                height: specH,
                width: double.infinity,
                child: RepaintBoundary(
                  child: CustomPaint(
                    painter: SdrSpectrumPainter(s, view: _view, offSweep: _offSweep, marker: marker),
                  ),
                ),
              ),
              Container(height: 1, color: C.silkLine),
              SizedBox(
                key: const ValueKey('sdr-waterfall'),
                height: wfH,
                width: double.infinity,
                child: RepaintBoundary(
                  child: CustomPaint(painter: SdrWaterfallPainter(s, view: _view, offSweep: _offSweep, scroll: wfScroll, images: _rowImages)),
                ),
              ),
            ],
          ),
          // a sweep's scan line: one line down the spectrum, under its lane, and the waterfall
          Positioned(
            left: 0,
            top: SdrPlot.lane,
            right: 0,
            bottom: 0,
            child: IgnorePointer(
              child: RepaintBoundary(
                child: CustomPaint(
                  key: const ValueKey('sdr-scan'),
                  painter: SdrScanLinePainter(s, view: _view, scan: _scan, offSweep: _offSweep),
                ),
              ),
            ),
          ),
          Positioned(left: 0, top: 0, right: 0, height: SdrPlot.lane, child: _fpvLabels(interactive)),
        ],
      );
      if (!interactive) return plots;
      return Listener(
        behavior: HitTestBehavior.opaque,
        onPointerDown: _down,
        onPointerMove: _move,
        onPointerUp: _up,
        onPointerCancel: (e) => _up(e, cancel: true),
        onPointerSignal: _wheel,
        onPointerPanZoomStart: _panStart,
        onPointerPanZoomUpdate: _panUpdate,
        onPointerPanZoomEnd: _panEnd,
        child: plots,
      );
    },
  );

  /// The FPV flags' chips in the spectrum's lane, over their lines, each with WATCH, in one row
  /// ([SdrFlagLabel.place]; one a transmitter, [sdrFpvFlagged]); they follow a scroll.
  Widget _fpvLabels(bool interactive) => ValueListenableBuilder<double?>(
    valueListenable: _view,
    builder: (context, v, _) {
      final fs = [for (final f in s.flags) if (f.fpv) f];
      if (fs.isEmpty || _ppm <= 0) return const SizedBox.shrink();
      final lo = (v ?? _baseMhz) - _rate / 2e6;
      final at = SdrFlagLabel.place(fs, [for (final f in fs) SdrPlot.left + (f.mhz - lo) * _ppm], SdrPlot.left, SdrPlot.left + _plotW);
      return Stack(
        clipBehavior: Clip.hardEdge,
        children: [
          for (final (i, f) in fs.indexed)
            if (at[i] case (final l, final compact))
              Positioned(
                left: l,
                top: (SdrPlot.lane - SdrFlagLabel.height) / 2,
                child: SdrFlagLabel(f, compact: compact, onWatch: interactive ? () => _watch(f) : null),
              ),
        ],
      );
    },
  );

  /// WATCH: the C5 on its FPV receiver; the spectrum paused under what it is doing, RESUME.
  Widget _watching(bool wide) {
    final ch = s.watchCh;
    final i = fpvChannelIndex(ch);
    final mhz = i >= 0 ? fpvMhz[i] : s.flags.where((f) => f.label == ch).firstOrNull?.mhz.round();
    return Stack(
      fit: StackFit.expand,
      children: [
        if (s.spec != null) IgnorePointer(child: Opacity(opacity: 0.3, child: _plots(wide, interactive: false))),
        Center(
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(16),
            child: Container(
              key: const ValueKey('sdr-watching'),
              constraints: const BoxConstraints(maxWidth: 380),
              padding: const EdgeInsets.fromLTRB(18, 16, 18, 16),
              decoration: BoxDecoration(
                color: C.bg.withValues(alpha: 0.92),
                borderRadius: BorderRadius.circular(4),
                border: Border.all(color: C.hot.withValues(alpha: 0.85)),
              ),
              child: Column(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Icon(Ph.videoCamera, size: 18, color: C.hot),
                      const SizedBox(width: 8),
                      Text(
                        ch.isEmpty ? 'WATCHING FPV' : 'WATCHING FPV $ch',
                        style: T.label.copyWith(color: C.hot, fontSize: 14, letterSpacing: 2),
                      ),
                    ],
                  ),
                  if (mhz != null) ...[
                    const SizedBox(height: 4),
                    Text('$mhz MHZ', style: T.silk.copyWith(color: C.pink)),
                  ],
                  const SizedBox(height: 10),
                  Text(
                    'The SDR is paused: the Recon is on its FPV receiver${ch.isEmpty ? '' : ' on $ch'}, and the video is on its screen, over the spectrum.',
                    textAlign: TextAlign.center,
                    style: T.meta.copyWith(color: C.soft),
                  ),
                  const SizedBox(height: 14),
                  Wrap(
                    spacing: 10,
                    runSpacing: 8,
                    alignment: WrapAlignment.center,
                    children: [
                      Btn('Resume', key: const ValueKey('sdr-resume'), icon: Ph.play, kind: BtnKind.filled, onTap: session.resume),
                      Btn(
                        'Video',
                        key: const ValueKey('sdr-video'),
                        icon: Ph.monitorPlay,
                        color: C.hot,
                        onTap: () => sdrWatchOpen.value = SdrFlag(SdrFlagKind.fpv, (mhz ?? 0).toDouble(), ch),
                      ),
                    ],
                  ),
                ],
              ),
            ),
          ),
        ),
      ],
    );
  }

  /// The receiver (SOURCE): the C5, or the PlutoSDR on the display's USB-C; only from a Recon whose
  /// firmware has both ([SdrState.canPluto]).
  Widget _source() => Seg<bool>(
    key: const ValueKey('sdr-source'),
    items: const [(false, 'C5'), (true, 'Pluto')],
    value: s.pluto,
    onChanged: (v) {
      _forget();
      setState(() => marker = null);
      unawaited(session.setSource(v));
    },
  );

  /// No Pluto to hear with, by what is on the display's USB-C: what it is, and what to do.
  (String, String) _noPluto() => switch (s.usbc) {
    'pc' => ('A COMPUTER IS ON THE USB-C', 'Unplug it from the Recon\'s display: the Pluto goes there.'),
    'dfu' => ('THE PLUTO WAITS FOR AN UPDATE', 'Unplug it, then plug it in again without holding its button.'),
    'node' => ('A MESH DETECT IS ON THE USB-C', 'Unplug it, then plug the Pluto in.'),
    'other' => ('NOT A PLUTO ON THE USB-C', 'Unplug it, then plug the Pluto in.'),
    _ => ('NO PLUTO YET', 'Its data port (SLAVE) goes to the Recon\'s display USB-C, a 5 V charger to its other port. It takes about 30 seconds to start.'),
  };

  /// What the session is doing when it is not receiving, and what to do about it. Off, why when
  /// the C5 went to FPV (the Recon's C5USE line, or FPV turned on here), which receiver, and Turn on.
  Widget _state() {
    final String head;
    String? text, why;
    var color = C.accent;
    Widget? action, above;
    if (!session.on && !(s.running && s.streamHz > 0)) {
      head = 'OFF';
      color = C.text;
      why = session.offWhy;
      text = s.byScreen && s.running
          ? 'The Recon\'s SDR tile is open. Turn it on here to see its spectrum too.'
          : s.pluto
          ? '${s.recv.words}, from a PlutoSDR on the Recon\'s display USB-C. Scanning and FPV go on while it is on.'
          : '2095 to 2715 and 4730 to 6000 MHz, FPV, cell, Wi-Fi and BLE flagged. Wi-Fi scanning pauses while it is on.';
      if (widget.legacySources && s.canPluto) above = _source();
      action = Btn('Turn on', icon: Ph.power, kind: BtnKind.filled, onTap: () => session.setOn(true));
    } else {
      // the C5 on its way to ESP-SDR, or the first spectrum on its way (a second or two): the
      // plots' place, empty, with no words about it; the plots take it over as the spectra come
      if (!s.heard || s.st == 'run' || _switching.contains(s.st)) return const SizedBox.expand(key: ValueKey('sdr-coming'));
      switch (s.st) {
        case 'noimage':
          head = 'ESP-SDR IS NOT INSTALLED';
          color = C.amber;
          text = s.card == 2
              ? 'It is on the Recon\'s card. It goes into its own slot on the radio, beside the FPV receiver and the scanner.'
              : 'Put espsdr-c5.bin on the Recon\'s card as /c5/espsdr-c5.bin, or send it from a computer (recon_ota.py).';
          if (s.card == 2) {
            action = Btn('Install ESP-SDR from the card', icon: Ph.downloadSimple, onTap: s.install < 0 ? () => _send(SdrCmd.install) : null);
          }
        case 'install':
          head = 'INSTALLING ESP-SDR';
          text = '${math.max(0, s.install)}%. The radio restarts into it when it is in.';
          action = SizedBox(width: 220, child: LinearProgressIndicator(value: math.max(0, s.install) / 100));
        case 'usb':
          head = 'RECEIVER ON USB';
          color = C.hot;
          text = 'Switch the board\'s USB to the SDR\'s radio: a computer talks to ESP-SDR directly (espargos.net/espsdr/app).';
          action = Btn('Take it back', icon: Ph.usb, color: C.hot, onTap: () => _send(SdrCmd.usb(false)));
        case 'plug':
          color = C.amber;
          (head, text) = _noPluto();
          action = Btn('Use the C5', key: const ValueKey('sdr-use-c5'), icon: Ph.cpu, onTap: () => unawaited(session.setSource(false)));
        case 'fail':
          head = s.pluto ? 'THE PLUTO DOES NOT WORK' : 'FAILED';
          color = C.red;
          text = s.err.isEmpty ? 'The SDR stopped.' : s.err;
          if (s.pluto && s.err.isNotEmpty) text = '${s.err[0].toUpperCase()}${s.err.substring(1)}. The Recon keeps trying.';
          action = s.pluto
              ? Btn('Use the C5', key: const ValueKey('sdr-use-c5'), icon: Ph.cpu, onTap: () => unawaited(session.setSource(false)))
              : Btn('Try again', icon: Ph.arrowClockwise, onTap: () => _send(SdrCmd.retry));
        default: // a state a newer Recon has and this app does not know
          head = s.phaseText.toUpperCase();
      }
    }
    // always whole in its pane, never a scroll: the text kept short, and on a small phone or at a
    // large text size the card shrinks to fit (it scrolled on a phone: "should fit on the mobile
    // app, no scroll")
    return LayoutBuilder(
      builder: (context, box) {
        // a low pane (a small phone) with the receiver to pick: no mark over the words, and the
        // receiver and Turn on beside each other, so the card stays big enough to read and to hit
        final tight = s.canPluto && box.maxHeight < 220, low = tight && above != null && action != null;
        return Padding(
          padding: const EdgeInsets.fromLTRB(20, 10, 20, 10),
          child: Center(
            child: FittedBox(
              key: const ValueKey('sdr-state-card'),
              fit: BoxFit.scaleDown,
              child: SizedBox(
                width: math.max(0.0, box.maxWidth - 40),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    if (!tight) ...[labelMark('sdr', 28, color)!, const SizedBox(height: 8)],
                    Text(head, textAlign: TextAlign.center, style: T.label.copyWith(color: color, fontSize: 12.5)),
                    if (why != null) ...[
                      const SizedBox(height: 6),
                      Text(why, key: const ValueKey('sdr-off-why'), textAlign: TextAlign.center, style: T.label.copyWith(color: C.hot, letterSpacing: 1)),
                    ],
                    if (text != null) ...[
                      const SizedBox(height: 8),
                      ConstrainedBox(
                        constraints: const BoxConstraints(maxWidth: 420),
                        child: Text(text, textAlign: TextAlign.center, style: T.meta.copyWith(color: s.st == 'fail' && session.on ? C.text : C.soft)),
                      ),
                    ],
                    if (low) ...[
                      const SizedBox(height: 10),
                      ConstrainedBox(
                        constraints: const BoxConstraints(maxWidth: 360),
                        child: Row(children: [Expanded(child: above), const SizedBox(width: 12), action]),
                      ),
                    ] else ...[
                      if (above != null) ...[const SizedBox(height: 12), SizedBox(width: 220, child: above)],
                      if (action != null) ...[const SizedBox(height: 12), action],
                    ],
                  ],
                ),
              ),
            ),
          ),
        );
      },
    );
  }

  // ---------------------------------------------------------------- the controls

  /// A chip, as the shortcuts' places have them: [name] in bold mono over a small line ([sub]: its
  /// MHz), 3 px corners, the ground with a silk edge; lit ([on]) in the accent. [key] is the chip's.
  Widget _chip(String name, String sub, {Key? key, bool on = false, required VoidCallback onTap}) {
    final c = on ? C.accent : C.text;
    return Material(
      key: key,
      color: on ? C.accent.withValues(alpha: 0.14) : C.bg,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(3),
        side: BorderSide(color: on ? C.accent.withValues(alpha: 0.9) : C.silkLine),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: Container(
          constraints: const BoxConstraints(minWidth: 46),
          padding: const EdgeInsets.fromLTRB(8, 6, 8, 5),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(name, style: TextStyle(fontFamily: mono, fontSize: 13, fontWeight: FontWeight.w700, color: c)),
              const SizedBox(height: 1),
              Text(
                sub,
                style: TextStyle(fontFamily: mono, fontSize: 8.5, fontWeight: FontWeight.w600, letterSpacing: 0.6, color: on ? c : C.silk),
              ),
            ],
          ),
        ),
      ),
    );
  }

  /// A row of OPTIONS, and a section of SHORTCUTS: its name in small silk, then what it holds.
  Widget _row(String label, Widget child) => Padding(
    padding: const EdgeInsets.only(bottom: 14),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(label, style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
        const SizedBox(height: 6),
        child,
      ],
    ),
  );

  /// The shortcuts' places ([sdrPlacesOf] the receiver, its page [page]) as OPTIONS has its rows:
  /// each section's name, then its places as chips ([_chip]), each its name over its MHz; the one
  /// whose span holds where the view is lit (80 MHz on the C5; none on a sweep: it is no place). A
  /// tap goes there ([_goTo]), then [after] (the sheet closes).
  List<Widget> _places({int page = 0, VoidCallback? after}) {
    final here = s.heard && !_sweepShown && _centre > 0 ? _centre : null;
    final lit = here == null ? null : sdrPlaceAt(here, recv: _recv);
    final pages = sdrPlacesOf(_recv);
    return [
      for (final (section, places) in pages[page.clamp(0, pages.length - 1)])
        _row(
          section,
          Wrap(
            spacing: 6,
            runSpacing: 6,
            children: [
              for (final (name, mhz, span) in places)
                _chip(
                  name,
                  '$mhz',
                  key: ValueKey('sdr-place-$name'),
                  on: name == lit,
                  onTap: () {
                    _goTo(mhz, span);
                    after?.call();
                  },
                ),
            ],
          ),
        ),
    ];
  }

  Widget _sheetTitle(String t) => Row(
    children: [
      Text(t, style: T.label.copyWith(color: C.text)),
      const SizedBox(width: 10),
      Expanded(child: Container(height: 1, color: C.silkLine)),
      const SizedBox(width: 10),
      Text(viewName, style: T.silk.copyWith(color: C.accent)),
    ],
  );

  /// How tall a sheet's list may be: all that the status bar, the gesture bar and the sheet's own
  /// handle leave (so OPTIONS, with the receiver to pick too, needs no scroll on a phone), 85% of
  /// the screen where that is more.
  double _sheetMax(BuildContext c) {
    final v = View.of(context), h = MediaQuery.sizeOf(c).height;
    return math.max(h * 0.85, h - (v.viewPadding.top + v.viewPadding.bottom) / v.devicePixelRatio - 56);
  }

  /// SHORTCUTS (its button): the places, a sheet from the bottom as OPTIONS is. The PlutoSDR's are
  /// three pages of them ([sdrPlacePages]), opened on the one the view is in.
  Future<void> _shortcutsSheet() {
    final page = ValueNotifier<int>(sdrPlacePage(_centre));
    return showSheet<void>(
      context: context,
      isScrollControlled: true,
      backgroundColor: C.panel,
      builder: (c) => ListenableBuilder(
        listenable: Listenable.merge([_listen, page]),
        builder: (c, _) => SafeArea(
          child: ConstrainedBox(
            constraints: BoxConstraints(maxHeight: _sheetMax(c)),
            child: ListView(
              key: const ValueKey('sdr-shortcuts'),
              shrinkWrap: true,
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
              children: [
                _sheetTitle('SHORTCUTS'),
                const SizedBox(height: 12),
                if (sdrPlacesOf(_recv).length > 1) ...[
                  Seg<int>(
                    key: const ValueKey('sdr-places-page'),
                    items: [for (final (i, name) in sdrPlacePages.indexed) (i, name)],
                    value: page.value,
                    onChanged: (v) => page.value = v,
                  ),
                  const SizedBox(height: 14),
                ],
                ..._places(page: page.value, after: () => Navigator.pop(c)),
              ],
            ),
          ),
        ),
      ),
    );
  }

  /// OPTIONS (its button): the receiver (from a Recon with both), span, gain, detector, peak hold,
  /// FFT bins, the waterfall's speed, the
  /// FPV scan's hop while it runs, the receiver's side, and the SDR off at the end (no bands or
  /// channels: SHORTCUTS has the places, SCAN FPV the scan, Prev and Next a band's channels).
  Future<void> _optionsSheet() => showSheet<void>(
    context: context,
    isScrollControlled: true,
    backgroundColor: C.panel,
    builder: (c) => ListenableBuilder(
      listenable: _listen,
      builder: (c, _) => SafeArea(
        child: ConstrainedBox(
          constraints: BoxConstraints(maxHeight: _sheetMax(c)),
          child: ListView(
            key: const ValueKey('sdr-options'),
            shrinkWrap: true,
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
            children: [
              _sheetTitle('OPTIONS'),
              const SizedBox(height: 12),
              ..._options(),
              _recvPanel(EdgeInsets.zero),
              const SizedBox(height: 14),
              _power(after: () => Navigator.pop(c)),
            ],
          ),
        ),
      ),
    ),
  );

  /// The options, as the sheet and a desktop's side panel have them. HOP SPEED only on the FPV
  /// scan, and only from a Recon that has `sdr hop` (its state says hop); its label says how long
  /// a pass takes now (the state's pass: at this hop, the others are not measured).
  List<Widget> _options() {
    final gains = <int>{-1, for (var g = 0; g <= s.gainMax; g += 12) g, if (s.gain >= 0) s.gain}.toList()..sort();
    final speed = s.streamHz > 0 ? s.streamHz : session.spectraHz;
    final pass = s.scanPassMs > 0 ? s.scanPassMs : s.passMs;
    return [
      if (widget.legacySources && s.canPluto)
        Padding(
          padding: const EdgeInsets.only(bottom: 14),
          child: Row(
            children: [
              Text('SOURCE', style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
              const SizedBox(width: 14),
              Expanded(child: _source()),
            ],
          ),
        ),
      _row('SPAN  MHZ', Seg<int>(items: [for (final m in _recv.spans) (m, '$m')], value: s.tuneSpan, onChanged: (v) => _send(SdrCmd.rate(v)))),
      _row(
        s.pluto ? 'GAIN  DB' : 'GAIN',
        () {
          final keys = [
            for (final g in gains)
              Padding(
                padding: const EdgeInsets.only(right: 6),
                child: Chip2(g < 0 ? 'AGC' : '$g', key: ValueKey('sdr-gain-$g'), on: g < 0 ? s.gain < 0 : s.gain == g, onTap: () => _send(SdrCmd.gain(g))),
              ),
          ];
          // (in a car they are all on view: the last ones go on in a second line)
          return CarScreen.I.on ? Wrap(runSpacing: 6, children: keys) : SingleChildScrollView(scrollDirection: Axis.horizontal, child: Row(children: keys));
        }(),
      ),
      _row('DETECTOR', Seg<bool>(items: const [(true, 'Max'), (false, 'Mean')], value: s.detMax, onChanged: (v) => _send(SdrCmd.det(v)))),
      _row(
        'PEAK HOLD',
        Row(
          children: [
            Expanded(
              child: Seg<bool>(items: const [(true, 'On'), (false, 'Off')], value: s.hold, color: C.hot, onChanged: (v) => _send(SdrCmd.hold(v))),
            ),
            const SizedBox(width: 8),
            Btn(
              'Clear',
              key: const ValueKey('sdr-hold-clear'),
              icon: Ph.eraser,
              kind: BtnKind.ghost,
              onTap: s.heard
                  ? () {
                      s.clearHold();
                      _send(SdrCmd.holdClear);
                    }
                  : null,
            ),
          ],
        ),
      ),
      _row('FFT BINS', Seg<int>(items: [for (final n in sdrBins) (n, '$n')], value: s.bins, onChanged: (v) => _send(SdrCmd.bins(v)))),
      _row('WATERFALL  ROWS A SECOND', Seg<int>(items: [for (final hz in sdrSpeeds) (hz, '$hz/s')], value: speed, onChanged: session.setSpeed)),
      if (s.fpvScan && s.hop > 0)
        _row(
          'HOP SPEED${pass > 0 ? '  PASS ${(pass / 1000).toStringAsFixed(1)} S' : ''}',
          Seg<int>(
            key: const ValueKey('sdr-hop'),
            items: [for (final (frames, word) in sdrHops) (frames, word)],
            value: s.hop,
            color: C.orange,
            onChanged: (v) => _send(SdrCmd.hop(sdrHops.firstWhere((h) => h.$1 == v).$2)),
          ),
        ),
    ];
  }

  /// The end of OPTIONS: the SDR off (the phone lets the session go: `sdr stream off`, `sdr off`),
  /// or on when it is off (the OFF card's Turn on, for when the Recon's own spectra show with no
  /// session here). [after]: the sheet closes.
  Widget _power({VoidCallback? after}) => Padding(
    padding: const EdgeInsets.only(bottom: 10),
    child: Btn(
      session.on ? 'Turn the SDR off' : 'Turn the SDR on',
      key: const ValueKey('sdr-power'),
      icon: Ph.power,
      kind: BtnKind.ghost,
      expand: true,
      onTap: () {
        session.setOn(!session.on);
        after?.call();
      },
    ),
  );

  /// The side panel of a wide window: the strip's actions the panel has no other way to (Prev, Next
  /// and SCAN FPV or SWEEP; its boxes have the shortcuts, the options, Tune and the peak hold), the
  /// shortcuts, the flags, the options, the receiver's side.
  Widget _side() {
    Widget box(String title, List<Widget> children, {Color? edge}) => Panel(
      margin: const EdgeInsets.only(bottom: 10),
      padding: const EdgeInsets.fromLTRB(14, 12, 14, 6),
      edge: edge,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(title, style: T.label.copyWith(color: edge ?? C.silk)),
          const SizedBox(height: 10),
          ...children,
        ],
      ),
    );
    const own = {'Prev', 'Next', 'Scan FPV', 'Sweep'};
    return ListView(
      key: const ValueKey('sdr-side'),
      padding: EdgeInsets.zero,
      children: [
        Padding(
          padding: const EdgeInsets.only(bottom: 10),
          child: _Actions([for (final a in _actions) if (own.contains(a.$1)) a], id: 'sdr-side-actions'),
        ),
        // the places are many: the sheet has them, as on a phone
        box('SHORTCUTS', [
          Padding(
            padding: const EdgeInsets.only(bottom: 10),
            child: Btn('Places to jump to', key: const ValueKey('sdr-side-shortcuts'), icon: Ph.squaresFour, kind: BtnKind.ghost, expand: true, onTap: _shortcutsSheet),
          ),
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text(
              s.pluto
                  ? 'Places on the spectrum, from FM radio to Wi-Fi 6E, each at the span it is best seen at. A drag goes on from there.'
                  : 'Places on the spectrum: Bluetooth, Wi-Fi, cell, FPV, the C5\'s two ranges. Tuned there at 80 MHz, a drag goes on from there.',
              style: T.meta.copyWith(fontSize: 11.5),
            ),
          ),
        ]),
        if (s.flags.isNotEmpty) box('FLAGS', [for (final f in s.flags) _flagRow(f)], edge: s.flags.any((f) => f.fpv) ? C.red : null),
        box('OPTIONS', [
          ..._options(),
          Padding(
            padding: const EdgeInsets.only(bottom: 10),
            child: Btn('Tune to a frequency', icon: Ph.crosshair, kind: BtnKind.ghost, expand: true, onTap: s.heard ? _tune : null),
          ),
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text(
              'Drag the spectrum sideways (or scroll sideways) to tune, the wheel for the span; drag the waterfall up to go back.',
              style: T.meta.copyWith(fontSize: 11.5),
            ),
          ),
          _power(),
        ]),
        _recvPanel(EdgeInsets.zero),
      ],
    );
  }

  /// A flag in the side panel: what and where, and WATCH for an FPV one.
  Widget _flagRow(SdrFlag f) {
    final c = sdrFlagColor(f.kind);
    return Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: Row(
        children: [
          Container(width: 3, height: 26, decoration: BoxDecoration(color: c)),
          const SizedBox(width: 10),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(f.text, style: TextStyle(fontFamily: mono, fontSize: 12, fontWeight: FontWeight.w700, color: c)),
                Text(
                  [
                    '${f.mhz.round()} MHz',
                    if (f.db > 0) '${f.db} dB over the noise',
                    if (f.width > 0) '${f.width.round()} MHz wide',
                  ].join('   '),
                  style: T.meta.copyWith(fontSize: 11),
                ),
              ],
            ),
          ),
          if (f.fpv) Btn('Watch', key: ValueKey('sdr-side-watch-${f.label}'), icon: Ph.eye, color: C.red, onTap: () => _watch(f)),
        ],
      ),
    );
  }

  Widget _recvPanel(EdgeInsets margin) => s.pluto ? _plutoPanel(margin) : _c5Panel(margin);

  /// The PlutoSDR's side: whether it is there, what it is plugged in with, and that it only listens.
  Widget _plutoPanel(EdgeInsets margin) {
    final there = s.usbc == 'pluto';
    return Panel(
      key: const ValueKey('sdr-pluto'),
      margin: margin,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Text('PLUTOSDR', style: T.label),
              const Spacer(),
              Text(there ? '${_recv.lo} - ${_recv.hi} MHZ' : 'NOT PLUGGED IN', style: T.silk.copyWith(color: there ? C.green : C.amber)),
            ],
          ),
          const SizedBox(height: 8),
          Text(
            'Its data port (SLAVE) on the Recon\'s display USB-C, a 5 V charger on its other port. It only listens: its transmitter is switched off. '
            'The C5 goes on scanning beside it. Nothing on its spectrum is named.',
            style: T.meta,
          ),
        ],
      ),
    );
  }

  /// The C5's side: where ESP-SDR is, a computer on its USB, the FPV image.
  Widget _c5Panel(EdgeInsets margin) => Panel(
    margin: margin,
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Text('ESP-SDR', style: T.label),
            const Spacer(),
            Text(
              s.slot >= 0 ? 'SLOT ${s.slot}' : (s.card == 2 ? 'ON THE CARD' : 'NOT FOUND'),
              style: T.silk.copyWith(color: s.slot >= 0 ? C.green : C.amber),
            ),
          ],
        ),
        const SizedBox(height: 8),
        Row(
          children: [
            Expanded(
              child: Text('A computer on the SDR radio\'s USB: the Recon gives it the receiver, the browser viewer or ESP-SDR\'s tools take it.', style: T.meta),
            ),
            const SizedBox(width: 8),
            Switch(value: s.usb, activeThumbColor: C.hot, onChanged: s.running || s.usb ? (v) => _send(SdrCmd.usb(v)) : null),
          ],
        ),
        if (s.slot < 0 || s.st == 'noimage') ...[
          const SizedBox(height: 8),
          Btn(
            s.install >= 0 ? 'Sending ${s.install}%' : 'Install ESP-SDR from the card',
            icon: Ph.downloadSimple,
            onTap: s.card == 2 && s.install < 0 ? () => _send(SdrCmd.install) : null,
          ),
        ],
        const SizedBox(height: 8),
        Text(
          'ESP-SDR by ESPARGOS (Florian Euchner, Zoltan Doczi and contributors), GPL-3.0, runs as its own image in its own slot on the Recon\'s radio, beside the FPV receiver and the scanner.',
          style: T.meta.copyWith(fontSize: 11.5),
        ),
      ],
    ),
  );
}

// ------------------------------------------------------------------ the actions

/// The actions as one printed strip, in the app's ActionStrip's look (each its icon over a silk
/// label, split by rules). Along the bottom each cell is as wide as its label wants and the room
/// left is shared out, so all seven fit a 360 px phone whole (equal cells cut the long labels
/// short); down the right of the plots ([down]: full screen on a phone on its side) one over
/// another, equal. Too little room: smaller, never cut.
class _Actions extends StatelessWidget {
  const _Actions(this.items, {this.down = false, this.id = 'sdr-actions'});
  final List<(String, IconData, Color, VoidCallback?)> items;
  final bool down;

  /// The strip's key (a desktop's side panel has its own).
  final String id;

  static final _label = T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.8);

  @override
  Widget build(BuildContext context) {
    Widget cell((String, IconData, Color, VoidCallback?) it) {
      final (l, ic, c, f) = it;
      return InkWell(
        onTap: f,
        child: FittedBox(
          fit: BoxFit.scaleDown,
          child: Padding(
            padding: down ? const EdgeInsets.symmetric(horizontal: 6, vertical: 2) : const EdgeInsets.symmetric(horizontal: 4, vertical: 10),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(ic, size: 19, color: f == null ? C.faint : c),
                SizedBox(height: down ? 3 : 5),
                Text(l.toUpperCase(), maxLines: 1, softWrap: false, style: _label.copyWith(color: c == C.text ? C.silk : c)),
              ],
            ),
          ),
        ),
      );
    }

    final box = BoxDecoration(
      color: C.bg.withValues(alpha: 0.72),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.silkLine),
    );
    if (down) {
      return Container(
        key: const ValueKey('sdr-actions-side'),
        width: 76,
        decoration: box,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            for (final (i, it) in items.indexed) ...[
              if (i > 0) Container(height: 1, color: C.silkLine),
              Expanded(child: cell(it)),
            ],
          ],
        ),
      );
    }
    return Container(
      key: ValueKey(id),
      decoration: box,
      child: LayoutBuilder(
        builder: (context, c) {
          // each cell as wide as its label (and its padding) wants, what is left shared out
          // equally; with less room than that, each in proportion
          final want = [for (final it in items) math.max(19.0, sdrTextWidth(it.$1.toUpperCase(), _label)) + 8];
          final room = c.maxWidth - (items.length - 1), need = want.fold<double>(0, (a, w) => a + w);
          final width = [for (final w in want) room >= need ? w + (room - need) / want.length : w * room / need];
          return IntrinsicHeight(
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                for (final (i, it) in items.indexed) ...[
                  if (i > 0) Container(width: 1, color: C.silkLine),
                  Expanded(flex: (width[i] * 100).round(), child: cell(it)),
                ],
              ],
            ),
          );
        },
      ),
    );
  }
}

// ------------------------------------------------------------------ an FPV flag's label

/// An FPV flag's chip in the spectrum's lane: FPV R3 5732, and WATCH; [compact] (the lane too full
/// for them whole), R3 and the eye.
class SdrFlagLabel extends StatelessWidget {
  const SdrFlagLabel(this.f, {super.key, this.onWatch, this.compact = false});
  final SdrFlag f;
  final VoidCallback? onWatch;
  final bool compact;

  static const height = 20.0;
  static const _text = TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w800, letterSpacing: 0.6, color: C.red);
  static const _watch = TextStyle(fontFamily: mono, fontSize: 9.5, fontWeight: FontWeight.w800, letterSpacing: 0.8, color: C.bg);

  /// What it says: FPV R3 5732; compact, the channel (its MHz when it has none).
  static String textOf(SdrFlag f, {bool compact = false}) => !compact ? f.text : (f.label.isEmpty ? '${f.mhz.round()}' : f.label);

  /// How wide it is drawn.
  static double widthOf(SdrFlag f, {bool compact = false}) =>
      sdrTextWidth(textOf(f, compact: compact), _text) + 8 + 1 + 6 + 11 + (compact ? 0 : 3 + sdrTextWidth('WATCH', _watch)) + 6 + 2;

  /// Where the chips of [fs] go in the lane (one row from [left] to [right]; [xs] their lines): each
  /// its left edge and whether it is compact, null for one left out. A chip always sits over its own
  /// line (the line meets it), so none can be read as another mark's: right of its line, or left of
  /// it at the right edge, or slid along as far as its width lets the line stay under it. The
  /// strongest first; all of them whole when they fit so, else compact (the most of them that fit)
  /// and then whole again where there is room, the strongest first. One whose line has no room over
  /// it is left out (its line stays, the strip counts it). A flag out of view has none.
  static List<(double, bool)?> place(List<SdrFlag> fs, List<double> xs, double left, double right, {double gap = 4}) {
    final seen = [for (var i = 0; i < fs.length; i++) if (xs[i] >= left && xs[i] <= right) i];
    final strong = [...seen]..sort((a, b) => fs[a].db != fs[b].db ? fs[b].db.compareTo(fs[a].db) : xs[a].compareTo(xs[b]));
    (double, double) span(List<(double, bool)?> at, int j) => (at[j]!.$1, at[j]!.$1 + widthOf(fs[j], compact: at[j]!.$2));
    List<(double, bool)?> each(bool compact) {
      final out = List<(double, bool)?>.filled(fs.length, null);
      for (final i in strong) {
        final p = _spot(xs[i], widthOf(fs[i], compact: compact), [for (final j in strong) if (out[j] != null) span(out, j)], left, right, gap);
        if (p != null) out[i] = (p, compact);
      }
      return out;
    }

    int count(List<(double, bool)?> at) => at.where((a) => a != null).length;
    final whole = each(false);
    if (count(whole) == seen.length) return whole;
    final out = each(true);
    for (final i in strong) {
      if (out[i] == null) continue;
      final p = _spot(xs[i], widthOf(fs[i]), [for (final j in strong) if (j != i && out[j] != null) span(out, j)], left, right, gap);
      if (p != null) out[i] = (p, false);
    }
    return count(out) > count(whole) ? out : whole;
  }

  /// The free place nearest where a chip [w] wide wants to be for its line at [x] (right of it, or
  /// left of it at the right edge), with the line still under it, clear of [taken] by [gap] and
  /// inside the row; null when there is none.
  static double? _spot(double x, double w, List<(double, double)> taken, double left, double right, double gap) {
    final want = x + w > right ? x - w : x;
    final lo = math.max(left, x - w), hi = math.min(right - w, x);
    if (hi < lo) return null;
    final spans = [...taken]..sort((p, q) => p.$1.compareTo(q.$1));
    double? best;
    var from = double.negativeInfinity;
    for (final (a, b) in [...spans, (double.infinity, double.infinity)]) {
      final p0 = math.max(from, lo), p1 = math.min(a - gap - w, hi);
      if (p1 >= p0) {
        final p = want.clamp(p0, p1).toDouble();
        if (best == null || (p - want).abs() < (best - want).abs()) best = p;
      }
      from = math.max(from, b + gap);
    }
    return best;
  }

  @override
  Widget build(BuildContext context) => Container(
    key: ValueKey('sdr-flag-${f.label}'),
    height: height,
    decoration: BoxDecoration(
      color: const Color(0xEB12060A),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.red.withValues(alpha: 0.9)),
    ),
    clipBehavior: Clip.antiAlias,
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 4),
          child: Text(textOf(f, compact: compact), style: _text),
        ),
        Container(width: 1, color: C.red.withValues(alpha: 0.6)),
        Material(
          color: C.red,
          child: InkWell(
            key: ValueKey('sdr-watch-${f.label}'),
            onTap: onWatch,
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 6),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  const Icon(Ph.eye, size: 11, color: C.bg),
                  if (!compact) ...[const SizedBox(width: 3), Text('WATCH', style: _watch)],
                ],
              ),
            ),
          ),
        ),
      ],
    ),
  );
}

// ------------------------------------------------------------------ painting

const sdrBg = Color(0xFF05070A);
const _range = 140; // power codes the plot shows: 70 dB

/// The plots' geometry: the dB scale (the waterfall's ages under it) left of the plot; along the
/// spectrum's top the lane of the marks' labels ([lane]: one row, FPV's chips with WATCH, the other
/// marks' names, their brackets and ticks), and under the spectrum the ruler of the channels in
/// view and the frequency axis.
class SdrPlot {
  static const left = 30.0, right = 4.0, axisH = 15.0, rulerRow = 11.0, lane = 24.0;
}

/// A sweep's scan line: its colour (the Recon draws its own in its title's colour, white in the
/// app's theme: it stands out from the accent trace, the hot peak hold, the red FPV lines and the
/// amber marker) and width (px).
/// The sweep's scan line: lime, where the C5 is listening now, with the channel it is on (the user: "lime green instead of
/// white and says which channel it's on as it goes"). The Recon's own is the same lime (C_LIME).
const sdrScanLineColor = Color(0xFF8CFF1A);
const sdrScanLineW = 2.0;

/// What the scan line says at [mhz]: on the 5.8 FPV scan the nearest channel and its frequency ("R3 5732"), else the MHz.
String sdrScanLabel(double mhz, {required bool fpv}) {
  if (!fpv) return '${mhz.round()} MHz';
  var best = -1;
  for (var i = 0; i < fpvMhz.length; i++) {
    if (best < 0 || (fpvMhz[i] - mhz).abs() < (fpvMhz[best] - mhz).abs()) best = i;
  }
  return '${fpvChannelName(best)} ${fpvMhz[best]}';
}

/// A sweep's scan line, one line straight down the spectrum (under its label lane, so it is laid
/// over the plot, the ruler and the axis) and on down the waterfall, at the same x in both: where
/// the Recon's scan is ([scan], MHz) while the view shows the sweep (not on its way off it).
/// Crisp: no glow, its edges on the screen's pixels.
class SdrScanLinePainter extends CustomPainter {
  SdrScanLinePainter(this.s, {required this.view, required this.scan, this.offSweep}) : super(repaint: Listenable.merge([view, scan, ?offSweep]));
  final SdrState s;
  final ValueListenable<double?> view, scan;
  final ValueListenable<int?>? offSweep;

  /// Where the line is (px from the left), across [width]; null: none (no scan said, no sweep
  /// shown, or out of view).
  double? lineX(double width) {
    final at = scan.value, w = width - SdrPlot.left - SdrPlot.right;
    if (at == null || !s.sweep || offSweep?.value != null || s.specRate <= 0 || w <= 0) return null;
    final span = s.specRate / 1e6, lo = (view.value ?? s.specMhz.toDouble()) - span / 2;
    if (at < lo || at > lo + span) return null;
    return SdrPlot.left + (at - lo) * w / span;
  }

  @override
  void paint(Canvas canvas, Size size) {
    final x = lineX(size.width);
    if (x == null) return;
    canvas.drawRect(
      Rect.fromLTWH(x - sdrScanLineW / 2, 0, sdrScanLineW, size.height),
      Paint()
        ..color = sdrScanLineColor
        ..isAntiAlias = false,
    );
    // the channel it is on, at the top beside the line (on its left past the middle), on black to be read over the trace
    final tp = TextPainter(
      text: TextSpan(
        text: sdrScanLabel(scan.value!, fpv: s.fpvScan),
        style: T.silk.copyWith(color: sdrScanLineColor, fontSize: 13, height: 1.1),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    final left = x > size.width / 2;
    final lx = left ? x - sdrScanLineW / 2 - 4 - tp.width - 4 : x + sdrScanLineW / 2 + 4;
    canvas.drawRect(Rect.fromLTWH(lx, 2, tp.width + 8, tp.height + 4), Paint()..color = const Color(0xD0000000));
    tp.paint(canvas, Offset(lx + 4, 4));
  }

  @override
  bool shouldRepaint(covariant CustomPainter old) => true;
}

/// A flag's colour: FPV red (an alert), a cell carrier lime, Wi-Fi sky, BLE violet.
Color sdrFlagColor(SdrFlagKind k) => switch (k) {
  SdrFlagKind.fpv => C.red,
  SdrFlagKind.cell => C.lime,
  SdrFlagKind.wifi => C.sky,
  SdrFlagKind.ble => C.violet,
};

/// A channel family's colour on the ruler (the cellular bands in their flags' lime).
Color sdrChanColor(SdrChanKind k) => switch (k) {
  SdrChanKind.wifi => C.sky,
  SdrChanKind.ble => C.violet,
  SdrChanKind.fpv => C.orange,
  SdrChanKind.cell => C.lime,
  SdrChanKind.other => C.teal,
};

/// A waterfall row's height: a sweep's (about one a second) taller than a spectrum's (four).
double sdrRowHeight(SdrRow r) => r.sweep ? 4.0 : 2.0;

/// The ruler's rows: the band's own channels (or Wi-Fi's and BLE's), the FPV bands', the
/// cellular bands', and a band inside one of those.
List<List<SdrChan>> sdrRulerRows(List<SdrChan> marks) => [
  for (final r in const [0, 1, 2, 3])
    if (marks.any((c) => c.row == r)) [for (final c in marks) if (c.row == r) c],
];

/// The spectrum, in the view's frequencies ([view]: where a scroll has it, else where the
/// Recon's spectra are from). Along its top the lane of the marks' labels ([SdrPlot.lane]: FPV's
/// chips, the view's own, and the other marks' names, brackets and ticks), and under it the plot,
/// whose levels map below the lane, so nothing of the trace, its fill, the peak hold or a line
/// down the plot is ever drawn over a label: the newest line, crisp, filled in the accent, the
/// phone's peak hold in hot pink, a 10 dB grid that stays where it is ([SdrState.scaleBottom]),
/// the floor just over its foot, the FPV flags' lines, the cell carriers' and busy channels'
/// widths, a marker; under the plot the ruler of the channels and the cellular bands in view and
/// the frequency axis (amber while a scroll leads).
class SdrSpectrumPainter extends CustomPainter {
  SdrSpectrumPainter(this.s, {required this.view, this.offSweep, this.marker})
    : super(repaint: offSweep == null ? view : Listenable.merge([view, offSweep]));
  final SdrState s;
  final ValueListenable<double?> view;

  /// A scroll taking the view off a sweep: the span (Hz) it is drawn at, the live one it goes
  /// to, as the live view it is becoming (null: the newest spectrum's span).
  final ValueListenable<int?>? offSweep;
  final double? marker;

  @override
  void paint(Canvas canvas, Size size) {
    const left = SdrPlot.left, top = SdrPlot.lane;
    canvas.drawRect(Offset.zero & size, Paint()..color = sdrBg);
    final off = offSweep?.value;
    final rate = off ?? (s.specRate > 0 ? s.specRate : s.rateHz);
    final sweep = s.sweep && off == null;
    final w = size.width - left - SdrPlot.right;
    if (w <= 0 || rate <= 0) {
      _text(canvas, 'No spectrum yet.', Offset(left + 8, size.height / 2 - 6), C.soft, 12);
      return;
    }
    final leading = view.value != null;
    final centre = view.value ?? (s.specMhz > 0 ? s.specMhz : s.mhz).toDouble();
    final span = rate / 1e6, lo = centre - span / 2, hi = centre + span / 2, ppm = w / span;
    double x(double f) => left + (f - lo) * ppm;
    final band = s.bandById(s.band);
    final marks = sdrMarked(lo, hi, band: band, sweep: sweep);
    final rows = sdrRulerRows(marks);
    final rulerH = rows.isEmpty ? 0.0 : rows.length * SdrPlot.rulerRow + 4;
    // the plot: under the lane, over the ruler and the axis
    final h = size.height - SdrPlot.axisH - rulerH, ph = h - top;
    if (ph < 20) return;
    final plot = Rect.fromLTRB(left, top, left + w, h);
    final spec = s.spec;
    // a fixed scale: the grid stays still and every level is read against the same lines
    final bottom = s.scaleBottom(_range);
    double y(int v) => (h - (v - bottom) / _range * ph).clamp(top, h);

    // the dB scale's numbers, left of the plot
    for (var v = ((bottom + 19) ~/ 20) * 20; v <= bottom + _range; v += 20) {
      final yy = y(v);
      if ((v ~/ 20).isEven && yy > top + 6) _text(canvas, '${v ~/ 2}', Offset(2, yy - 6), C.silk, 9);
    }

    // everything of the plot inside it: nothing reaches up into the lane, not a line's soft edge
    canvas.save();
    canvas.clipRect(plot);
    // the grid: 10 dB, and the frequencies at round steps; its frame just inside its edges
    final grid = Paint()
      ..color = C.silkLine
      ..strokeWidth = 0.6;
    for (var v = ((bottom + 19) ~/ 20) * 20; v <= bottom + _range; v += 20) {
      final yy = y(v);
      canvas.drawLine(Offset(left, yy), Offset(left + w, yy), grid);
    }
    final step = _gridStep(span);
    final faint = Paint()
      ..color = C.silkLine.withValues(alpha: 0.55)
      ..strokeWidth = 0.5;
    for (var f = (lo / step).ceil() * step; f <= hi; f += step) {
      canvas.drawLine(Offset(x(f), top), Offset(x(f), h), faint);
    }
    canvas.drawRect(
      plot.deflate(0.5),
      Paint()
        ..color = C.silkLine
        ..style = PaintingStyle.stroke,
    );
    // the noise floor
    if (spec != null && s.specFloor > 0) {
      final fy = y(s.specFloor);
      final dash = Paint()
        ..color = C.accent.withValues(alpha: 0.28)
        ..strokeWidth = 0.8;
      for (var xx = left; xx < left + w; xx += 7) {
        canvas.drawLine(Offset(xx, fy), Offset(xx + 3, fy), dash);
      }
    }
    // the flags' widths behind the trace: FPV's occupied width, a Wi-Fi channel's or a cell
    // carrier's (its bracket is in the lane)
    for (final f in s.flags) {
      if (f.fpv) {
        final half = f.channelMhz / 2 * ppm;
        canvas.drawRect(Rect.fromLTRB(x(f.mhz) - half, top, x(f.mhz) + half, h), Paint()..color = C.red.withValues(alpha: 0.09));
      } else if (f.bracketed) {
        final a = x(f.mhz - f.channelMhz / 2), b = x(f.mhz + f.channelMhz / 2);
        canvas.drawRect(Rect.fromLTRB(a, top, b, h), Paint()..color = sdrFlagColor(f.kind).withValues(alpha: 0.05));
      }
    }
    if (spec == null || spec.isEmpty || s.specRate <= 0) {
      _text(canvas, 'No spectrum yet.', Offset(left + 8, top + ph / 2 - 6), C.soft, 12);
    } else {
      // the newest line, where it was tuned (a scroll moves the view, not the data)
      final n = spec.length, sLo = s.specMhz - s.specRate / 2e6, bw = s.specRate / 1e6 / n;
      double bx(int i) => x(sLo + (i + 0.5) * bw);
      final line = Path(), fill = Path()..moveTo(bx(0), h);
      for (var i = 0; i < n; i++) {
        final xx = bx(i), yy = y(spec[i]);
        i == 0 ? line.moveTo(xx, yy) : line.lineTo(xx, yy);
        fill.lineTo(xx, yy);
      }
      fill
        ..lineTo(bx(n - 1), h)
        ..close();
      canvas.drawPath(
        fill,
        Paint()..shader = ui.Gradient.linear(Offset(0, top + ph * 0.15), Offset(0, h), [C.accent.withValues(alpha: 0.34), C.accent.withValues(alpha: 0.02)]),
      );
      canvas.drawPath(
        line,
        Paint()
          ..color = C.accent
          ..style = PaintingStyle.stroke
          ..strokeWidth = 1.4
          ..strokeJoin = StrokeJoin.round,
      );
      final p = s.peak;
      if (s.hold && p != null && p.length == n) {
        final pp = Path();
        for (var i = 0; i < n; i++) {
          i == 0 ? pp.moveTo(bx(i), y(p[i])) : pp.lineTo(bx(i), y(p[i]));
        }
        canvas.drawPath(
          pp,
          Paint()
            ..color = C.hot.withValues(alpha: 0.9)
            ..style = PaintingStyle.stroke
            ..strokeWidth = 1,
        );
      }
    }
    // FPV flags: a red line down the plot (its chip is in the lane)
    for (final f in s.flags) {
      if (!f.fpv) continue;
      final fx = x(f.mhz);
      canvas.drawLine(
        Offset(fx, top),
        Offset(fx, h),
        Paint()
          ..color = C.red
          ..strokeWidth = 1.3,
      );
    }

    // a marker
    final m = marker;
    if (m != null && m >= lo && m <= hi) {
      final mx = x(m);
      final dash = Paint()
        ..color = C.amber
        ..strokeWidth = 1;
      for (var yy = top; yy < h; yy += 6) {
        canvas.drawLine(Offset(mx, yy), Offset(mx, math.min(h, yy + 3)), dash);
      }
      var t = '${m.toStringAsFixed(span <= 20 ? 1 : 0)} MHz';
      if (spec != null && s.specRate > 0) {
        final i = ((m - (s.specMhz - s.specRate / 2e6)) / (s.specRate / 1e6) * spec.length).floor();
        if (i >= 0 && i < spec.length) t += '  ${spec[i] ~/ 2} dB';
      }
      final tp = _layout(t, C.amber, 10.5);
      final tx = mx + 6 + tp.width < left + w ? mx + 6 : mx - 6 - tp.width;
      final ty = h - tp.height - 6;
      canvas.drawRect(Rect.fromLTWH(tx - 3, ty - 1, tp.width + 6, tp.height + 2), Paint()..color = sdrBg.withValues(alpha: 0.85));
      tp.paint(canvas, Offset(tx, ty));
    }
    canvas.restore();

    // the lane: the other marks' names, brackets and ticks
    _lane(canvas, x, left, w);

    // the ruler: the channels in view, faint, fewer labels where they would collide
    if (rows.isNotEmpty) _ruler(canvas, rows, x, left, w, h + 3);

    // the frequency axis, where a scroll has the view while it leads
    final fmt = span <= 20 ? 1 : 0;
    final col = leading ? C.amber : C.silk;
    final ay = size.height - SdrPlot.axisH + 2;
    _text(canvas, lo.toStringAsFixed(fmt), Offset(left, ay), col, 9.5);
    final mid = _layout(centre.toStringAsFixed(leading ? fmt : 0), leading ? C.amber : C.soft, 9.5, bold: true);
    mid.paint(canvas, Offset(left + w / 2 - mid.width / 2, ay));
    final hiT = _layout(hi.toStringAsFixed(fmt), col, 9.5);
    hiT.paint(canvas, Offset(left + w - hiT.width, ay));
  }

  /// The lane's marks other than FPV's (whose chips are the view's, [SdrFlagLabel]): a busy
  /// Wi-Fi channel or a cell carrier a bracket over its width along the lane's foot, on the plot's
  /// top edge, a busy BLE channel a tick there, each named over it where FPV's chips and the names
  /// before it leave room (one row: a name with none is left out, its mark stays, and the strip
  /// counts it).
  void _lane(Canvas canvas, double Function(double) x, double left, double w) {
    const top = SdrPlot.lane, foot = top - 3.5;
    final busy = [for (final f in s.flags) if (!f.fpv) f];
    if (busy.isEmpty) return;
    final fpv = [for (final f in s.flags) if (f.fpv) f];
    final chips = SdrFlagLabel.place(fpv, [for (final f in fpv) x(f.mhz)], left, left + w);
    final taken = <(double, double)>[
      for (final (i, c) in chips.indexed)
        if (c != null) (c.$1, c.$1 + SdrFlagLabel.widthOf(fpv[i], compact: c.$2)),
    ];
    canvas.save();
    canvas.clipRect(Rect.fromLTRB(left, 0, left + w, top));
    for (final f in busy) {
      final c = sdrFlagColor(f.kind), mid = x(f.mhz);
      final pen = Paint()
        ..color = c
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.3;
      if (f.bracketed) {
        final a = x(f.mhz - f.channelMhz / 2), b = x(f.mhz + f.channelMhz / 2);
        final br = Path()
          ..moveTo(a, top)
          ..lineTo(a, foot)
          ..lineTo(b, foot)
          ..lineTo(b, top);
        canvas.drawPath(br, pen);
      } else {
        canvas.drawLine(Offset(mid, top - 6), Offset(mid, top), pen..strokeWidth = 1.6);
      }
      if (mid < left || mid > left + w) continue;
      final tp = _layout(f.text, c, 9.5, bold: true);
      final lx = (mid - tp.width / 2).clamp(left + 2, math.max(left + 2, left + w - tp.width - 2)).toDouble();
      if (taken.any((t) => lx - 6 < t.$2 && lx + tp.width + 6 > t.$1)) continue;
      taken.add((lx, lx + tp.width));
      tp.paint(canvas, Offset(lx, foot - 2 - tp.height));
    }
    canvas.restore();
  }

  void _ruler(Canvas canvas, List<List<SdrChan>> rows, double Function(double) x, double left, double w, double top) {
    final flagged = {for (final f in s.flags) '${f.kind.name}:${f.label.toUpperCase()}'};
    // the channel zoomed in on, in its own family
    final band = s.bandById(s.band);
    final curKind = band == null
        ? null
        : band.isBle
        ? SdrChanKind.ble
        : band.isFpv
        ? SdrChanKind.fpv
        : band.isWifi
        ? SdrChanKind.wifi
        : SdrChanKind.other;
    final cur = s.chi > 0 ? s.ch.toUpperCase() : '';
    for (final (r, chans) in rows.indexed) {
      final y0 = top + r * SdrPlot.rulerRow;
      if (chans.first.isBand) {
        _bands(canvas, chans, flagged, x, left, w, y0);
        continue;
      }
      final lit = <bool>[], cols = <Color>[], tps = <TextPainter?>[];
      for (final c in chans) {
        final hit = flagged.contains('${c.kind.name}:${c.name.toUpperCase()}');
        final here = c.kind == curKind && c.name.toUpperCase() == cur;
        final base = sdrChanColor(c.kind);
        final col = hit
            ? sdrFlagColor(SdrFlagKind.values.byName(c.kind.name))
            : here
            ? C.accent
            : (c.kind == SdrChanKind.fpv && !c.name.startsWith('R') ? base.withValues(alpha: 0.42) : base.withValues(alpha: 0.7));
        lit.add(hit || here);
        cols.add(col);
        tps.add(c.named || hit || here ? _layout(c.name, col, 8.5, bold: hit || here) : null);
      }
      // a flagged channel's name and the one zoomed in on first, then by rank: none overlap
      final keep = sdrPlaceLabels(
        [for (final c in chans) x(c.mhz.toDouble())],
        [for (final t in tps) t?.width ?? 0],
        [for (final (i, c) in chans.indexed) lit[i] ? -1 : (tps[i] == null ? 99 : c.rank)],
        lo: left,
        hi: left + w,
      );
      for (final (i, c) in chans.indexed) {
        final cx = x(c.mhz.toDouble());
        if (cx < left || cx > left + w) continue;
        canvas.drawLine(
          Offset(cx, y0),
          Offset(cx, y0 + (lit[i] ? 3.5 : 2.5)),
          Paint()
            ..color = cols[i]
            ..strokeWidth = lit[i] ? 1.5 : 1,
        );
        final tp = tps[i];
        if (tp != null && keep[i]) tp.paint(canvas, Offset(cx - tp.width / 2, y0 + 1.5));
      }
    }
  }

  /// A row of bands (the cellular ones, 4.9 GHz public safety), as the Recon's screen draws them:
  /// a bar over each one's extent, its ends ticked where they are in view, its name at its start
  /// where it fits inside it and clears the name before it; lit in the flag's colour while a
  /// carrier in it is flagged.
  void _bands(Canvas canvas, List<SdrChan> bands, Set<String> flagged, double Function(double) x, double left, double w, double y0) {
    var last = double.negativeInfinity;
    for (final c in bands) {
      final a = x(c.mhz.toDouble()), b = x(c.hi.toDouble());
      final x0 = math.max(a, left), x1 = math.min(b, left + w);
      if (x1 <= x0) continue;
      final hit = flagged.contains('${c.kind.name}:${c.name.toUpperCase()}');
      final col = hit ? sdrFlagColor(SdrFlagKind.cell) : sdrChanColor(c.kind).withValues(alpha: 0.7);
      final pen = Paint()
        ..color = col
        ..strokeWidth = hit ? 1.5 : 1;
      canvas.drawLine(Offset(x0, y0 + 0.5), Offset(x1, y0 + 0.5), pen);
      if (a >= left) canvas.drawLine(Offset(a, y0), Offset(a, y0 + 3), pen);
      if (b <= left + w) canvas.drawLine(Offset(b, y0), Offset(b, y0 + 3), pen);
      final tp = _layout(c.name, col, 8.5, bold: hit);
      final lx = x0 + 3;
      if (lx < last + 4 || lx + tp.width > x1 - 1) continue;
      tp.paint(canvas, Offset(lx, y0 + 1.5));
      last = lx + tp.width;
    }
  }

  /// Faint frequency lines this far apart (MHz) for a span of [span] MHz.
  static double _gridStep(double span) => span <= 5
      ? 0.5
      : span <= 10
      ? 1
      : span <= 20
      ? 2
      : span <= 40
      ? 5
      : span <= 100
      ? 10
      : span <= 1300
      ? 50
      : 200;

  @override
  bool shouldRepaint(covariant CustomPainter old) => true;
}

/// Each waterfall row as an image one pixel high, made the first time it is drawn (its colours
/// from its own noise floor): the waterfall is then an image draw a row however far it is
/// scrolled, retuned or zoomed, so a scroll stays smooth. Only the rows the waterfall still has
/// keep theirs ([keep]): a row gone (past [SdrState.maxRows], or every row for another board)
/// has its image disposed then and there, not left for the garbage collector to find, so the
/// images on the GPU never outnumber the waterfall's rows by more than a few dozen.
class SdrRowImages {
  final _img = <SdrRow, ui.Image>{};
  final _none = <SdrRow>{};

  /// Rows let go of in one go: the cache is swept once this many have left the waterfall.
  static const slack = 64;

  /// The rows with an image (or none to be had).
  int get length => _img.length + _none.length;

  ui.Image? of(SdrRow r) {
    final have = _img[r];
    if (have != null || _none.contains(r)) return have;
    try {
      final rec = ui.PictureRecorder();
      final c = Canvas(rec);
      _runs(r, (a, b, level) => c.drawRect(Rect.fromLTRB(a.toDouble(), 0, b.toDouble(), 1), Paint()..color = _heat[level]));
      final pic = rec.endRecording();
      final img = pic.toImageSync(r.d.length, 1);
      pic.dispose();
      _img[r] = img;
      return img;
    } catch (_) {
      _none.add(r); // drawn as rectangles instead
      return null;
    }
  }

  /// Lets go of every row not in [rows] (the waterfall's own), disposing its image; looked at
  /// each paint, done once [slack] of them have built up.
  void keep(List<SdrRow> rows) {
    if (length <= rows.length + slack) return;
    final live = Set<SdrRow>.identity()..addAll(rows);
    _img.removeWhere((r, img) {
      if (live.contains(r)) return false;
      img.dispose();
      return true;
    });
    _none.removeWhere((r) => !live.contains(r));
  }

  void dispose() {
    for (final img in _img.values) {
      img.dispose();
    }
    _img.clear();
    _none.clear();
  }
}

/// A row's runs of one colour, 4 dB under its floor black to 46 dB over it white.
void _runs(SdrRow r, void Function(int from, int to, int level) run) {
  final lo = r.floor - 8, d = r.d;
  if (d.isEmpty) return;
  var start = 0, cur = _level(d[0], lo);
  for (var i = 1; i <= d.length; i++) {
    final l = i < d.length ? _level(d[i], lo) : -1;
    if (l == cur) continue;
    run(start, i, cur);
    start = i;
    cur = l;
  }
}

int _level(int v, int lo) => (((v - lo) / 100) * 31).round().clamp(0, 31);

/// The waterfall: a row a spectrum, newest on top, each where it was tuned (a scroll or a
/// retune moves the history sideways with the frequency, a narrower span draws narrower),
/// scrolled back [scroll] px; black - blue - cyan - green - amber - pink - white from 4 dB under
/// the noise floor to 46 dB over it (as the Recon's own screen); the FPV flags' red lines; the
/// rows' ages down the left every 10 s.
class SdrWaterfallPainter extends CustomPainter {
  SdrWaterfallPainter(this.s, {required this.view, this.offSweep, this.scroll = 0, required this.images})
    : super(repaint: offSweep == null ? view : Listenable.merge([view, offSweep]));
  final SdrState s;
  final ValueListenable<double?> view;

  /// A scroll taking the view off a sweep: the span (Hz) it is drawn at (see the spectrum's).
  final ValueListenable<int?>? offSweep;
  final double scroll;
  final SdrRowImages images;

  @override
  void paint(Canvas canvas, Size size) {
    try {
      _paint(canvas, size);
    } finally {
      images.keep(s.rows); // the rows gone let go of, once this frame's new ones are drawn
    }
  }

  void _paint(Canvas canvas, Size size) {
    const left = SdrPlot.left;
    final w = size.width - left - SdrPlot.right, h = size.height;
    canvas.drawRect(Offset.zero & size, Paint()..color = sdrBg);
    final rows = s.rows;
    if (w <= 0 || h <= 0) return;
    final rate = offSweep?.value ?? (s.specRate > 0 ? s.specRate : s.rateHz);
    if (rows.isEmpty || rate <= 0) {
      _text(canvas, 'The waterfall fills as spectra come.', Offset(left + 8, h / 2 - 6), C.soft, 11);
      return;
    }
    final centre = view.value ?? (s.specMhz > 0 ? s.specMhz : s.mhz).toDouble();
    final span = rate / 1e6, lo = centre - span / 2, ppm = w / span;
    double x(double f) => left + (f - lo) * ppm;
    final plot = Rect.fromLTWH(left, 0, w, h);
    canvas.save();
    canvas.clipRect(plot);
    final p = Paint()..filterQuality = FilterQuality.none;
    var top = -scroll;
    var first = -1;
    for (var r = 0; r < rows.length; r++) {
      final row = rows[r], rh = sdrRowHeight(row);
      if (top + rh <= 0) {
        top += rh;
        continue;
      }
      if (top >= h) break;
      if (first < 0) first = r;
      final a = x(row.lo), b = x(row.hi);
      if (b >= left && a <= left + w) {
        final img = images.of(row);
        final dst = Rect.fromLTRB(a, top, b, top + rh + 0.35);
        if (img != null) {
          canvas.drawImageRect(img, Rect.fromLTWH(0, 0, img.width.toDouble(), 1), dst, p);
        } else {
          final cw = (b - a) / row.d.length;
          _runs(row, (i, j, level) {
            if (level > 0) canvas.drawRect(Rect.fromLTRB(a + i * cw, top, a + j * cw + 0.4, top + rh + 0.35), Paint()..color = _heat[level]);
          });
        }
      }
      top += rh;
    }
    // FPV flags: their lines down the waterfall too
    for (final f in s.flags) {
      if (!f.fpv) continue;
      final fx = x(f.mhz);
      canvas.drawLine(
        Offset(fx, 0),
        Offset(fx, h),
        Paint()
          ..color = C.red.withValues(alpha: 0.85)
          ..strokeWidth = 1,
      );
    }
    canvas.restore();
    // the rows' ages down the left
    if (first < 0) return;
    final t0 = rows.first.t;
    var mark = ((t0 - rows[first].t) / 10).floor();
    final tick = Paint()
      ..color = C.silk
      ..strokeWidth = 1;
    var y = -scroll;
    for (var r = 0; r < rows.length; r++) {
      final rh = sdrRowHeight(rows[r]);
      if (r >= first) {
        if (y >= h) break;
        final m = ((t0 - rows[r].t) / 10).floor();
        if (m > mark) {
          mark = m;
          canvas.drawLine(Offset(left - 5, y), Offset(left - 1, y), tick);
          if (y > 6 && y < h - 6) _text(canvas, '${m * 10}s', Offset(1, y - 5), C.silk, 8.5);
        }
      }
      y += rh;
    }
    if (scroll > 0) {
      final tp = _layout('${(t0 - rows[first].t).round()} S BACK', C.amber, 9.5);
      canvas.drawRect(Rect.fromLTWH(left + w - tp.width - 8, 2, tp.width + 6, tp.height + 2), Paint()..color = sdrBg.withValues(alpha: 0.85));
      tp.paint(canvas, Offset(left + w - tp.width - 5, 3));
    }
  }

  @override
  bool shouldRepaint(covariant CustomPainter old) => true;
}

/// 32 steps of the waterfall's colours (as the Recon's own screen).
final List<Color> _heat = List.generate(32, (i) {
  const stops = [
    (0.0, Color(0xFF05070A)),
    (0.16, Color(0xFF0E1646)),
    (0.35, Color(0xFF185ADC)),
    (0.55, Color(0xFF2EE6D6)),
    (0.72, Color(0xFF3DFF9A)),
    (0.86, Color(0xFFFFD647)),
    (0.96, Color(0xFFFF3DA8)),
    (1.0, Color(0xFFFFFFFF)),
  ];
  final t = i / 31;
  for (var k = 0; k < stops.length - 1; k++) {
    final (a, ca) = stops[k];
    final (b, cb) = stops[k + 1];
    if (t <= b) return Color.lerp(ca, cb, (t - a) / (b - a))!;
  }
  return stops.last.$2;
});

// the labels, laid out once and kept: the same few hundred are drawn every frame of a scroll
// (and no more than [_laidMax]: the axis's numbers change all through one)
final _laid = <String, TextPainter>{};
const _laidMax = 600;

/// How many labels are laid out and kept now (the soak test: never more than 600).
@visibleForTesting
int get sdrLaidCount => _laid.length;

TextPainter _layout(String t, Color c, double size, {bool bold = false, double spacing = 0.4}) {
  final k = '$t|${c.toARGB32()}|$size|$bold|$spacing';
  final have = _laid[k];
  if (have != null) return have;
  if (_laid.length >= _laidMax) _laid.clear();
  return _laid[k] = TextPainter(
    text: TextSpan(
      text: t,
      style: TextStyle(
        fontFamily: mono,
        fontSize: size,
        color: c,
        fontWeight: bold ? FontWeight.w800 : FontWeight.w500,
        letterSpacing: spacing,
      ),
    ),
    textDirection: TextDirection.ltr,
  )..layout();
}

void _text(Canvas canvas, String t, Offset at, Color c, double size, {bool bold = false}) => _layout(t, c, size, bold: bold).paint(canvas, at);

/// How wide [t] is drawn in [style].
double sdrTextWidth(String t, TextStyle style) => (TextPainter(text: TextSpan(text: t, style: style), textDirection: TextDirection.ltr)..layout()).width;
