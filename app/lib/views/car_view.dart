// The app on a car's screen (data/car_screen.dart): the drive page, made of the app's own parts,
// with big keys and words to be read at arm's length. The keys stand down the driver's side, the
// map fills the middle with its camera keys and miles, and beside it are the Recon's state, the
// live detections and the drive's figures. MENU opens the app's own pages (main.dart Shell), each
// beside the same six keys ([CarPage]): back, DRIVE, SEARCH, ALERTS, SETTINGS, MENU.
//
// Driving: a key does its thing at one tap, nothing here asks or waits for an answer, and nothing
// is longer than a name and a figure.
import 'adsb_module.dart';
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../auto/auto_finger.dart';
import '../data/alerts.dart' show alertHead, alertLine;
import '../data/blue_modes.dart';
import '../data/car_drive.dart';
import '../data/car_screen.dart';
import '../data/desk.dart' show theMachine;
import '../data/det_kinds.dart';
import '../data/macdb.dart' show MacDb;
import '../data/model.dart';
import '../data/net_finder.dart';
import '../data/recon_gps.dart';
import '../data/tiles.dart' show currentLayerId, mapLayers;
import '../data/wardrive.dart';
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';
import 'air_map.dart';
import 'car_host.dart';
import 'car_map_controls.dart';
import 'car_windows.dart';
import 'common.dart';
import 'freedriver_view.dart' show FdLink, fdLink, openFreedriver;
import 'shown.dart';
import 'wardrive_view.dart';
import 'wd_flag.dart';

/// [child] drawn [k] times larger, and told the room that leaves it; its words by [text] on top.
class _Larger extends StatelessWidget {
  const _Larger(this.k, {this.text, required this.child});
  final double k;
  final TextScaler? text;
  final Widget child;
  @override
  Widget build(BuildContext context) {
    final mq = MediaQuery.of(context);
    return FittedBox(
      fit: BoxFit.fill,
      child: SizedBox.fromSize(
        size: mq.size / k,
        child: MediaQuery(
          data: mq.copyWith(
            size: mq.size / k,
            devicePixelRatio: mq.devicePixelRatio * k,
            textScaler: text,
            padding: mq.padding / k,
            viewPadding: mq.viewPadding / k,
            viewInsets: mq.viewInsets / k,
            systemGestureInsets: mq.systemGestureInsets / k,
          ),
          child: child,
        ),
      ),
    );
  }
}

/// The app's words on a car's screen: the small print a phone in the hand can have grows the most, a
/// name less, a heading hardly, so a caption is read from the seat and nothing big runs out of room. A
/// radio set to large words has them larger still, up to what every page has room for.
class CarText extends TextScaler {
  CarText(TextScaler system) : under = system.clamp(maxScaleFactor: 1.15);

  /// The size the system's settings ask for.
  final TextScaler under;

  /// From this size up the words are as they are.
  static const big = 26.0;

  @override
  double scale(double fontSize) {
    final s = under.scale(fontSize);
    return s <= 0 || s >= big ? s : s + (big - s) * 0.21;
  }

  @override
  double get textScaleFactor => scale(14) / 14;

  @override
  bool operator ==(Object other) => other is CarText && other.under == under;

  @override
  int get hashCode => Object.hash(CarText, under);
}

/// The whole app on a car's screen, drawn [carScale] times larger (and [carPages]): every page,
/// sheet and dialog in it. Anywhere else, the app as it is.
class CarScale extends StatefulWidget {
  const CarScale({super.key, required this.child});
  final Widget child;
  @override
  State<CarScale> createState() => _CarScaleState();
}

class _CarScaleState extends State<CarScale> {
  final _app = GlobalKey(); // the app carries on where it is when the layout is switched
  bool _car = false;

  // the screen made anew under a running app (closed and opened again) has the system's bars back
  late final AppLifecycleListener _life = AppLifecycleListener(onResume: () => _car ? _hold() : null);

  @override
  void initState() {
    super.initState();
    CarScreen.I.addListener(_changed);
    _life;
    _system();
  }

  @override
  void dispose() {
    _life.dispose();
    CarScreen.I.removeListener(_changed);
    super.dispose();
  }

  void _changed() {
    _system();
    if (mounted) setState(() {});
  }

  void _system() {
    final on = CarScreen.I.on;
    if (on == _car) return;
    _car = on;
    unawaited(SystemChrome.setPreferredOrientations(const [])); // the way it is built in, or held
    _hold();
  }

  void _hold() {
    unawaited(layoutBars());
    unawaited(CarScreen.I.awake(_car));
  }

  @override
  Widget build(BuildContext context) {
    final app = KeyedSubtree(key: _app, child: widget.child);
    if (!CarScreen.I.on) return app;
    final mq = MediaQuery.of(context);
    return Theme(
      data: _carTheme(Theme.of(context)),
      child: _Larger(carScale(mq.padding.deflateSize(mq.size)) * carPages, text: CarText(mq.textScaler), child: CarHost(child: app)),
    );
  }
}

/// The app's theme on a car's screen: a dialog takes the height there is, at the top of it (with the
/// keyboard up little is left), its keys a finger's size at arm's length.
ThemeData _carTheme(ThemeData t) => t.copyWith(
  dialogTheme: t.dialogTheme.copyWith(
    insetPadding: const EdgeInsets.symmetric(horizontal: 24, vertical: 10),
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(8), side: const BorderSide(color: C.line2)),
  ),
  textButtonTheme: TextButtonThemeData(
    style: (t.textButtonTheme.style ?? const ButtonStyle()).copyWith(
      minimumSize: const WidgetStatePropertyAll(Size(84, 46)),
      textStyle: const WidgetStatePropertyAll(TextStyle(fontFamily: sans, fontSize: 16, fontWeight: FontWeight.w600)),
    ),
  ),
);

/// Words on a car's keys and over its figures.
const _word = TextStyle(fontFamily: mono, color: C.text, fontSize: 17, fontWeight: FontWeight.w700, letterSpacing: 0.4, height: 1.15);

/// A figure, and a detection's name.
final _figure = T.num.copyWith(fontSize: 25, letterSpacing: -0.4, height: 1.15);
const _name = TextStyle(fontFamily: sans, color: C.text, fontSize: 22, fontWeight: FontWeight.w600, letterSpacing: -0.3, height: 1.15);
const _under = TextStyle(fontFamily: sans, color: C.soft, fontSize: 18, fontWeight: FontWeight.w500, height: 1.2);

/// One of a car's keys: its picture and its word, the whole cell to hit. [lit] marks it by the
/// edge, as a tab on the rail is.
class CarKey extends StatelessWidget {
  const CarKey({
    super.key,
    this.icon,
    this.pic,
    required this.word,
    required this.onTap,
    this.color = C.text,
    this.lit = false,
    this.size = 36,
    this.badge,
    this.across = false,
    this.said,
    this.saidColor = C.green,
  });
  final IconData? icon;

  /// A picture of the app's own in place of the icon ([CarItem.icon]).
  final Widget Function(Color c, double size)? pic;
  final String word;
  final VoidCallback? onTap;
  final Color color;
  final bool lit;
  final double size;
  final Widget? badge;

  /// In a row along the bottom: the lit mark along its top.
  final bool across;

  /// What the last tap did, under the word (beside it in a row along the bottom).
  final String? said;
  final Color saidColor;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    // (seven of them beside the car's own key on a low screen: the picture gives way, the word stays)
    builder: (context, room) => _key(math.min(size, math.max(20, room.maxHeight - 25 - (said == null || across ? 0 : 22)))),
  );

  Widget _key(double size) {
    final c = onTap == null ? C.off : color;
    final said = this.said == null ? null : Text(this.said!, textAlign: TextAlign.center, style: _word.copyWith(fontSize: 15, letterSpacing: 0, color: saidColor));
    final key = Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        Stack(
          clipBehavior: Clip.none,
          children: [
            pic == null ? Icon(icon, size: size, color: c) : SizedBox(width: size * 1.35, height: size, child: Center(child: pic!(c, size))),
            if (badge != null) Positioned(left: size * 0.72, top: -4, child: badge!),
          ],
        ),
        const SizedBox(height: 4),
        // (the longest of the pages' names a little smaller, never cut)
        Padding(
          // (clear of the mark at the edge)
          padding: EdgeInsets.symmetric(horizontal: across ? 5 : 7),
          child: FittedBox(
            fit: BoxFit.scaleDown,
            child: Text(word, maxLines: 1, softWrap: false, style: _word.copyWith(color: onTap == null ? C.off : (lit && pic != null ? c : C.text))),
          ),
        ),
        if (said != null && !across) ...[const SizedBox(height: 4), said],
      ],
    );
    return Semantics(
      button: true,
      label: word,
      excludeSemantics: true,
      child: InkWell(
        onTap: onTap,
        child: Stack(
          children: [
            if (lit)
              across
                  ? Positioned(top: 0, left: 14, right: 14, height: 3, child: ColoredBox(color: c))
                  : Positioned(left: 0, top: 14, bottom: 14, width: 3, child: ColoredBox(color: c)),
            Center(
              child: said == null || !across ? key : Row(mainAxisSize: MainAxisSize.min, children: [key, const SizedBox(width: 10), said]),
            ),
          ],
        ),
      ),
    );
  }
}

/// The drive page: the keys, the wardrive map, the Recon and what it finds.
class CarDrive extends StatefulWidget {
  const CarDrive({super.key, required this.onMenu, required this.onMore, required this.onOpen});

  final VoidCallback onMenu;

  /// One of MENU's pages, by its word: a window on the map tapped.
  final void Function(String page) onOpen;

  /// The app's own list of detections: what does not fit beside the map.
  final VoidCallback onMore;
  @override
  State<CarDrive> createState() => _CarDriveState();
}

class _CarDriveState extends State<CarDrive> {
  final _hand = WdMapHand(at: CarScreen.I.zoom, onZoom: CarScreen.I.keepZoom);
  final _drive = DriveKeys();
  final _map = GlobalKey(); // the same map when the screen is turned
  _Layers? _layers;
  bool _maximized = false;

  void _show(_Layers? panel) => setState(() => _layers = panel);

  void _toggleMap() => setState(() {
    _layers = null;
    _maximized = !_maximized;
  });

  @override
  void dispose() {
    _drive.dispose();
    super.dispose();
  }

  // Back dismisses a picker first, then restores a maximized map.
  @override
  Widget build(BuildContext context) => PopScope(
    canPop: _layers == null && !_maximized,
    onPopInvokedWithResult: (did, _) {
      if (did || !pageShown(context)) return;
      if (_layers != null) {
        _show(null);
      } else if (_maximized) {
        _toggleMap();
      }
    },
    child: _Larger(1 / carPages, child: Builder(builder: _page)),
  );

  Widget _page(BuildContext context) {
    final mq = MediaQuery.of(context);
    final wide = mq.size.width >= mq.size.height;
    // the names on the map at a size to be read from the seat
    Widget map({required bool credit}) => MediaQuery(
      key: _map,
      data: mq.copyWith(textScaler: const TextScaler.linear(1.6), padding: EdgeInsets.zero),
      child: MetaData(
        metaData: AutoFinger.map,
        child: RepaintBoundary(child: WdCarMap(hand: _hand, credit: credit)),
      ),
    );
    final full = _maximized && _layers == null;
    final seen = CarWindows(
      map: map,
      hand: _hand,
      onOpen: widget.onOpen,
      showWindows: !_maximized,
      controls: CarMapControls(full: full),
    );
    final keys = _Keys(
      drive: _drive,
      layers: _layers,
      onLayers: _show,
      onScope: _hand.nextRuns,
      maximized: _maximized,
      onToggleMap: _toggleMap,
      onMenu: () {
        if (_layers != null) _show(null);
        widget.onMenu();
      },
      across: !wide,
    );
    final panel = _layers == null
        ? _Panel(drive: _drive, onMore: widget.onMore)
        : CarLayers(
            key: ValueKey(_layers),
            hand: _hand,
            onStyleClose: _layers == _Layers.styles ? () => _show(null) : null,
          );
    return MediaQuery.withNoTextScaling(
      child: SafeArea(
        child: wide
            ? Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  SizedBox(width: carKeysW, child: keys),
                  Expanded(child: seen),
                  if (!full) SizedBox(width: carPanelW(mq.size.width), child: panel),
                ],
              )
            : Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(flex: 6, child: seen),
                  if (!full) Expanded(flex: 5, child: panel),
                  SizedBox(height: carKeysH, child: keys),
                ],
              ),
      ),
    );
  }
}

/// START (twice a key's room: the one thing to hit before a drive), then STOP and PAUSE in its
/// place. The camera keys live on the map itself.
class _Keys extends StatelessWidget {
  const _Keys({
    required this.drive,
    required this.layers,
    required this.onLayers,
    required this.onScope,
    required this.maximized,
    required this.onToggleMap,
    required this.onMenu,
    required this.across,
  });
  final DriveKeys drive;
  final _Layers? layers;
  final ValueChanged<_Layers?> onLayers;
  final VoidCallback onScope;
  final bool maximized;
  final VoidCallback onToggleMap;
  final VoidCallback onMenu;
  final bool across;

  @override
  Widget build(BuildContext context) => ShownBuilder(
    listenable: Listenable.merge([drive, WdMapPrefs.I, Wardrive.I, App.I.m, reconTheme]),
    every: const Duration(milliseconds: 60),
    builder: (context, _) {
      final w = Wardrive.I, n = App.I.m.alertsUnacked;
      final s = w.current;
      final styles = layers == _Layers.styles, switches = layers == _Layers.all;
      final all = WdMapPrefs.I.allWd;
      Widget cell(Widget k, {int flex = 1}) => Expanded(flex: flex, child: k);
      final keys = [
        if (s == null)
          cell(
            flex: 2,
            CarKey(
              key: const ValueKey('car-start'),
              icon: PhF.record,
              word: 'START',
              color: C.red,
              size: across ? 36 : 58,
              onTap: w.read ? drive.start : null, // (one that was open may go on)
              across: across,
              said: drive.said,
              saidColor: drive.last == null ? C.amber : C.green,
            ),
          )
        else ...[
          // a dashboard's wardrive is the dashboard's to stop
          cell(CarKey(key: const ValueKey('car-stop'), icon: PhF.stop, word: 'STOP', color: C.red, onTap: s.remote ? null : drive.stop, across: across)),
          cell(
            w.paused
                ? CarKey(key: const ValueKey('car-pause'), icon: PhF.play, word: 'RESUME', color: C.green, lit: true, onTap: s.remote ? null : drive.pause, across: across)
                : CarKey(key: const ValueKey('car-pause'), icon: PhF.pause, word: 'PAUSE', color: C.amber, onTap: s.remote ? null : drive.pause, across: across),
          ),
        ],
        cell(
          CarKey(
            key: const ValueKey('car-style'),
            icon: styles ? PhF.mapTrifold : Ph.mapTrifold,
            word: 'LAYERS',
            color: styles ? C.accent : C.text,
            lit: styles,
            onTap: () => onLayers(styles ? null : _Layers.styles),
            across: across,
          ),
        ),
        cell(
          CarKey(
            key: const ValueKey('car-scope'),
            icon: all ? Ph.stack : Ph.record,
            word: all ? 'WD ALL' : 'WD SESSION',
            color: all ? C.accent : C.red,
            onTap: onScope,
            across: across,
          ),
        ),
        cell(
          CarKey(
            key: const ValueKey('car-full'),
            icon: maximized ? Ph.arrowsIn : Ph.arrowsOut,
            word: maximized ? 'RESTORE' : 'MAX MAP',
            color: maximized ? C.accent : C.text,
            lit: maximized,
            onTap: onToggleMap,
            across: across,
          ),
        ),
        cell(
          CarKey(
            key: const ValueKey('car-layers'),
            icon: switches ? PhF.stack : Ph.stack,
            word: 'FILTERS',
            color: switches ? C.accent : C.text,
            lit: switches,
            onTap: () => onLayers(switches ? null : _Layers.all),
            across: across,
          ),
        ),
        cell(CarKey(key: const ValueKey('car-menu'), icon: Ph.squaresFour, word: 'MENU', onTap: onMenu, badge: n > 0 ? countBadge(n, C.red) : null, across: across)),
      ];
      return DecoratedBox(
        decoration: railGround(rail: !across),
        child: Material(
          type: MaterialType.transparency,
          child: across
              ? Row(crossAxisAlignment: CrossAxisAlignment.stretch, children: keys)
              : Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [const _CarsKey(left: true), ...keys]),
        ),
      );
    },
  );
}

/// What the wardrive map shows, on big keys beside it: the switches the map's own bar and bottom row
/// have on a phone, and the same settings. Nothing of it lies over the map.
class CarLayers extends StatefulWidget {
  const CarLayers({super.key, required this.hand, this.onStyleClose});
  final WdMapHand hand;
  /// LAYERS opens this picker directly. From FILTERS it goes back to the switches.
  final VoidCallback? onStyleClose;
  @override
  State<CarLayers> createState() => _CarLayersState();
}

/// The switches, or a list one of them opens in their place.
enum _Layers { all, styles, drivers, windows, aircraft }

class _CarLayersState extends State<CarLayers> {
  late _Layers _at = widget.onStyleClose == null ? _Layers.all : _Layers.styles;
  void _go(_Layers v) {
    if (v == _Layers.all && widget.onStyleClose != null) return widget.onStyleClose!();
    setState(() => _at = v);
  }

  static final _sources = Listenable.merge([TrafficAccess.controls, WdMapPrefs.I, Wardrive.I, NetFinder.I, Board.I, reconTheme, AutoFinger.I.holds]);

  @override
  Widget build(BuildContext context) => ColoredBox(
    color: C.bg,
    child: Material(
      type: MaterialType.transparency,
      child: ShownBuilder(
        listenable: _sources,
        every: const Duration(milliseconds: 100),
        builder: (context, _) => switch (_at) {
          _Layers.all when CarHost.of(context).keyOnRight => Column(children: [const _Lamps(), Expanded(child: _Grid(_switches(context)))]),
          _Layers.all => _Grid(_switches(context)),
          _Layers.styles => _headed('MAP STYLE', _Grid(_styles())),
          _Layers.aircraft => _headed('ADS-B', ListView(padding: const EdgeInsets.symmetric(horizontal: 12), children: const [AirControls()])),
          _Layers.windows => _headed('WINDOWS', _Grid(_windows())),
          _Layers.drivers => _headed('WARDRIVERS', WdDrivers(builder: _drivers)),
        },
      ),
    ),
  );

  List<Widget> _switches(BuildContext context) {
    final pr = WdMapPrefs.I, w = Wardrive.I, f = NetFinder.I;
    final (n, more) = widget.hand.count;
    Widget tog(String word, IconData icon, bool on, Color c, void Function(WdMapPrefs p) flip) =>
        _LayerKey(word, icon: icon, color: c, on: on, onTap: () => pr.set(flip));
    // FREEDRIVER's check: as the car on the map's top left
    final can = fdLink == FdLink.recon && f.canCheck, checks = can && f.on;
    return [
      _LayerKey(
        pr.allWd ? 'ALL' : 'SESSION',
        icon: pr.allWd ? Ph.stack : Ph.record,
        value: '${wdCountText(n)}${more ? '+' : ''}',
        color: pr.allWd ? C.accent : C.red,
        on: true,
        onTap: widget.hand.nextRuns,
      ),
      _LayerKey(
        'TRACK',
        icon: Ph.path,
        value: WdMapPrefs.trackWords[pr.track],
        color: C.me,
        on: pr.track != WdMapPrefs.trackOff,
        onTap: () => pr.set((p) => p.track = (p.track + 1) % WdMapPrefs.trackWords.length),
      ),
      for (final item in CarMapControls.filters)
        _LayerKey(item.word, icon: item.icon, color: item.color, on: item.on, onTap: item.onTap),
      if (TrafficAccess.sea) _LayerKey('AIS OPTIONS', icon: Ph.faders, onTap: () => openAircraft(context, marine: true)),
      if (TrafficAccess.air) _LayerKey('ADS-B OPTIONS', icon: Ph.faders, onTap: () => _go(_Layers.aircraft)),
      tog('NAMES', Ph.tag, pr.labels, C.accent, (p) => p.labels = !p.labels),
      _LayerKey(
        'DETECTIONS',
        pic: (c, size) => Tinted('assets/art/marker-spider.png', width: size, fit: BoxFit.contain, color: c),
        color: C.red,
        on: pr.dets,
        onTap: () => pr.set((p) => p.dets = !p.dets),
      ),
      _LayerKey(
        'FREEDRIVER',
        pic: (c, size) => Tinted(artFor('freedriver')!, width: size * 1.5, height: size * 1.5 * 69 / 256, fit: BoxFit.contain, color: c),
        value: can ? (checks ? 'ON' : 'OFF') : null,
        on: checks,
        off: !can,
        onTap: can ? () => unawaited(f.setOn(!f.on, Board.I.send)) : () => unawaited(openFreedriver(context)),
        onHold: () => unawaited(openFreedriver(context)),
      ),
      _LayerKey('WARDRIVERS', icon: Ph.carProfile, onTap: () => _go(_Layers.drivers)),
      _LayerKey('WINDOWS', icon: Ph.cards, value: '${carWindowsOn().length}', on: carWindowsOn().isNotEmpty, onTap: () => _go(_Layers.windows)),
      _LayerKey('MAP STYLE', icon: Ph.mapTrifold, onTap: () => _go(_Layers.styles)),
      _LayerKey(
        'RECORDS',
        icon: PhF.record,
        value: w.mode == WdMode.always ? 'AUTO' : 'MANUAL',
        color: C.red,
        onTap: () => unawaited(w.setMode(w.mode == WdMode.always ? WdMode.sessions : WdMode.always)),
      ),
      // the next tap a finger held down, as the HOLD beside the pages (_PageKeys): FREEDRIVER held opens its networks
      if (CarScreen.I.cast) _LayerKey('HOLD', key: const ValueKey('car-hold'), icon: Ph.handTap, on: AutoFinger.I.holds.value, onTap: () => AutoFinger.I.holds.value = !AutoFinger.I.holds.value && !AutoFinger.I.pressing),
    ];
  }

  /// The small windows on the map (car_windows.dart): which.
  List<Widget> _windows() => [
    for (final w in carWindows)
      _LayerKey(
        w.word,
        pic: w.mark,
        on: carWindowsOn().contains(w),
        onTap: () => setState(() => carWindowPick(w)),
      ),
  ];

  List<Widget> _styles() {
    final s = App.I.s;
    void keep() {
      unawaited(s.save());
      widget.hand.restyle();
    }

    return [
      for (final l in mapLayers)
        _LayerKey(
          l.name,
          on: l.id == currentLayerId(s.tileLayer),
          onTap: () {
            s.tileLayer = l.id;
            keep();
            _go(_Layers.all);
          },
        ),
      // off: only the tiles that are on the radio already (no internet in the car)
      _LayerKey(
        'New tiles',
        value: s.tilesOnline ? 'ON' : 'OFF',
        color: C.green,
        on: s.tilesOnline,
        onTap: () {
          s.tilesOnline = !s.tilesOnline;
          keep();
          setState(() {});
        },
      ),
    ];
  }

  Widget _drivers(BuildContext context, List<WdDriver> all) => ListView(
    padding: const EdgeInsets.symmetric(vertical: 4),
    children: [
      // a node picked out elsewhere (the lists, a saved wardrive): every node's again
      if (Wardrive.I.pick.isNotEmpty)
        Padding(
          padding: const EdgeInsets.fromLTRB(5, 0, 5, 6),
          child: SizedBox(height: 60, child: _LayerKey('SHOW ALL', icon: Ph.funnel, color: C.amber, on: true, onTap: () => Wardrive.I.setPick({}))),
        ),
      for (final d in all)
        Padding(
          padding: const EdgeInsets.fromLTRB(12, 9, 8, 9),
          child: Row(
            children: [
              Dot(d.dot, size: 13),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(d.name, style: _name),
                    const SizedBox(height: 3),
                    Text(d.found == null ? 'Off' : '${carCount(d.found!)} found', style: _under),
                    if (d.note case final n? when n.isNotEmpty) Text(n, style: _word.copyWith(fontSize: 15, letterSpacing: 0, color: C.amber)),
                  ],
                ),
              ),
              if (d.own) ...[
                const SizedBox(width: 8),
                SizedBox(
                  width: 78,
                  height: 62,
                  child: _LayerKey(d.on == null ? '...' : (d.on! ? 'ON' : 'OFF'), color: C.green, on: d.on == true, onTap: d.on == null ? null : () => unawaited(Board.I.wdSet(!d.on!))),
                ),
              ],
            ],
          ),
        ),
      if (all.isEmpty) const Padding(padding: EdgeInsets.all(20), child: Text('None heard yet', textAlign: TextAlign.center, style: _name)),
    ],
  );

  /// Keep the back target and the first row clear of Android Auto's own button.
  Widget _headed(String name, Widget child) {
    final mq = MediaQuery.of(context);
    final corner = mq.size.width >= mq.size.height ? CarHost.of(context).keyRoom(mq.devicePixelRatio, left: false) : 0.0;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(
          height: math.max(64, corner),
          child: Padding(
            padding: EdgeInsets.only(right: corner.ceilToDouble()),
            child: InkWell(
              key: const ValueKey('car-layers-back'),
              onTap: () => _go(_Layers.all),
              child: Row(
                children: [
                  const SizedBox(width: 12),
                  const Icon(Ph.arrowLeft, size: 28, color: C.text),
                  const SizedBox(width: 12),
                  Expanded(child: Text(name, style: _word)),
                ],
              ),
            ),
          ),
        ),
        Expanded(child: child),
      ],
    );
  }
}

/// Keys filling a room, all in view: two across beside the map, more under it.
class _Grid extends StatelessWidget {
  const _Grid(this.keys);
  final List<Widget> keys;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final n = box.maxWidth > box.maxHeight ? 4 : 2, rows = (keys.length / n).ceil();
      return Padding(
        padding: const EdgeInsets.all(3),
        child: Column(
          children: [
            for (var r = 0; r < rows; r++)
              Expanded(
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    for (var i = r * n; i < (r + 1) * n; i++)
                      Expanded(
                        child: i < keys.length ? Padding(padding: const EdgeInsets.all(3), child: keys[i]) : const SizedBox.shrink(),
                      ),
                  ],
                ),
              ),
          ],
        ),
      );
    },
  );
}

/// One of the map's switches: its picture (and what it stands at), its word under it; lit in its
/// colour while on, as on the map's own bar.
class _LayerKey extends StatelessWidget {
  const _LayerKey(this.word, {super.key, this.icon, this.pic, this.value, this.color, this.on = false, this.off = false, required this.onTap, this.onHold});
  final String word;
  final IconData? icon;
  final Widget Function(Color c, double size)? pic;
  final String? value;

  /// Its colour lit: the accent unless given.
  final Color? color;
  final bool on;

  /// Greyed out: the Recon cannot do it now (a tap says why, on its own page).
  final bool off;
  final VoidCallback? onTap;

  /// Held down, or a right click.
  final VoidCallback? onHold;

  static const _size = 27.0;

  @override
  Widget build(BuildContext context) {
    final lit = color ?? C.accent;
    final c = off ? C.off : (on ? lit : C.silk);
    final picture = pic?.call(c, _size) ?? (icon == null ? null : Icon(icon, size: _size, color: c));
    final head = picture != null || value != null;
    final label = Text(word, textAlign: TextAlign.center, style: _word.copyWith(fontSize: 16, letterSpacing: 0, color: off ? C.off : (on ? C.text : C.soft)));
    return Semantics(
      button: true,
      toggled: on,
      label: value == null ? word : '$word $value',
      excludeSemantics: true,
      child: Material(
        color: on ? Color.alphaBlend(lit.withValues(alpha: 0.10), C.bg) : C.bg,
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(5), side: on ? BorderSide(color: lit, width: 1.8) : const BorderSide(color: C.silkLine)),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: onTap,
          onLongPress: onHold,
          onSecondaryTap: onHold,
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 5),
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                if (head)
                  Flexible(
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          ?picture,
                          if (picture != null && value != null) const SizedBox(width: 7),
                          if (value != null) Text(value!, maxLines: 1, softWrap: false, style: _word.copyWith(fontSize: 16, letterSpacing: 0, color: on ? C.text : C.soft)),
                        ],
                      ),
                    ),
                  ),
                if (head) const SizedBox(height: 4),
                // Let multiword styles wrap, but keep a name like OpenStreetMap intact.
                if (head || !word.contains(' ')) FittedBox(fit: BoxFit.scaleDown, child: label) else label,
              ],
            ),
          ),
        ),
      ),
    );
  }
}

/// How long a detection counts as live, and how long a fresh one stands out.
const _liveS = 600.0, _freshS = 12.0;

/// Beside the map: the Recon's lamps, the live detections (the app's own list of them, newest
/// first), the drive's figures. Built once a second, and at once when one is caught.
class _Panel extends StatefulWidget {
  const _Panel({required this.drive, required this.onMore});
  final DriveKeys drive;
  final VoidCallback onMore;
  @override
  State<_Panel> createState() => _PanelState();
}

class _PanelState extends State<_Panel> {
  Timer? _tick;
  StreamSubscription<Object?>? _caught;
  bool _onView = true;

  @override
  void initState() {
    super.initState();
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => _draw());
    _caught = App.I.m.allAlerts.listen((_) => _draw());
    widget.drive.addListener(_draw);
    Wardrive.I.addListener(_soon);
  }

  // the recording started, paused or stopped: at once, not at the next second
  (bool, bool) _was = (false, false);
  void _soon() {
    final now = (Wardrive.I.running, Wardrive.I.paused);
    if (now == _was) return;
    _was = now;
    _draw();
  }

  void _draw() {
    if (mounted && _onView) setState(() {});
  }

  @override
  void dispose() {
    _tick?.cancel();
    _caught?.cancel();
    widget.drive.removeListener(_draw);
    Wardrive.I.removeListener(_soon);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    _onView = pageShown(context);
    final m = App.I.m;
    final live = allDetections(m, since: m.now - _liveS);
    return RepaintBoundary(
      child: ColoredBox(
        color: C.bg,
        child: Material(
          type: MaterialType.transparency,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const _Lamps(),
              Expanded(child: live.isEmpty ? const _Quiet() : _Live(live, now: m.now, onMore: widget.onMore)),
              CarFigures(carFigures(clockNow(), last: widget.drive.last)),
            ],
          ),
        ),
      ),
    );
  }
}

/// The Recon at a glance, as a dashboard's lamps: linked (and how), a GPS fix, its wardriver (and, red, that
/// the radio cannot keep what it finds). Green is well, amber is not yet, red is not there.
List<(IconData, String, Color)> carLamps() {
  final m = App.I.m, b = Board.I, live = isLive(m), state = linkStatus(m).$2, fix = gpsFixNow();
  final on = b.unified ? b.ctl.wdOn : null;
  final unkept = MacDb.full.value ? 'NO SPACE' : (MacDb.lost.value ? 'NOT KEPT' : null);
  return [
    (
      m.conns['usb']?.up == true ? Ph.usb : (m.conns['ble']?.up == true ? Ph.bluetooth : Ph.plugs),
      live ? 'RECON' : (state == C.amber ? 'LINKING' : 'NO RECON'),
      live ? C.green : state,
    ),
    (fix ? PhF.gpsFix : Ph.gpsSlash, fix ? 'GPS' : 'NO GPS', fix ? C.green : C.amber),
    if (unkept != null)
      (Ph.warning, unkept, C.red)
    else
      (on == true ? PhF.carProfile : Ph.carProfile, on == false ? 'WD OFF' : 'WD', !live ? C.red : (on == true ? C.green : C.amber)),
  ];
}

/// What [carLamps] go by.
final Listenable carLampsBy = Listenable.merge([App.I.m, Board.I, Wardrive.I, ReconGps.I, MacDb.full, MacDb.lost]);

class _Lamps extends StatelessWidget {
  const _Lamps({this.first = false});

  /// They begin at the screen's left edge.
  final bool first;

  /// Their height, the car's own key beside them whole.
  static double tall(BuildContext context, {double less = 1}) {
    final dpr = MediaQuery.devicePixelRatioOf(context);
    final host = CarHost.of(context);
    return [66 / less, for (final left in const [true, false]) host.keyRoom(dpr, left: left)].reduce(math.max);
  }

  // its wardriver is switched here as in the wardrivers' box on the phone
  void _third(BuildContext context) {
    if (MacDb.full.value || MacDb.lost.value) {
      showToast(
        context,
        SnackBar(
          content: Text(
            MacDb.full.value ? 'No room left on $theMachine: nothing found is kept until there is some.' : 'The storage of $theMachine takes nothing more: nothing found is kept.',
          ),
        ),
        drive: true,
      );
    } else if (Board.I.ctl.wdOn case final on?) {
      unawaited(Board.I.wdSet(!on));
    }
  }

  // as soon as one of them changes, not at the next second
  @override
  Widget build(BuildContext context) => SelectBuilder<String>(
    listenable: carLampsBy,
    select: () => carLamps().join(),
    builder: (context) {
      final l = carLamps();
      return SizedBox(
        height: tall(context),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (first) const _CarsKey(left: true),
            for (final (i, (icon, word, color)) in l.indexed)
              Expanded(
                child: _Lamp(
                  icon,
                  word,
                  color,
                  onTap: switch (i) {
                    0 => () => openSettings(context),
                    2 when MacDb.full.value || MacDb.lost.value || (Board.I.unified && Board.I.ctl.wdOn != null) => () => _third(context),
                    _ => null,
                  },
                ),
              ),
            const _CarsKey(left: false),
          ],
        ),
      );
    },
  );
}

/// The room of the car's own BACK key, where it comes up over the app in that upper corner (auto_whole).
class _CarsKey extends StatelessWidget {
  const _CarsKey({required this.left});
  final bool left;
  @override
  Widget build(BuildContext context) => SizedBox.square(dimension: CarHost.of(context).keyRoom(MediaQuery.devicePixelRatioOf(context), left: left));
}

class _Lamp extends StatelessWidget {
  const _Lamp(this.icon, this.word, this.color, {this.onTap});
  final IconData icon;
  final String word;
  final Color color;
  final VoidCallback? onTap;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: onTap,
    child: Column(
      mainAxisAlignment: MainAxisAlignment.center,
      children: [
        Icon(icon, size: 30, color: color),
        const SizedBox(height: 3),
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 5), // (clear of the next one's)
          child: FittedBox(fit: BoxFit.scaleDown, child: Text(word, maxLines: 1, softWrap: false, style: _word.copyWith(fontSize: 16, letterSpacing: 0, color: color))),
        ),
      ],
    ),
  );
}

/// The newest of [live] that fit, each whole: nothing to scroll while driving, and none cut at the
/// edge. How many more there are is a key to the app's own list.
class _Live extends StatelessWidget {
  const _Live(this.live, {required this.now, required this.onMore});
  final List<Det> live;
  final double now;
  final VoidCallback onMore;

  static const _moreH = 44.0;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final heights = [for (final d in live.take(12)) CarDet.height(d, box.maxWidth)];
      var n = 0;
      var h = 0.0;
      while (n < heights.length && h + heights[n] <= box.maxHeight) {
        h += heights[n++];
      }
      // room for the key under them, when some are left
      while (n > 1 && n < live.length && h + _moreH > box.maxHeight) {
        h -= heights[--n];
      }
      final more = live.length - n;
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final d in live.take(n)) CarDet(d, key: ValueKey(d.mac), fresh: now - d.ts < _freshS),
          if (more > 0 && h + _moreH <= box.maxHeight) ...[
            const Spacer(),
            SizedBox(
              height: _moreH,
              child: InkWell(
                key: const ValueKey('car-more'),
                onTap: onMore,
                child: Center(child: Text('$more MORE', style: _word.copyWith(color: C.accent))),
              ),
            ),
          ],
        ],
      );
    },
  );
}

/// A live detection, as the app's lists show one ([DetRow]): what it is, how long ago, how strong.
/// Its name wraps, never cut short. A fresh one stands out for a few seconds. A tap opens it.
class CarDet extends StatelessWidget {
  const CarDet(this.d, {super.key, this.fresh = false});
  final Det d;
  final bool fresh;

  static const _pad = EdgeInsets.fromLTRB(12, 9, 12, 9);
  static const _icon = 46.0, _gap = 11.0, _lead = 3.0;

  /// What it is; a drone by its own name.
  static String title(Det d) => (isDrone(d) ? detectionWhat(d.mac) : null) ?? deviceTitle(d.mac, d.descr);

  static double _textH(String s, TextStyle style, double width) {
    final t = TextPainter(text: TextSpan(text: s, style: style), textDirection: TextDirection.ltr)..layout(maxWidth: width);
    final h = t.height;
    t.dispose();
    return h;
  }

  // (a serial number has no place to break: one line, smaller)
  static const _least = 0.6;

  /// How tall it is at [width].
  static double height(Det d, double width) {
    final t = title(d), w = math.max(1.0, width - _pad.horizontal - _icon - _gap);
    final name = _textH(t, wholeWords(t, _name, w, TextScaler.noScaling, least: _least), w);
    return _pad.vertical + math.max(_icon, name + _lead + _textH('0', _under, 1000)).ceilToDouble();
  }

  @override
  Widget build(BuildContext context) {
    final drone = isDrone(d), kind = drone ? null : detKind(d);
    final a = ago(d.ts);
    return InkWell(
      onTap: () => openDevice(context, d.mac, drone: drone),
      child: Container(
        color: fresh ? C.hot.withValues(alpha: 0.12) : null,
        padding: _pad,
        child: Row(
          children: [
            IconTile(
              kind != null ? kindIcon(kind) : domIcon(d.dom, drone: drone),
              fresh ? C.hot : typeColor(d),
              size: _icon,
              art: drone ? 'assets/art/marker-mavic.png' : (kind?.kind == DetKind.person ? senseArt : null),
            ),
            const SizedBox(width: _gap),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  WholeWords(title(d), style: _name, least: _least),
                  const SizedBox(height: _lead),
                  Row(
                    children: [
                      Expanded(child: Text(a == 'now' ? 'now' : '$a ago', style: _under.copyWith(color: fresh ? C.hot : C.soft))),
                      if (d.rssi != null && !isSensed(d.type)) Transform.scale(scale: 1.6, alignment: Alignment.centerRight, child: RssiBar(d.rssi)),
                    ],
                  ),
                ],
              ),
            ),
          ],
        ),
      ),
    );
  }
}

/// No live detection: what to do when the Recon is not there, else that all is quiet.
class _Quiet extends StatelessWidget {
  const _Quiet();
  @override
  Widget build(BuildContext context) => SelectBuilder<bool>(
    listenable: App.I.m,
    select: () => isLive(App.I.m),
    builder: (context) {
      final linked = isLive(App.I.m);
      return Padding(
        padding: const EdgeInsets.symmetric(horizontal: 16),
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            Tinted('assets/art/eye.png', width: 104, fit: BoxFit.contain, color: linked ? C.accent : C.red),
            const SizedBox(height: 6),
            Text(linked ? 'Nothing caught' : (CarScreen.I.cast ? 'Switch the Recon on' : 'Plug in the Recon'), textAlign: TextAlign.center, style: _name),
            const SizedBox(height: 5),
            Text(linked ? 'in the last 10 minutes' : (CarScreen.I.cast ? 'near the phone' : 'any USB port of the radio'), textAlign: TextAlign.center, style: _under),
          ],
        ),
      );
    },
  );
}

/// The drive in figures, each with its word (and a colour of its own): how long, how many found, how far; the one
/// just stopped ([last]) for a minute after. Else what there is in all: the devices kept and the miles driven.
List<(String, String, Color?)> carFigures(double now, {WdSession? last}) {
  final w = Wardrive.I, s = w.current ?? last;
  String miles(double? metres) => wdMilesText(metres).replaceAll(' mi', '');
  String two(int v) => v.toString().padLeft(2, '0');
  if (s == null) return [(carCount(w.total), 'FOUND IN ALL', null), (miles(w.miles.allM), 'MILES IN ALL', null)];
  final paused = w.paused && s.id == w.currentId;
  final run = (s.ended ? s.duration : math.max(0.0, now - s.start)).floor(), hours = run ~/ 3600;
  return [
    // the hour's clock has no room for its seconds: it says it is hours
    (hours > 0 ? '$hours:${two(run % 3600 ~/ 60)}' : '${run ~/ 60}:${two(run % 60)}', paused ? 'PAUSED' : (hours > 0 ? 'HOURS' : 'TIME'), paused ? C.amber : null),
    (carCount(s.ended || w.onDb || w.pick.isEmpty ? s.size : w.inScope(session: s.id).length), 'FOUND', null),
    (miles(s.metres), 'MILES', null),
  ];
}

/// A count as it is said: 12,345.
String carCount(int n) {
  final s = '$n', b = StringBuffer();
  for (var i = 0; i < s.length; i++) {
    if (i > 0 && (s.length - i) % 3 == 0) b.write(',');
    b.write(s[i]);
  }
  return '$b';
}

/// Figures in a row, each over its word (and in a colour of its own), each as wide as it is.
class CarFigures extends StatelessWidget {
  const CarFigures(this.items, {super.key});
  final List<(String, String, Color?)> items;
  @override
  Widget build(BuildContext context) => SizedBox(
    height: 68,
    child: Row(
      mainAxisAlignment: MainAxisAlignment.spaceEvenly,
      children: [
        for (final (v, word, c) in items)
          Column(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Text(v, maxLines: 1, softWrap: false, style: _figure.copyWith(color: c)),
              const SizedBox(height: 1),
              Text(word, maxLines: 1, softWrap: false, style: _word.copyWith(fontSize: 15, letterSpacing: 0, color: c ?? C.soft)),
            ],
          ),
      ],
    ),
  );
}

/// The way about a car's screen from any page: the shell (main.dart) sets it. Each closes the pages
/// over the tabs first.
class CarNav {
  static VoidCallback? onDrive, onMenu, onSearch;

  static void _go(BuildContext context, VoidCallback? to) {
    Navigator.of(context).popUntil((r) => r.isFirst);
    to?.call();
  }

  static void drive(BuildContext context) => _go(context, onDrive);
  static void menu(BuildContext context) => _go(context, onMenu);
  static void search(BuildContext context) => _go(context, onSearch);
}

/// A page of the app on a car's screen: the keys down the driver's side (along the bottom of a
/// screen built upright), the same six in the same places on every page, and all the rest of the
/// screen for [child]. The first key is where you are: [here], lit, or over a page opened from
/// another the way back ([onBack]). MENU is where the drive page has it.
class CarPage extends StatelessWidget {
  const CarPage({super.key, this.here, this.onBack, this.at, required this.child});
  final CarItem? here;
  final VoidCallback? onBack;

  /// The key of the page on view, when it has one of them: 'alerts', 'settings'.
  final String? at;
  final Widget child;

  @override
  Widget build(BuildContext context) {
    final mq = MediaQuery.of(context);
    final wide = mq.size.width >= mq.size.height;
    // the keys as large as on the drive page: in the car's own scale, not the pages'
    final room = wide ? Size(carKeysW / carPages + mq.padding.left, mq.size.height) : Size(mq.size.width, carKeysH / carPages + mq.padding.bottom);
    final keys = SizedBox.fromSize(
      size: room,
      child: MediaQuery(
        data: mq.copyWith(
          size: room,
          textScaler: TextScaler.noScaling,
          padding: wide ? mq.padding.copyWith(right: 0) : mq.padding.copyWith(top: 0),
        ),
        child: _Larger(1 / carPages, child: _PageKeys(here: here, onBack: onBack, at: at, across: !wide)),
      ),
    );
    final page = MediaQuery(
      data: mq.copyWith(
        size: wide ? Size(mq.size.width - room.width, mq.size.height) : Size(mq.size.width, mq.size.height - room.height),
        padding: wide ? mq.padding.copyWith(left: 0) : mq.padding.copyWith(bottom: 0),
        viewInsets: EdgeInsets.zero,
      ),
      // (the keys along the bottom of an upright screen are under the keyboard already)
      child: Builder(builder: (context) => _underLamps(context, _Typed(keyboard: math.max(0, mq.viewInsets.bottom - (wide ? 0 : room.height)), child: child), rail: wide)),
    );
    // Resizing into split screen can move the rail to the bottom while the
    // keyboard is open. Preserve the page element and the focused field.
    return Flex(
      direction: wide ? Axis.horizontal : Axis.vertical,
      verticalDirection: wide ? VerticalDirection.down : VerticalDirection.up,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [keys, Expanded(child: page)],
    );
  }
}

/// On a car's own screen (auto_whole) a page stands under the drive page's lamps, with their room for the car's BACK key,
/// which comes up in the corner over whatever is there.
Widget _underLamps(BuildContext context, Widget page, {required bool rail}) {
  if (!CarScreen.I.cast) return page;
  final mq = MediaQuery.of(context);
  // Keep the page mounted, including its focus and scroll position, when
  // the host moves its button onto the rail and the lamps are no longer needed.
  final tall = rail && CarHost.of(context).keyLeft ? 0.0 : _Lamps.tall(context, less: carPages);
  return Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      SizedBox(height: mq.padding.top),
      SizedBox(
        height: tall,
        child: tall == 0
            ? null
            : MediaQuery(
                data: mq.copyWith(size: Size(mq.size.width, tall), padding: EdgeInsets.zero, viewInsets: EdgeInsets.zero, textScaler: TextScaler.noScaling),
                child: _Larger(1 / carPages, child: _Lamps(first: !rail)),
              ),
      ),
      Expanded(
        child: MediaQuery(
          data: mq.copyWith(size: Size(mq.size.width, mq.size.height - mq.padding.top - tall), padding: mq.padding.copyWith(top: 0)),
          child: page,
        ),
      ),
    ],
  );
}

/// A page with the on-screen keyboard up: it ends above it while one of its own fields is typed into. Under
/// a box or a sheet that has the keyboard it stays as it is, and so do the keys beside it: a radio's
/// keyboard takes half of the screen, and a page pressed into the other half is no page.
class _Typed extends StatefulWidget {
  const _Typed({required this.keyboard, required this.child});
  final double keyboard;
  final Widget child;
  @override
  State<_Typed> createState() => _TypedState();
}

class _TypedState extends State<_Typed> {
  bool _own = false;

  void _look() {
    final at = FocusManager.instance.primaryFocus?.context;
    final own = at != null && at.mounted && identical(at.findAncestorStateOfType<_TypedState>(), this);
    if (own != _own && mounted) setState(() => _own = own);
  }

  @override
  void initState() {
    super.initState();
    FocusManager.instance.addListener(_look);
  }

  @override
  void dispose() {
    FocusManager.instance.removeListener(_look);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Padding(
    padding: EdgeInsets.only(bottom: _own ? widget.keyboard : 0),
    child: CarTyping(on: _own && widget.keyboard > 0, child: widget.child),
  );
}

/// An alert on a page of the app: a strip along its bottom for a few seconds, so nothing on the page moves
/// and nothing waits for an answer. A tap opens what was caught, the cross takes it away; either takes it
/// off the count ALERTS wears. It stands clear of a box to type in and of the keys along a map's foot
/// ([CarFoot]), and while a box is typed into there is none: the count and the sound say it. The drive page
/// has its own list and shows none.
class CarAlert extends StatefulWidget {
  const CarAlert({super.key, required this.child});
  final Widget child;

  /// How long one stays.
  static const shown = Duration(seconds: 8);
  static bool get visible => _CarAlertState._up.value != null;

  @override
  State<CarAlert> createState() => _CarAlertState();
}

class _CarAlertState extends State<CarAlert> {
  /// The one up now: one for every page (a page opened meanwhile shows it too).
  static final _up = ValueNotifier<Alert?>(null);
  static Timer? _gone;
  static void _down() {
    _gone?.cancel();
    _gone = null;
    _up.value = null;
  }

  late final Model _m = App.I.m;
  final _feet = CarFeet();
  StreamSubscription<Alert>? _new;
  static int _pages = 0;

  @override
  void initState() {
    super.initState();
    _pages++;
    _new = _m.alertStream.listen((a) {
      _up.value = a;
      _gone?.cancel();
      _gone = Timer(CarAlert.shown, _down);
    });
    _m.addListener(_seen);
  }

  // dismissed on the Alerts page, cleared on the board, or all silenced meanwhile
  void _seen() {
    final a = _up.value;
    if (a != null && (_m.alertsUnacked == 0 || _m.muteAll || !_m.alerts.contains(a))) _down();
  }

  @override
  void dispose() {
    _new?.cancel();
    _m.removeListener(_seen);
    super.dispose(); // (the last page gone, with the strip still up: nothing left to show it)
    if (--_pages == 0) _down();
  }

  void _take(Alert a, {bool open = false}) {
    _down();
    _m.alertsDismissed(1);
    if (open) openDevice(context, a.det.mac, drone: isDrone(a.det));
  }

  @override
  Widget build(BuildContext context) {
    final typing = CarTyping.of(context), foot = MediaQuery.paddingOf(context).bottom;
    return Stack(
      fit: StackFit.expand,
      children: [
        CarFeetOf(feet: _feet, child: widget.child),
        ListenableBuilder(
          listenable: Listenable.merge([_up, _feet.height]),
          builder: (context, _) => switch (_up.value) {
            final a? when !typing => Positioned(left: 8, right: 8, bottom: 8 + math.max(foot, _feet.height.value), child: _strip(a)),
            _ => const SizedBox.shrink(),
          },
        ),
      ],
    );
  }

  Widget _strip(Alert a) => Material(
    key: const ValueKey('car-alert'),
    color: Color.alphaBlend(C.hot.withValues(alpha: 0.12), C.bg),
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(6), side: const BorderSide(color: C.hot)),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: () => _take(a, open: true),
      child: Row(
        children: [
          const SizedBox(width: 12),
          const Icon(PhF.warning, color: C.hot, size: 24),
          const SizedBox(width: 12),
          Expanded(
            child: Padding(
              padding: const EdgeInsets.symmetric(vertical: 7),
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(alertHead(a), style: T.row.copyWith(color: C.hot)),
                  Text(alertLine(a, _m), style: T.meta.copyWith(color: C.soft)),
                ],
              ),
            ),
          ),
          InkWell(
            key: const ValueKey('car-alert-off'),
            onTap: () => _take(a),
            child: const SizedBox(width: 60, height: 50, child: Icon(Ph.x, size: 24, color: C.text)),
          ),
        ],
      ),
    ),
  );
}

class _PageKeys extends StatelessWidget {
  const _PageKeys({this.here, this.onBack, this.at, required this.across});
  final CarItem? here;
  final VoidCallback? onBack;
  final String? at;
  final bool across;

  static (int, bool, bool, bool, Color, int) _now() {
    final m = App.I.m, w = Wardrive.I;
    return (m.alertsUnacked, w.running, w.paused, isLive(m), linkStatus(m).$2, reconTheme.value);
  }

  @override
  Widget build(BuildContext context) => SelectBuilder<((int, bool, bool, bool, Color, int), bool)>(
    listenable: Listenable.merge([App.I.m, Wardrive.I, reconTheme, AutoFinger.I.holds]),
    select: () => (_now(), AutoFinger.I.holds.value),
    builder: (context) {
      final (n, running, paused, live, state, _) = _now();
      final here = this.here;
      Widget lamp(Color c) => Container(
        width: 13,
        height: 13,
        decoration: BoxDecoration(color: c, shape: BoxShape.circle, border: Border.all(color: C.bg, width: 2)),
      );
      final keys = [
        if (onBack != null)
          CarKey(key: const ValueKey('car-back'), icon: Ph.arrowLeft, word: 'BACK', onTap: onBack, across: across)
        else if (here != null)
          CarKey(key: const ValueKey('car-here'), pic: here.icon, word: here.word, color: C.accent, lit: true, onTap: () {}, across: across),
        // the drive that is being recorded goes on while another page is on view
        CarKey(
          key: const ValueKey('car-drive'),
          icon: PhF.steeringWheel,
          word: 'DRIVE',
          onTap: () => CarNav.drive(context),
          badge: running ? lamp(paused ? C.amber : C.red) : null,
          across: across,
        ),
        CarKey(key: const ValueKey('car-search'), icon: Ph.magnifyingGlass, word: 'SEARCH', onTap: () => CarNav.search(context), across: across),
        CarKey(
          key: const ValueKey('car-alerts'),
          icon: n > 0 ? PhF.bellRinging : Ph.bell,
          word: 'ALERTS',
          color: n > 0 ? C.hot : C.text,
          lit: at == 'alerts',
          onTap: () => openAlerts(context),
          badge: n > 0 ? countBadge(n, C.red) : null,
          across: across,
        ),
        // what the Recon's lamp on the drive page opens, with its lamp
        CarKey(
          key: const ValueKey('car-settings'),
          icon: Ph.gearSix,
          word: 'SETTINGS',
          lit: at == 'settings',
          onTap: () => openSettings(context),
          badge: lamp(live ? C.green : state),
          across: across,
        ),
        // (a finger held down, which a car's own screen does not tell: for the next tap)
        if (CarScreen.I.cast)
          CarKey(
            key: const ValueKey('car-hold'),
            icon: Ph.handTap,
            word: 'HOLD',
            color: AutoFinger.I.holds.value ? C.accent : C.text,
            lit: AutoFinger.I.holds.value,
            onTap: () => AutoFinger.I.holds.value = !AutoFinger.I.holds.value && !AutoFinger.I.pressing,
            across: across,
          ),
        CarKey(key: const ValueKey('car-menu-key'), icon: Ph.squaresFour, word: 'MENU', onTap: () => CarNav.menu(context), across: across),
      ];
      return DecoratedBox(
        decoration: railGround(rail: !across),
        child: Material(
          type: MaterialType.transparency,
          child: SafeArea(
            child: across
                ? Row(crossAxisAlignment: CrossAxisAlignment.stretch, children: [for (final k in keys) Expanded(child: k)])
                : Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [const _CarsKey(left: true), for (final k in keys) Expanded(child: k)]),
          ),
        ),
      );
    },
  );
}

/// One of the menu's keys.
class CarItem {
  const CarItem(this.word, this.icon, this.onTap, {this.on = false, this.off = false, this.badge});
  final String word;

  /// Its picture, drawn [size] large in the colour given.
  final Widget Function(Color c, double size) icon;
  final VoidCallback onTap;
  final bool on; // the page on view, of the app's tabs
  final bool off; // greyed out, no taps: what the board on the radio cannot do
  final Widget? badge;
}

/// The app's pages as a grid of big keys, all on the one screen.
class CarMenu extends StatelessWidget {
  const CarMenu({super.key, required this.items});
  final List<CarItem> items;

  /// How many keys across make the largest keys of [n] in a room this size.
  static int across(Size room, int n) {
    var best = 1;
    var most = 0.0;
    for (var c = 1; c <= n; c++) {
      final size = math.min(room.width / c / 1.3, room.height / (n / c).ceil());
      if (size > most + 0.5) (best, most) = (c, size);
    }
    return best;
  }

  @override
  Widget build(BuildContext context) => _Larger(1 / carPages, child: Builder(builder: _page));

  Widget _page(BuildContext context) => MediaQuery.withNoTextScaling(
    child: SafeArea(
      child: Padding(
        padding: const EdgeInsets.all(6),
        child: LayoutBuilder(
          builder: (context, all) {
            final box = CarScreen.I.cast ? all.deflate(EdgeInsets.only(top: _Lamps.tall(context))) : all;
            final n = across(box.biggest, items.length), rows = (items.length / n).ceil();
            return Column(
              children: [
                if (CarScreen.I.cast) const _Lamps(first: true),
                for (var r = 0; r < rows; r++)
                  Expanded(
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        for (var i = r * n; i < (r + 1) * n; i++) Expanded(child: i < items.length ? _cell(items[i], box.maxHeight / rows) : const SizedBox.shrink()),
                      ],
                    ),
                  ),
              ],
            );
          },
        ),
      ),
    ),
  );

  Widget _cell(CarItem it, double tall) {
    final size = (tall * 0.42).clamp(40.0, 72.0);
    return Padding(
      padding: const EdgeInsets.all(5),
      child: Material(
        color: C.bg.withValues(alpha: 0.72),
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(6), side: const BorderSide(color: C.silkLine)),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: it.off ? null : it.onTap,
          child: Center(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Stack(
                  clipBehavior: Clip.none,
                  children: [
                    SizedBox(width: size * 1.4, height: size, child: Center(child: it.icon(it.off ? C.off : C.accent, size))),
                    if (it.badge != null) Positioned(right: -6, top: -4, child: it.badge!),
                  ],
                ),
                SizedBox(height: size * 0.14),
                FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(it.word, maxLines: 1, softWrap: false, style: _word.copyWith(fontSize: 19, color: it.off ? C.off : C.title)),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}
