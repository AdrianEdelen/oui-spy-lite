// A radar's cone or motion tracker on the whole screen with its readings live below it (the user:
// "have to be able to maximize cone or tracker mode on screen with readouts in realtime below it, all
// the goodies"): from the expand button beside its Cone / Tracker tab, on a mesh radar's page and on
// the Grove radar's view. The tab switches it here too (one for every radar, kept, as
// everywhere); the tracker sounds here as on a radar's page. Below it, all it reads, as it reads it:
// someone there or nobody and for how long, heart rate and breathing with their last minutes, how far,
// how many, the light, each person it places, how far it sees. All of it on the screen at once, never
// scrolled to on a phone (the user: "you shouldn't have to scroll on mobile"): heart rate and breathing
// take the room the screen has left, and the view gives some up only where the screen is short. On a
// phone the system bars go; a desktop's window goes full screen. The button, Esc or the back gesture
// leaves.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show defaultTargetPlatform, TargetPlatform;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/car_screen.dart' show CarScreen, layoutBars;
import '../data/desk.dart' show DeskWindow;
import '../data/mesh_sensors.dart';
import '../main.dart' show desktopApp;
import '../theme.dart';
import 'mesh_sensor_page.dart' show SensePersonLines;
import 'mesh_sensors_view.dart' show SenseConeLive, SenseConeView, SensePresence, SenseRadarReadings, SenseTile, senseAgo;
import 'motion_tracker.dart' show trackerAspect;
import 'shown.dart';

/// A radar maximized: [get] it as it is now (a mesh radar by its node, the Grove's off the board),
/// [listen] what tells of a new reading, [clock] the clock its readings are on, [title] its name.
void openSenseMax(
  BuildContext context, {
  required MeshSensor? Function() get,
  required Listenable listen,
  required double Function() clock,
  required String title,
}) => Navigator.of(context).push(
  MaterialPageRoute<void>(
    fullscreenDialog: true,
    builder: (_) => SenseMaxPage(get: get, listen: listen, clock: clock, title: title),
  ),
);

/// The button that maximizes a radar's cone or tracker (beside its tab); [close]: the one that leaves.
class SenseMaxButton extends StatelessWidget {
  const SenseMaxButton(this.onTap, {super.key, this.close = false});
  final VoidCallback onTap;
  final bool close;
  @override
  Widget build(BuildContext context) {
    final car = CarScreen.I.on; // (a finger's size at arm's length)
    final b = Material(
      color: C.panel2,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(8), side: const BorderSide(color: C.line)),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        key: ValueKey(close ? 'senseMaxClose' : 'senseMax'),
        onTap: onTap,
        child: Padding(padding: EdgeInsets.all(car ? 12 : 7), child: Icon(close ? Ph.arrowsIn : Ph.arrowsOut, size: car ? 20 : 17, color: C.text)),
      ),
    );
    return desktopApp ? Tooltip(message: close ? 'Leave full screen' : 'Full screen', child: b) : b;
  }
}

class SenseMaxPage extends StatefulWidget {
  const SenseMaxPage({super.key, required this.get, required this.listen, required this.clock, required this.title});
  final MeshSensor? Function() get;
  final Listenable listen;
  final double Function() clock;
  final String title;
  @override
  State<SenseMaxPage> createState() => _SenseMaxPageState();
}

class _SenseMaxPageState extends State<SenseMaxPage> {
  Timer? _tick;

  static bool get _phone => defaultTargetPlatform == TargetPlatform.android || defaultTargetPlatform == TargetPlatform.iOS;

  @override
  void initState() {
    super.initState();
    if (_phone) SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky);
    if (desktopApp) unawaited(DeskWindow.fullScreen(true));
    // its times ("for 2 min", "last report 3 s ago") move on between readings
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    if (_phone) unawaited(layoutBars());
    if (desktopApp) unawaited(DeskWindow.fullScreen(false));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => CallbackShortcuts(
    bindings: {const SingleActivator(LogicalKeyboardKey.escape): () => Navigator.of(context).maybePop()},
    child: Focus(
      autofocus: true,
      child: Scaffold(
        resizeToAvoidBottomInset: !CarScreen.I.on, // (a car's keyboard lies over it: the box typed into keeps clear by itself)
        backgroundColor: C.bg,
        body: SafeArea(
          child: ShownBuilder(
            listenable: widget.listen,
            builder: (context, _) {
              final s = widget.get();
              if (s == null) return _gone(context);
              return LayoutBuilder(builder: (context, box) => _body(context, s, widget.clock(), box));
            },
          ),
        ),
      ),
    ),
  );

  Widget _gone(BuildContext context) => Column(
    children: [
      _bar(context, null, null),
      const Expanded(child: Center(child: Text('Not heard just now.', style: T.body))),
    ],
  );

  Widget _bar(BuildContext context, MeshSensor? s, Widget? tabs) {
    final now = widget.clock();
    final live = s != null && s.live(now);
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 8, 10, 8),
      child: Row(
        children: [
          Expanded(
            child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(widget.title, style: T.title.copyWith(fontSize: 19), maxLines: 1, softWrap: false)),
          ),
          const SizedBox(width: 8),
          if (s != null) ...[
            Tag(live ? 'LIVE' : 'QUIET ${senseAgo(now - s.last)}', color: live ? C.green : C.silk),
            const SizedBox(width: 10),
          ],
          if (tabs != null) ...[SizedBox(width: 176, child: tabs), const SizedBox(width: 10)],
          SenseMaxButton(() => Navigator.of(context).maybePop(), close: true),
        ],
      ),
    );
  }

  Widget _body(BuildContext context, MeshSensor s, double now, BoxConstraints box) {
    final cone = SenseConeLive(s, clock: widget.clock);
    // a car's low, wide screen: what it reads in the column, the view beside it as big as the room
    if (CarSplit.of(context)) {
      final side = CarSplit.sideOf(box.maxWidth);
      final w = box.maxWidth - side - 1, h = math.min(w / trackerAspect, box.maxHeight);
      return SenseConeView(
        s,
        sound: true,
        maxHeight: h,
        cone: SizedBox(width: w, height: h, child: cone),
        layout: (tabs, view) => CarSplit(
          side: [
            Row(
              children: [
                Expanded(child: Text(widget.title, style: T.row)),
                SenseMaxButton(() => Navigator.of(context).maybePop(), close: true),
              ],
            ),
            tabs,
            SenseRadarReadings(s, now: now),
            if (s.personsAt(now).isNotEmpty) Panel(padding: const EdgeInsets.fromLTRB(10, 6, 10, 6), child: SensePersonLines(s, clock: widget.clock, compact: true)),
            Text(_Readouts.reachLine(s, now), style: T.meta),
          ],
          child: Center(child: view),
        ),
      );
    }
    if (box.maxWidth < 900) {
      // a phone: everything on the screen at once, never scrolled to (the user: "you shouldn't have
      // to scroll on mobile"). The view as big as the width lets it, heart rate and breathing as tall
      // as the room left lets them; where the screen is short the two give some up (three parts to the
      // view, two to them), the rest of the readings whole under them.
      return SenseConeView(
        s,
        sound: true,
        cone: LayoutBuilder(
          builder: (context, b) => SizedBox(
            width: double.infinity,
            height: math.min(b.maxWidth / trackerAspect, b.maxHeight),
            child: cone,
          ),
        ),
        layout: (tabs, view) => Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            _bar(context, s, tabs),
            Flexible(flex: 3, child: view),
            ..._phoneReadouts(s, now, widget.clock),
          ],
        ),
      );
    }
    // a wide window: the view as big as the width lets it, most of its height, the readings in a row
    // under it
    final viewH = math.min(box.maxWidth / trackerAspect, math.max(220.0, box.maxHeight * 0.6));
    return SenseConeView(
      s,
      sound: true,
      maxHeight: viewH,
      cone: SizedBox(height: viewH, child: cone),
      layout: (tabs, view) => Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _bar(context, s, tabs),
          view,
          Expanded(child: _Readouts(s, now: now, clock: widget.clock)),
        ],
      ),
    );
  }
}

/// All it reads now, under the view on a phone, parts of the page's column so they are all on the
/// screen at once (nothing to scroll): someone there or nobody; heart rate and breathing sharing the
/// room left with the view (their last minutes filling it, no taller than a tile wants); how far, how
/// many and the light in a row; each person it places, a line each; how far it sees.
List<Widget> _phoneReadouts(MeshSensor s, double now, double Function() clock) {
  final on = s.presentAt(now);
  final ps = s.personsAt(now);
  final vr = s.vitalsRange;
  final far = on && vr != null && (s.distanceAt(now) ?? 0) > vr ? 'reads within ${vr.toStringAsFixed(1)} m' : null;
  Widget row(List<Widget> tiles) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 12),
    child: Row(crossAxisAlignment: CrossAxisAlignment.stretch, children: [for (final t in tiles) Expanded(child: t)]),
  );
  return [
    const SizedBox(height: 8),
    SensePresence(s, now: now),
    Flexible(
      flex: 2,
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxHeight: 240),
        child: row([
          SenseTile('Heart rate', on ? s.heartRate?.round().toString() : null, 'bpm', Ph.heartbeat, series: s.series('hr'), big: true, note: far, fill: true),
          SenseTile('Breathing', on ? s.breathRate?.round().toString() : null, '/min', Ph.wind, series: s.series('br'), big: true, note: far, fill: true),
        ]),
      ),
    ),
    IntrinsicHeight(
      child: row([
        SenseTile('Distance', s.distanceAt(now)?.toStringAsFixed(2), 'm', Ph.ruler, series: s.series('dist')),
        SenseTile('People', on ? '${s.people}' : '0', '', Ph.users, series: s.series('n')),
        if (s.lux != null) SenseTile('Light', '${s.lux}', 'lx', Ph.sun, series: s.series('lux')),
      ]),
    ),
    if (ps.isNotEmpty)
      Panel(
        margin: const EdgeInsets.fromLTRB(16, 4, 16, 0),
        padding: const EdgeInsets.fromLTRB(12, 6, 12, 6),
        child: SensePersonLines(s, clock: clock, compact: true),
      ),
    Padding(padding: const EdgeInsets.fromLTRB(18, 8, 16, 8), child: Text(_Readouts.reachLine(s, now), style: T.meta)),
  ];
}

/// All it reads now, under the view on a wide window: as many to a row as the width fits.
class _Readouts extends StatelessWidget {
  const _Readouts(this.s, {required this.now, required this.clock});
  final MeshSensor s;
  final double now;
  final double Function() clock;
  @override
  Widget build(BuildContext context) {
    final on = s.presentAt(now);
    final ps = s.personsAt(now);
    final vr = s.vitalsRange;
    final far = on && vr != null && (s.distanceAt(now) ?? 0) > vr ? 'reads within ${vr.toStringAsFixed(1)} m' : null;
    final big = [
      SenseTile('Heart rate', on ? s.heartRate?.round().toString() : null, 'bpm', Ph.heartbeat, series: s.series('hr'), big: true, note: far),
      SenseTile('Breathing', on ? s.breathRate?.round().toString() : null, '/min', Ph.wind, series: s.series('br'), big: true, note: far),
    ];
    final small = [
      SenseTile('Distance', s.distanceAt(now)?.toStringAsFixed(2), 'm', Ph.ruler, series: s.series('dist')),
      SenseTile('People', on ? '${s.people}' : '0', '', Ph.users, series: s.series('n')),
      if (s.lux != null) SenseTile('Light', '${s.lux}', 'lx', Ph.sun, series: s.series('lux')),
    ];
    // presence and the two big ones in a row, the small ones beside
    Widget grid(List<SenseTile> tiles, int cols) => Padding(
      padding: const EdgeInsets.symmetric(horizontal: 12),
      child: LayoutBuilder(
        builder: (context, b) {
          var n = cols;
          while (n > 1 && (b.maxWidth - 8) / n < 120) {
            n--;
          }
          final w = (b.maxWidth - 8) / n;
          return Wrap(children: [for (final t in tiles) SizedBox(width: w + 8 / n, child: t)]);
        },
      ),
    );
    final fovLine = reachLine(s, now);
    return ListView(
      padding: const EdgeInsets.only(top: 10, bottom: 16),
      children: [
        Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Expanded(flex: 2, child: SensePresence(s, now: now, big: true)),
            Expanded(flex: 3, child: grid(big, 2)),
            Expanded(flex: 3, child: grid(small, 3)),
          ],
        ),
        if (ps.isNotEmpty)
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 6, 16, 0),
            padding: const EdgeInsets.fromLTRB(12, 8, 12, 8),
            child: SensePersonLines(s, clock: clock),
          ),
        Padding(padding: const EdgeInsets.fromLTRB(18, 10, 16, 0), child: Text(fovLine, style: T.meta)),
      ],
    );
  }

  static String _m(double v) => '${v.toStringAsFixed(v % 1 == 0 ? 0 : 1)} m';

  /// How wide it sees and how far, how far it reads heart and breathing, its last report.
  static String reachLine(MeshSensor s, double now) {
    final vr = s.vitalsRange;
    return '${s.fov.round()}° · sees ${_m(s.range)}${vr != null ? ' · heart and breathing within ${_m(vr)}' : ''}'
        '${s.last > 0 ? ' · last report ${senseAgo(now - s.last)} ago' : ''}';
  }
}
