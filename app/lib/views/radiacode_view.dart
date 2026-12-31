// The Radiacode detector (data/radiacode.dart): its row in Sensors > BLUETOOTH (bt_sensors_view.dart)
// and its own page, opened from that row. Found and picked there, then three screens: LIVE (dose
// rate, counts, dose, temperature, battery), SPECTRUM (every nuclide's lines on it, those found
// marked by themselves) and SETTINGS (find it, sound, vibration, screen, alarm levels, resets).
// Built of the app's own pieces (theme.dart); colour only where it says something. None of them
// scrolls: a short pane shows less, and the full screen button the rest. The app itself makes no
// alert: the detector's own alarms do.
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/radiacode.dart';
import '../data/steady.dart';
import '../main.dart' show ReconPage;
import '../theme.dart';
import 'radiacode_spectrum.dart';
import 'sense_max.dart';

/// A dose rate (uSv/h) as a colour and a word: under 0.3 is the usual background, 1 and over is
/// far above it. A guide for the eye, not a safety limit.
Color doseColor(double? r) => r == null ? C.accent : (r < 0.3 ? C.green : (r < 1 ? C.amber : C.red));
String doseWord(double r) => r < 0.3 ? 'NORMAL' : (r < 1 ? 'RAISED' : 'HIGH');

/// Which screen is on view, on its page and full screen alike.
final radiacodeScreen = ValueNotifier<int>(0);

/// The Radiacode's page, from its row in Sensors > BLUETOOTH.
void openRadiacode(BuildContext context) => Navigator.of(context).push(
  MaterialPageRoute<void>(builder: (_) => const ReconPage(title: 'Bluetooth sensor', body: RadiacodePane())),
);

/// How the detector stands, in a word: on its page's heads and its row in the list.
Tag radiacodeTag(Radiacode r, bool fresh) => r.unheard ? const Tag('Not heard', color: C.amber) : switch (r.state) {
  RcState.up => fresh ? const Tag('Live', color: C.green) : const Tag('No reading', color: C.amber),
  RcState.connecting => const Tag('Linking', color: C.amber),
  RcState.lost => const Tag('Retrying', color: C.red),
  RcState.scanning => const Tag('Looking', color: C.amber),
  _ => const Tag('Off'),
};

/// Its row in Sensors > BLUETOOTH: what it is ([about]: a line saying what it reads), how it
/// stands, and while it reads its dose rate (in the colour of its band) and counts, else the
/// detector linked. A tap opens its page.
class RadiacodeRow extends StatelessWidget {
  const RadiacodeRow({super.key, this.about = true, this.now = true});

  /// [about]: a line saying what it is; [now]: the line saying what it reads now and its tag (left
  /// out where the list has no room: its name, in its ring's colour, on one line).
  final bool about, now;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Radiacode.I,
    builder: (context, _) {
      final r = Radiacode.I, n = r.now;
      final fresh = r.freshAt(timeNow());
      final rate = fresh ? n.rate : null;
      // the serial: the part that tells two apart
      final serial = r.name.split('#').last;
      final InlineSpan line = r.id.isEmpty
          ? TextSpan(text: r.state == RcState.scanning ? 'Looking for it' : 'None linked yet: open it to find yours')
          : rate == null
          ? TextSpan(text: serial)
          // a number and its unit held together (a no-break space)
          : TextSpan(
              children: [
                TextSpan(text: '${rate.toStringAsFixed(rate >= 100 ? 0 : (rate >= 10 ? 1 : 3))}\u00a0µSv/h', style: TextStyle(color: doseColor(rate))),
                if (n.cps != null) TextSpan(text: ' · ${n.cps!.toStringAsFixed(n.cps! >= 100 ? 0 : 1)}\u00a0cps'),
              ],
            );
      return Tile(
        icon: Ph.radioactive,
        color: rate != null ? doseColor(rate) : C.muted,
        title: 'Radiacode 110',
        subtitle: about || now
            ? Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  if (about) const Text('Radiation detector: dose rate, spectrum, isotopes', style: T.meta),
                  if (about && now) const SizedBox(height: 3),
                  if (now) Text.rich(line, style: T.code),
                ],
              )
            : null,
        trailing: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (now && (r.id.isNotEmpty || r.state == RcState.scanning)) ...[radiacodeTag(r, fresh), const SizedBox(width: 8)],
            const Icon(Ph.caretRight, size: 15, color: C.silkMark),
          ],
        ),
        onTap: () => openRadiacode(context),
      );
    },
  );
}

class RadiacodePane extends StatefulWidget {
  const RadiacodePane({super.key, this.full = false});

  /// The page of its own, over the whole window.
  final bool full;
  @override
  State<RadiacodePane> createState() => _RadiacodePaneState();
}

class _RadiacodePaneState extends State<RadiacodePane> {
  @override
  void initState() {
    super.initState();
    Radiacode.I.open();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([Radiacode.I, radiacodeScreen]),
    builder: (context, _) {
      final r = Radiacode.I;
      // heights are counted in text lines: larger text, less on view
      final scale = MediaQuery.textScalerOf(context).scale(14) / 14;
      return Padding(
        padding: const EdgeInsets.fromLTRB(16, 8, 16, 6),
        child: LayoutBuilder(builder: (context, box) => r.id.isEmpty ? _find(r, box.maxHeight / scale) : _detector(context, r, scale)),
      );
    },
  );

  Widget _find(Radiacode r, double height) {
    final looking = r.state == RcState.scanning;
    // the nearest, yours being the one in your hand
    final found = r.found.take(height < 220 ? 1 : (height < 420 ? 2 : 3)).toList();
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (height >= 420) const _Head('Radiacode 110'),
        if (height >= 360 || (height >= 130 && found.isEmpty))
          Panel(
            margin: const EdgeInsets.only(bottom: 8),
            padding: const EdgeInsets.all(12),
            child: Text(r.error.isNotEmpty ? r.error : 'Turn on its Bluetooth and close other apps connected to it.', style: r.error.isNotEmpty ? T.body.copyWith(color: C.amber) : T.body),
          ),
        Btn(looking ? 'Looking...' : 'Find my Radiacode', icon: Ph.bluetooth, expand: true, onTap: looking ? null : r.scan),
        for (final d in found)
          Panel(
            margin: const EdgeInsets.only(top: 6),
            padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 5),
            onTap: () => r.use(d),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                // the serial: the part that tells two apart
                Text(d.name.split('#').last, style: T.row),
                Text('${d.rssi} dBm', style: T.code.copyWith(color: C.rssi(d.rssi))),
              ],
            ),
          ),
      ],
    );
  }

  void _full(BuildContext context) => Navigator.of(context).push(
    MaterialPageRoute<void>(builder: (_) => const Scaffold(body: SafeArea(child: RadiacodePane(full: true)))),
  );

  Widget _detector(BuildContext context, Radiacode r, double scale) {
    final view = radiacodeScreen.value, fresh = r.freshAt(timeNow());
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Expanded(
              child: Seg<int>(
                items: const [(0, 'Live'), (1, 'Spectrum'), (2, 'Settings')],
                // sliders: the gear is the app's own Settings
                icons: const {2: Ph.slidersHorizontal},
                value: view,
                onChanged: (i) => radiacodeScreen.value = i,
              ),
            ),
            const SizedBox(width: 8),
            widget.full
                ? IconButton(onPressed: () => Navigator.of(context).pop(), icon: const Icon(Ph.arrowsIn, size: 17, color: C.text))
                : SenseMaxButton(() => _full(context)),
          ],
        ),
        const SizedBox(height: 8),
        Expanded(
          child: LayoutBuilder(
            builder: (context, box) => switch (view) {
              1 => const RadiacodeSpectrumView(),
              2 => _controls(r, box.maxHeight, box.maxWidth, scale, car: CarSplit.of(context)),
              _ => _readings(r, fresh, box.maxHeight / scale, car: CarSplit.of(context)),
            },
          ),
        ),
      ],
    );
  }

  Widget _readings(Radiacode r, bool fresh, double height, {bool car = false}) {
    final n = r.now;
    String f(double? v, int d) => v == null ? '-' : v.toStringAsFixed(v.abs() >= 1000 ? 0 : (v.abs() >= 100 ? math.min(d, 1) : d));
    final h = r.history;
    // old numbers stay on view, in amber, once they stop coming
    Widget big(String label, String value, String unit, Color color, double? err) {
      final says = Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        mainAxisSize: car ? MainAxisSize.min : MainAxisSize.max,
        children: [
          Text(label, style: T.silk),
          Text(value, style: T.num.copyWith(color: color, fontSize: height < 360 && !car ? 20 : 32)),
          if (height >= 150) Text(unit, style: T.meta),
          if (height >= 360 && err != null) Text('+/- ${err.toStringAsFixed(0)}%', style: T.meta),
        ],
      );
      return Expanded(
        child: Panel(
          margin: EdgeInsets.zero,
          padding: EdgeInsets.symmetric(horizontal: 10, vertical: height < 160 ? 4 : 10),
          // (in a car, in the middle of its room, and no larger than that)
          child: car ? FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: says) : says,
        ),
      );
    }

    Widget small(String label, String value, [Color color = C.text]) => Expanded(
      child: Panel(
        margin: EdgeInsets.zero,
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 7),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [Text(label, style: T.silk), Text(value, style: T.row.copyWith(color: color))],
        ),
      ),
    );
    final stateButton = r.state == RcState.idle;
    // not there: that is what to say, not empty readings
    if (r.unheard) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (height >= 300) _Head('Radiacode 110', trailing: radiacodeTag(r, false)),
          Panel(
            margin: EdgeInsets.zero,
            padding: EdgeInsets.all(height < 150 ? 8 : 12),
            child: Text(height < 150 ? 'Not heard. Switch it on and bring it near.' : Radiacode.notHeard, style: T.body.copyWith(color: C.amber)),
          ),
        ],
      );
    }
    final dose = big('DOSE', f(n.rate, height < 360 ? 2 : 3), 'µSv/h', fresh ? doseColor(n.rate) : C.amber, n.rateErr);
    final counts = big('COUNTS', f(n.cps, 1), 'cps', fresh ? C.text : C.amber, n.cpsErr);
    final scale = SizedBox(height: 12, child: CustomPaint(painter: DoseScale(n.rate), child: const SizedBox.expand()));
    final trace = Panel(
      margin: EdgeInsets.zero,
      padding: const EdgeInsets.all(10),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(h.isEmpty ? 'COUNTS PER SECOND' : 'CPS ${h.reduce(math.min).toStringAsFixed(0)} to ${h.reduce(math.max).toStringAsFixed(0)}', style: T.silk),
          const SizedBox(height: 6),
          Expanded(child: h.length < 2 ? const SizedBox.expand() : CustomPaint(painter: _Trace(List.of(h), fresh ? C.accent : C.amber), child: const SizedBox.expand())),
        ],
      ),
    );
    final facts = Row(
      children: [
        small('TOTAL µSv', n.dose == null ? '-' : f(n.dose, 2)),
        const SizedBox(width: 8),
        small('TEMP', n.temp == null ? '-' : '${f(n.temp, 1)}°'),
        const SizedBox(width: 8),
        small('POWER', n.battery == null ? '-' : '${f(n.battery, 0)}%', (n.battery ?? 100) < 20 ? C.red : C.text),
      ],
    );
    final export = Btn('Export CSV', icon: Ph.export, expand: true, kind: BtnKind.ghost, onTap: r.log.isEmpty ? null : () => shareCsv('radiacode-readings', [
      'time,cps,uSv/h',
      for (final x in r.log) '${x.at.toIso8601String()},${x.cps.toStringAsFixed(2)},${x.rate.toStringAsFixed(4)}',
    ]));
    // a car's low, wide screen: the two readings beside the trace
    if (car) {
      return Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(
            width: 190,
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [dose, const SizedBox(height: 8), counts, const SizedBox(height: 8), stateButton ? Btn('Connect', icon: Ph.bluetooth, expand: true, onTap: r.connect) : export],
            ),
          ),
          const SizedBox(width: 8),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                if (r.error.isNotEmpty) Padding(padding: const EdgeInsets.only(bottom: 6), child: Text(r.error, style: T.meta.copyWith(color: C.red))),
                scale,
                const SizedBox(height: 8),
                Expanded(child: trace),
                const SizedBox(height: 8),
                facts,
              ],
            ),
          ),
        ],
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (height >= 300)
          _Head('Radiacode 110', trailing: Row(mainAxisSize: MainAxisSize.min, children: [
            if (fresh && n.rate != null) ...[Tag(doseWord(n.rate!), color: doseColor(n.rate)), const SizedBox(width: 6)],
            radiacodeTag(r, fresh),
          ])),
        if (r.error.isNotEmpty && height >= 400) Padding(padding: const EdgeInsets.only(bottom: 6), child: Text(r.error, style: T.meta.copyWith(color: C.red))),
        Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            dose,
            const SizedBox(width: 8),
            counts,
          ],
        ),
        if (height >= 220) ...[const SizedBox(height: 8), scale],
        if (stateButton) ...[
          const SizedBox(height: 8),
          if (height >= 180) Btn('Connect', icon: Ph.bluetooth, expand: true, onTap: r.connect),
        ],
        if (height >= 300) ...[
          const SizedBox(height: 8),
          Expanded(child: trace),
        ] else
          const Spacer(),
        if (height >= 260) ...[const SizedBox(height: 8), facts],
        if (height >= 400) ...[const SizedBox(height: 8), export],
      ],
    );
  }

  /// The next of [choices] above [now], round to the first.
  static T2 _next<T2 extends num>(List<T2> choices, num now) => choices.firstWhere((c) => c > now, orElse: () => choices.first);

  /// A tile for each thing to set, the ones most used first; a short pane shows as many as fit.
  Widget _controls(Radiacode r, double height, double width, double scale, {bool car = false}) {
    final s = r.state == RcState.up ? r.settings : null;
    String v(double? x) => x == null ? '-' : '${x == x.roundToDouble() ? '${x.round()}' : x.toStringAsFixed(2)} µSv/h';
    String onOff(bool? b) => b == null ? '-' : (b ? 'On' : 'Off');
    final tiles = <_Set>[
      _Set('FIND IT', 'Beep', s == null ? null : r.beep),
      r.state == RcState.idle ? _Set('LINK', 'Connect', r.connect) : _Set('LINK', 'Disconnect', r.disconnect),
      _Set('SOUND', onOff(s?.sound), s == null ? null : () => r.setSound(!s.sound)),
      _Set('VIBRATION', onOff(s?.vibro), s == null ? null : () => r.setVibro(!s.vibro)),
      _Set('ALARM 1', v(s?.alarm1), s == null ? null : () => r.setAlarm(1, _next(const [0.4, 1.0, 2.5, 5.0], s.alarm1))),
      _Set('ALARM 2', v(s?.alarm2), s == null ? null : () => r.setAlarm(2, _next(const [1.0, 5.0, 10.0, 50.0], s.alarm2))),
      _Set('SCREEN', s == null ? '-' : 'Bright ${s.brightness}', s == null ? null : () => r.setBrightness(_next(const [0, 3, 6, 9], s.brightness))),
      _Set('DETECTOR', 'Forget', r.forget),
      _Set('DOSE', 'Hold: reset', null, hold: s == null ? null : r.resetDose),
      _Set('SPECTRUM', 'Hold: reset', null, hold: s == null ? null : r.resetSpectrum),
    ];
    final across = width > 700 ? 5 : (car ? 3 : 2); // (a car's low screen: every one on view)
    final head = height >= 420 * scale;
    final row = 24 + 36 * scale; // a tile and the gap under it
    final rows = math.min((tiles.length / across).ceil(), math.max(1, ((height - (head ? 8 + 24 * scale : 0)) / row).floor()));
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (head) _Head(r.name.split('#').last, trailing: radiacodeTag(r, r.freshAt(timeNow()))),
        for (var row = 0; row < rows; row++)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Row(
              children: [
                for (var i = row * across; i < (row + 1) * across; i++) ...[
                  if (i > row * across) const SizedBox(width: 8),
                  Expanded(child: i < tiles.length ? tiles[i] : const SizedBox()),
                ],
              ],
            ),
          ),
      ],
    );
  }
}

/// A section head's line flush with this pane's own margins (SectionHead brings its own).
class _Head extends StatelessWidget {
  const _Head(this.title, {this.trailing});
  final String title;
  final Widget? trailing;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(bottom: 8),
    child: SectionLine(title: Text(title.toUpperCase(), style: T.label), trailing: trailing),
  );
}

/// One thing the detector can be told: its name and how it stands, a tap or a hold.
class _Set extends StatelessWidget {
  const _Set(this.label, this.value, this.onTap, {this.hold});
  final String label, value;
  final VoidCallback? onTap, hold;
  @override
  Widget build(BuildContext context) => Panel(
    margin: EdgeInsets.zero,
    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 7),
    onTap: onTap,
    onLongPress: hold,
    child: SizedBox(
      width: double.infinity,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(label, style: T.silk),
          Text(value, style: T.row.copyWith(color: onTap == null && hold == null ? C.muted : C.text)),
        ],
      ),
    ),
  );
}

/// Where the dose rate stands, 0.03 to 100 uSv/h on a log scale: the three bands of
/// [doseColor] in flat colour, a marker at the reading.
class DoseScale extends CustomPainter {
  DoseScale(this.rate);
  final double? rate;

  static double at(double r) => (math.log(r.clamp(0.03, 100) / 0.03) / math.log(100 / 0.03)).toDouble();

  @override
  void paint(Canvas canvas, Size size) {
    final ends = [0.0, at(0.3), at(1), 1.0];
    for (var i = 0; i < 3; i++) {
      canvas.drawRect(Rect.fromLTRB(size.width * ends[i] + 1, 4, size.width * ends[i + 1] - 1, size.height - 4), Paint()..color = const [C.green, C.amber, C.red][i]);
    }
    if (rate case final r?) {
      final x = (size.width * at(r)).clamp(3.0, size.width - 3);
      canvas.drawRect(Rect.fromLTWH(x - 3, 0, 6, size.height), Paint()..color = C.bg);
      canvas.drawRect(Rect.fromLTWH(x - 1.5, 0, 3, size.height), Paint()..color = C.text);
    }
  }

  @override
  bool shouldRepaint(DoseScale old) => old.rate != rate;
}

/// The counts per second as flat bars, newest at the right, from zero.
class _Trace extends CustomPainter {
  _Trace(this.v, this.color);
  final List<double> v;
  final Color color;

  @override
  void paint(Canvas canvas, Size size) {
    final top = math.max(v.reduce(math.max), 1.0);
    final step = size.width / Radiacode.historyLen;
    final x0 = size.width - step * v.length;
    final bar = Paint()..color = color;
    for (var i = 0; i < v.length; i++) {
      final bh = size.height * v[i] / top;
      canvas.drawRect(Rect.fromLTWH(x0 + step * i, size.height - bh, math.max(1, step - 1), bh), bar);
    }
  }

  @override
  bool shouldRepaint(_Trace old) => true;
}
