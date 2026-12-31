// USB RX stays local. Only display peaks go to Recon or the selected S3 bridge.
import 'dart:convert';
import '../data/blue_modes.dart';
import '../data/pluto_display.dart';
import '../data/pluto_air.dart';
import '../data/pluto_bands.dart';
import '../data/pluto_audio.dart';
import 'dart:async';
import '../data/sdr.dart' show SdrRow;
import 'sdr_view.dart' show SdrRowImages, sdrBg;
import 'dart:io';
import 'dart:isolate';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart';
import 'package:pluto_usb/pluto_usb.dart';

import '../theme.dart';
import 'shown.dart';
import 'air_map.dart';
import 'traffic_roster.dart';

bool get directPlutoSupported =>
    Platform.isAndroid || Platform.isMacOS || Platform.isLinux;

class PlutoDirect extends StatefulWidget {
  const PlutoDirect({super.key, this.board});
  final Board? board;
  @override
  State<PlutoDirect> createState() => _PlutoDirectState();
}

class _PlutoDirectState extends State<PlutoDirect> with WidgetsBindingObserver {
  final images = SdrRowImages();
  final portal = OverlayPortalController();
  late final rx = widget.board == null ? PlutoRx.shared : PlutoRx(widget.board);
  @override
  void initState() {
    super.initState();
    rx.addListener(refresh);
  }

  void refresh() {
    if (mounted) setState(() {});
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    if (!pageShown(context)) rx.leavePanel();
  }

  @override
  void dispose() {
    images.dispose();
    rx.removeListener(refresh);
    if (widget.board != null) {
      rx.stop();
    } else {
      rx.leavePanel();
    }
    if (widget.board != null) rx.mhz.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => PopScope(
    canPop: !portal.isShowing,
    onPopInvokedWithResult: (didPop, result) {
      if (!didPop && portal.isShowing) setState(portal.hide);
    },
    child: OverlayPortal(
      controller: portal,
      overlayChildBuilder: (ctx) => Positioned.fill(
        child: Material(
          color: C.bg,
          child: SafeArea(
            child: rx.panel(ctx, () => setState(portal.hide), true, images),
          ),
        ),
      ),
      child: rx.panel(context, () => setState(portal.show), false, images),
    ),
  );
}

class PlutoRx extends ChangeNotifier with WidgetsBindingObserver {
  PlutoRx(this.board);
  static final shared = PlutoRx(null);
  final Board? board;
  int layout = 0;
  void update(VoidCallback fn) {
    fn();
    notifyListeners();
  }

  final mhz = TextEditingController(text: '100.000');
  int hz = 100000000, rate = 10000000, gain = -1, bins = 1024;
  final history = <SdrRow>[];
  // Keep each USB burst once. C5 and Pluto share the same noise-relative
  // waterfall palette and image cache. Each plot owns its GPU resources.
  void remember(Uint8List row) {
    final counts = List<int>.filled(256, 0);
    for (final v in row) {
      counts[v]++;
    }
    int median = 0, total = 0;
    while (median < 255 && (total += counts[median]) < row.length ~/ 2) {
      median++;
    }
    history.insert(
      0,
      SdrRow(
        row,
        clock.elapsedMilliseconds / 1000,
        aircraft ? 1090 : hz ~/ 1000000,
        aircraft ? 4000000 : rate,
        median,
      ),
    );
    if (history.length > 120) history.removeLast();
  }

  final marks = <int>{};
  Future<void> copySpectrum(BuildContext context) async {
    final frame = data;
    if (frame == null) return;
    final csv = StringBuffer('frequency_hz,dbfs\n');
    for (int i = 0; i < frame.bins.length; i++) {
      final f =
          frame.meta[0] +
          (frame.meta[1] * (i / frame.bins.length - .5)).round();
      csv.writeln('$f,${(frame.bins[i] - 240) / 2}');
    }
    await Clipboard.setData(ClipboardData(text: csv.toString()));
    if (context.mounted) {
      ScaffoldMessenger.of(
        context,
      ).showSnackBar(const SnackBar(content: Text('Spectrum copied as CSV')));
    }
  }

  Uint8List? peak;
  bool hold = false, frozen = false, connecting = false;
  String? error;
  Spectrum? data;
  Timer? timer;
  SendPort? worker;
  bool sending = false, aircraft = false;
  int generation = 0, samples = 0;
  AirTraffic traffic = AirTraffic();
  final audio = PlutoAudio();
  int audioMode = 0;
  void listen(int mode) {
    audio.stop();
    audioMode = mode;
    clear();
    frozen = false;
    error = null;
  }

  Object get request => aircraft
      ? (gain: gain, generation: generation)
      : audioMode == 0
      ? tuning
      : (tuning: tuning, mode: audioMode);
  void changeMode(bool air) {
    if (aircraft == air) return;
    update(() {
      if (!air && !AirFeed.I.online) AirFeed.I.end();
      _panHz = null;
      listen(0);
      aircraft = air;
      generation++;
      clear();
      frozen = false;
      traffic = AirTraffic();
      samples = 0;
    });
  }

  // A configured Cardputer sends the active spectrum automatically. Other
  // hosts, and background ADS-B reception, still require explicit sharing.
  static Future<String> _bridgeId() async {
    final home = Platform.environment['HOME'];
    if (!Platform.isLinux || home == null) return '';
    try {
      final config = await File(
        '$home/.config/recon-bridge.env',
      ).readAsString();
      final id = RegExp(
        r'(?:s3-|unit_)([A-Fa-f0-9:]{12,17})(?:-|$)',
      ).firstMatch(config.trim())?.group(1)?.replaceAll(':', '').toUpperCase();
      if (id != null && id.length == 12) return id.substring(6);
    } on FileSystemException {
      // An ordinary Linux host has no bridge service.
    }
    return '';
  }

  String bridgeId = '', bridgeStatus = '';
  bool? shareOverride;
  bool _bridge(Board b) =>
      b.local && b.family == BoardFamily.ouispy && b.fwKind == ouispyBlueKind;
  bool _sharing(Board b) =>
      shareOverride ??
      (_bridge(b) && !aircraft && bridgeId.isNotEmpty && bridgeId == b.nodeId);

  Future<String> _status() async {
    final dir = Platform.environment['XDG_RUNTIME_DIR'];
    if (dir == null) return 'S3 USB · peaks only';
    try {
      final status = jsonDecode(
        await File('$dir/recon-bridge/status.json').readAsString(),
      );
      final age =
          DateTime.now().millisecondsSinceEpoch ~/ 1000 -
          (status['updated'] as int);
      if (age < 0 || age > 3 || status['linked'] != true) {
        return 'Waiting for Recon';
      }
      if (status['plot_queued'] == true) return 'LR · peaks queued';
      if (status['plot_error'] == 'offline') return 'Waiting for Recon';
      return 'Waiting for S3 spectrum support';
    } catch (_) {
      return 'Check the S3 bridge service';
    }
  }

  final clock = Stopwatch()..start();
  int nextFrame = 0;
  Future<void> forward(Spectrum frame) async {
    if (sending || clock.elapsedMilliseconds < nextFrame) return;
    final board = this.board ?? Board.I;
    final viaBridge = _bridge(board);
    final share = _sharing(board);
    if (!board.local ||
        (viaBridge ? !share : board.family != BoardFamily.recon)) {
      return;
    }
    nextFrame = clock.elapsedMilliseconds + (viaBridge ? 510 : 200);
    sending = true;
    final session = epoch;
    try {
      if (viaBridge) {
        final ok = await board.sendQuiet(
          plutoBridgeLine(frame.meta, frame.bins),
        );
        final status = ok ? await _status() : 'Waiting for USB';
        if (session == epoch) bridgeStatus = status;
      } else {
        final line = plutoDisplayLine(frame.meta, frame.bins);
        await board.sendQuiet(
          share ? line.replaceFirst('plutoview ', 'plutomesh ') : line,
        );
      }
    } catch (_) {
      // A lost display link must never interrupt local USB reception.
    } finally {
      sending = false;
    }
  }

  int epoch = 0;
  Tuning get tuning => (hz: hz, rate: rate, gain: gain, bins: bins);
  bool get active => connecting || worker != null;
  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.paused && active) update(stop);
  }

  bool autoAircraft = false;
  void disconnect() {
    autoAircraft = false;
    stop();
  }

  // Leaving manual spectrum tuning returns the same USB worker to 1090 MHz.
  void leavePanel() {
    if (aircraft || !active) return;
    if (!autoAircraft) {
      stop();
      return;
    }
    final session = epoch;
    scheduleMicrotask(() {
      if (active && autoAircraft && epoch == session && !aircraft) {
        changeMode(true);
      }
    });
  }

  void stop() {
    audio.stop();
    _panHz = null;
    clear();
    WidgetsBinding.instance.removeObserver(this);
    if (aircraft && !AirFeed.I.online) AirFeed.I.end();
    ++epoch;
    shareOverride = null;
    bridgeStatus = '';
    samples = 0;
    traffic = AirTraffic();
    timer?.cancel();
    worker?.send(null);
    worker = null;
    connecting = false;
  }

  void clear() {
    history.clear();
    peak = null;
    data = null;
  }

  double? _panHz;
  int minHz = 70000000, maxHz = 6000000000;
  void pan(double dx, double width, double span) {
    if (width <= 0 || dx == 0) return;
    if (aircraft) {
      // The first horizontal scrub leaves the fixed 1090 MHz decoder.
      // Keep the gesture anchored at its displayed center and span.
      changeMode(false);
      rate = 4000000;
      _panHz = 1090000000;
    }
    // A second drag can arrive before USB has returned the first tuning.
    final start = _panHz ?? hz.toDouble();
    _panHz = (start - dx * span * 1e6 / width).clamp(
      minHz.toDouble(),
      maxHz.toDouble(),
    );
    // The USB worker always takes the newest request when it is ready.
    tune(_panHz!.round(), sliding: true);
  }

  void finishPan() {
    if (_panHz == null) return;
    update(() {
      _panHz = null;
    });
  }

  void tune(int next, {bool sliding = false}) {
    if (aircraft) return;
    final value = next.clamp(minHz, maxHz);
    update(() {
      if (!sliding) _panHz = null;
      frozen = false;
      hz = value;
      mhz.text = (hz / 1e6)
          .toStringAsFixed(6)
          .replaceFirst(RegExp(r'0+$'), '')
          .replaceFirst(RegExp(r'\.$'), '');
      if (!sliding || !active) clear();
    });
  }

  Future<void> start() async {
    if (active) return;
    WidgetsBinding.instance.addObserver(this);
    final id = ++epoch;
    update(() {
      connecting = true;
      error = null;
      frozen = false;
      clear();
    });
    final inbox = ReceivePort();
    SendPort? port;
    try {
      bridgeId = await _bridgeId();
      await AirFeed.I.load();
      if (id != epoch) return;
      final fd = Platform.isAndroid
          ? await const MethodChannel(
              'ouispy/pluto_usb',
            ).invokeMethod<int>('open')
          : -1;
      await Isolate.spawn(
        plutoWorker,
        (inbox.sendPort, fd ?? -1),
        onExit: inbox.sendPort,
        onError: inbox.sendPort,
      );
      await for (final message in inbox) {
        if (message == null) break;
        if (message is SendPort) port = message;
        if (id != epoch) {
          port?.send(null);
          break;
        }
        if (message is SendPort) {
          worker = message;
          continue;
        }
        if (message == true) {
          update(() {
            connecting = false;
          });
          port?.send(request);
        } else if (message is AirBatch) {
          if (aircraft && request == message.request) {
            final plot = (
              bins: message.plot,
              meta: <int>[1090000000, 4000000, 0, 0, 4000000],
              requested: tuning,
            );
            unawaited(forward(plot));
            update(() {
              traffic.ingest(message.messages, clock.elapsedMilliseconds);
              AirFeed.I.publish(traffic, clock.elapsedMilliseconds);
              samples += message.samples;
              data = plot;
              remember(message.plot);
            });
          }
          port?.send(request);
        } else if (message is AudioBatch) {
          port?.send(request);
          if (message.request != request) continue;
          unawaited(
            audio.feed(message.pcm).catchError((Object e) {
              if (id == epoch && audioMode != 0)
                update(() {
                  listen(0);
                  error = 'Audio output unavailable: $e';
                });
            }),
          );
          if (!frozen) {
            final frame = message.plot;
            unawaited(forward(frame));
            update(() {
              if (data?.meta[0] != frame.meta[0]) clear();
              minHz = frame.meta[2];
              maxHz = frame.meta[3];
              data = frame;
              remember(frame.bins);
              peak ??= Uint8List(frame.bins.length);
              for (int i = 0; i < frame.bins.length; i++) {
                peak![i] = math.max(peak![i], frame.bins[i]);
              }
            });
          }
        } else if (message is Spectrum) {
          if (audioMode == 0 &&
              !aircraft &&
              !frozen &&
              message.requested == tuning) {
            unawaited(forward(message));
            update(() {
              if (data?.meta[0] != message.meta[0] ||
                  data?.meta[1] != message.meta[1]) {
                clear();
              }
              minHz = message.meta[2];
              maxHz = message.meta[3];
              data = message;
              remember(message.bins);

              peak ??= Uint8List(bins);
              for (int i = 0; i < bins; i++) {
                peak![i] = math.max(peak![i], message.bins[i]);
              }
            });
          }
          timer = Timer(const Duration(milliseconds: 65), () {
            if (epoch == id) port?.send(request);
          });
        } else {
          throw StateError(message.toString());
        }
      }
    } catch (e) {
      if (id == epoch) {
        error = e is PlatformException
            ? e.message
            : e.toString().replaceAll('Bad state: ', '');
      }
    } finally {
      port?.send(null);
      inbox.close();
      if (id == epoch) update(stop);
    }
  }

  Widget panel(
    BuildContext context,
    VoidCallback expand,
    bool full,
    SdrRowImages images,
  ) {
    final m = data?.meta;
    final moving =
        !aircraft &&
        (_panHz != null || (data != null && data!.requested.hz != hz));
    final center = aircraft ? 1090.0 : (moving ? hz : m?[0] ?? hz) / 1e6,
        span = aircraft
            ? 4.0
            : audioMode != 0
            ? 2.4
            : (m?[1] ?? rate) / 1e6;
    final level = moving ? null : data?.bins;
    int strongest = 0;
    if (level != null) {
      for (int i = 1; i < level.length; i++) {
        if (level[i] > level[strongest]) strongest = i;
      }
    }
    final status = connecting
        ? 'OPENING'
        : !active
        ? 'USB OFF'
        : frozen
        ? 'FROZEN'
        : level == null
        ? 'TUNING'
        : 'LIVE';
    final tint = connecting || frozen
        ? C.amber
        : active
        ? C.accent
        : C.muted;
    final peakHz = level == null
        ? null
        : ((center + span * (strongest / level.length - .5)) * 1e6).round();
    Widget tool(
      String label,
      IconData icon,
      bool selected,
      VoidCallback? press,
    ) => Semantics(
      selected: selected,
      child: IconButton(
        tooltip: label,
        onPressed: press,
        style: IconButton.styleFrom(
          backgroundColor: selected ? C.accent.withValues(alpha: .14) : null,
          foregroundColor: selected ? C.accent : C.soft,
          shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(4)),
        ),
        icon: Icon(icon, size: 21),
      ),
    );
    final capture = <Widget>[
      tool(
        frozen ? 'Resume' : 'Freeze',
        frozen ? Ph.play : Ph.pause,
        frozen,
        active ? () => update(() => frozen = !frozen) : null,
      ),
      tool(
        hold ? 'Clear hold' : 'Peak hold',
        Ph.chartLine,
        hold,
        () => update(() {
          hold = !hold;
          peak = null;
        }),
      ),
    ];
    Widget scope({bool compact = false}) => Container(
      key: const ValueKey('pluto-scope'),
      decoration: BoxDecoration(
        color: sdrBg,
        borderRadius: BorderRadius.circular(4),
        border: Border.all(
          color: active ? tint.withValues(alpha: .65) : C.silkLine,
        ),
      ),
      clipBehavior: Clip.antiAlias,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          ColoredBox(
            color: C.panel,
            child: Padding(
              padding: const EdgeInsets.only(left: 10),
              child: Row(
                children: [
                  Expanded(
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              Dot(tint, size: 7),
                              const SizedBox(width: 6),
                              Text(
                                'PLUTO NANO',
                                style: T.silk.copyWith(color: C.soft),
                              ),
                              const SizedBox(width: 8),
                              Text(status, style: T.silk.copyWith(color: tint)),
                            ],
                          ),
                          Text(
                            '${center.toStringAsFixed(3)} MHz',
                            style: T.code.copyWith(
                              color: C.text,
                              fontSize: 18,
                              fontWeight: FontWeight.w600,
                            ),
                          ),
                        ],
                      ),
                    ),
                  ),
                  if (compact || MediaQuery.sizeOf(context).width < 600)
                    tool(
                      connecting
                          ? 'Cancel'
                          : active
                          ? 'Disconnect'
                          : 'Connect',
                      Ph.plugsConnected,
                      active,
                      active ? () => update(disconnect) : start,
                    )
                  else
                    Btn(
                      connecting
                          ? 'Cancel'
                          : active
                          ? 'Disconnect'
                          : 'Connect',
                      kind: active ? BtnKind.ghost : BtnKind.filled,
                      onTap: active ? () => update(disconnect) : start,
                    ),
                  tool(
                    full ? 'Restore' : 'Maximize',
                    full ? Ph.arrowsIn : Ph.arrowsOut,
                    false,
                    expand,
                  ),
                ],
              ),
            ),
          ),
          LayoutBuilder(
            builder: (context, box) => GestureDetector(
              dragStartBehavior: DragStartBehavior.down,
              onHorizontalDragUpdate: (e) =>
                  pan(e.delta.dx, box.maxWidth, span),
              onHorizontalDragEnd: (_) => finishPan(),
              onHorizontalDragCancel: finishPan,
              child: _BandRuler(center, span, aircraft ? null : tune),
            ),
          ),
          Expanded(
            child: LayoutBuilder(
              builder: (context, box) => MediaQuery(
                data: MediaQuery.of(context).copyWith(
                  gestureSettings: const DeviceGestureSettings(touchSlop: 4),
                ),
                child: GestureDetector(
                  key: const ValueKey('pluto-hud'),
                  behavior: HitTestBehavior.opaque,
                  dragStartBehavior: DragStartBehavior.down,
                  onHorizontalDragUpdate: (e) =>
                      pan(e.delta.dx, box.maxWidth, span),
                  onHorizontalDragEnd: (_) => finishPan(),
                  onHorizontalDragCancel: finishPan,
                  onTapUp: aircraft
                      ? null
                      : (e) => tune(
                          ((center +
                                      (e.localPosition.dx / box.maxWidth - .5) *
                                          span) *
                                  1e6)
                              .round(),
                        ),
                  child: RepaintBoundary(
                    child: CustomPaint(
                      painter: _SpectrumPaint(
                        history,
                        hold ? peak : null,
                        C.accent,
                        layout,
                        images,
                        moving && m != null ? (m[0] / 1e6 - center) / span : 0,
                        connecting
                            ? 'Opening USB…'
                            : active
                            ? 'Waiting for samples'
                            : 'Connect Pluto to receive',
                      ),
                    ),
                  ),
                ),
              ),
            ),
          ),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 3),
            child: Row(
              mainAxisAlignment: MainAxisAlignment.spaceBetween,
              children: [
                for (final x in [center - span / 2, center, center + span / 2])
                  Text(
                    x.toStringAsFixed(2),
                    style: T.code.copyWith(
                      color: x == center ? C.accent : C.soft,
                      fontSize: 11,
                    ),
                  ),
              ],
            ),
          ),
          ColoredBox(
            color: C.panel,
            child: Row(
              children: [
                Expanded(
                  child: TextButton(
                    key: const ValueKey('pluto-mode'),
                    onPressed: () => changeMode(!aircraft),
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Icon(
                            aircraft ? Ph.waveform : Ph.airplaneTilt,
                            size: 18,
                          ),
                          const SizedBox(width: 5),
                          Text(
                            aircraft ? 'SPECTRUM' : 'ADS-B',
                            style: T.silk.copyWith(color: C.accent),
                          ),
                        ],
                      ),
                    ),
                  ),
                ),
                if (!aircraft && !compact) ...capture,
                for (final (i, label, icon) in [
                  (0, 'Split', Ph.rows),
                  (1, 'Trace only', Ph.waveform),
                  (2, 'Waterfall only', Ph.waves),
                ])
                  tool(
                    label,
                    icon,
                    layout == i,
                    () => update(() => layout = i),
                  ),
              ],
            ),
          ),
        ],
      ),
    );
    final compactActions = Row(
      mainAxisAlignment: MainAxisAlignment.spaceEvenly,
      children: capture,
    );
    if (full) return scope();
    final controls = <Widget>[
      if (error != null)
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 6),
          child: Text(error!, style: T.meta.copyWith(color: C.hot)),
        ),
      if (!aircraft) ...[
        const SizedBox(height: 8),
        Text('RECEIVE AUDIO', style: T.silk),
        Seg<int>(
          items: const [(0, 'Off'), (1, 'FM audio'), (2, 'NOAA')],
          value: audioMode,
          onChanged: (v) => update(() {
            listen(v);
            if (v == 2 && (hz < 162400000 || hz > 162550000)) tune(162475000);
            if (v == 1 && (hz < 87500000 || hz > 108000000)) tune(99900000);
          }),
        ),
        if (audioMode != 0)
          Text('Mono · 2.4 MS/s · USB host audio', style: T.meta),
        if (audioMode == 2)
          Wrap(
            spacing: 6,
            children: [
              for (int k = 0; k < 7; k++)
                ActionChip(
                  label: Text((162.4 + k * .025).toStringAsFixed(3)),
                  onPressed: () => tune(162400000 + k * 25000),
                ),
            ],
          ),
      ],
      if (aircraft) ...[
        const SizedBox(height: 10),
        _AirPanel(traffic, clock.elapsedMilliseconds, samples, active),
      ] else ...[
        LayoutBuilder(
          builder: (ctx, box) {
            final small = box.maxWidth < 260;
            Widget step(int direction) => IconButton(
              tooltip: direction < 0 ? 'Tune down' : 'Tune up',
              onPressed: () => tune(
                hz +
                    direction *
                        (audioMode == 2
                            ? 25000
                            : audioMode == 1
                            ? 100000
                            : rate ~/ 4),
              ),
              icon: Icon(direction < 0 ? Icons.remove : Icons.add),
            );
            final field = TextField(
              controller: mhz,
              keyboardType: const TextInputType.numberWithOptions(
                decimal: true,
              ),
              style: T.code.copyWith(color: C.text, fontSize: 15),
              decoration: InputDecoration(
                isDense: true,
                contentPadding: const EdgeInsets.symmetric(
                  horizontal: 8,
                  vertical: 14,
                ),
                labelText: 'Center MHz',
                suffixIcon: IconButton(
                  tooltip: 'Apply frequency',
                  onPressed: applyFrequency,
                  icon: const Icon(Icons.check),
                ),
              ),
              onSubmitted: (_) => applyFrequency(),
            );
            return Padding(
              padding: const EdgeInsets.only(top: 8),
              child: small
                  ? Column(
                      children: [
                        field,
                        Row(
                          mainAxisAlignment: MainAxisAlignment.spaceAround,
                          children: [
                            step(-1),
                            Text(
                              audioMode == 2
                                  ? '±25 kHz'
                                  : audioMode == 1
                                  ? '±100 kHz'
                                  : '±${span / 4} MHz',
                              style: T.code,
                            ),
                            step(1),
                          ],
                        ),
                      ],
                    )
                  : Row(
                      children: [
                        step(-1),
                        Expanded(child: field),
                        step(1),
                      ],
                    ),
            );
          },
        ),
        const SizedBox(height: 8),
        LayoutBuilder(
          builder: (ctx, box) {
            const bands = [
              ('FM', 100, 20),
              ('AIR', 127, 20),
              ('WX', 162.475, 3),
              ('UHF', 433.92, 3),
              ('868', 868, 5),
              ('915', 915, 20),
              ('L BAND', 1575.42, 5),
              ('2.4 GHz', 2437, 40),
              ('5.8 GHz', 5800, 56),
            ];
            final inCar = CarSide.of(ctx);
            Widget band(String label, double mhz, int ms) {
              final frequency = (mhz * 1e6).round();
              final selected = hz == frequency;
              return Semantics(
                button: true,
                selected: selected,
                child: Material(
                  color: selected
                      ? Color.alphaBlend(C.accent.withValues(alpha: .13), C.bg)
                      : C.panel,
                  shape: RoundedRectangleBorder(
                    borderRadius: BorderRadius.circular(4),
                    side: BorderSide(color: selected ? C.accent : C.silkLine),
                  ),
                  child: InkWell(
                    onTap: () {
                      rate = ms * 1000000;
                      tune(frequency);
                    },
                    child: SizedBox(
                      height: inCar ? 44 : 40,
                      width: inCar ? (box.maxWidth - 10) / 3 : null,
                      child: Padding(
                        padding: EdgeInsets.symmetric(
                          horizontal: inCar ? 4 : 12,
                        ),
                        child: Center(
                          child: FittedBox(
                            fit: BoxFit.scaleDown,
                            child: Text(
                              label,
                              style: T.code.copyWith(
                                fontWeight: FontWeight.w600,
                                color: selected ? C.accent : C.soft,
                              ),
                            ),
                          ),
                        ),
                      ),
                    ),
                  ),
                ),
              );
            }

            final buttons = [
              for (final (label, mhz, ms) in bands)
                band(label, mhz.toDouble(), ms),
            ];
            if (inCar) {
              return Wrap(spacing: 5, runSpacing: 5, children: buttons);
            }
            return SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              child: Row(
                children: [
                  for (final b in buttons)
                    Padding(padding: const EdgeInsets.only(right: 6), child: b),
                ],
              ),
            );
          },
        ),
        if (marks.isNotEmpty)
          SingleChildScrollView(
            scrollDirection: Axis.horizontal,
            child: Row(
              children: [
                for (final mark in marks)
                  Padding(
                    padding: const EdgeInsets.only(right: 6),
                    child: InputChip(
                      label: Text('${mark / 1e6} MHz'),
                      onPressed: () => tune(mark),
                      onDeleted: () => update(() => marks.remove(mark)),
                    ),
                  ),
              ],
            ),
          ),
        if (level != null && peakHz != null) ...[
          _SignalMeter(level, strongest),
          Text(
            'Peak ${(peakHz / 1e6).toStringAsFixed(4)} MHz · ${((level[strongest] - 240) / 2).toStringAsFixed(1)} dBFS',
            style: T.code.copyWith(color: C.text),
          ),
        ],
        const SizedBox(height: 8),
        Wrap(
          spacing: 6,
          runSpacing: 6,
          children: [
            Btn(
              marks.contains(hz) ? 'Unmark' : 'Mark',
              kind: BtnKind.ghost,
              icon: Ph.bookmark,
              onTap: () => update(() {
                if (!marks.add(hz)) marks.remove(hz);
              }),
            ),
            if (peakHz != null)
              Btn('Tune peak', kind: BtnKind.ghost, onTap: () => tune(peakHz)),
            if (level != null)
              Btn(
                'Copy CSV',
                kind: BtnKind.ghost,
                onTap: () => copySpectrum(context),
              ),
          ],
        ),
        const SizedBox(height: 14),
        if (audioMode == 0) ...[
          Text('SAMPLE RATE · MS/s', style: T.silk),
          Seg<int>(
            items: [
              for (final n in [3, 5, 10, 20, 40, 56]) (n, '$n'),
            ],
            value: rate ~/ 1000000,
            onChanged: (v) => update(() {
              rate = v * 1000000;
              clear();
            }),
          ),
        ],
      ],
      const SizedBox(height: 12),
      Text('GAIN · dB', style: T.silk),
      Seg<int>(
        items: const [
          (-1, 'AGC'),
          (0, '0'),
          (15, '15'),
          (30, '30'),
          (45, '45'),
          (60, '60'),
        ],
        value: gain,
        onChanged: (v) => update(() {
          gain = v;
          clear();
        }),
      ),
      const SizedBox(height: 12),
      if (!aircraft && audioMode == 0) ...[
        Text('FFT · BINS', style: T.silk),
        Seg<int>(
          items: [
            for (final n in [256, 512, 1024, 2048]) (n, '$n'),
          ],
          value: bins,
          onChanged: (v) => update(() {
            bins = v;
            clear();
          }),
        ),
      ],
      if (active)
        SwitchListTile.adaptive(
          dense: true,
          contentPadding: EdgeInsets.zero,
          title: Text('Share spectrum with mesh', style: T.meta),
          subtitle: _sharing(board ?? Board.I)
              ? Text(
                  _bridge(board ?? Board.I)
                      ? (bridgeStatus.isEmpty
                            ? 'S3 bridge · peaks only'
                            : bridgeStatus)
                      : ((board ?? Board.I).family == BoardFamily.recon
                            ? 'Via linked Recon · peak levels only'
                            : 'Waiting for USB board'),
                  style: T.meta,
                )
              : null,
          value: _sharing(board ?? Board.I),
          onChanged: (v) => update(() {
            shareOverride = v;
            bridgeStatus = '';
          }),
        ),
      if (m != null && !aircraft)
        Text(
          'RX ${m[2] ~/ 1000000}–${m[3] ~/ 1000000} MHz · Gain ${m[5]} to ${m[6]} dB · ${(m[4] / 1e6).toStringAsFixed(1)} MHz filter',
          style: T.meta,
        ),
    ];
    return LayoutBuilder(
      builder: (context, box) {
        final car = CarSplit.of(context);
        if (car && box.maxWidth >= 460) {
          final width = (box.maxWidth * .36).clamp(226.0, 314.0);
          final compact = box.maxWidth - width < 345;
          return CarSplit(
            sideW: width,
            side: [if (compact && !aircraft) compactActions, ...controls],
            child: Padding(
              padding: const EdgeInsets.all(6),
              child: scope(compact: compact),
            ),
          );
        }
        if (box.maxWidth >= 860 && box.maxHeight >= 280) {
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Expanded(
                child: Padding(
                  padding: const EdgeInsets.all(10),
                  child: scope(),
                ),
              ),
              SizedBox(
                width: 320,
                child: ListView(
                  padding: const EdgeInsets.all(10),
                  children: controls,
                ),
              ),
            ],
          );
        }
        return ListView(
          padding: const EdgeInsets.fromLTRB(12, 8, 12, 20),
          children: [
            SizedBox(
              height: (box.maxHeight * .67).clamp(236.0, 475.0),
              child: scope(compact: box.maxWidth < 340),
            ),
            if (box.maxWidth < 340 && !aircraft) compactActions,
            ...controls,
          ],
        );
      },
    );
  }

  void applyFrequency() {
    final v = double.tryParse(mhz.text.trim());
    if (v == null || !v.isFinite || v < 1 || v > 6000) {
      update(() => error = 'Enter a center frequency between 1 and 6000 MHz.');
      return;
    }
    error = null;
    tune((v * 1e6).round());
  }
}

class _SpectrumPaint extends CustomPainter {
  _SpectrumPaint(
    this.rows,
    this.peak,
    this.color,
    this.layout,
    this.images,
    this.shift,
    this.prompt,
  );
  final List<SdrRow> rows;
  final Uint8List? peak;
  final Color color;
  final int layout;
  final SdrRowImages images;
  final double shift;
  final String prompt;

  @override
  void paint(Canvas canvas, Size size) {
    if (size.isEmpty) return;
    final w = size.width, h = size.height;
    final traceH = layout == 2
        ? 0.0
        : layout == 1
        ? h
        : h * .52;
    final paint = Paint()..color = C.silkLine;
    void label(String text, double x, double y, {bool centered = false}) {
      final tp = TextPainter(
        text: TextSpan(
          text: text,
          style: T.code.copyWith(color: C.soft, fontSize: 11),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      tp.paint(
        canvas,
        Offset(centered ? x - tp.width / 2 : x, y - tp.height / 2),
      );
      tp.dispose();
    }

    canvas.save();
    canvas.clipRect(Offset.zero & size);
    for (int i = 1; i < 8; i++) {
      final x = w * i / 8;
      canvas.drawLine(
        Offset(x, 0),
        Offset(x, rows.isEmpty ? h : traceH),
        paint,
      );
    }
    if (traceH > 0) {
      final ticks = traceH >= 168 ? 6 : 3;
      for (int i = 0; i < ticks; i++) {
        final y = i * traceH / ticks;
        canvas.drawLine(Offset(0, y), Offset(w, y), paint);
        if (traceH >= 86) {
          label(i == 0 ? 'dBFS' : '−${120 * i ~/ ticks}', 5, y + 9);
        }
      }
    }
    if (rows.isEmpty) {
      label(prompt, w / 2, h / 2, centered: true);
      canvas.restore();
      return;
    }
    void trace(Uint8List bins, Color ink, {bool fill = false}) {
      final path = Path();
      for (int i = 0; i < bins.length; i++) {
        final x = i * w / bins.length,
            y = traceH * (1 - bins[i] / 240).clamp(0.0, 1.0);
        if (i == 0) {
          path.moveTo(x, y);
        } else {
          path.lineTo(x, y);
        }
      }
      if (fill) {
        final area = Path.from(path)
          ..lineTo(w, traceH)
          ..lineTo(0, traceH)
          ..close();
        canvas.drawPath(
          area,
          Paint()
            ..shader = LinearGradient(
              begin: Alignment.topCenter,
              end: Alignment.bottomCenter,
              colors: [ink.withValues(alpha: .36), ink.withValues(alpha: .02)],
            ).createShader(Rect.fromLTWH(0, 0, w, traceH)),
        );
      }
      canvas.drawPath(
        path,
        Paint()
          ..color = ink
          ..style = PaintingStyle.stroke
          ..strokeWidth = 1.4,
      );
    }

    canvas.save();
    canvas.translate(w * shift, 0);
    if (traceH > 0) {
      if (peak != null) trace(peak!, C.hot);
      trace(rows.first.d, color, fill: true);
    }
    if (layout != 1) {
      images.keep(rows);
      final step = (h - traceH) / 120,
          brush = Paint()..filterQuality = FilterQuality.none;
      for (int i = 0; i < rows.length; i++) {
        final image = images.of(rows[i]);
        if (image == null) continue;
        canvas.drawImageRect(
          image,
          Rect.fromLTWH(0, 0, image.width.toDouble(), 1),
          Rect.fromLTWH(0, traceH + i * step, w, step + .15),
          brush,
        );
      }
    }
    canvas.restore();
    paint.color = color.withValues(alpha: .6);
    canvas.drawLine(Offset(w / 2, 0), Offset(w / 2, h), paint);
    canvas.restore();
  }

  @override
  bool shouldRepaint(_SpectrumPaint old) => true;
}

class _SignalMeter extends StatelessWidget {
  const _SignalMeter(this.bins, this.peak);
  final Uint8List bins;
  final int peak;
  @override
  Widget build(BuildContext context) {
    final counts = List<int>.filled(256, 0);
    for (final v in bins) {
      counts[v]++;
    }
    int mid = 0, total = 0;
    while (mid < 255 && (total += counts[mid]) < bins.length ~/ 2) {
      mid++;
    }
    final delta = (bins[peak] - mid) / 2;
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 10),
      child: Column(
        children: [
          Row(
            mainAxisAlignment: MainAxisAlignment.spaceBetween,
            children: [
              Text(
                'Floor ${((mid - 240) / 2).toStringAsFixed(1)} dBFS',
                style: T.meta,
              ),
              Text(
                'Peak +${delta.toStringAsFixed(1)} dB',
                style: T.meta.copyWith(color: C.accent),
              ),
            ],
          ),
          const SizedBox(height: 6),
          LinearProgressIndicator(
            value: (delta / 80).clamp(0.0, 1.0),
            color: C.accent,
            backgroundColor: C.silkLine,
            minHeight: 4,
          ),
        ],
      ),
    );
  }
}

class _AirPanel extends StatefulWidget {
  const _AirPanel(this.air, this.now, this.samples, this.active);
  final AirTraffic air;
  final int now, samples;
  final bool active;
  @override
  State<_AirPanel> createState() => _AirPanelState();
}

class _AirPanelState extends State<_AirPanel> {
  final _order = <String>{};
  String? open;
  @override
  Widget build(BuildContext context) {
    final air = widget.air;
    final ids = air.contacts.keys;
    _order.removeWhere((id) => !air.contacts.containsKey(id));
    _order.addAll(ids);
    final planes = [for (final id in _order) air.contacts[id]!];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Icon(Icons.flight_takeoff_rounded, color: C.accent, size: 20),
            const SizedBox(width: 6),
            Expanded(child: Text('1090 MHz', style: T.code)),
            Text('4 MS/s  ·  DF17', style: T.meta),
          ],
        ),
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 6),
          child: Wrap(
            spacing: 10,
            children: [
              Text('AIRCRAFT', style: T.code.copyWith(color: C.accent)),
              Text('${planes.length}', style: T.code),
              Text('${air.frames} frames', style: T.meta),
              Text(
                '${(widget.samples / 1e6).toStringAsFixed(1)} MSamp',
                style: T.meta,
              ),
            ],
          ),
        ),
        const AirControls(),
        if (planes.isEmpty)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 12),
            child: Text(
              widget.active
                  ? 'Listening for valid aircraft messages…'
                  : 'Connect Pluto to receive aircraft messages.',
              style: T.meta,
              textAlign: TextAlign.center,
            ),
          ),
        for (final p in planes)
          TrafficRow(
            p,
            AirFeed.I,
            widget.now,
            key: ValueKey(p.icao),
            expanded: open == p.icao,
            toggle: () => setState(() => open = open == p.icao ? null : p.icao),
          ),
      ],
    );
  }
}

class _BandRuler extends StatelessWidget {
  const _BandRuler(this.center, this.span, this.tune);
  final double center, span;
  final ValueChanged<int>? tune;
  Future<void> open(BuildContext context, List<RadioMark> nearby) async {
    String query = '';
    final choice = await showModalBottomSheet<RadioMark>(
      context: context,
      isScrollControlled: true,
      useSafeArea: true,
      builder: (ctx) => Padding(
        padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(ctx).bottom),
        child: FractionallySizedBox(
          heightFactor: .88,
          child: StatefulBuilder(
            builder: (ctx, refresh) {
              final items = query.isEmpty
                  ? [...nearby, ...plutoGuide.where((e) => !nearby.contains(e))]
                  : plutoGuide
                        .where(
                          (m) => '${m.label} ${m.range}'.toLowerCase().contains(
                            query,
                          ),
                        )
                        .toList();
              return Column(
                children: [
                  Padding(
                    padding: const EdgeInsets.fromLTRB(14, 8, 6, 4),
                    child: Row(
                      children: [
                        Expanded(child: Text('BAND GUIDE', style: T.label)),
                        IconButton(
                          tooltip: 'Close',
                          icon: const Icon(Ph.x),
                          onPressed: () => Navigator.pop(ctx),
                        ),
                      ],
                    ),
                  ),
                  Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          'Typical US uses and international channel plans. Labels do not identify a received signal.${tune == null ? " ADS-B stays on 1090 MHz." : ""}',
                          style: T.meta,
                        ),
                        const SizedBox(height: 6),
                        TextField(
                          decoration: const InputDecoration(
                            prefixIcon: Icon(Ph.magnifyingGlass),
                            hintText: 'Service, channel or MHz',
                            isDense: true,
                          ),
                          onChanged: (v) =>
                              refresh(() => query = v.trim().toLowerCase()),
                        ),
                      ],
                    ),
                  ),
                  Expanded(
                    child: items.isEmpty
                        ? const Center(child: Text('No matching bands'))
                        : ListView.builder(
                            itemCount: items.length,
                            itemBuilder: (ctx, i) {
                              final m = items[i];
                              return ListTile(
                                title: Text(m.label, style: T.row),
                                subtitle: Text(m.range, style: T.code),
                                leading: Icon(
                                  nearby.contains(m) ? Ph.waveform : Ph.radio,
                                  color: nearby.contains(m) ? C.accent : C.soft,
                                ),
                                trailing: tune == null
                                    ? null
                                    : const Icon(Ph.crosshair),
                                onTap: tune == null
                                    ? null
                                    : () => Navigator.pop(ctx, m),
                              );
                            },
                          ),
                  ),
                ],
              );
            },
          ),
        ),
      ),
    );
    if (choice != null && context.mounted) {
      tune?.call((choice.center * 1e6).round());
    }
  }

  @override
  Widget build(BuildContext context) {
    final nearby = plutoInView(center, span);
    return Semantics(
      label: 'Band guide',
      button: true,
      child: GestureDetector(
        key: const ValueKey('band-guide'),
        behavior: HitTestBehavior.opaque,
        onTap: () => open(context, nearby),
        child: SizedBox(
          height: 30,
          child: LayoutBuilder(
            builder: (context, box) {
              final w = box.maxWidth, left = center - span / 2;
              double pos(double mhz) => ((mhz - left) / span * w).clamp(0.0, w);
              final occupied = <Rect>[];
              final parts = <Widget>[];
              for (final m in nearby) {
                final lo = pos(m.lo), hi = pos(m.hi ?? m.lo);
                final color = m.hi == null ? C.amber : C.accent;
                parts.add(
                  Positioned(
                    left: lo.clamp(0.0, w - 1),
                    width: math.max(1, hi - lo),
                    bottom: 0,
                    height: m.hi == null ? 7 : 2,
                    child: ColoredBox(color: color),
                  ),
                );
                final width = math.min(w - 32, m.label.length * 7.0 + 10);
                final x = ((lo + hi - width) / 2).clamp(0.0, w - 30 - width);
                final bounds = Rect.fromLTWH(x, 0, width, 20);
                if (occupied.any((r) => r.overlaps(bounds))) continue;
                occupied.add(bounds);
                parts.add(
                  Positioned(
                    left: x,
                    top: 4,
                    width: width,
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Text(
                        m.label,
                        style: T.code.copyWith(color: color, fontSize: 11),
                      ),
                    ),
                  ),
                );
              }
              return Stack(
                children: [
                  if (nearby.isEmpty)
                    Center(child: Text('Band guide', style: T.meta)),
                  ...parts,
                  Positioned(
                    right: 7,
                    top: 5,
                    child: Icon(Ph.bookOpen, color: C.soft, size: 16),
                  ),
                ],
              );
            },
          ),
        ),
      ),
    );
  }
}
