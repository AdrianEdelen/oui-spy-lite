// FPV: the Recon's 5.8 GHz receiver as a screen of the phone, mirroring the display's own
// app (app_video.cpp): the live picture with scan / sweep / hop beside it, the 6x8 channel map
// with each channel's heat and a flag on the strongest (which the Recon's shell can't even
// open), the lock snaps, and what was found; the picture's settings in OPTIONS.
import 'dart:async' show unawaited;
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:intl/intl.dart';

import '../data/blue_modes.dart' show Board;
import '../data/car_parked.dart';
import '../data/car_screen.dart';
import '../data/desk.dart' show DeskWindow, machineName, theMachine;
import '../data/fpv.dart';
import '../data/steady.dart';
import '../data/usb_link.dart';
import '../icons.dart' show labelMark;
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'det_menu.dart';
import 'fpv_detail.dart' show openFpv;
import 'shown.dart';

class FpvView extends StatefulWidget {
  const FpvView({super.key, this.targeted = false});
  final bool targeted;
  @override
  State<FpvView> createState() => _FpvViewState();
}

/// The pushed FPV page asks for the video while it is open ([Fpv.watch]).
class _FpvViewState extends State<FpvView> {
  @override
  void initState() {
    super.initState();
    if (widget.targeted) {
      Fpv.I.watch(this, true);
    } else {
      Fpv.I.openView(this, true);
    }
  }

  @override
  void dispose() {
    Fpv.I.watch(this, false);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => const ReconPage(title: '5.8 GHZ FPV', body: FpvBody());
}

/// From this width the FPV screen runs in two columns: the picture, its controls and the lock
/// snaps on the left; the channel map and the transmitters beside them (a wide window, a tablet
/// on its side). Narrower, one column: the picture the main event, as wide as the screen edge to
/// edge and as tall as that makes it, its controls along its foot; the channel map under it,
/// small; then the lock snaps and the transmitters.
const fpvWideFrom = 900.0;

/// The FPV screen's content: a tab of its own, and the page the Drones feed opens. One layout:
/// the switch and OPTIONS; the picture, with its own buttons on it (a snapshot, recording, full
/// screen) and the receiver's controls along its foot (scan, sweep, hop, stop, a channel down or
/// up); the channel map, each channel's heat and a flag on each transmitter's channel; the lock
/// snaps; the transmitters found. The rest (the picture's mode, smoothing, clean lines, auto
/// scan, lock snaps on or off, the picture over Bluetooth) is in OPTIONS.
class FpvBody extends StatefulWidget {
  const FpvBody({super.key});
  @override
  State<FpvBody> createState() => _FpvBodyState();
}

class _FpvBodyState extends State<FpvBody> {
  void _full() => Navigator.of(context).push(MaterialPageRoute(fullscreenDialog: true, builder: (_) => const _FpvFullscreen()));

  @override
  Widget build(BuildContext context) {
    final f = Fpv.I;
    return LayoutBuilder(
      builder: (context, box) => ShownBuilder(
        listenable: f,
        builder: (context, _) {
          if (CarSplit.of(context)) return _car(f, box.biggest);
          final wide = box.maxWidth >= fpvWideFrom;
          // a phone's map is small: its title and flags inside it, on one slim row
          final map = wide ? [_mapHead(f, box.maxWidth * 11 / 20), _ChannelMap(f)] : [_ChannelMap(f, flags: _flags(f), small: true)];
          final snaps = _snaps(f, wide: wide), tx = _transmitters(f);
          if (!wide) {
            // a phone: the picture the main event, edge to edge and as tall as that makes it (it
            // never gives way to the map), its controls along its foot; the map under it, small;
            // the lock snaps and the transmitters below
            return ListView(
              padding: const EdgeInsets.only(bottom: 24),
              children: [_head(f), _Live(f: f, full: _full, edge: true), ...map, ...snaps, ...tx],
            );
          }
          // wide: the picture no taller than leaves its column's controls and lock snaps on screen
          final tall = box.maxHeight.isFinite ? box.maxHeight - _Live.besides : double.infinity;
          final live = [_head(f), _Live(f: f, full: _full, maxHeight: tall)];
          // a wide window: the pictures (live and saved) on the left, the radio (the map, the
          // larger, and what it found) on the right, each column scrolling on its own
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Expanded(
                flex: 9,
                child: ListView(primary: false, padding: const EdgeInsets.only(bottom: 24), children: [...live, ...snaps]),
              ),
              Expanded(
                flex: 11,
                child: ListView(primary: false, padding: const EdgeInsets.only(bottom: 24), children: [...map, ...tx]),
              ),
            ],
          );
        },
      ),
    );
  }

  /// A car's low, wide screen: the receiver's keys in a column, the picture beside them as large as the
  /// room lets it be. The channel map, the lock snaps and the transmitters under it, or, on a screen
  /// wide enough for a picture of the whole height, under the keys.
  Widget _car(Fpv f, Size box) {
    final i = f.info, on = f.enabled, video = fpvShowPicture(f);
    final doing = i == null || !i.scanning ? '' : (i.hop ? 'HOP' : (i.survey ? 'SWEEP' : 'SCAN'));
    final state = !on
        ? 'OFF'
        : (i == null ? (f.askedS < fpvQuietS ? 'ON' : 'NO RECEIVER') : (i.scanning ? (i.hop ? 'HOPPING' : (i.survey ? 'SWEEPING' : 'SCANNING')) : (i.video ? 'LOCK' : 'NO SIGNAL')));
    Color lit(String k) => doing == k ? C.accent : C.text;
    const air = 8.0;
    final tall = (box.height - 2 * air) * fpvW / fpvH + 2 * air; // the picture's width at the whole height
    final besides = box.width - tall >= 400;
    final rest = [
      _ChannelMap(f, flags: _flags(f), small: true),
      ..._transmitters(f),
      ..._snaps(f, wide: false),
    ];
    final keys = [
      CarSwitch('5.8 GHZ FPV', state: state, color: !on ? C.silk : (state == 'LOCK' ? C.green : (state == 'ON' ? C.accent : C.amber)), on: on, onChanged: f.setEnabled),
      CarKeys([
        ('Scan', Ph.magnifyingGlass, lit('SCAN'), on ? f.scan : null),
        ('Sweep', Ph.chartBar, lit('SWEEP'), on ? f.sweep : null),
        ('Hop', Ph.shuffle, lit('HOP'), on ? f.hop : null),
        ('Stop', Ph.stop, C.text, on ? f.stop : null),
      ]),
      CarKeys([
        ('Down', Ph.caretLeft, C.text, on ? () => f.step(-1) : null),
        ('Up', Ph.caretRight, C.text, on ? () => f.step(1) : null),
        ('Snap', Ph.camera, C.text, video ? () => unawaited(fpvSnapshot(f)) : null),
        ('Rec', f.record ? PhF.record : Ph.record, f.record ? C.red : C.text, on ? () => f.setRecord(!f.record) : null),
      ]),
      CarKeys([
        ('Options', Ph.slidersHorizontal, C.accent, () => _fpvOptions(context)),
        ('Full screen', Ph.arrowsOut, C.text, video ? _full : null),
      ]),
    ];
    Widget picture() => on
        ? GestureDetector(
            onDoubleTap: _full,
            child: _Picture(f: f, video: video, buttons: false),
          )
        : _Off(f);
    if (besides) {
      return CarSplit(
        sideW: box.width - tall - 1,
        side: [...keys, ...rest],
        child: Padding(padding: const EdgeInsets.all(air), child: Center(child: picture())),
      );
    }
    return CarSplit(
      narrow: true,
      side: keys,
      child: ListView(
        primary: false,
        padding: const EdgeInsets.only(bottom: 16),
        children: [
          if (on) Padding(padding: const EdgeInsets.fromLTRB(air, air, air, 0), child: picture()) else picture(),
          ...rest,
        ],
      ),
    );
  }

  /// OPTIONS, and FPV on or off.
  Widget _head(Fpv f) => SectionHead(
    '5.8 GHz FPV',
    top: firstHeadTop, // the first on the screen: up under the search bar
    trailing: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        _IconBtn(Ph.slidersHorizontal, () => _fpvOptions(context), key: const ValueKey('fpv-options'), tip: 'Options'),
        const SizedBox(width: 8),
        Switch(value: f.enabled, onChanged: f.setEnabled, materialTapTargetSize: MaterialTapTargetSize.shrinkWrap),
      ],
    ),
  );

  /// A wide window's map head: its title, and the flagged channels in [w] at most.
  Widget _mapHead(Fpv f, double w) {
    final fl = _flags(f);
    return SectionHead(
      'Channel map',
      trailing: fl == null
          ? null
          : ConstrainedBox(
              constraints: BoxConstraints(maxWidth: w * 0.55),
              child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerRight, child: fl),
            ),
    );
  }

  /// The flagged channels, one a transmitter, the strongest first, each by name and frequency in
  /// its heat (a tap tunes one); null with none.
  Widget? _flags(Fpv f) {
    final fl = f.flagged();
    if (fl.isEmpty) return null;
    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        for (final (k, s) in fl.indexed)
          GestureDetector(
            key: ValueKey('fpv-flag-${s.channelName}'),
            onTap: () => f.tune(s.channel),
            child: Padding(
              padding: EdgeInsets.only(left: k == 0 ? 0 : 12),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(PhF.flag, size: 13, color: fpvHeat(s.signal)),
                  const SizedBox(width: 5),
                  Text(fl.length == 1 ? '${s.channelName}  ${s.mhz} MHz' : '${s.channelName} ${s.mhz}', style: T.silk.copyWith(color: fpvHeat(s.signal))),
                ],
              ),
            ),
          ),
      ],
    );
  }

  /// The lock snaps: a strip of them, newest first (a tap shows one large).
  List<Widget> _snaps(Fpv f, {required bool wide}) => [
    SectionHead('Lock snaps', trailing: Text('${f.snaps.length}', style: T.silk)),
    if (f.snaps.isEmpty)
      Padding(
        padding: const EdgeInsets.fromLTRB(20, 0, 20, 0),
        child: Text(
          f.snapOnLock ? 'The picture is saved each time the receiver locks onto a channel; they show here, newest first.' : 'Lock snaps are off (OPTIONS). Snapshots you take show here.',
          style: T.meta,
        ),
      )
    else
      _SnapStrip(f, w: wide ? 152 : 112),
  ];

  /// The transmitters found: each once, how long it was on the air.
  List<Widget> _transmitters(Fpv f) => [
    SectionHead('Transmitters', trailing: Text('${f.contacts.length}', style: T.silk)),
    if (f.contacts.isEmpty)
      Padding(
        padding: const EdgeInsets.fromLTRB(20, 0, 20, 0),
        child: Text('Each transmitter the receiver locks onto shows here once, and in the Drones feed.', style: T.meta),
      )
    else
      Panel(
        padding: EdgeInsets.zero,
        margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
        child: Column(
          children: [
            for (final (k, c) in f.contacts.indexed) ...[if (k > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine), _ContactRow(c)],
          ],
        ),
      ),
  ];
}

/// OPTIONS: what the screen does not need every time. The picture's mode, the hunt going back
/// to scanning, smoothing, clean lines, lock snaps, and over Bluetooth the picture's rate.
Future<void> _fpvOptions(BuildContext context) => showSheet<void>(
  context: context,
  isScrollControlled: true,
  backgroundColor: C.panel,
  builder: (c) => ListenableBuilder(
    listenable: Fpv.I,
    builder: (c, _) {
      final f = Fpv.I, i = f.info;
      Widget row(String label, String? about, Widget child) => Padding(
        padding: const EdgeInsets.only(bottom: 14),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(label, style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
            if (about != null) ...[const SizedBox(height: 3), Text(about, style: T.meta.copyWith(fontSize: 11.5))],
            const SizedBox(height: 6),
            child,
          ],
        ),
      );
      const onOff = [(true, 'On'), (false, 'Off')];
      return SafeArea(
        child: ConstrainedBox(
          constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.85)),
          child: ListView(
            key: const ValueKey('fpv-options-sheet'),
            shrinkWrap: true,
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
            children: [
              Row(
                children: [
                  Text('OPTIONS', style: T.label.copyWith(color: C.text)),
                  const SizedBox(width: 10),
                  Expanded(child: Container(height: 1, color: C.silkLine)),
                  const SizedBox(width: 10),
                  Text('5.8 GHZ FPV', style: T.silk.copyWith(color: C.accent)),
                ],
              ),
              const SizedBox(height: 12),
              row('PICTURE', null, Seg<int>(key: const ValueKey('fpv-opt-mode'), items: const [(0, 'Auto: fastest'), (1, 'Fine: best'), (2, 'Raw: 8 bit')], value: i?.mode ?? 0, onChanged: f.mode)),
              row('AUTO SCAN', 'Back to scanning when the channel goes quiet; a channel tapped holds it 30 s.', Seg<bool>(key: const ValueKey('fpv-opt-auto'), items: onOff, value: f.hunt, onChanged: f.setHunt)),
              row('SMOOTHING', 'The receiver\'s own smoothing of the picture.', Seg<bool>(key: const ValueKey('fpv-opt-smooth'), items: onOff, value: i?.smoothing ?? true, onChanged: f.smooth)),
              row('CLEAN LINES', 'Takes out the clicks and the lines a weak link garbles (on this screen only).', Seg<bool>(key: const ValueKey('fpv-opt-clean'), items: onOff, value: f.clean, onChanged: f.setClean)),
              row('LOCK SNAPS', 'Saves the picture each time the receiver locks onto a channel.', Seg<bool>(key: const ValueKey('fpv-opt-snaps'), items: onOff, value: f.snapOnLock, onChanged: f.setSnapOnLock)),
              if (f.overBle)
                row(
                  'PICTURE OVER BLUETOOTH',
                  'Half size, as many a second as the link carries, up to this.',
                  Seg<int>(key: const ValueKey('fpv-opt-ble'), items: const [(0, 'Off'), (6, '6/s'), (12, '12/s'), (20, '20/s'), (30, '30/s')], value: f.bleFps, onChanged: f.setBleFps),
                ),
            ],
          ),
        ),
      );
    },
  ),
);

/// The picture with the receiver's controls along its foot, at 4:3: on a phone ([edge]) as wide
/// as the screen, edge to edge, and as tall as that makes it; in a wide window as wide as its
/// column and no taller than [maxHeight] (what leaves the rest of the column on screen).
/// FPV off: what that means, and TURN ON.
class _Live extends StatelessWidget {
  const _Live({required this.f, required this.full, this.maxHeight = double.infinity, this.edge = false});
  final Fpv f;
  final VoidCallback full;

  /// The picture's height at most (a wide window).
  final double maxHeight;

  /// Edge to edge across the screen (a phone).
  final bool edge;

  /// The controls' row along the picture's foot.
  static const ctlH = 42.0;

  /// A wide window's column besides its picture: the head, the controls and the lock snaps.
  static const besides = 340.0;

  @override
  Widget build(BuildContext context) {
    if (!f.enabled) return _Off(f);
    final picture = GestureDetector(
      onDoubleTap: full,
      child: _Picture(f: f, video: fpvShowPicture(f), onFull: full, foot: true, edge: edge),
    );
    if (edge) return Column(mainAxisSize: MainAxisSize.min, crossAxisAlignment: CrossAxisAlignment.stretch, children: [picture, _Controls(f, edge: true)]);
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16),
      child: LayoutBuilder(
        builder: (context, box) {
          // no taller than [maxHeight], 240 wide at least
          final w = maxHeight.isFinite ? (maxHeight * fpvW / fpvH).clamp(math.min(240.0, box.maxWidth), box.maxWidth).toDouble() : box.maxWidth;
          return Align(
            alignment: Alignment.topLeft,
            heightFactor: 1,
            child: SizedBox(
              width: w,
              child: Column(mainAxisSize: MainAxisSize.min, children: [picture, _Controls(f)]),
            ),
          );
        },
      ),
    );
  }
}

/// FPV off: the C5 is the Recon's Wi-Fi scanner meanwhile.
class _Off extends StatelessWidget {
  const _Off(this.f);
  final Fpv f;
  @override
  Widget build(BuildContext context) => Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 0),
    padding: const EdgeInsets.fromLTRB(12, 10, 12, 10),
    child: Row(
      children: [
        Tinted('assets/art/fpv-detail.png', width: 40, height: 40, color: C.accent),
        const SizedBox(width: 12),
        Expanded(
          child: Text(
            // (on a PlutoSDR the SDR goes on beside it: the C5 is not its)
            'FPV is off: the C5 scans Wi-Fi. On, it runs the 5.8 GHz receiver instead${Board.I.ctl.sdr.pluto ? '' : ', and the SDR goes off'}.',
            style: T.meta.copyWith(color: C.text),
          ),
        ),
        const SizedBox(width: 10),
        HeadKey(
          onTap: () => f.setEnabled(true),
          child: Text('TURN ON', style: T.silk.copyWith(color: C.accent)),
        ),
      ],
    ),
  );
}

/// The receiver's controls, one row along the picture's foot: a channel down, SCAN, SWEEP and HOP
/// (the one the receiver is doing lit), STOP, a channel up (a tap on the map goes straight to
/// one).
class _Controls extends StatelessWidget {
  const _Controls(this.f, {this.edge = false});
  final Fpv f;

  /// Edge to edge under an edge to edge picture: no corners, no sides.
  final bool edge;
  @override
  Widget build(BuildContext context) {
    final i = f.info;
    final doing = i == null || !i.scanning ? '' : (i.hop ? 'HOP' : (i.survey ? 'SWEEP' : 'SCAN'));
    Widget cell(String label, IconData icon, VoidCallback onTap, {String? tip}) {
      final lit = label.isNotEmpty && label == doing;
      final c = lit ? C.accent : C.text;
      final w = InkWell(
        key: ValueKey('fpv-${label.isEmpty ? tip!.toLowerCase().replaceAll(' ', '-') : label.toLowerCase()}'),
        onTap: onTap,
        child: Container(
          color: lit ? C.accent.withValues(alpha: 0.12) : null,
          padding: const EdgeInsets.symmetric(horizontal: 6),
          alignment: Alignment.center,
          // a narrow cell scales its label down, never cuts it
          child: FittedBox(
            fit: BoxFit.scaleDown,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(icon, size: 17, color: c),
                if (label.isNotEmpty) ...[const SizedBox(width: 6), Text(label, style: T.silk.copyWith(fontSize: 10, letterSpacing: 1.0, color: lit ? C.accent : C.silk))],
              ],
            ),
          ),
        ),
      );
      return tip != null && desktopApp ? Tooltip(message: tip, child: w) : w;
    }

    const v = VerticalDivider(width: 1, thickness: 1, color: C.silkLine);
    return Container(
      height: _Live.ctlH,
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.72),
        borderRadius: edge ? null : const BorderRadius.vertical(bottom: Radius.circular(3)),
        border: edge ? const Border(bottom: BorderSide(color: C.silkLine)) : Border.all(color: C.silkLine),
      ),
      clipBehavior: Clip.antiAlias,
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Expanded(child: cell('', Ph.caretLeft, () => f.step(-1), tip: 'Channel down')),
          v,
          Expanded(flex: 2, child: cell('SCAN', Ph.magnifyingGlass, f.scan)),
          v,
          Expanded(flex: 2, child: cell('SWEEP', Ph.chartBar, f.sweep)),
          v,
          Expanded(flex: 2, child: cell('HOP', Ph.shuffle, f.hop)),
          v,
          Expanded(flex: 2, child: cell('STOP', Ph.stop, f.stop)),
          v,
          Expanded(child: cell('', Ph.caretRight, () => f.step(1), tip: 'Channel up')),
        ],
      ),
    );
  }
}

class _IconBtn extends StatelessWidget {
  const _IconBtn(this.icon, this.onTap, {super.key, this.tip});
  final IconData icon;
  final VoidCallback onTap;

  /// What it does, under the pointer on a desktop.
  final String? tip;
  @override
  Widget build(BuildContext context) {
    final car = CarScreen.I.on; // (a key to hit while the car moves, dark over the picture)
    final b = InkWell(
      onTap: onTap,
      customBorder: const CircleBorder(),
      child: Container(
        padding: EdgeInsets.all(car ? 13 : 6),
        decoration: BoxDecoration(
          shape: BoxShape.circle,
          color: car ? C.bg.withValues(alpha: 0.72) : null,
          border: const Border.fromBorderSide(BorderSide(color: C.silkLine)),
        ),
        child: Icon(icon, size: car ? 24 : 16, color: C.text),
      ),
    );
    return tip != null && desktopApp ? Tooltip(message: tip, child: b) : b;
  }
}

/// Words over the picture: on a car's screen big enough for arm's length, on a dark plate.
Widget _overPicture(String words, Color color, {Key? key}) {
  if (!CarScreen.I.on) return Text(words, key: key, style: T.code.copyWith(color: color, shadows: const [Shadow(blurRadius: 4)]));
  return Align(
    alignment: Alignment.topLeft,
    child: Container(
      padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
      decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.72), borderRadius: BorderRadius.circular(4)),
      child: Text(words, key: key, style: T.code.copyWith(color: color, fontSize: 19)),
    ),
  );
}

/// Why there is no receiver, in words: what to do about it.
String fpvWaitingWhy() {
  final App a;
  try {
    a = App.I;
  } catch (_) {
    return 'No receiver yet.'; // no app around it (a test)
  }
  if (!usbHere) {
    return "The picture comes over USB, and iOS lets no app reach a board on the iPhone's USB port: watch it on the Recon's own screen, or in the Android, Mac or Linux app. FPV detections still come over Bluetooth.";
  }
  if (!a.s.useUsb && a.ble == null) return 'USB is off: turn it on in Settings > Connections, then plug in the receiver.';
  final u = a.usb;
  if (u == null) {
    return a.ble != null
        ? 'No receiver on USB. Plug the C5 (or a Recon) into $theMachine; the node over Bluetooth stays connected.'
        : 'No receiver on USB. Plug the C5 (or a Recon) into $theMachine${machineName == 'phone' ? ' with an OTG cable' : ''}.';
  }
  final l = u.link;
  final st = l is UsbLink ? l.status : (l.open ? 'connected' : 'not connected');
  if (st != 'connected') return 'USB ${l.name}: $st';
  return 'USB ${l.name} is connected but sends no video link. A detector node is not a receiver; a C5 reconnects by itself within 12 s.';
}

/// The picture saved as a snapshot, and said so.
Future<void> fpvSnapshot(Fpv f) async {
  final p = await f.snapshot();
  App.I.m.toast(p == null ? 'no picture to save' : 'snapshot saved');
}

/// The picture, or what the receiver is doing instead. Over a picture: one line of what it is
/// (locked or scanning, the channel, its frequency, PAL or NTSC, the frame rate) and its own
/// buttons (a snapshot, recording, full screen). Full screen has its own line, and no buttons.
class _Picture extends StatelessWidget {
  const _Picture({required this.f, required this.video, this.full = false, this.onFull, this.foot = false, this.edge = false, this.buttons = true});
  final Fpv f;
  final bool video, full;
  final VoidCallback? onFull;

  /// The controls run along its foot: square there.
  final bool foot;

  /// Edge to edge across a phone: square, its frame only along the top and the foot.
  final bool edge;

  /// Its buttons over it; none where they are keys beside it (a car's screen).
  final bool buttons;
  @override
  Widget build(BuildContext context) {
    final i = f.info;
    final locked = video && i != null && i.video && !i.scanning;
    return AspectRatio(
      aspectRatio: fpvW / fpvH,
      child: Container(
        decoration: BoxDecoration(
          color: Colors.black,
          borderRadius: full || edge ? BorderRadius.zero : (foot ? const BorderRadius.vertical(top: Radius.circular(3)) : BorderRadius.circular(3)),
          border: full
              ? null
              : (edge
                    ? Border.symmetric(horizontal: BorderSide(color: locked ? C.green.withValues(alpha: 0.6) : C.silkLine))
                    : Border.all(color: locked ? C.green.withValues(alpha: 0.6) : C.silkLine)),
        ),
        clipBehavior: Clip.antiAlias,
        child: Stack(
          fit: StackFit.expand,
          children: [
            if (video) RawImage(image: f.frame, fit: BoxFit.fill, filterQuality: FilterQuality.low) else _Waiting(i: i, full: full),
            if (!full && video && i != null) Positioned(left: 0, right: 0, bottom: 0, child: _Caption(f: f, i: i, locked: locked)),
            if (!full && buttons && (video || f.record))
              Positioned(
                top: 6,
                right: 6,
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    if (video)
                      _OverBtn(Ph.camera, 'Snapshot', () => unawaited(fpvSnapshot(f))),
                    _OverBtn(f.record ? PhF.record : Ph.record, f.record ? 'Stop recording' : 'Record every frame', () => f.setRecord(!f.record), color: f.record ? C.red : C.text),
                    if (video && onFull != null) _OverBtn(Ph.arrowsOut, 'Full screen', onFull!),
                  ],
                ),
              ),
          ],
        ),
      ),
    );
  }
}

/// No picture: what the receiver is doing (scanning, hopping, sweeping, or on a channel with no
/// signal), where, and with no receiver at all, why.
class _Waiting extends StatelessWidget {
  const _Waiting({required this.i, required this.full});
  final FpvInfo? i;
  final bool full;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final i = this.i;
      // the C5 on its way to its receiver (a second or two): the picture's place, empty, with no
      // words about it; why there is no receiver only once that has gone on too long
      if (i == null && Fpv.I.askedS < fpvQuietS) return const SizedBox.expand(key: ValueKey('fpv-coming'));
      return Center(
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 12),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(
                i == null ? 'NO RECEIVER' : Fpv.I.frameLive ? 'PICTURE WHEN PARKED' : (i.scanning ? (i.hop ? 'HOPPING' : (i.survey ? 'SWEEPING' : 'SCANNING')) : 'NO SIGNAL'),
                textAlign: TextAlign.center,
                style: T.label.copyWith(color: C.amber),
              ),
              const SizedBox(height: 6),
              Text(i?.channelName ?? '--', style: T.num.copyWith(fontSize: (box.maxHeight * 0.22).clamp(22.0, 44.0))),
              if (i != null && i.mhz != 0) Text('${i.mhz} MHZ${!i.scanning && i.errorText.isNotEmpty ? '  ${i.errorText.toUpperCase()}' : ''}', style: T.silk),
              if (i == null && !full) ...[
                const SizedBox(height: 8),
                Text(fpvWaitingWhy(), textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 12)),
              ],
            ],
          ),
        ),
      );
    },
  );
}

/// One line along the foot of the picture: LOCK (or what the receiver is doing), the channel,
/// its frequency and PAL or NTSC, and the frame rate while locked.
class _Caption extends StatelessWidget {
  const _Caption({required this.f, required this.i, required this.locked});
  final Fpv f;
  final FpvInfo i;
  final bool locked;
  @override
  Widget build(BuildContext context) {
    final what = locked ? 'LOCK' : (i.scanning ? (i.hop ? 'HOP' : (i.survey ? 'SWEEP' : 'SCAN')) : 'NO SYNC');
    final s = T.code.copyWith(fontSize: 10.5, color: C.text);
    return Container(
      padding: const EdgeInsets.fromLTRB(8, 14, 8, 5),
      decoration: BoxDecoration(
        gradient: LinearGradient(begin: Alignment.topCenter, end: Alignment.bottomCenter, colors: [Colors.black.withValues(alpha: 0), Colors.black.withValues(alpha: 0.75)]),
      ),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.end,
        children: [
          Text(what, style: s.copyWith(color: locked ? C.green : C.amber, fontWeight: FontWeight.w700)),
          const SizedBox(width: 7),
          Expanded(child: Text('${i.channelName}  ${i.mhz} MHz${locked ? (i.pal ? '  PAL' : '  NTSC') : ''}', style: s)),
          if (locked) Text('${fpvFpsText(f, 0)} fps', style: s.copyWith(color: C.green)),
        ],
      ),
    );
  }
}

/// A round button over the picture.
class _OverBtn extends StatelessWidget {
  const _OverBtn(this.icon, this.tip, this.onTap, {this.color = C.text});
  final IconData icon;
  final String tip;
  final VoidCallback onTap;
  final Color color;
  @override
  Widget build(BuildContext context) {
    final b = Padding(
      padding: const EdgeInsets.only(left: 6),
      child: Material(
        color: Colors.black.withValues(alpha: 0.55),
        shape: CircleBorder(side: BorderSide(color: Colors.white.withValues(alpha: 0.22))),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          key: ValueKey('fpv-pic-${tip.toLowerCase().replaceAll(' ', '-')}'),
          onTap: onTap,
          child: Padding(padding: const EdgeInsets.all(6), child: Icon(icon, size: 15, color: color)),
        ),
      ),
    );
    return desktopApp ? Tooltip(message: tip, child: b) : b;
  }
}

/// The picture filling the screen, turned sideways, with the channel and signal over it. A
/// desktop's window goes full screen for it (Esc, a click or the button leaves).
class _FpvFullscreen extends StatefulWidget {
  const _FpvFullscreen();
  @override
  State<_FpvFullscreen> createState() => _FpvFullscreenState();
}

class _FpvFullscreenState extends State<_FpvFullscreen> {
  @override
  void initState() {
    super.initState();
    SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky);
    // (a car's screen is never turned: one built upright would show the picture on its side)
    if (!CarScreen.I.on) SystemChrome.setPreferredOrientations([DeviceOrientation.landscapeLeft, DeviceOrientation.landscapeRight]);
    if (desktopApp) DeskWindow.fullScreen(true);
  }

  @override
  void dispose() {
    // (a car's screen stays as it is built in, its bars off: car_screen.dart)
    layoutBars();
    layoutTurn();
    if (desktopApp) DeskWindow.fullScreen(false);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => CallbackShortcuts(
    bindings: {const SingleActivator(LogicalKeyboardKey.escape): () => Navigator.of(context).maybePop()},
    child: Focus(autofocus: true, child: _body(context)),
  );

  Widget _body(BuildContext context) => Scaffold(
    backgroundColor: Colors.black,
    body: ListenableBuilder(
      listenable: Fpv.I,
      builder: (context, _) {
        final f = Fpv.I, i = f.info;
        final video = fpvShowPicture(f);
        return GestureDetector(
          onTap: () => Navigator.of(context).pop(),
          child: Stack(
            children: [
              Center(
                child: _Picture(f: f, video: video, full: true),
              ),
              Positioned(
                left: 16,
                top: 12,
                right: 80,
                child: _overPicture(
                  [
                    i?.channelName ?? '--',
                    if (i != null && i.mhz > 0) '${i.mhz} MHz',
                    if (i != null) '${(i.signal * 100).round()}%',
                    if (video) '${fpvFpsText(f, 0)} fps',
                  ].join('   '),
                  C.green,
                ),
              ),
              Positioned(right: 12, top: 8, child: _IconBtn(Ph.arrowsIn, () => Navigator.of(context).pop())),
            ],
          ),
        );
      },
    ),
  );
}

/// One distinct transmitter: channel, when it was first and last heard, time on the air,
/// strongest signal. Tap to tune it; a long press (a right click on a desktop) deletes it and
/// every find on its channel (det_menu.dart).
class _ContactRow extends StatelessWidget {
  const _ContactRow(this.c);
  final FpvContact c;
  @override
  Widget build(BuildContext context) {
    final live = clockNow() - c.last < fpvRunGapS;
    void menu() => fpvDetMenu(context, FpvDet(ts: c.last, mhz: c.mhz, channel: c.channel, level: c.peak, node: c.node), channel: true);
    return InkWell(
      onTap: () => Fpv.I.tune(c.channel),
      onLongPress: menu,
      onSecondaryTap: menu,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
        child: Row(
          children: [
            IconTile(Ph.videoCamera, live ? C.green : C.orange),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Text(c.name, style: T.row),
                      const SizedBox(width: 8),
                      Text('${c.mhz} MHz', style: T.code),
                      if (live) ...[const SizedBox(width: 8), const Tag('on air', color: C.green)],
                      if (c.snapshot != null) ...[const SizedBox(width: 6), const Icon(Ph.camera, size: 14, color: C.silk)],
                    ],
                  ),
                  const SizedBox(height: 3),
                  Text(
                    [
                      '${clock(c.first)} to ${clock(c.last)}',
                      'on air ${dur(c.onAir < 1 ? 1 : c.onAir)}',
                      if (c.runs > 1) '${c.runs} times',
                      if (c.node.isNotEmpty) App.I.m.nodeName(c.node),
                    ].join('  ·  '),
                    style: T.meta.copyWith(fontSize: 12),
                  ),
                ],
              ),
            ),
            const SizedBox(width: 8),
            Column(
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                Text(
                  '${(c.peak * 100).round()}%',
                  style: T.code.copyWith(color: fpvHeat(c.peak), fontWeight: FontWeight.w600),
                ),
                const SizedBox(height: 4),
                Text('peak', style: T.silk),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

/// One FPV find: channel, frequency, strength, when, and its snapshot if one was taken. A tap
/// opens its channel's page (fpv_detail.dart), unless [onTap] says otherwise (the page's own
/// list tunes the receiver); a long press (a right click on a desktop) deletes it
/// (det_menu.dart): this find, or with [channel] (a row that stands for its channel, as the
/// Feed's) every find there.
class FpvDetRow extends StatelessWidget {
  const FpvDetRow(this.d, {super.key, this.channel = false, this.onDeleted, this.onTap});
  final FpvDet d;
  final bool channel;

  /// It was deleted: a list that holds its rows drops it at once.
  final VoidCallback? onDeleted;

  /// A tap, in place of opening the channel's page.
  final VoidCallback? onTap;

  void _menu(BuildContext context) => fpvDetMenu(context, d, channel: channel, deleted: onDeleted);

  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap ?? () => openFpv(context, d.channel),
    onLongPress: () => _menu(context),
    onSecondaryTap: () => _menu(context),
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
      child: Row(
        children: [
          IconTile(Ph.videoCamera, C.orange),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Text('FPV  ${d.name}', style: T.row),
                    const SizedBox(width: 8),
                    const Tag('5.8 GHz analog', color: C.orange),
                    if (d.snapshot != null) ...[const SizedBox(width: 6), const Icon(Ph.camera, size: 14, color: C.silk)],
                  ],
                ),
                const SizedBox(height: 3),
                Text('${d.mhz} MHz${d.node.isNotEmpty ? '  ·  ${App.I.m.nodeName(d.node)}' : ''}', style: T.code),
              ],
            ),
          ),
          Column(
            crossAxisAlignment: CrossAxisAlignment.end,
            children: [
              Text(clock(d.ts), style: T.code.copyWith(fontSize: 11.5)),
              const SizedBox(height: 4),
              Text(
                '${(d.level * 100).round()}%',
                style: T.code.copyWith(color: C.rssi(-95 + (d.level * 60).round()), fontWeight: FontWeight.w600),
              ),
            ],
          ),
        ],
      ),
    ),
  );
}

/// A channel's heat: its signal (0..1) on one smooth scale, from red when it is cold (nothing
/// heard), through orange, to yellow halfway, up to green when it is hot (a strong signal). The
/// hue runs from the theme's red to its green the short way round, as bright as both ends, so
/// no step on the way is dull (the two mixed as they are would pass through a muddy brown).
Color fpvHeat(double v) {
  final t = v.isNaN ? 0.0 : v.clamp(0.0, 1.0);
  if (t <= 0) return C.red;
  if (t >= 1) return C.green;
  final a = _cold, b = _hot;
  const yellow = 60.0; // halfway
  final from = a.hue > 180 ? a.hue - 360 : a.hue; // up from red through 0, not down through blue
  final h = t < 0.5 ? from + (yellow - from) * t * 2 : yellow + (b.hue - yellow) * (t - 0.5) * 2;
  return HSVColor.fromAHSV(1, h % 360, a.saturation + (b.saturation - a.saturation) * t, a.value + (b.value - a.value) * t).toColor();
}

final _cold = HSVColor.fromColor(C.red), _hot = HSVColor.fromColor(C.green);

/// The channel map: 6 bands x 8 channels, each filled as high as what the receiver last
/// measured on it (a scan, hop or sweep passing it, or tuned to it), in its heat ([fpvHeat]):
/// red cold up to green hot; a flag on each transmitter's channel ([Fpv.flagged]). Under it the
/// scale, and what the marks mean. Tap a channel to tune it. [small] (a phone): low cells, its
/// title and [flags] on one slim row inside it, the scale and the marks on one line.
class _ChannelMap extends StatelessWidget {
  const _ChannelMap(this.f, {this.flags, this.small = false});
  final Fpv f;
  final Widget? flags;
  final bool small;
  @override
  Widget build(BuildContext context) {
    final any = Iterable<int>.generate(48).any((c) => f.measured(c) != null);
    final note = T.meta.copyWith(fontSize: small ? 11 : 11.5);
    WidgetSpan mark(Widget w) => WidgetSpan(alignment: PlaceholderAlignment.middle, child: w);
    Widget swatch(Color fill, Color frame) => Container(
      width: 11,
      height: 11,
      decoration: BoxDecoration(color: fill, borderRadius: BorderRadius.circular(2), border: Border.all(color: frame, width: 1.5)),
    );
    // what the marks mean: one line, which a narrow screen scales down rather than cut or wrap
    final legend = FittedBox(
      fit: BoxFit.scaleDown,
      alignment: Alignment.centerLeft,
      child: !any
          ? Text(f.enabled ? 'Tap SCAN or SWEEP to measure every channel.' : 'Turn FPV on to measure the channels.', style: note)
          : Text.rich(
              TextSpan(
                children: [
                  mark(const Icon(PhF.flag, size: 12, color: C.text)),
                  TextSpan(text: small ? ' transmitter  ' : ' a transmitter   '),
                  mark(swatch(C.panel, C.text)),
                  TextSpan(text: small ? ' tuned  ' : ' tuned   '),
                  mark(swatch(C.panel, C.silkLine)),
                  TextSpan(text: small ? ' not measured in ${Fpv.surveyKeepS.round()} s' : ' not measured in ${Fpv.surveyKeepS.round()} s   Tap one to tune it'),
                ],
              ),
              style: note,
            ),
    );
    if (!small) {
      return Panel(
        margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
        padding: const EdgeInsets.fromLTRB(8, 6, 8, 8),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            _HeatGrid(f),
            const SizedBox(height: 7),
            const Padding(
              padding: EdgeInsets.only(left: _HeatGrid.side),
              child: _HeatScale(),
            ),
            const SizedBox(height: 6),
            legend,
          ],
        ),
      );
    }
    final mk = labelMark('Channel map', 12, C.silk);
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 10, 16, 4),
      padding: const EdgeInsets.fromLTRB(6, 5, 6, 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(
            height: 18,
            child: Row(
              children: [
                if (mk != null) ...[mk, const SizedBox(width: 6)],
                Text('CHANNEL MAP', style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
                const SizedBox(width: 10),
                if (flags != null) Expanded(child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerRight, child: flags)),
              ],
            ),
          ),
          const SizedBox(height: 3),
          _HeatGrid(f),
          const SizedBox(height: 5),
          Row(
            children: [
              const SizedBox(width: 104, child: _HeatScale(small: true)),
              const SizedBox(width: 10),
              Expanded(child: legend),
            ],
          ),
        ],
      ),
    );
  }
}

/// The 48 channels: the bands down the side, the channel numbers along the top. A cell takes
/// the room it has: low on a phone, so the picture is the main event and the map stays small
/// under it; on a wide window big enough to carry its channel's name.
class _HeatGrid extends StatelessWidget {
  const _HeatGrid(this.f);
  final Fpv f;
  static const side = 20.0; // the bands' letters

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final slot = (box.maxWidth - side) / 8;
      final named = slot >= 58;
      // a phone's are low: the map small under the picture; a car's as tall as a finger at arm's
      // length finds
      final h = named ? (slot * 0.85).clamp(34.0, 58.0) : (CarScreen.I.on ? 32.0 : (slot * 0.36).clamp(15.0, 18.0));
      final tuned = f.info?.channel, flags = {for (final s in f.flagged()) s.channel};
      return Column(
        children: [
          Row(
            children: [
              const SizedBox(width: side),
              for (var c = 0; c < 8; c++)
                Expanded(
                  child: Text('${c + 1}', textAlign: TextAlign.center, style: T.silk.copyWith(fontSize: named ? 11 : 9.5)),
                ),
            ],
          ),
          const SizedBox(height: 2),
          for (var b = 0; b < 6; b++)
            Row(
              children: [
                SizedBox(
                  width: side,
                  child: Text(fpvBands[b], style: T.silk.copyWith(fontSize: named ? 12 : null)),
                ),
                for (var c = 0; c < 8; c++)
                  Expanded(
                    child: _HeatCell(f, b * 8 + c, height: h, named: named, tuned: tuned == b * 8 + c, flagged: flags.contains(b * 8 + c)),
                  ),
              ],
            ),
        ],
      );
    },
  );
}

/// One channel: filled from its foot as high as its signal, in its heat, and framed in it; its
/// signal in percent (none while nothing is heard); a flag on a transmitter's channel; a white
/// frame while tuned. Dark while it has not been measured. The level glides to each new
/// measurement, along the scale.
class _HeatCell extends StatelessWidget {
  const _HeatCell(this.f, this.ch, {required this.height, required this.named, required this.tuned, required this.flagged});
  final Fpv f;
  final int ch;
  final double height;
  final bool named, tuned, flagged;

  @override
  Widget build(BuildContext context) {
    final s = f.measured(ch);
    final cell = GestureDetector(
      onTap: () => f.tune(ch),
      child: s == null
          ? _box(null)
          : TweenAnimationBuilder<double>(
              tween: Tween(end: s.signal),
              duration: const Duration(milliseconds: 350),
              curve: Curves.easeOut,
              builder: (context, v, _) => _box(v, pct: (s.signal * 100).round()),
            ),
    );
    if (!desktopApp) return cell;
    return Tooltip(
      message: _tip(s),
      waitDuration: const Duration(milliseconds: 400),
      child: cell,
    );
  }

  /// The channel in words, under the pointer on a desktop.
  String _tip(FpvInfo? s) {
    final head = '${fpvChannelName(ch)}  ${fpvMhz[ch]} MHz';
    if (s == null) return '$head\nnot measured in the last ${Fpv.surveyKeepS.round()} s';
    final pct = (s.signal * 100).round();
    return '$head\n${pct == 0 ? 'cold: nothing heard' : 'signal $pct%'}${flagged ? ', a transmitter\'s channel' : ''}';
  }

  Widget _box(double? v, {int pct = 0}) {
    final c = v == null ? null : fpvHeat(v);
    final big = height >= 46;
    // the level: a sliver at least, so a cold channel shows its red
    final level = v == null ? 0.0 : v.clamp(0.07, 1.0);
    // what the cell says (its name on a wide window, its signal, the flag), in [ink]
    Widget says(Color ink) => Stack(
      children: [
        if (named)
          Positioned(
            left: 5,
            top: 3,
            child: Text(fpvChannelName(ch), style: T.silk.copyWith(fontSize: 10, color: c == null ? C.silk : ink)),
          ),
        if (pct > 0)
          // a low flagged cell (a phone's): the number left of the flag, clear of it
          Padding(
            padding: EdgeInsets.only(right: flagged && !big ? 14 : 0),
            child: Center(
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Text('$pct', style: T.code.copyWith(color: ink, fontSize: big ? 17 : 12, fontWeight: FontWeight.w700)),
              ),
            ),
          ),
        if (flagged)
          big
              ? Positioned(right: 3, top: 3, child: Icon(PhF.flag, size: 13, color: ink))
              : Positioned(right: 3, top: 0, bottom: 0, child: Center(child: Icon(PhF.flag, size: 10, color: ink))),
      ],
    );
    return Container(
      key: ValueKey('fpv-ch-${fpvChannelName(ch)}'),
      height: height,
      margin: const EdgeInsets.all(1.5),
      clipBehavior: Clip.antiAlias,
      decoration: BoxDecoration(
        // measured: a breath of its heat behind the level
        color: c == null ? C.panel : Color.alphaBlend(c.withValues(alpha: 0.1), C.panel),
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: tuned ? C.text : (c == null ? C.silkLine : c.withValues(alpha: 0.45 + 0.55 * v!)), width: tuned ? 2 : 1),
      ),
      child: c == null
          ? says(C.text)
          : Stack(
              children: [
                // up from the foot, as high as the signal, in its heat at full strength
                Positioned.fill(
                  child: Align(
                    alignment: Alignment.bottomCenter,
                    child: FractionallySizedBox(widthFactor: 1, heightFactor: level, child: ColoredBox(color: c)),
                  ),
                ),
                // white over the dark, dark over the level: crisp wherever the level stands
                Positioned.fill(child: ClipRect(clipper: _LevelClip(level, over: false), child: says(C.text))),
                Positioned.fill(child: ClipRect(clipper: _LevelClip(level, over: true), child: says(C.bg))),
              ],
            ),
    );
  }
}

/// The part of a cell over its level ([over]), or above it.
class _LevelClip extends CustomClipper<Rect> {
  _LevelClip(this.level, {required this.over});
  final double level;
  final bool over;
  @override
  Rect getClip(Size size) {
    final top = size.height * (1 - level);
    return over ? Rect.fromLTRB(0, top, size.width, size.height) : Rect.fromLTRB(0, 0, size.width, top);
  }

  @override
  bool shouldReclip(_LevelClip old) => old.level != level || old.over != over;
}

/// The scale the channels are coloured on, under the map: COLD in red to HOT in green.
class _HeatScale extends StatelessWidget {
  const _HeatScale({this.small = false});

  /// A phone's: smaller, beside the marks' line.
  final bool small;
  @override
  Widget build(BuildContext context) => Row(
    children: [
      Text('COLD', style: T.silk.copyWith(fontSize: small ? 8.5 : 9.5, letterSpacing: small ? 0.8 : null, color: C.red)),
      SizedBox(width: small ? 5 : 8),
      Expanded(
        child: Container(
          height: small ? 5 : 6,
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(3),
            gradient: LinearGradient(colors: [for (var k = 0; k <= 12; k++) fpvHeat(k / 12)]),
          ),
        ),
      ),
      SizedBox(width: small ? 5 : 8),
      Text('HOT', style: T.silk.copyWith(fontSize: small ? 8.5 : 9.5, letterSpacing: small ? 0.8 : null, color: C.green)),
    ],
  );
}

/// The frame rate as text: `--` while no picture is coming.
String fpvFpsText(Fpv f, int digits) => f.fps <= 0 ? '--' : f.fps.toStringAsFixed(digits);

/// Whether the picture area shows the picture: whatever the receiver sees now, locked video or
/// the snow of each channel as a scan or hop passes it, as an analog receiver shows it.
bool fpvShowPicture(Fpv f) => f.info != null && f.frameLive && carPictureOk();

/// A small live picture for other screens (the Drones feed).
class FpvThumb extends StatelessWidget {
  const FpvThumb({super.key, this.width = 112});
  final double width;
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Fpv.I,
    builder: (_, _) {
      final ui.Image? img = carPictureOk() ? Fpv.I.frame : null;
      return Container(
        width: width,
        height: width * fpvH / fpvW,
        decoration: BoxDecoration(
          color: Colors.black,
          borderRadius: BorderRadius.circular(2),
          border: Border.all(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: img == null ? const Icon(Ph.videoCameraSlash, color: C.faint, size: 20) : RawImage(image: img, fit: BoxFit.fill),
      );
    },
  );
}

/// When a snap was taken: the time on the day it was taken, the day and the time before.
String _snapWhen(DateTime at, {bool seconds = false}) {
  final now = timeNow();
  final today = at.year == now.year && at.month == now.month && at.day == now.day;
  return DateFormat('${today ? '' : 'MMM d '}HH:mm${seconds ? ':ss' : ''}').format(at);
}

/// One channel's lock snaps as a strip (an FPV transmitter's page, fpv_detail.dart): the FPV
/// tab's own strip, the same taps and long presses, only that channel's pictures.
class FpvSnapStrip extends StatelessWidget {
  const FpvSnapStrip({super.key, required this.channel, this.w = 112});
  final int channel;
  final double w;
  @override
  Widget build(BuildContext context) => _SnapStrip(Fpv.I, w: w, channel: channel);
}

/// The lock snaps (and snapshots), newest first, as a strip: each its picture, its channel and
/// when it was taken. A tap shows it large.
class _SnapStrip extends StatelessWidget {
  const _SnapStrip(this.f, {required this.w, this.channel});
  final Fpv f;

  /// A picture's width (a wide window's are bigger).
  final double w;

  /// Only this channel's pictures (an FPV transmitter's page); null: all of them.
  final int? channel;
  @override
  Widget build(BuildContext context) {
    final h = w * fpvH / fpvW;
    final snaps = channel == null ? f.snaps : [for (final s in f.snaps) if (s.channel == channel) s];
    return SizedBox(
      height: h + 24,
      child: ListView.separated(
        key: const ValueKey('fpv-snaps'),
        scrollDirection: Axis.horizontal,
        padding: const EdgeInsets.symmetric(horizontal: 16),
        itemCount: snaps.length,
        separatorBuilder: (_, _) => const SizedBox(width: 8),
        itemBuilder: (context, k) {
          final s = snaps[k];
          // a long press (a right click on a desktop): delete the picture (det_menu.dart)
          void menu() {
            Feedback.forLongPress(context);
            snapMenu(context, s, when: _snapWhen(s.at, seconds: true));
          }

          return GestureDetector(
            key: ValueKey('fpv-snap-${fpvBaseName(s.path)}'),
            onTap: () => Navigator.of(context).push(MaterialPageRoute(fullscreenDialog: true, builder: (_) => _SnapView(List.of(snaps), k))),
            onLongPress: menu,
            onSecondaryTap: menu,
            child: SizedBox(
              width: w,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Container(
                    width: w,
                    height: h,
                    decoration: BoxDecoration(
                      color: Colors.black,
                      borderRadius: BorderRadius.circular(3),
                      border: Border.all(color: C.silkLine),
                    ),
                    clipBehavior: Clip.antiAlias,
                    child: Image.file(
                      File(s.path),
                      fit: BoxFit.cover,
                      gaplessPlayback: true,
                      filterQuality: FilterQuality.medium,
                      errorBuilder: (_, _, _) => const Center(child: Icon(Ph.imageBroken, size: 18, color: C.silk)),
                    ),
                  ),
                  const SizedBox(height: 4),
                  // (an older one's day and time are wider than a narrow picture: smaller, on one line)
                  FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text.rich(
                      TextSpan(
                        children: [
                          TextSpan(text: s.name, style: const TextStyle(color: C.text, fontWeight: FontWeight.w600)),
                          TextSpan(text: '  ${_snapWhen(s.at)}'),
                        ],
                      ),
                      maxLines: 1,
                      softWrap: false,
                      style: T.code.copyWith(fontSize: 11),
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
}

/// A snap large, the others a swipe away (on a desktop, the arrows): its channel and frequency,
/// when it was taken, the signal of a lock snap's find, and which kind it is.
class _SnapView extends StatefulWidget {
  const _SnapView(this.snaps, this.start);
  final List<FpvSnap> snaps;
  final int start;
  @override
  State<_SnapView> createState() => _SnapViewState();
}

class _SnapViewState extends State<_SnapView> {
  late final pages = PageController(initialPage: widget.start);
  late int at = widget.start;

  @override
  void dispose() {
    pages.dispose();
    super.dispose();
  }

  void _go(int k) => pages.animateToPage(k, duration: const Duration(milliseconds: 220), curve: Curves.easeOut);

  /// A long press on the picture (a right click on a desktop): delete it (det_menu.dart). The
  /// next one takes its place; with none left the view closes.
  void _menu(BuildContext context, FpvSnap s) {
    Feedback.forLongPress(context);
    snapMenu(
      context,
      s,
      when: _snapWhen(s.at, seconds: true),
      deleted: () {
        if (!mounted) return;
        widget.snaps.remove(s);
        if (widget.snaps.isEmpty) {
          Navigator.of(this.context).maybePop();
          return;
        }
        setState(() => at = at.clamp(0, widget.snaps.length - 1));
        if (pages.hasClients) pages.jumpToPage(at);
      },
    );
  }

  @override
  Widget build(BuildContext context) {
    final s = widget.snaps[at];
    final turn = CarScreen.I.on; // (keys to the next one: no swipe to aim while the car moves)
    final words = [
      s.channel >= 0 ? '${s.name}  ${fpvMhz[s.channel]} MHz' : s.name,
      _snapWhen(s.at, seconds: true),
      if (s.find != null) '${(s.find!.level * 100).round()}%',
      s.lock ? 'lock snap' : 'snapshot',
    ].join('   ');
    return Scaffold(
      backgroundColor: Colors.black,
      body: SafeArea(
        child: Stack(
          children: [
            PageView.builder(
              controller: pages,
              itemCount: widget.snaps.length,
              onPageChanged: (k) => setState(() => at = k),
              itemBuilder: (c, k) => GestureDetector(
                key: ValueKey('fpv-snap-large-$k'),
                onLongPress: () => _menu(c, widget.snaps[k]),
                onSecondaryTap: () => _menu(c, widget.snaps[k]),
                child: Center(
                  child: Image.file(
                    File(widget.snaps[k].path),
                    width: double.infinity,
                    height: double.infinity,
                    fit: BoxFit.contain,
                    gaplessPlayback: true,
                    filterQuality: FilterQuality.medium,
                    errorBuilder: (_, _, _) => Text('This picture is gone from $theMachine.', style: T.meta),
                  ),
                ),
              ),
            ),
            Positioned(left: 16, right: turn ? 80 : 64, top: 14, child: _overPicture(words, C.text, key: const ValueKey('fpv-snap-words'))),
            Positioned(right: 12, top: 8, child: _IconBtn(Ph.x, () => Navigator.of(context).pop())),
            if (widget.snaps.length > 1) Positioned(left: 0, right: 0, bottom: 12, child: Center(child: Text('${at + 1} / ${widget.snaps.length}', style: T.silk))),
            if ((desktopApp || turn) && at > 0) Positioned(left: 12, top: 0, bottom: 0, child: Center(child: _IconBtn(Ph.caretLeft, () => _go(at - 1)))),
            if ((desktopApp || turn) && at < widget.snaps.length - 1) Positioned(right: 12, top: 0, bottom: 0, child: Center(child: _IconBtn(Ph.caretRight, () => _go(at + 1)))),
          ],
        ),
      ),
    );
  }
}
