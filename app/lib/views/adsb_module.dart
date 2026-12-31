import '../data/blue_modes.dart' show Board;
import '../data/pluto_air.dart';
import '../data/mesh_pluto.dart';
import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import '../data/air_log.dart';
import '../data/car_screen.dart';
import '../data/traffic_online.dart';
import '../data/wardrive.dart';
import '../main.dart' show ReconPage, App;
import 'export_sheet.dart' show wdOut;
import 'map_view.dart' show fleetCenter, dashTiles, MapCredit;
import 'map_layers.dart' show worldOnly;
import '../theme.dart';
import 'air_map.dart';
import 'traffic_roster.dart';
import 'pluto_direct.dart';

/// Poll Android's composite USB inventory without claiming the radio or
/// requesting permission. Other hosts report a successful USB session.
class PlutoPresence with WidgetsBindingObserver {
  static final available = ValueNotifier(false);
  Timer? _timer;
  bool _checking = false, _disposed = false;
  Timer? _lease;
  final _clock = Stopwatch();
  AirTraffic? _traffic;

  void _request(bool on) {
    unawaited(Board.I.sendQuiet(on ? 'cpzair on' : 'cpzair off').catchError((_) => false));
  }

  void _route() {
    final active = !_disposed && TrafficAccess.meshAir && AirFeed.I.show;
    if (active == (_lease != null)) return;
    if (!active) {
      _lease?.cancel();
      _lease = null;
      MeshPluto.onAircraft = null;
      _request(false);
      final last = _traffic;
      _traffic = null;
      if (last != null && identical(AirFeed.I.traffic, last)) AirFeed.I.end();
      return;
    }
    _clock..reset()..start();
    _lease = Timer.periodic(const Duration(seconds: 2), (_) {
      _request(true);
      final data = _traffic;
      if (data == null) return;
      final now = _clock.elapsedMilliseconds;
      data.ingest(Uint8List(0), now);
      AirFeed.I.publish(data, now);
    });
    MeshPluto.onAircraft = (packet) {
      final data = _traffic ??= AirTraffic();
      final now = _clock.elapsedMilliseconds;
      data.ingest(packet, now);
      AirFeed.I.publish(data, now);
    };
    _request(true);
  }

  void start() {
    TrafficAccess.controls.addListener(_route);
    _route();
    if (!directPlutoSupported) return;
    if (Platform.isAndroid) {
      WidgetsBinding.instance.addObserver(this);
      check();
      _timer = Timer.periodic(const Duration(seconds: 2), (_) => check());
    } else {
      PlutoRx.shared.addListener(_session);
      _session();
    }
  }

  void _session() {
    final rx = PlutoRx.shared;
    available.value = rx.worker != null && !rx.connecting;
  }

  bool _resume = false, _wasConnecting = false;
  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    final rx = PlutoRx.shared;
    if (state == AppLifecycleState.paused) {
      _resume = rx.autoAircraft && rx.active;
      _wasConnecting = rx.connecting;
    } else if (state == AppLifecycleState.resumed) {
      unawaited(check());
    }
  }

  Future<void> check() async {
    if (_checking ||
        _disposed ||
        WidgetsBinding.instance.lifecycleState == AppLifecycleState.paused) {
      return;
    }
    _checking = true;
    try {
      final list = await const MethodChannel(
        'ouispy/pluto_usb',
      ).invokeListMethod<Map>('inventory');
      if (!_disposed) {
        final attached =
            list?.any(
              (d) =>
                  d['vid'] == 0x0456 && d['pid'] == 0xb673 && d['iio'] == true,
            ) ??
            false;
        if (WidgetsBinding.instance.lifecycleState ==
            AppLifecycleState.paused) {
          return;
        }
        final same = attached == available.value;
        available.value = attached;
        if (Platform.isAndroid &&
            same &&
            attached &&
            _resume &&
            (!_wasConnecting ||
                (list?.any(
                      (d) =>
                          d['vid'] == 0x0456 &&
                          d['pid'] == 0xb673 &&
                          d['iio'] == true &&
                          d['permission'] == true,
                    ) ??
                    false)) &&
            PlutoRx.shared.autoAircraft &&
            !PlutoRx.shared.active) {
          startAircraftRx(showLayer: false);
        }
        _resume = false;
      }
    } on PlatformException {
      // A failed poll is inconclusive. Do not churn a working USB connection.
    } on MissingPluginException {
      if (!_disposed) available.value = false;
    } finally {
      _checking = false;
    }
  }

  void dispose() {
    _disposed = true;
    TrafficAccess.controls.removeListener(_route);
    _route();
    WidgetsBinding.instance.removeObserver(this);
    _timer?.cancel();
    PlutoRx.shared.removeListener(_session);
  }
}

class TrafficAccess {
  static final web = ValueNotifier(0);
  static final changes = Listenable.merge([PlutoPresence.available, MeshPluto.available, web]);
  static final controls = Listenable.merge([changes, AirFeed.I.settings, AirFeed.sea.settings]);
  static bool get radio => PlutoPresence.available.value || MeshPluto.available.value;
  static bool get meshAir => MeshPluto.available.value && !PlutoPresence.available.value && !TrafficSource.air.enabled;
  static bool get air => radio || TrafficSource.air.enabled;
  static bool get sea => radio || TrafficSource.sea.enabled;
}

// Fallback is enabled explicitly for this session. A late web response
// must never replace a live USB frame.
class TrafficSource extends ChangeNotifier {
  TrafficSource(this.feed);
  static final air = TrafficSource(AirFeed.I), sea = TrafficSource(AirFeed.sea);
  final AirFeed feed;
  bool enabled = false, pending = false;
  bool webOnly = false;
  void selectWebOnly(bool v) {
    if (feed.marine || !enabled || webOnly == v) return;
    webOnly = v;
    _tryUsb = !v;
    if (v && local) PlutoRx.shared.update(PlutoRx.shared.disconnect);
    if (!feed.show) feed.toggleMap();
    unawaited(refresh());
    notifyListeners();
  }

  String token = '', status = '';
  Timer? _timer;
  int _epoch = 0, _due = 0;
  bool get local =>
      !feed.marine && PlutoRx.shared.aircraft && PlutoRx.shared.active;
  String get provider => feed.marine ? 'AIS Friends' : 'adsb.lol';
  void enable(bool v) {
    if (enabled == v) return;
    enabled = v;
    TrafficAccess.web.value++;
    if (!v) webOnly = false;
    _epoch++;
    _timer?.cancel();
    unawaited(Wardrive.I.watchGps(v));
    if (v) {
      _tryUsb = true;
      if (!feed.show) feed.toggleMap();
      _timer = Timer.periodic(const Duration(seconds: 2), (_) => refresh());
      unawaited(refresh());
    } else {
      if (feed.online) feed.end();
      status = '';
    }
    notifyListeners();
  }

  Future<void> refresh() async {
    if (!enabled || pending) return;
    final now = DateTime.now().millisecondsSinceEpoch;
    if (feed.online) {
      feed.advance(now);
    }
    if (local ||
        !feed.show ||
        WidgetsBinding.instance.lifecycleState == AppLifecycleState.paused) {
      return;
    }
    if (!feed.marine &&
        !webOnly &&
        PlutoPresence.available.value &&
        !PlutoRx.shared.active &&
        _tryUsb) {
      _tryUsb = false;
      startAircraftRx();
      return;
    }
    if (now < _due) return;
    final fix = trafficPosition();
    if (fix == null) {
      status = 'Waiting for a GPS fix';
      notifyListeners();
      return;
    }
    if (feed.marine && token.trim().isEmpty) {
      status = 'Enter an AIS Friends token in Settings';
      notifyListeners();
      return;
    }
    pending = true;
    final ticket = _epoch;
    _due = now + (feed.marine ? 62000 : 15000);
    status = 'Updating $provider…';
    notifyListeners();
    try {
      final batch = await fetchTraffic(
        feed.marine,
        fix.latitude,
        fix.longitude,
        token.trim(),
      );
      if (ticket != _epoch || local || !feed.show) {
        if (ticket == _epoch) status = '';
        return;
      }
      feed.publish(batch, DateTime.now().millisecondsSinceEpoch, network: true);
      status = '';
    } catch (e) {
      if (ticket == _epoch) {
        status = e is HttpException
            ? e.message
            : '$provider unavailable · retrying';
      }
    } finally {
      pending = false;
      notifyListeners();
    }
  }

  bool _tryUsb = true;
  void usbChanged(bool attached, {required bool android}) {
    final rx = PlutoRx.shared;
    if (!attached) {
      _tryUsb = true;
      if (android) {
        rx.autoAircraft = false;
        if (rx.active) rx.update(rx.disconnect);
      }
      return;
    }
    if (android && !rx.active && !webOnly) {
      startAircraftRx();
      return;
    }
    _tryUsb = true;
    if (enabled) unawaited(refresh());
  }
}

LatLng? trafficPosition() {
  final w = Wardrive.I;
  final fix = w.phoneLiveFresh
      ? w.phoneLive.value
      : ((DateTime.now().millisecondsSinceEpoch / 1000 - w.fixTs).abs() < 120
            ? w.fix
            : null);
  return fix == null ? fleetCenter() : LatLng(fix.lat, fix.lon);
}

void startAircraftRx({bool showLayer = true}) {
  final rx = PlutoRx.shared;
  TrafficSource.air.webOnly = false;
  TrafficSource.air._tryUsb = false;
  rx.autoAircraft = true;
  rx.changeMode(true);
  if (showLayer && !AirFeed.I.show) AirFeed.I.toggleMap();
  if (!rx.active) unawaited(rx.start());
}

void toggleAircraft() => toggleTraffic(TrafficSource.air);
void toggleTraffic(TrafficSource src) {
  final f = src.feed;
  f.toggleMap();
  if (!f.show) return;
  if (!f.marine &&
      !src.webOnly &&
      PlutoPresence.available.value &&
      !PlutoRx.shared.active) {
    startAircraftRx();
  } else if (src.enabled) {
    unawaited(src.refresh());
  }
}

void openAircraft(BuildContext context, {bool marine = false}) {
  Navigator.of(context).push(
    MaterialPageRoute<void>(
      builder: (_) => ReconPage(
        title: marine ? 'AIS' : 'ADS-B',
        body: AdsbModule(marine: marine),
      ),
    ),
  );
}

class TrafficKeys extends StatelessWidget {
  const TrafficKeys({
    super.key,
    this.size = 48,
    this.reverse = false,
    this.vertical = false,
    this.prefix = 'map',
  });
  final double size;
  final bool reverse, vertical;
  final String prefix;
  @override
  Widget build(BuildContext context) => Flex(
    direction: vertical ? Axis.vertical : Axis.horizontal,
    mainAxisSize: MainAxisSize.min,
    children: [
      for (final marine in reverse ? [true, false] : [false, true]) ...[
        if (marine != reverse) const SizedBox(width: 6, height: 6),
        _TrafficKey(
          key: ValueKey('$prefix-${marine ? 'ais' : 'adsb'}'),
          source: marine ? TrafficSource.sea : TrafficSource.air,
          size: size,
        ),
      ],
    ],
  );
}

class _TrafficKey extends StatelessWidget {
  const _TrafficKey({super.key, required this.source, required this.size});
  final TrafficSource source;
  final double size;
  @override
  Widget build(BuildContext context) {
    final f = source.feed;
    void open() => openAircraft(context, marine: f.marine);
    return ListenableBuilder(
      listenable: f.settings,
      builder: (_, _) {
        final ink = !f.show
            ? C.silk
            : !f.connected
            ? C.amber
            : f.online
            ? C.cyan
            : C.accent;
        return Semantics(
          button: true,
          toggled: f.show,
          label:
              '${f.service} · ${f.show ? (f.connected ? (f.online ? 'online' : 'USB') : 'waiting') : 'off'}',
          child: Tooltip(
            message: f.marine ? 'AIS vessels' : 'ADS-B aircraft',
            triggerMode: TooltipTriggerMode.manual,
            child: Material(
              color: C.bg.withValues(alpha: .94),
              animationDuration: Duration.zero,
              shape: RoundedRectangleBorder(
                borderRadius: BorderRadius.circular(3),
                side: BorderSide(
                  color: f.show ? ink : C.silkLine,
                  width: f.show ? 1.6 : 1,
                ),
              ),
              clipBehavior: Clip.antiAlias,
              child: InkWell(
                onTap: () {
                  toggleTraffic(source);
                  if (f.show &&
                      !source.enabled &&
                      !f.connected &&
                      !source.local) {
                    App.I.m.toast(
                      '${f.service} · Hold ${f.marine ? "the boat" : "the plane"} for source settings',
                    );
                  }
                },
                onLongPress: () {
                  unawaited(HapticFeedback.mediumImpact());
                  open();
                },
                onSecondaryTap: open,
                child: SizedBox.square(
                  dimension: size,
                  child: FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(
                          f.marine ? PhF.boat : PhF.airplaneTilt,
                          size: size * .46,
                          color: ink,
                        ),
                        Text(
                          f.service,
                          style: T.silk.copyWith(
                            color: ink,
                            fontSize: size * .21,
                            letterSpacing: 0,
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ),
          ),
        );
      },
    );
  }
}

class AdsbModule extends StatefulWidget {
  const AdsbModule({super.key, this.marine = false});
  final bool marine;
  @override
  State<AdsbModule> createState() => _ModuleState();
}

class _ModuleState extends State<AdsbModule> {
  int page = 0;
  LatLng? focus;
  TrafficSource get src =>
      widget.marine ? TrafficSource.sea : TrafficSource.air;
  @override
  Widget build(BuildContext context) {
    final f = src.feed, rx = PlutoRx.shared;
    final phone = !CarScreen.I.on;
    final tabs = Seg<int>(
      items: const [
        (0, 'Traffic'),
        (1, 'Live map'),
        (2, 'Logs'),
        (3, 'Settings'),
      ],
      value: page,
      onChanged: (p) {
        focus = null;
        if (p == 1 && !f.show) toggleTraffic(src);
        setState(() => page = p);
      },
    );
    final source = ListenableBuilder(
      listenable: Listenable.merge([
        f.settings,
        src,
        rx,
        TrafficAccess.changes,
      ]),
      builder: (_, _) {
        final running = src.local;
        final mesh = !widget.marine && TrafficAccess.meshAir && !running;
        final text = mesh
            ? (f.connected ? 'Pluto mesh · 1090 MHz' : f.show ? 'Mesh · waiting for ADS-B' : 'Cardputer · Pluto')
            : running
            ? (rx.connecting ? 'Connecting…' : 'Pluto USB · 1090 MHz')
            : src.status.isNotEmpty
            ? src.status
            : f.online
            ? 'Online · ${src.provider}'
            : !f.marine && rx.error != null
            ? rx.error!
            : widget.marine
            ? 'AIS Friends · Internet'
            : 'Pluto preferred';
        if (phone && page != 3) {
          final usb =
              !f.marine &&
              !src.webOnly &&
              (running || PlutoPresence.available.value);
          final stop = mesh ? f.show : usb ? running : src.enabled;
          final action = mesh ? (stop ? 'Stop mesh' : 'Start mesh') : usb
              ? (running
                    ? 'Stop RX'
                    : rx.active
                    ? 'Use ADS-B'
                    : 'Start RX')
              : (stop ? 'Stop web' : 'Online settings');
          return IconButton(
            tooltip: '$action · $text',
            color: stop ? C.accent : C.soft,
            icon: Icon(
              stop
                  ? Icons.stop_circle_outlined
                  : usb
                  ? Icons.play_circle_outline
                  : Icons.cloud_outlined,
            ),
            onPressed: () {
              if (mesh) {
                toggleAircraft();
              } else if (usb) {
                if (running) {
                  src._tryUsb = false;
                  rx.update(rx.disconnect);
                } else {
                  startAircraftRx();
                }
              } else if (stop) {
                src.enable(false);
              } else {
                setState(() => page = 3);
              }
            },
          );
        }
        return Row(
          children: [
            Expanded(
              child: Text(
                text,
                style: T.code.copyWith(color: f.connected ? C.accent : C.soft),
                maxLines: 2,
                overflow: TextOverflow.ellipsis,
              ),
            ),
            if (mesh) Btn(f.show ? 'Stop mesh' : 'Start mesh', onTap: toggleAircraft),
            if (!widget.marine &&
                !src.webOnly &&
                (PlutoPresence.available.value || running))
              Btn(
                running
                    ? 'Stop RX'
                    : rx.active
                    ? 'Use ADS-B'
                    : 'Start RX',
                onTap: running
                    ? () {
                        src._tryUsb = false;
                        rx.update(rx.disconnect);
                      }
                    : startAircraftRx,
              ),
            if (!running &&
                (widget.marine ||
                    src.webOnly ||
                    !PlutoPresence.available.value ||
                    rx.error != null))
              Btn(
                src.enabled ? 'Stop web' : 'Online',
                onTap: () =>
                    src.enabled ? src.enable(false) : setState(() => page = 3),
              ),
          ],
        );
      },
    );
    return Padding(
      padding: EdgeInsets.all(phone ? 4 : 6),
      child: Column(
        children: [
          if (phone && page != 3)
            Row(
              children: [
                Expanded(child: tabs),
                source,
              ],
            )
          else ...[
            tabs,
            const SizedBox(height: 4),
            source,
          ],
          const SizedBox(height: 4),
          Expanded(
            child: switch (page) {
              1 => _TrafficMap(feed: f, focus: focus, key: ValueKey(f.service)),
              2 => _Logs(key: ValueKey(f.service), marine: f.marine),
              3 => _Settings(key: ValueKey(f.service), source: src),
              _ => TrafficRoster(
                f,
                key: ValueKey(f.service),
                locate: (p) {
                  if (!f.show) toggleTraffic(src);
                  setState(() {
                    focus = LatLng(p.latitude!, p.longitude!);
                    page = 1;
                  });
                },
              ),
            },
          ),
        ],
      ),
    );
  }
}

class _Settings extends StatelessWidget {
  const _Settings({super.key, required this.source});
  final TrafficSource source;
  @override
  Widget build(BuildContext context) {
    final f = source.feed;
    return ListenableBuilder(
      listenable: Listenable.merge([source, f.settings]),
      builder: (_, _) => ListView(
        children: [
          Text(
            f.marine
                ? 'AIS FRIENDS'
                : source.webOnly
                ? 'INTERNET ONLY'
                : 'PLUTO USB FIRST',
            style: T.silk,
          ),
          if (f.marine)
            TextFormField(
              initialValue: source.token,
              obscureText: true,
              enableSuggestions: false,
              autocorrect: false,
              decoration: const InputDecoration(
                labelText: 'AIS Friends API token',
                helperText: 'Held in memory for this session only',
              ),
              onChanged: (v) {
                source.token = v;
              },
              onFieldSubmitted: (_) => source.refresh(),
            ),
          SwitchListTile(
            contentPadding: EdgeInsets.zero,
            title: Text(
              f.marine ? 'Use online AIS' : 'Allow online ADS-B',
              style: T.row,
            ),
            value: source.enabled,
            onChanged: source.enable,
          ),
          if (!f.marine && source.enabled)
            SwitchListTile(
              contentPadding: EdgeInsets.zero,
              title: Text('Internet only', style: T.row),
              subtitle: Text(
                'Use adsb.lol and leave Pluto free for SDR.',
                style: T.meta,
              ),
              value: source.webOnly,
              onChanged: source.selectWebOnly,
            ),
          Text(
            'Sends approximate coordinates rounded to 0.1° to ${source.provider} while the layer is on. ${f.marine ? "Requires an AIS Friends contributor token." : "adsb.lol · ODbL 1.0. Online aircraft stay out of local radio logs."}',
            style: T.meta,
          ),
          if (f.marine) ...[
            SwitchListTile(
              title: const Text('Vessels on maps'),
              value: f.show,
              onChanged: (_) => f.toggleMap(),
            ),
            SwitchListTile(
              title: const Text('Vessel tracks'),
              value: f.trails,
              onChanged: (v) {
                f.trails = v;
                f.save();
              },
            ),
            SwitchListTile(
              title: const Text('Vessel names'),
              value: f.labels,
              onChanged: (v) {
                f.labels = v;
                f.save();
              },
            ),
            SwitchListTile(
              title: const Text('Flagged vessels only'),
              value: f.flaggedOnly,
              onChanged: (v) {
                f.flaggedOnly = v;
                f.save();
              },
            ),
            Text(
              'Flag vessels in Traffic for alerts. Online reports may be delayed.',
              style: T.meta,
            ),
          ] else
            const AirControls(),
        ],
      ),
    );
  }
}

class _TrafficMap extends StatefulWidget {
  const _TrafficMap({super.key, required this.feed, this.focus});
  final LatLng? focus;
  final AirFeed feed;
  @override
  State<_TrafficMap> createState() => _TrafficMapState();
}

class _TrafficMapState extends State<_TrafficMap> {
  final ctl = MapController();
  bool ready = false, moved = false;
  @override
  void initState() {
    super.initState();
    widget.feed.addListener(_first);
  }

  @override
  void dispose() {
    widget.feed.removeListener(_first);
    ctl.dispose();
    super.dispose();
  }

  void _first() {
    if (ready && !moved) _fit();
  }

  void _fit() {
    final pts = [
      for (final p in widget.feed.traffic.contacts.values)
        if (widget.feed.visible(p)) LatLng(p.latitude!, p.longitude!),
    ];
    if (pts.isEmpty) return;
    moved = true;
    if (pts.length == 1) {
      ctl.move(pts.first, 10);
    } else {
      ctl.fitCamera(
        CameraFit.coordinates(
          coordinates: pts,
          padding: const EdgeInsets.fromLTRB(40, 80, 40, 64),
          maxZoom: 12,
        ),
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    final at = widget.focus ?? trafficPosition();
    return Stack(
      children: [
        FlutterMap(
          mapController: ctl,
          options: MapOptions(
            cameraConstraint: worldOnly,
            initialCenter: at ?? const LatLng(20, 0),
            initialZoom: widget.focus != null
                ? 10
                : at == null
                ? 2
                : 8,
            onMapReady: () {
              ready = true;
              moved = widget.focus != null;
              _first();
            },
            onPositionChanged: (_, gesture) {
              if (gesture) moved = true;
            },
          ),
          children: [
            dashTiles(),
            const AircraftLayer(mapButton: false),
            const MapCredit(),
          ],
        ),
        const Positioned(top: 6, left: 6, child: TrafficKeys(prefix: 'live')),
        Positioned(
          bottom: 24,
          left: 6,
          right: 6,
          child: IgnorePointer(
            child: ListenableBuilder(
              listenable: widget.feed,
              builder: (_, _) {
                final f = widget.feed, items = f.traffic.contacts.values;
                final mapped = items.where(f.visible).length;
                final message = !f.show
                    ? '${f.service} layer off'
                    : items.isEmpty
                    ? 'Waiting for ${f.service} traffic'
                    : mapped > 0
                    ? '$mapped of ${items.length} on map'
                    : items.any(f.hasPosition)
                    ? 'Positions hidden by filters'
                    : '${items.length} heard · Waiting for positions';
                return Center(
                  child: Material(
                    color: C.bg,
                    borderRadius: BorderRadius.circular(5),
                    child: Padding(
                      padding: const EdgeInsets.symmetric(
                        horizontal: 8,
                        vertical: 4,
                      ),
                      child: Text(
                        message,
                        style: T.meta.copyWith(color: C.text),
                      ),
                    ),
                  ),
                );
              },
            ),
          ),
        ),
        Positioned(
          right: 6,
          top: 6,
          child: Material(
            color: C.bg,
            child: IconButton(
              tooltip: 'Fit contacts',
              icon: const Icon(Ph.frameCorners),
              onPressed: _fit,
            ),
          ),
        ),
      ],
    );
  }
}

class _Logs extends StatefulWidget {
  const _Logs({super.key, required this.marine});
  final bool marine;
  @override
  State<_Logs> createState() => _LogsState();
}

class _LogsState extends State<_Logs> {
  late final entries = AirLog.entries(widget.marine);
  Future<void> preview(String id) async {
    try {
      final rows = await AirLog.recent(id, widget.marine);
      if (!mounted) return;
      await Navigator.of(context).push(
        MaterialPageRoute<void>(
          builder: (_) => ReconPage(
            title: '${widget.marine ? "AIS" : "ADS-B"} · $id',
            body: ListView.builder(
              itemCount: rows.length + 1,
              itemBuilder: (_, i) {
                if (i == 0) {
                  return const ListTile(
                    title: Text('Latest 100 reports · UTC'),
                  );
                }
                final r = rows[i - 1];
                return ListTile(
                  title: Text(
                    '${r[2].isEmpty ? r[1] : r[2]} · ${r[3]}',
                    style: T.code,
                  ),
                  subtitle: Text(
                    [
                      r[0],
                      r[1],
                      if (r[5].isNotEmpty) '${r[5]}, ${r[6]}',
                      if (r[7].isNotEmpty) '${r[7]} ft',
                      if (r[8].isNotEmpty) '${r[8]} kt',
                      if (r[9].isNotEmpty) '${r[9]}°',
                      if (r[10].isNotEmpty) r[10],
                    ].join(' · '),
                    style: T.meta,
                  ),
                );
              },
            ),
          ),
        ),
      );
    } catch (_) {
      App.I.m.toast('Could not read the session log');
    }
  }

  Future<void> export(String? id, bool download) async {
    try {
      await wdOut(
        await AirLog.export(id, marine: widget.marine),
        download: download,
      );
    } catch (e) {
      App.I.m.toast('Export failed · $e');
    }
  }

  @override
  Widget build(BuildContext context) => FutureBuilder(
    future: entries,
    builder: (context, snapshot) {
      if (snapshot.hasError) return const Text('Could not read logs');
      final rows = snapshot.data;
      if (rows == null) return const Center(child: CircularProgressIndicator());
      return ListView(
        children: [
          Text(
            widget.marine
                ? 'Online AIS · Wardrive sessions'
                : 'Pluto ADS-B · Wardrive sessions',
            style: T.code,
          ),
          if (rows.isEmpty)
            const Text(
              'No logs yet. Start a Wardrive session to record reports.',
            ),
          if (rows.isNotEmpty)
            ListTile(
              title: const Text('All sessions · CSV'),
              trailing: IconButton(
                tooltip: 'Download all',
                icon: const Icon(Ph.downloadSimple),
                onPressed: () => export(null, true),
              ),
            ),
          for (final (id, date, size) in rows)
            ListTile(
              onTap: () => preview(id),
              title: Text(
                '$id · ${date.toLocal().toString().split(".").first}',
                style: T.code,
              ),
              subtitle: Text(
                '${(size / 1024).toStringAsFixed(1)} KB · CSV',
                style: T.meta,
              ),
              trailing: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  IconButton(
                    tooltip: 'Share CSV',
                    icon: const Icon(Ph.shareNetwork),
                    onPressed: () => export(id, false),
                  ),
                  IconButton(
                    tooltip: 'Download CSV',
                    icon: const Icon(Ph.downloadSimple),
                    onPressed: () => export(id, true),
                  ),
                ],
              ),
            ),
        ],
      );
    },
  );
}
