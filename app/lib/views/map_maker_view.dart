import 'adsb_module.dart';
import 'air_map.dart';
// Saves a map (Settings > Map, and the MAP tab's save button): for the app's own map with no internet, for
// the Recon's SD card, or for both. A frame on the map, over the very pictures that will be saved, names
// over them to find the place by; the map slides and zooms under the frame, and its corners drag. Beside
// it what the map comes to (tiles, size, time), how close in it goes, and where to, a switch each: this
// machine, and the card, which shows by itself when it goes in. Then data/map_maker.dart makes the map and
// writes the card; the page only shows how that goes, and can be left meanwhile.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart' hide Path;

import '../data/desk.dart';
import '../data/map_area.dart';
import '../data/map_maker.dart';
import '../data/saved_maps.dart';
import '../data/sd_card.dart';
import '../data/tiles.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show askText, confirm;
import 'map_edit.dart' show preciseFix;
import 'map_layers.dart' show worldOnly;
import 'map_view.dart' show MapCredit, fleetCenter, layerTiles, nodeMarkers;
import 'saved_maps_view.dart';

/// Opens [MapMakerView], its map at [at] (the MAP tab's own place) when given. [card]: for a card before
/// all.
Future<void> openMapMaker(BuildContext context, {LatLng? at, double? zoom, bool card = false}) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => MapMakerView(at: at, zoom: zoom, card: card)));

/// The row that opens it: what it is for, or how the map being made is doing. Among the Recon's own
/// ([card]) it is the card's, and greyed out where there is no way to one, with what to use instead.
class MapMakerTile extends StatelessWidget {
  const MapMakerTile({super.key, this.card = false});
  final bool card;
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: MapMaker.I,
    builder: (context, _) {
      final cannot = card ? CardReader.I.cannot : null;
      return Tile(
        key: const ValueKey('map-maker'),
        off: cannot != null,
        icon: card ? Ph.simCard : Ph.mapTrifold,
        color: C.accent,
        title: card ? 'Put maps on the SD card' : 'Save a map',
        subtitle: Text(
          cannot ??
              mapMakerSays(MapMaker.I) ??
              (card ? "Pick an area, and its satellite pictures go on a microSD card for the Recon's MAP." : "Satellite pictures of an area: for this app with no internet, and for the Recon's SD card."),
          style: T.meta,
        ),
        onTap: () => openMapMaker(context, card: card),
      );
    },
  );
}

/// How the map being made is doing, in a line; null with none.
String? mapMakerSays(MapMaker k) {
  final p = '${(k.progress * 100).floor()}%';
  return switch (k.stage) {
    MakerStage.none => null,
    MakerStage.getting => '${k.job!.name}: getting the pictures, $p',
    MakerStage.writing => '${k.job!.name}: writing it, $p',
    MakerStage.stopped when k.allHere => '${k.job!.name}: ready for the card',
    MakerStage.stopped => '${k.job!.name}: stopped at $p',
    MakerStage.done => '${k.job!.name}: ${[if (k.job!.keep) 'saved on $thisMachine', if (k.onCard.isNotEmpty) k.card?.folder == true ? 'in the folder' : 'on the card'].join(', and ')}',
  };
}

/// The page left with a map under way, which goes on by itself: how it ended is said wherever the app
/// is then, once.
void _sayAtTheEnd(MapMaker k) {
  if (identical(_toSay, k)) return;
  _toSay = k;
  late final VoidCallback told;
  told = () {
    if (k.busy) return;
    k.removeListener(told);
    _toSay = null;
    if (_MapMakerViewState._open > 0) return;
    if (mapMakerSays(k) case final s?) App.I.m.toast(k.problem.isEmpty ? s : '${k.job!.name}: ${k.problem}');
  };
  k.addListener(told);
}

MapMaker? _toSay;

/// What the page's map shows: the pictures as they will be, and names over them. (The Recon's map has
/// the pictures only.)
final _layer = () {
  final l = layerById(usgsImagery.layer);
  return MapLayer(l.id, l.name, l.url, maxZoom: l.maxZoom, labels: 'esri-labels', credit: l.credit, links: l.links);
}();

class MapMakerView extends StatefulWidget {
  const MapMakerView({super.key, this.at, this.zoom, this.card = false});

  /// Where the map opens, when it comes from a map.
  final LatLng? at;
  final double? zoom;

  /// It is for a card before all: one that has to be formatted first is gone on with too.
  final bool card;
  @override
  State<MapMakerView> createState() => _MapMakerViewState();
}

class _MapMakerViewState extends State<MapMakerView> with WidgetsBindingObserver {
  static int _open = 0;
  final k = MapMaker.I;
  final ctl = MapController();

  /// The same ones for as long as the page is open: it is built again with every step of a map under
  /// way, and its tiles are then left as they are.
  final _pictures = layerTiles(_layer);

  /// What is in the frame now.
  final _area = ValueNotifier<MapArea?>(null);
  EdgeInsets? _in; // the frame: how far in from each side of the map it is
  Size _box = Size.zero;
  bool _ready = false, _loaded = false, _fixing = false;
  bool _tight = false; // a small phone, or window: less air, so it all fits

  /// Picking another map while one that stopped is still here.
  bool _another = false;

  int _want = usgsImagery.maxZoom; // how close in, as far as the area lets it
  String? _named;
  bool _app = true; // it is for the app's own map too
  bool? _onCard; // and for the card; null until it is said

  List<CardInfo> _cards = const [];
  OwnSlot _slot = OwnSlot.none; // a phone, with no card picked
  CardInfo? _folder; // picked, not found
  String _sel = ''; // the one to write to, by id
  String _out = ''; // ejected, by what it is known by after that: safe to take out
  bool _left = false; // and it has been taken out
  bool _same = false; // the card just written has not been out since
  String _said = ''; // why a pick or an eject did not work
  Timer? _look;
  bool _looking = false, _fresh = false;
  bool _asking = false, _formatting = false;
  double? _formatted; // how far, where that is known
  String _after = ''; // a card was formatted: what to do with it, until it is here
  int _outs = 0; // cards ejected so far

  bool get _picking => k.stage == MakerStage.none || _another;

  /// Its name: the one given to it, else one no other map here has.
  String get _name {
    if (_named case final n?) return n;
    final had = {for (final m in k.maps.all) m.job.name};
    for (var n = 1; ; n++) {
      final name = n == 1 ? 'Map' : 'Map $n';
      if (!had.contains(name)) return name;
    }
  }

  /// Where it goes: the app's own map; the card that is picked. A card shows up switched on when it is good
  /// as it is: one to be formatted first may be in for something else.
  bool get _toApp => _picking ? _app : k.job!.keep;
  bool get _toCard => _picking ? _onCard ?? (widget.card || (_card?.good ?? true)) : k.job!.card;

  void _sendApp(bool on) => _picking ? setState(() => _app = on) : unawaited(k.want(keep: on));
  void _sendCard(bool on) {
    if (_picking) return setState(() => _onCard = on);
    if (k.stage != MakerStage.done) unawaited(k.want(card: on)); // (done: it is picked for one more)
  }

  @override
  void initState() {
    super.initState();
    _open++;
    WidgetsBinding.instance.addObserver(this);
    k.addListener(_told);
    unawaited(
      k.load().then((_) {
        if (!mounted) return;
        setState(() => _loaded = true);
        _aim();
        unawaited(_folderAgain());
      }),
    );
    unawaited(_lookNow(fresh: true));
    _look = Timer.periodic(const Duration(seconds: 2), (_) {
      final life = WidgetsBinding.instance.lifecycleState ?? AppLifecycleState.resumed;
      if (!_formatting && (CardReader.I.finds || life == AppLifecycleState.resumed)) unawaited(_lookNow()); // (not from a pocket)
    });
  }

  @override
  void dispose() {
    _open--;
    _look?.cancel();
    k.removeListener(_told);
    if (k.busy) _sayAtTheEnd(k);
    k.pageClosed();
    WidgetsBinding.instance.removeObserver(this);
    _area.dispose();
    super.dispose();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed && !_formatting) unawaited(_lookNow(fresh: true)); // room made on it, elsewhere
  }

  MakerStage _was = MakerStage.none;
  MapJob? _job;
  void _told() {
    if (!mounted) return;
    if (!identical(_job, k.job)) {
      _job = k.job;
      if (k.stage == MakerStage.stopped) _backToIt(); // another one, out of the saved maps
    }
    if (k.stage == MakerStage.done && _was != MakerStage.done) _same = true;
    if (k.fault != null) unawaited(_lookNow(fresh: true)); // whether it is still in, at once
    if (k.running) _another = false;
    _was = k.stage;
    setState(() {});
  }

  // ------------------------------------------------------------------- the card

  Future<void> _lookNow({bool fresh = false}) async {
    _fresh |= fresh; // (while it looks: the next time)
    if (_looking) return;
    _looking = true;
    try {
      final outs = _outs, anew = _fresh;
      _fresh = false;
      final l = await CardReader.I.cards(fresh: anew);
      final slot = l.isEmpty ? await CardReader.I.slot() : OwnSlot.none;
      if (!mounted || outs != _outs) return; // (a card was ejected meanwhile: it may still be in this list)
      final back = l.any((c) => _ejected(c) && (_left || !c.closed)); // (Linux still has it while it is in)
      if (_out.isNotEmpty && !l.any(_ejected)) _left = true;
      if (!back && slot == _slot && _alike(l, _cards)) return;
      setState(() {
        _slot = slot;
        if (back) _out = '';
        if (!l.any((c) => c.id == k.card?.id)) _same = false;
        if (l.any((c) => c.good)) _after = '';
        _cards = l;
      });
    } finally {
      _looking = false;
    }
  }

  static bool _alike(List<CardInfo> a, List<CardInfo> b) => a.length == b.length && [for (var i = 0; i < a.length; i++) a[i] == b[i]].every((x) => x);

  bool _ejected(CardInfo c) => _out.isNotEmpty && (c.device == _out || c.whole == _out || c.id == _out);

  /// Every place a map can go: the cards that are in, but for one that was ejected and is not out yet;
  /// and a folder that was picked.
  List<CardInfo> get _places => [
    for (final c in _cards)
      if (!(c.closed && _ejected(c))) c,
    if (_folder != null && !_cards.any((c) => c.id == _folder!.id)) _folder!,
  ];

  CardInfo? get _card {
    final l = _places;
    return l.where((c) => c.id == _sel).firstOrNull ?? l.where((c) => c.good).firstOrNull ?? l.firstOrNull;
  }

  /// The one it is written to.
  CardInfo? get _target => _toCard ? _card : null;

  // The folder a map stopped part of the way goes to, picked before this page was opened: still its place.
  Future<void> _folderAgain() async {
    final to = k.card;
    if (k.job == null || to == null || !to.folder || !CardReader.I.finds) return;
    final f = await CardReader.I.folder(to.id);
    if (!mounted || f == null || _folder != null) return;
    setState(() {
      _folder = f;
      _sel = f.id;
    });
  }

  Future<void> _pickPlace() async {
    setState(() => _said = '');
    try {
      final c = await CardReader.I.pick();
      if (!mounted || c == null) return;
      setState(() {
        CardReader.I.finds ? _folder = c : _cards = [c];
        _sel = c.id;
        _out = _after = '';
      });
      _sendCard(true);
    } on CardError catch (e) {
      if (mounted) setState(() => _said = 'That did not work: ${e.said.isEmpty ? e.why.name : e.said}.');
    }
    await _lookNow();
  }

  Future<void> _eject(CardInfo c) async {
    setState(() => _said = '');
    final why = await CardReader.I.eject(c);
    if (!mounted) return;
    setState(() {
      if (why == null) {
        _out = [c.device, c.whole, c.id].firstWhere((x) => x.isNotEmpty);
        _left = false;
        _outs++;
        _same = false;
        _cards = [for (final x in _cards) if (x.id != c.id) x];
      } else {
        _said = 'The card was not let go: $why';
      }
    });
    await _lookNow();
  }

  /// Card [c] formatted for a Recon; on a phone with none here, the one in its reader. It says once what
  /// goes, and of which card.
  Future<void> _format([CardInfo? c]) async {
    if (_asking || _formatting) return;
    final r = CardReader.I, picked = c != null;
    _asking = true;
    setState(() => _said = _after = '');
    try {
      final it = c ?? await r.inReader();
      if (!mounted) return;
      if (it.locked) throw const CardError(CardFail.locked);
      final size = it.all == null ? '' : '${sizeText(it.all!)} ';
      if (!await confirm(context, 'Format ${it.name}?', 'Everything on this ${size}card goes, for good. It is empty then, and ready for a Recon.', yes: 'Format')) return;
      if (!mounted) return;
      setState(() {
        _formatting = true;
        _formatted = null;
      });
      await r.format(it, step: (x) {
        if (mounted) setState(() => _formatted = x);
      });
      // it goes out and comes in again, as the system has it
      CardInfo? now;
      for (var i = 0; i < 30 && mounted && now == null; i++) {
        if (i > 0) await Future<void>.delayed(const Duration(milliseconds: 500));
        await _lookNow(fresh: true);
        now = _cards.where((x) => x.whole == it.whole && x.good).firstOrNull;
        if (!picked) break;
      }
      if (!mounted) return;
      setState(() {
        _sel = now?.id ?? '';
        if (now == null) _after = picked ? 'Take it out, and put it back in.' : 'Now pick it: press Use this folder, then Allow.';
      });
      _sendCard(true);
    } on CardError catch (e) {
      final why = switch (e.why) {
        CardFail.gone => e.said.isEmpty ? 'it is not there any more' : e.said,
        CardFail.locked => 'it is locked. Slide the little switch on its adapter the other way',
        CardFail.busy => 'something on $thisMachine has it open. Close that, and try again',
        _ => e.said.isEmpty ? e.why.name : e.said,
      };
      _said = 'The card was not formatted: $why.${deskBuild && (e.why == CardFail.other || e.why == CardFail.denied) ? ' By hand: ${MapMaker.byHand}' : ''}';
    } finally {
      if (!picked) await r.giveBack();
      _asking = _formatting = false;
      if (mounted) setState(() {});
    }
  }

  // ------------------------------------------------------------------- the map

  // the least the frame is across and down; how near it goes to the map's sides: clear of the map's
  // buttons on the right, and of its credit at the bottom
  static const _least = 90.0, _edge = EdgeInsets.fromLTRB(14, 14, 66, 14 + MapCredit.height);

  EdgeInsets _fit(EdgeInsets i, Size s) {
    (double, double) keep(double a, double b, double leastA, double leastB, double all) {
      a = math.max(a, leastA);
      b = math.max(b, leastB);
      final over = a + b + _least - all;
      if (over <= 0) return (a, b);
      // too small a map for it: both sides give, as far as they go
      final fromA = math.min(over / 2, a - leastA), fromB = math.min(over - fromA, b - leastB);
      return (a - math.min(over - fromB, a - leastA), b - fromB);
    }

    final (l, r) = keep(i.left, i.right, _edge.left, _edge.right, s.width);
    final (t, b) = keep(i.top, i.bottom, _edge.top, _edge.bottom, s.height);
    return EdgeInsets.fromLTRB(l, t, r, b);
  }

  Rect get _frame {
    final i = _in ?? EdgeInsets.zero;
    return Rect.fromLTRB(i.left, i.top, _box.width - i.right, _box.height - i.bottom);
  }

  // the map moved, its box changed, or the frame did
  void _measure() {
    if (SchedulerBinding.instance.schedulerPhase == SchedulerPhase.persistentCallbacks) {
      SchedulerBinding.instance.addPostFrameCallback((_) => _measure());
      return;
    }
    if (!mounted || !_ready || _box.isEmpty) return;
    final cam = ctl.camera, f = _frame;
    final a = cam.screenOffsetToLatLng(f.topLeft), b = cam.screenOffsetToLatLng(f.bottomRight);
    _area.value = boxOf(a.latitude, a.longitude, b.latitude, b.longitude);
  }

  /// The map put where it starts: over the map that is here, else where it was asked to open, else the
  /// last area made.
  void _aim() {
    if (!_ready || !_loaded) return;
    final j = _picking ? null : k.job, a = j?.area ?? (widget.at == null ? k.last?.area : null);
    if (a != null) _show(a);
    _measure();
  }

  void _show(MapArea a) => ctl.fitCamera(
    CameraFit.bounds(
      bounds: LatLngBounds(LatLng(a.south, a.west), LatLng(a.north, a.east)),
      padding: _picking ? _in ?? EdgeInsets.zero : _edge + const EdgeInsets.all(12),
      maxZoom: 17,
    ),
  );

  void _backToIt() {
    setState(() => _another = false);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted && k.job != null) _show(k.job!.area);
    });
  }

  Future<void> _whereIAm() async {
    final m = App.I.m;
    setState(() => _fixing = true);
    final f = await preciseFix(wait: const Duration(seconds: 6));
    if (!mounted) return;
    setState(() => _fixing = false);
    if (f == null) return m.toast("$theMachine can't tell where it is (location off or not allowed)");
    ctl.move(LatLng(f.$1, f.$2), math.max(ctl.camera.zoom, 10));
  }

  void _zoomBy(double by) => ctl.move(ctl.camera.center, (ctl.camera.zoom + by).clamp(2.0, 18.0));

  void _drag(Alignment corner, Offset by) {
    final i = _in!;
    final w = _box.width - _least, h = _box.height - _least;
    setState(() {
      _in = _fit(
        EdgeInsets.fromLTRB(
          corner.x < 0 ? (i.left + by.dx).clamp(_edge.left, math.max(_edge.left, w - i.right)) : i.left,
          corner.y < 0 ? (i.top + by.dy).clamp(_edge.top, math.max(_edge.top, h - i.bottom)) : i.top,
          corner.x > 0 ? (i.right - by.dx).clamp(_edge.right, math.max(_edge.right, w - i.left)) : i.right,
          corner.y > 0 ? (i.bottom - by.dy).clamp(_edge.bottom, math.max(_edge.bottom, h - i.top)) : i.bottom,
        ),
        _box,
      );
    });
    _measure();
  }

  // ------------------------------------------------------------------- the page

  @override
  Widget build(BuildContext context) => BarPage(
    title: 'Save a map',
    actions: [
      ListenableBuilder(
        listenable: k.maps,
        builder: (context, _) => k.maps.all.isEmpty ? const SizedBox.shrink() : IconButton(tooltip: 'Saved maps', icon: const Icon(Ph.stack), onPressed: () => openSavedMaps(context, onMaker: true)),
      ),
    ],
    body: LayoutBuilder(
      builder: (context, box) {
        final wide = box.maxWidth >= 700;
        _tight = box.maxHeight < 620;
        final says = _picking ? ValueListenableBuilder(valueListenable: _area, builder: (context, a, _) => _pickPanel(a)) : _jobPanel();
        // a car's low, wide screen: the map the higher of the two, beside what is asked of it
        if (CarSplit.of(context)) return CarSplit(sideW: (box.maxWidth * 0.44).clamp(250.0, 340.0), side: [says], child: _map());
        final panel = SafeArea(
          top: false,
          left: !wide,
          child: SingleChildScrollView(padding: const EdgeInsets.fromLTRB(16, 8, 16, 10), child: says),
        );
        return wide
            ? Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(child: _map()),
                  Container(width: 1, color: C.silkLine),
                  SizedBox(width: math.min(400, box.maxWidth * 0.45), child: panel),
                ],
              )
            : Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(child: _map()),
                  Container(height: 1, color: C.silkLine),
                  ConstrainedBox(
                    constraints: BoxConstraints(maxHeight: box.maxHeight * 0.66),
                    child: panel,
                  ),
                ],
              );
      },
    ),
  );

  Widget _map() => LayoutBuilder(
    builder: (context, box) {
      if (box.biggest != _box) {
        _box = box.biggest;
        final m = (_box.shortestSide * 0.12).clamp(22.0, 64.0);
        _in = _fit(_in ?? EdgeInsets.all(m), _box);
        _measure();
      }
      final at = widget.at ?? fleetCenter();
      final j = _picking ? null : k.job;
      return Stack(
        children: [
          FlutterMap(
            mapController: ctl,
            options: MapOptions(
              cameraConstraint: worldOnly,
              initialCenter: at ?? const LatLng(39.5, -98.35),
              initialZoom: widget.zoom ?? 10,
              initialCameraFit: at != null ? null : CameraFit.bounds(bounds: LatLngBounds(const LatLng(24.4, -125), const LatLng(49.5, -66.9)), padding: const EdgeInsets.all(16)),
              minZoom: 2,
              maxZoom: 18,
              backgroundColor: const Color(0xFF0A0D12),
              // north stays up: the map's tiles are cut that way, and the frame with them
              interactionOptions: const InteractionOptions(flags: InteractiveFlag.all & ~InteractiveFlag.rotate),
              onMapReady: () {
                _ready = true;
                _aim();
              },
              onPositionChanged: (_, _) => _measure(),
            ),
            children: [
              _pictures,
              const AircraftLayer(mapButton: false),
              nodeMarkers(),
              if (j != null)
                PolygonLayer(
                  polygons: [
                    Polygon(
                      points: [LatLng(j.area.north, j.area.west), LatLng(j.area.north, j.area.east), LatLng(j.area.south, j.area.east), LatLng(j.area.south, j.area.west)],
                      color: Colors.transparent,
                      borderColor: C.accent,
                      borderStrokeWidth: 2,
                    ),
                  ],
                ),
            ],
          ),
          if (_picking) ...[
            Positioned.fill(
              child: IgnorePointer(child: CustomPaint(key: const ValueKey('map-frame'), painter: _FramePainter(_frame, C.accent))),
            ),
            Positioned(
              left: _frame.center.dx - 110,
              width: 220,
              top: _frame.top + 8,
              child: IgnorePointer(
                child: ValueListenableBuilder(
                  valueListenable: _area,
                  builder: (context, a, _) => a == null
                      ? const SizedBox.shrink()
                      : Center(
                          child: Container(
                            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
                            decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3)),
                            child: Text(a.sizeText, style: T.code.copyWith(color: C.text, fontWeight: FontWeight.w600)),
                          ),
                        ),
                ),
              ),
            ),
            for (final c in const [Alignment.topLeft, Alignment.topRight, Alignment.bottomLeft, Alignment.bottomRight]) _corner(c),
          ],
          const Align(alignment: Alignment.centerLeft, child: Padding(padding: EdgeInsets.only(left: 6), child: TrafficKeys(vertical:true,size:40))),
          MapCredit(layer: _layer), // (over the shade: it is there to be read)
          Positioned(
            right: 8,
            top: 8,
            child: Column(
              children: [
                _mapBtn('Closer', Ph.plus, () => _zoomBy(1)),
                const SizedBox(height: 6),
                _mapBtn('Wider', Ph.minus, () => _zoomBy(-1)),
                const SizedBox(height: 6),
                if (_picking) _mapBtn(deskBuild ? 'Where this $deskName is' : 'Where I am', Ph.gpsFix, _fixing ? null : _whereIAm, color: C.me) else _mapBtn('Show the area', Ph.frameCorners, () => _show(k.job!.area)),
              ],
            ),
          ),
        ],
      );
    },
  );

  Widget _mapBtn(String tip, IconData icon, VoidCallback? onTap, {Color color = C.text}) => Tooltip(
    message: tip,
    child: DecoratedBox(
      decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3)),
      child: Btn('', icon: icon, kind: BtnKind.ghost, color: color, onTap: onTap),
    ),
  );

  static const _grip = 44.0;

  Widget _corner(Alignment c) => Positioned(
    left: (c.x < 0 ? _frame.left : _frame.right) - _grip / 2,
    top: (c.y < 0 ? _frame.top : _frame.bottom) - _grip / 2,
    width: _grip,
    height: _grip,
    child: MouseRegion(
      cursor: c.x == c.y ? SystemMouseCursors.resizeUpLeftDownRight : SystemMouseCursors.resizeUpRightDownLeft,
      child: GestureDetector(
        key: ValueKey('map-corner-${c.x < 0 ? 'l' : 'r'}${c.y < 0 ? 't' : 'b'}'),
        behavior: HitTestBehavior.opaque,
        onPanUpdate: (d) => _drag(c, d.delta),
      ),
    ),
  );

  // ------------------------------------------------------------------- picking

  Widget _pickPanel(MapArea? area) {
    final a = area ?? const MapArea(0, 0, 0, 0);
    final zoom = deepestZoom(a, _want) ?? closest.first.$1, plan = TilePlan(a, zoom);
    final card = _target, app = _toApp;
    final why = area == null ? null : MapMaker.whyNot(plan, card, keep: app);
    final here = usgsImagery.has(a);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      mainAxisSize: MainAxisSize.min,
      children: [
        if (_another && k.job != null) ...[
          _line(Ph.pause, '${k.job!.name} is still here, stopped at ${(k.progress * 100).floor()}%', action: 'Back to it', onTap: _backToIt),
          const SizedBox(height: 8),
        ],
        _line(
          Ph.tag,
          _name,
          label: 'NAME',
          action: 'Rename',
          onTap: () async {
            final v = await askText(context, 'Name this map', _name, hint: 'Its name here, and on the card');
            if (v != null && v.isNotEmpty && mounted) setState(() => _named = v);
          },
        ),
        const SizedBox(height: 6),
        Row(
          children: [
            Text('HOW CLOSE IN', style: T.silk),
            const SizedBox(width: 10),
            Expanded(
              child: Text.rich(
                TextSpan(
                  children: [
                    TextSpan(text: closeName(zoom), style: T.row),
                    TextSpan(text: '  ${feetPerDot((a.south + a.north) / 2, zoom).round()} ft a dot', style: T.meta),
                  ],
                ),
                textAlign: TextAlign.right,
              ),
            ),
          ],
        ),
        SliderTheme(
          data: SliderTheme.of(context).copyWith(
            trackHeight: 3,
            activeTrackColor: C.accent,
            inactiveTrackColor: C.silkLine,
            thumbColor: C.accent,
            overlayColor: C.accent.withValues(alpha: 0.1),
            thumbShape: const RoundSliderThumbShape(enabledThumbRadius: 8),
            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 8),
          ),
          child: Slider(
            key: const ValueKey('map-close'),
            value: zoom.toDouble(),
            min: closest.first.$1.toDouble(),
            max: closest.last.$1.toDouble(),
            divisions: closest.length - 1,
            onChanged: (v) => setState(() => _want = v.round()),
          ),
        ),
        if (here && zoom < _want) ...[Text('As close in as a map this big goes: a smaller area goes closer.', style: T.meta), const SizedBox(height: 6)],
        ReadoutStrip([
          ('Tiles', here ? countText(plan.tiles) : '-', C.text),
          ('Size', here ? sizeText(plan.bytes) : '-', C.text),
          ('Time', here ? waitText(plan.seconds) : '-', C.text),
        ], margin: EdgeInsets.zero, compact: _tight),
        SizedBox(height: _tight ? 4 : 8),
        ..._whereTo(),
        if (_bad case final b?) ...[const SizedBox(height: 4), Text(b, style: T.meta.copyWith(color: C.red))],
        if (_whyNow(why, card) case final w?) ...[const SizedBox(height: 4), Text(w, style: T.meta.copyWith(color: C.amber))],
        const SizedBox(height: 6),
        _onward(
          card,
          'map-start',
          k.busy ? (card == null ? 'Starting' : 'Looking at the card') : _does(card, app),
          Ph.downloadSimple,
          area == null || why != null || k.busy || _formatting ? null : () => unawaited(k.start(MapJob(name: _name, area: area, zoom: zoom, keep: app), card)),
        ),
        const SizedBox(height: 8),
        Text('Pictures: USGS, free to keep. The US, not Alaska.', style: T.meta),
      ],
    );
  }

  /// What [why] (MapMaker.whyNot) leaves to say: not what a row says already.
  String? _whyNow(String? why, CardInfo? card) {
    if (why == null || _formatting) return null;
    if (why == MapMaker.noCard) return _places.isEmpty ? null : 'Switch on where it goes.';
    return card != null && card.toFormat && why == MapMaker.cardTrouble(card) ? null : why;
  }

  /// What its button does, by where the map goes.
  static String _does(CardInfo? to, bool app) => switch ((to, app)) {
    (null, true) => 'Save it on $thisMachine',
    (CardInfo(folder: true), true) => 'Save it on $thisMachine and in the folder',
    (_, true) => 'Save it on $thisMachine and the card',
    (CardInfo(folder: true), false) => 'Put it in the folder',
    _ => 'Put it on the card',
  };

  /// What went wrong, the map maker's words first.
  String? get _bad => k.problem.isNotEmpty && !_righted ? k.problem : (_said.isNotEmpty ? _said : null);

  // It was the card's doing, and that is put right: the one that was not there is back; the one that had
  // too little room has enough, or another is picked in its place.
  bool get _righted {
    final f = k.fault, now = _card;
    if (f == null) return false;
    final (card, why) = f;
    if (why == CardFail.gone) return _places.any((c) => c.id == card.id);
    if (now == null) return false;
    return now.id != card.id || (k.needs > 0 && (now.free ?? 0) >= k.needs);
  }

  Widget _line(IconData icon, String text, {String? label, String? action, VoidCallback? onTap}) => InkWell(
    onTap: onTap,
    child: Padding(
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Row(
        children: [
          if (label != null) Text(label, style: T.silk) else Icon(icon, size: 17, color: C.silk),
          const SizedBox(width: 10),
          Expanded(child: Text(text, style: label == null ? T.meta : T.row)),
          if (action != null) ...[const SizedBox(width: 10), Text(action, style: T.meta.copyWith(color: C.accent, fontWeight: FontWeight.w600))],
        ],
      ),
    ),
  );

  // ------------------------------------------------------------------ where it goes

  /// Where the map goes, a switch each: this machine, for the app's own map, and the card, or a folder.
  List<Widget> _whereTo() {
    final l = _places, finds = CardReader.I.finds, cannot = CardReader.I.cannot;
    return [
      Row(
        children: [
          Expanded(child: Text('WHERE TO', style: T.silk)),
          if (cannot == null && !_formatting && (finds || l.isNotEmpty)) _choose(finds ? 'Choose a folder' : 'Pick another'),
        ],
      ),
      const SizedBox(height: 4),
      _place(deskBuild ? Ph.desktop : Ph.deviceMobile, _toApp ? C.accent : C.silk, _upper(thisMachine), "The app's map, with no internet", () => _sendApp(!_toApp), key: 'map-to-app', on: _toApp),
      if (cannot != null)
        Opacity(opacity: 0.45, child: _place(Ph.simCard, C.silk, "The Recon's SD card", cannot, null))
      else
        ..._cardRows(),
    ];
  }

  static String _upper(String s) => s[0].toUpperCase() + s.substring(1);

  Widget _choose(String text) => InkWell(
    key: const ValueKey('map-folder'),
    onTap: _pickPlace,
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 3),
      child: Text(text, style: T.meta.copyWith(color: C.accent, fontWeight: FontWeight.w600)),
    ),
  );

  /// The cards that are in, and a folder that was picked; with none, how to get one here. [pick]: one is
  /// chosen for the map that is done (a check on it), not switched on or off.
  List<Widget> _cardRows({bool pick = false}) {
    final l = _places, now = _card;
    if (_formatting) {
      return [
        _place(Ph.simCard, C.accent, 'Formatting the card', 'Leave it in.', null),
        ClipRRect(
          borderRadius: BorderRadius.circular(2),
          child: LinearProgressIndicator(value: _formatted, minHeight: 6, color: C.accent, backgroundColor: C.silkLine),
        ),
      ];
    }
    if (l.isEmpty && !_toCard) return const []; // the app's own map alone, and no card here
    if (l.isEmpty && !CardReader.I.finds) {
      return [
        _pair([
          Btn('Pick the card', key: const ValueKey('map-pick'), icon: Ph.simCard, expand: true, onTap: _pickPlace),
          Btn('Format a card', key: const ValueKey('map-format'), icon: Ph.eraser, kind: BtnKind.ghost, color: C.text, expand: true, onTap: _format),
        ]),
        const SizedBox(height: 6),
        if (_after.isEmpty)
          Text(switch (_slot) {
            OwnSlot.none => 'With the card in a USB-C reader: pick it, press Use this folder, then Allow.',
            OwnSlot.maps => 'In $thisMachine: pick it, press Use this folder, then Allow.',
            OwnSlot.bare => 'In $thisMachine: pick it, press Create new folder, name it maps, then Use this folder and Allow.',
          }, style: T.meta)
        else
          Text('The card is formatted. $_after', style: T.meta.copyWith(color: C.green)),
      ];
    }
    return [
      if (_after.isNotEmpty)
        _place(Ph.checkCircle, C.green, 'The card is formatted', _after, null)
      else if (l.isEmpty)
        _place(Ph.simCard, C.silk, 'Put the microSD card in a card reader', 'It shows here by itself.', null),
      for (final c in l)
        () {
          final on = c.id == now?.id && (pick || _toCard);
          return _place(
            c.folder ? Ph.folderSimple : Ph.simCard,
            on && c.good ? C.accent : C.silk,
            c.name,
            _about(c),
            () {
              setState(() => _sel = c.id);
              if (!pick) _sendCard(!on);
            },
            on: on,
            pick: pick,
            of: c,
          );
        }(),
    ];
  }

  /// The button to go on with; a card that a Recon cannot read as it is has to be formatted first.
  Widget _onward(CardInfo? c, String key, String text, IconData icon, VoidCallback? onTap) => c != null && !_formatting && c.toFormat
      ? Btn('Format the card', key: const ValueKey('map-format'), icon: Ph.eraser, kind: BtnKind.filled, expand: true, onTap: k.busy ? null : () => _format(c))
      : Btn(text, key: ValueKey(key), icon: icon, kind: BtnKind.filled, expand: true, onTap: onTap);

  String _about(CardInfo c) => [
    if (c.folder) 'A folder on $thisMachine, to copy to a card' else if (c.gpt && c.format == CardFormat.fat) 'FAT32 with a GUID map' else if (c.formatName.isNotEmpty) c.formatName else if (c.toFormat && c.all != null) sizeText(c.all!),
    if (c.toFormat) c.format == CardFormat.fat && !c.gpt ? 'opened for reading only' : 'a Recon cannot read it yet' else if (!c.folder && (c.gpt || c.format == CardFormat.exfat || c.format == CardFormat.other)) 'a Recon cannot read it' else if (c.free != null) c.freeText else if (c.all != null) sizeText(c.all!),
  ].join('  ·  ');

  /// A place, or what there is to say of one. [on]: with a switch, or a check on the one that is picked
  /// ([pick]). [of]: its card, with a way to format it.
  Widget _place(IconData icon, Color color, String title, String? sub, VoidCallback? onTap, {String? key, bool? on, bool pick = false, CardInfo? of}) => Padding(
    key: key == null ? null : ValueKey(key),
    padding: const EdgeInsets.only(bottom: 4),
    child: Material(
      color: C.bg.withValues(alpha: 0.72),
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: on == true ? C.accent.withValues(alpha: 0.6) : C.silkLine)),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(12, 6, 8, 6),
          child: Row(
            children: [
              Icon(icon, size: 20, color: color),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(title, style: T.row),
                    if (sub != null && sub.isNotEmpty) Text(sub, style: of != null && of.toFormat ? T.meta.copyWith(color: C.amber) : T.meta),
                  ],
                ),
              ),
              if (of != null && of.whole.isNotEmpty && !of.locked && (of.toFormat ? on != true : on == true))
                InkWell(
                  key: const ValueKey('map-format'),
                  onTap: k.busy ? null : () => _format(of),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                    child: Text('Format', style: T.meta.copyWith(color: C.accent, fontWeight: FontWeight.w600)),
                  ),
                ),
              if (pick) ...[
                if (on == true) Padding(padding: const EdgeInsets.only(right: 4), child: Icon(Ph.check, size: 16, color: C.accent)),
              ] else if (on != null)
                SizedBox(
                  height: 28,
                  child: FittedBox(
                    child: Switch(value: on, materialTapTargetSize: MaterialTapTargetSize.shrinkWrap, onChanged: onTap == null ? null : (_) => onTap()),
                  ),
                ),
            ],
          ),
        ),
      ),
    ),
  );

  // --------------------------------------------------------------- the map under way

  Widget _jobPanel() {
    final j = k.job!, stage = k.stage;
    final folder = k.card?.folder == true, put = k.onCard.isNotEmpty;
    final (String head, Color color) = switch (stage) {
      MakerStage.getting => ('GETTING THE PICTURES', C.accent),
      MakerStage.writing => (folder ? 'WRITING THE FOLDER' : 'WRITING THE CARD', C.accent),
      MakerStage.done => ([if (j.keep) 'SAVED ON ${thisMachine.toUpperCase()}', if (put) folder ? 'IN THE FOLDER' : 'ON THE CARD'].join(', AND '), C.green),
      _ when k.allHere => ('READY FOR THE CARD', C.accent),
      _ => ('STOPPED', C.amber),
    };
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(j.name, style: T.h2),
        const SizedBox(height: 2),
        Text('${j.area.sizeText}  ·  ${closeName(j.zoom)}', style: T.meta),
        SizedBox(height: _tight ? 4 : 10),
        Row(
          children: [
            Expanded(child: Text(head, style: T.label.copyWith(color: color))),
            if (k.progress < 1) Text('${(k.progress * 100).floor()}%', style: T.num.copyWith(fontSize: 20)),
          ],
        ),
        const SizedBox(height: 8),
        ClipRRect(
          borderRadius: BorderRadius.circular(2),
          child: LinearProgressIndicator(value: k.progress, minHeight: 6, color: color, backgroundColor: C.silkLine),
        ),
        const SizedBox(height: 8),
        Text(_how(), style: T.body),
        if (j.missed > 0 && stage == MakerStage.done) Text('${countText(j.missed)} of its tiles would not come: the wider picture shows there.', style: T.meta),
        if (k.waiting) ...[
          const SizedBox(height: 6),
          Text('No answer from the map server. It is asked again, and the map goes on from here, once there is internet.', style: T.meta.copyWith(color: C.amber)),
        ],
        SizedBox(height: _tight ? 6 : 10),
        if (k.running) ...[
          Text(_meanwhile(), style: T.meta),
          const SizedBox(height: 12),
          Btn('Stop', key: const ValueKey('map-stop'), icon: Ph.stop, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => unawaited(k.stop())),
        ] else if (stage == MakerStage.stopped)
          ..._stopped()
        else
          ..._done(),
      ],
    );
  }

  String _how() {
    final left = k.secondsLeft, wait = left == null ? '' : '  ·  ${waitText(left)} left';
    return switch (k.stage) {
      MakerStage.writing => '${sizeText(k.wrote)} of ${sizeText(k.toWrite)}$wait',
      MakerStage.done when k.onCard.isNotEmpty => [for (final e in k.onCard) '${e.name}, ${sizeText(e.size)}'].join('\n'),
      MakerStage.done => '${countText(k.total)} tiles  ·  ${sizeText(k.bytes)}',
      MakerStage.stopped when k.allHere => '${countText(k.total)} tiles  ·  ${sizeText(k.bytes)}, on $thisMachine',
      _ => '${countText(k.settled)} of ${countText(k.total)} tiles  ·  ${sizeText(k.bytes)}$wait',
    };
  }

  String _meanwhile() {
    final card = k.job!.card;
    if (k.stage == MakerStage.writing) return k.card?.folder == true ? 'Almost there.' : 'Leave the card in.';
    if (deskBuild) return 'You can leave this page: it goes on.${card ? ' The card is written at the end.' : ''}';
    return 'Keep the app open${card ? ' and the card in: it is written at the end' : ''}. If you leave, it goes on when you are back.';
  }

  List<Widget> _stopped() {
    final card = _target, app = _toApp, trouble = card == null ? null : MapMaker.cardTrouble(card);
    final why = trouble ?? (!app && !_toCard ? 'Switch on where it goes.' : null);
    return [
      if (_bad case final b?) ...[Text(b, style: T.meta.copyWith(color: C.red)), const SizedBox(height: 8)],
      ..._whereTo(),
      if (why != null && !_formatting && !(card != null && card.toFormat)) ...[const SizedBox(height: 4), Text(why, style: T.meta.copyWith(color: C.amber))],
      const SizedBox(height: 6),
      _onward(
        card,
        'map-carry-on',
        k.busy ? (card == null ? 'Starting' : 'Looking at the card') : (k.allHere ? _does(card, false) : 'Carry on'),
        k.allHere ? Ph.downloadSimple : Ph.play,
        why != null || (k.allHere && card == null) || k.busy || _formatting ? null : () => unawaited(k.carryOn(card)),
      ),
      const SizedBox(height: 8),
      _newMap(() => setState(() => _another = true)),
    ];
  }

  List<Widget> _done() {
    final j = k.job!, put = k.onCard.isNotEmpty, to = put ? k.card : null, folder = to?.folder == true, card = _card;
    final still = _same && to != null && _cards.any((c) => c.id == to.id);
    final more = card != null && card.good && !(card.id == to?.id && (_same || folder));
    return [
      if (j.keep)
        Text("The app's map shows it with no internet${savedOn.contains(App.I.s.tileLayer) ? '' : ', on its Satellite layer: pick that with Layer, on the MAP tab'}.", style: T.body),
      if (put)
        Text(
          folder
              ? "Copy the folder's maps folder to the top of a FAT32 card. Then put the card in the Recon while it is off, turn it on, and open MAP."
              : 'Put the card in the Recon while it is off, turn it on, and open MAP.',
          style: T.body,
        ),
      const SizedBox(height: 10),
      if (_bad case final b?) ...[Text(b, style: T.meta.copyWith(color: C.red)), const SizedBox(height: 8)],
      if (_out.isNotEmpty) ...[_place(Ph.checkCircle, C.green, 'The card is safe to take out', null, null), const SizedBox(height: 8)],
      if (still && CardReader.I.ejects) ...[
        Btn('Eject the card', key: const ValueKey('map-eject'), icon: Ph.eject, kind: BtnKind.filled, expand: true, onTap: () => _eject(to)),
        const SizedBox(height: 8),
      ],
      if (more) ...[
        ..._cardRows(pick: true),
        const SizedBox(height: 6),
        Btn(put ? 'Put it there too' : _does(card, false), key: const ValueKey('map-again'), icon: Ph.copy, expand: true, onTap: _formatting ? null : () => unawaited(k.writeTo(card))),
        const SizedBox(height: 8),
      ],
      _pair([
        if (j.keep) Btn('Show it', key: const ValueKey('map-show'), icon: Ph.mapTrifold, expand: true, onTap: () => showSavedMap(context, j.area)),
        _newMap(() {
          _out = '';
          _onCard = null;
          unawaited(k.clear());
        }),
      ]),
    ];
  }

  /// Two keys side by side; in a car's column each on a line of its own, its words on one.
  Widget _pair(List<Widget> keys) => CarSplit.of(context)
      ? Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [for (final (i, b) in keys.indexed) ...[if (i > 0) const SizedBox(height: 8), b]],
        )
      : Row(children: [for (final (i, b) in keys.indexed) ...[if (i > 0) const SizedBox(width: 10), Expanded(child: b)]]);

  Widget _newMap(VoidCallback then) => Btn(
    'New map',
    key: const ValueKey('map-new'),
    icon: Ph.plus,
    kind: BtnKind.ghost,
    color: C.text,
    expand: true,
    onTap: k.busy
        ? null
        : () {
            _named = null;
            _said = '';
            then();
          },
  );
}

/// A box on the map from its corners as the map gives them: the world goes round, so a place can come
/// as 190 E; the box does not cross the line at 180, as no map of a place there needs it to.
MapArea boxOf(double north, double west, double south, double east) {
  final mid = (west + east) / 2, turn = ((mid + 180) / 360).floorToDouble() * 360;
  return MapArea(south.clamp(-85.0, 85.0), math.max(-180, west - turn), north.clamp(-85.0, 85.0), math.min(180, east - turn));
}

/// The frame: what is outside it in the shade, a hairline round it, and the corners to drag marked as
/// the app's panels are.
class _FramePainter extends CustomPainter {
  const _FramePainter(this.frame, this.color);
  final Rect frame;
  final Color color;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawPath(
      Path()
        ..fillType = PathFillType.evenOdd
        ..addRect(Offset.zero & size)
        ..addRect(frame),
      Paint()..color = C.bg.withValues(alpha: 0.55),
    );
    final line = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.2
      ..color = color;
    canvas.drawRect(frame, line);
    const n = 20.0;
    for (final (w, c) in [(7.0, C.bg.withValues(alpha: 0.85)), (4.0, color)]) {
      final p = Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = w
        ..color = c;
      for (final (at, dx, dy) in [(frame.topLeft, 1.0, 1.0), (frame.topRight, -1.0, 1.0), (frame.bottomLeft, 1.0, -1.0), (frame.bottomRight, -1.0, -1.0)]) {
        canvas.drawPath(
          Path()
            ..moveTo(at.dx + dx * n, at.dy)
            ..lineTo(at.dx, at.dy)
            ..lineTo(at.dx, at.dy + dy * n),
          p,
        );
      }
    }
  }

  @override
  bool shouldRepaint(_FramePainter o) => o.frame != frame || o.color != color;
}
