import 'dart:io';
import 'dart:isolate';
import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:pluto_usb/pluto_usb.dart';
import '../theme.dart';
import 'shown.dart';
import 'pluto_direct.dart';

const _patterns = [
  ('Sine', 'Single tone · +125 kHz'),
  ('Two tone', 'Two tones · +125 and +250 kHz'),
  ('Steps', 'Four steps · +125 to +500 kHz'),
  ('Chirp', 'Linear sweep · 0 to +1 MHz'),
  ('Square', 'Square wave · 125 kHz'),
  ('Saw', 'Sawtooth · 125 kHz'),
  ('Triangle', 'Triangle wave · 125 kHz'),
];

class PlutoBench extends StatefulWidget {
  const PlutoBench({super.key, this.worker = benchWorker});
  final Future<void> Function((SendPort, int, int, int)) worker;
  @override
  State<PlutoBench> createState() => _PlutoBenchState();
}

class _PlutoBenchState extends State<PlutoBench> with WidgetsBindingObserver {
  int pattern = 0, mhz = 915;
  bool continuous = false,
      busy = false,
      cancelled = false,
      visible = true,
      live = false;
  String status = 'Output off';
  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    visible = pageShown(context);
    if (!visible) cancelled = true;
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state != AppLifecycleState.resumed && busy) stop();
  }

  @override
  void dispose() {
    cancelled = true;
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  void stop() {
    cancelled = true;
    if (mounted && busy) setState(() => status = 'Stopping…');
  }

  Future<void> start() async {
    if (busy || !visible) return;
    if (PlutoRx.shared.active) {
      PlutoRx.shared.update(PlutoRx.shared.disconnect);
      setState(() => status = 'RX disconnected. Press transmit when ready.');
      return;
    }
    setState(() {
      busy = true;
      cancelled = false;
      status = 'Checking USB…';
    });
    final inbox = ReceivePort();
    String result = 'TX status unknown. Check Pluto power.';
    final elapsed = Stopwatch();
    try {
      final fd = Platform.isAndroid
          ? await const MethodChannel(
              'ouispy/pluto_usb',
            ).invokeMethod<int>('open')
          : -1;
      // Even after permission cancellation the worker takes ownership of the fd.
      await Isolate.spawn(
        widget.worker,
        (inbox.sendPort, fd ?? -1, pattern, mhz),
        onExit: inbox.sendPort,
        onError: inbox.sendPort,
      );
      await for (final event in inbox) {
        if (event == null) break;
        if (event is String) {
          result = event;
          break;
        }
        if (event case (SendPort channel, int count)) {
          final go =
              mounted &&
              visible &&
              !cancelled &&
              WidgetsBinding.instance.lifecycleState ==
                  AppLifecycleState.resumed &&
              (continuous || count == 0 || elapsed.elapsedMilliseconds < 250);
          channel.send(go);
          if (go && count == 0) {
            elapsed.start();
            setState(() {
              live = true;
              status = continuous ? 'Streaming' : 'Burst active';
            });
          }
        }
      }
    } catch (e) {
      result = e is PlatformException ? e.message ?? e.code : e.toString();
    } finally {
      inbox.close();
      if (mounted) {
        setState(() {
          busy = false;
          live = false;
          status = result;
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final tint = live
        ? C.hot
        : busy
        ? C.amber
        : C.accent;
    final scope = Container(
      color: C.panel,
      padding: const EdgeInsets.all(12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Dot(tint, size: 8),
              const SizedBox(width: 8),
              Expanded(
                child: Text('PLUTO TX', style: T.label.copyWith(color: tint)),
              ),
              Text('$mhz MHz', style: T.code.copyWith(color: C.text)),
            ],
          ),
          const SizedBox(height: 8),
          Expanded(child: CustomPaint(painter: _Pattern(pattern, tint))),
          const SizedBox(height: 8),
          Text(_patterns[pattern].$2, style: T.code.copyWith(color: C.text)),
          Text('Pattern preview · 4 MS/s · TX gain −60 dB', style: T.meta),
        ],
      ),
    );
    final action = ListenableBuilder(
      listenable: PlutoRx.shared,
      builder: (_, _) => Btn(
        busy
            ? 'STOP'
            : PlutoRx.shared.active
            ? 'Disconnect RX'
            : continuous
            ? 'Start continuous'
            : 'Transmit burst',
        icon: busy ? PhF.stop : Ph.waveform,
        expand: true,
        kind: BtnKind.filled,
        color: busy ? C.red : C.accent,
        onTap: busy ? stop : start,
      ),
    );
    final options = <Widget>[
      Text(status, style: T.code.copyWith(color: busy ? tint : C.soft)),
      IgnorePointer(
        ignoring: busy,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text('TEST PATTERN', style: T.silk),
            const SizedBox(height: 6),
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                for (int i = 0; i < _patterns.length; i++)
                  Btn(
                    _patterns[i].$1,
                    kind: pattern == i ? BtnKind.filled : BtnKind.ghost,
                    onTap: () => setState(() => pattern = i),
                  ),
              ],
            ),
            const SizedBox(height: 12),
            Seg<int>(
              items: const [(915, '915 MHz'), (2450, '2450 MHz')],
              value: mhz,
              onChanged: (v) => setState(() => mhz = v),
            ),
            const SizedBox(height: 8),
            Seg<bool>(
              items: const [(false, 'Burst'), (true, 'Continuous')],
              value: continuous,
              onChanged: (v) => setState(() => continuous = v),
            ),
          ],
        ),
      ),
      Text(
        continuous
            ? 'Streams until Stop or leaving TX. USB stalls can interrupt the signal.'
            : 'One short burst per press · approximately 250 ms',
        style: T.meta,
      ),
      Text(
        'Shielded bench only. Use a suitable load or attenuator. Gain is a radio setting, not measured output power.',
        style: T.meta,
      ),
    ];
    return ColoredBox(
      color: C.bg,
      child: SafeArea(
        child: Padding(
          padding: const EdgeInsets.all(10),
          child: Column(
            children: [
              Expanded(
                child: LayoutBuilder(
                  builder: (context, box) {
                    final side =
                        box.maxWidth > 540 && box.maxWidth > box.maxHeight;
                    final list = ListView(
                      children: [
                        if (!side) SizedBox(height: 180, child: scope),
                        for (final opt in options)
                          Padding(
                            padding: const EdgeInsets.only(top: 10),
                            child: opt,
                          ),
                      ],
                    );
                    return side
                        ? Row(
                            children: [
                              Expanded(child: scope),
                              const SizedBox(width: 12),
                              Expanded(child: list),
                            ],
                          )
                        : list;
                  },
                ),
              ),
              const SizedBox(height: 8),
              action,
            ],
          ),
        ),
      ),
    );
  }
}

class _Pattern extends CustomPainter {
  _Pattern(this.pattern, this.tint);
  final int pattern;
  final Color tint;
  @override
  void paint(Canvas c, Size s) {
    final pen = Paint()..color = C.silkLine;
    for (int i = 1; i < 8; i++) {
      c.drawLine(
        Offset(s.width * i / 8, 0),
        Offset(s.width * i / 8, s.height),
        pen,
      );
    }
    c.drawLine(Offset(0, s.height / 2), Offset(s.width, s.height / 2), pen);
    final path = Path();
    for (int i = 0; i <= 640; i++) {
      final t = i / 640, a = 8 * math.pi * t;
      final v = switch (pattern) {
        0 => math.cos(a),
        1 => (math.cos(a) + math.cos(2 * a)) / 2,
        2 => math.cos(a * (1 + (t * 4).floor())),
        3 => math.cos(4 * a * t),
        _ =>
          [
                for (int k = 1; k <= 7; k++)
                  if (pattern == 5 || k.isOdd)
                    math.sin(k * a) *
                        (pattern == 6
                            ? (k % 4 == 1 ? 1 : -1) / (k * k)
                            : 1 / k),
              ].reduce((a, b) => a + b) /
              2.6,
      };
      final x = t * s.width, y = s.height * (.5 - .42 * v);
      if (i == 0) {
        path.moveTo(x, y);
      } else {
        path.lineTo(x, y);
      }
    }
    c.drawPath(
      path,
      pen
        ..color = tint
        ..strokeWidth = 1.65
        ..style = PaintingStyle.stroke,
    );
  }

  @override
  bool shouldRepaint(_Pattern old) =>
      old.pattern != pattern || old.tint != tint;
}
