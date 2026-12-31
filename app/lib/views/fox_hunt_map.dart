// THE FOXHUNT MAP: the hunt on a map of its own, the whole screen (the user: "Foxhunting not on
// main map, foxhunt needs its own map just for foxhunting"). The main MAP tab has no hunt tools;
// this has all of them, reached from the foxhunt area: FIND IT's Hunt map (its FULL, or Open the
// foxhunt map), Devices > Hunt (MAP at its top) and the Foxhunter panel (Foxhunt map).
//
// - the strip (fox_strip.dart): what is hunted by its name (the device's with its pencil to name
//   it), the meter, BUZZ (greyed on a computer) and HEAT;
// - the map (fox_map.dart FoxMap, full): the walk on the RSSI ramp and HEAT's heatmap under it,
//   where the target most likely is (its ring) and where it was loudest, FOXGEO's lines, you with
//   the way the Recon points; FOLLOW, FIT, and what the walk says, with Clear walk;
// - STOP while Foxhunter hunts, HUNT AGAIN once its hunt ended: the walk stays till a new hunt
//   begins (fox_hunt.dart), as it did on the MAP tab;
// - with no hunt, the plain word that nothing is hunted, and how to start a hunt;
// - opened by HUNT on a device's row or its page ([FoxHuntMapPage.mac]: row_hunt.dart,
//   device_detail.dart), till the board takes the hunt: that it is starting, over the map with
//   nothing of another device's walk on it, never "nothing is hunted" meanwhile.
//
// Its marks and buttons wear the hunt's raccoon (hunt_stop.dart huntArt).
//
// HEAT and BUZZ are kept for this map ([FoxMapPrefs]). While it is on view the board is asked for
// its walk (FoxHunt.watch), so a hunt begun on the Recon's own screen shows up here too.
//
// MAX (on the map's row, while a hunt runs) fills the whole screen with the map, its HUD over it
// (fox_hud.dart): no header, nothing round it, the phone's bars hidden (a computer's window full
// screen). RESTORE, or Back, puts the page back as it was, and so does the hunt ending. The map
// and the strip are the very same ones, moved: nothing of the map is built again.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show layoutBars;
import '../data/desk.dart' show DeskWindow, thisMachine;
import '../data/fox_hunt.dart';
import '../main.dart' show App, ReconPage;
import '../theme.dart';
import 'fox_hud.dart';
import 'fox_map.dart';
import 'fox_strip.dart';
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'hunt_stop.dart' show huntArt, huntStart, huntWho, stopHunt;
import 'map_layers.dart' show mapChip;

/// The foxhunt map's own choices, kept between runs: HEAT (the walk's readings as a heatmap under
/// it) and BUZZ (the phone vibrating with the signal while the map is on view). The MAP tab kept
/// them while the hunt was on it (map.prefs.v1): taken from there once, till this map saves its own.
class FoxMapPrefs {
  bool heat = true, buzz = true;

  static const _key = 'foxmap.prefs.v1', _was = 'map.prefs.v1';

  Future<void> load() async {
    try {
      final p = await SharedPreferences.getInstance();
      final s = p.getString(_key) ?? p.getString(_was);
      if (s == null) return;
      final j = jsonDecode(s);
      if (j is! Map) return;
      if (j['heat'] is bool) heat = j['heat'] as bool;
      if (j['buzz'] is bool) buzz = j['buzz'] as bool;
    } catch (_) {}
  }

  Future<void> save() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_key, jsonEncode({'heat': heat, 'buzz': buzz}));
    } catch (_) {}
  }
}

/// The foxhunt map, on a page of its own: the board's hunt, or with no board that hunts the app's
/// own hunt of a device (fox_app_hunt.dart).
Future<void> openFoxHuntMap(BuildContext context) => Navigator.of(context).push(
  MaterialPageRoute<void>(builder: (_) => FoxHuntMapPage(hunt: !Board.I.unified && FoxAppHunt.I.mac.isNotEmpty ? FoxAppHunt.I : null)),
);

class FoxHuntMapPage extends StatefulWidget {
  const FoxHuntMapPage({super.key, this.hunt, this.mac = '', this.title = ''});

  /// FoxHunt.I unless given (tests).
  final FoxHunt? hunt;

  /// The device it was opened to hunt (HUNT on its row: AA:BB:CC:DD:EE:FF), '' none: the hunt is
  /// starting till the board hunts it, for at most [startS]; [title] what the page calls it.
  final String mac, title;

  /// How long the page waits for the board to take the hunt it was opened for (the board's own
  /// wait for Foxhunter to come up, and some).
  static const startS = 15;

  @override
  State<FoxHuntMapPage> createState() => _FoxHuntMapPageState();
}

class _FoxHuntMapPageState extends State<FoxHuntMapPage> {
  FoxHunt get h => widget.hunt ?? FoxHunt.I;
  final prefs = FoxMapPrefs();

  // MAX: the map filling the screen under its HUD. The map and the strip keep their place in the
  // tree by these keys, so they move rather than being built anew
  bool _max = false;
  final _mapKey = GlobalKey(), _stripKey = GlobalKey();
  final _hud = FoxMapHud();

  /// MAX on or off: the phone's bars hidden while on (a computer's window full screen).
  void _setMax(bool on) {
    if (on == _max || !mounted) return;
    setState(() => _max = on);
    _bars(on);
  }

  static void _bars(bool full) {
    unawaited(full ? SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky) : layoutBars());
    unawaited(DeskWindow.fullScreen(full));
  }

  /// What the page is laid out for: a hunt running or not, a walk or none, and what it is of. The
  /// page is built again only when that changes: a reading redraws the strip alone, a page of the
  /// walk the map's own layers, never the map itself.
  ({bool running, bool empty, String target, String probe, bool starting}) _shape = (running: false, empty: true, target: '', probe: '', starting: false);

  ({bool running, bool empty, String target, String probe, bool starting}) get _shapeNow {
    final s = h.scene;
    return (running: h.running, empty: s.isEmpty, target: s.target, probe: s.probe, starting: _starting);
  }

  // the hunt it was opened for: taken by the board yet, or waited for long enough
  bool _took = false, _waited = false;
  Timer? _wait;

  bool get _starting => widget.mac.isNotEmpty && !_took && !_waited;

  void _onHunt() {
    if (widget.mac.isNotEmpty && h.running && h.target == widget.mac) _took = true;
    final now = _shapeNow;
    if (now != _shape && mounted) setState(() => _shape = now);
    // the hunt over: the page as it was, its words and Hunt again
    if (_max && !now.running) _setMax(false);
  }

  @override
  void initState() {
    super.initState();
    // asked for its walk while the page is up, the map or not: a hunt begun elsewhere shows up
    h.watch(true);
    _took = widget.mac.isEmpty || (h.running && h.target == widget.mac);
    _shape = _shapeNow;
    h.addListener(_onHunt);
    if (_starting) {
      _wait = Timer(const Duration(seconds: FoxHuntMapPage.startS), () {
        _waited = true;
        _onHunt();
      });
    }
    prefs.load().then((_) {
      if (mounted) setState(() {});
    });
  }

  @override
  void dispose() {
    _wait?.cancel();
    h.removeListener(_onHunt);
    h.watch(false);
    if (_max) _bars(false);
    _hud.dispose();
    super.dispose();
  }

  void _set(void Function() f) {
    setState(f);
    unawaited(prefs.save());
  }

  void _heat() => _set(() => prefs.heat = !prefs.heat);

  /// The app's own hunt (no board that hunts here: fox_app_hunt.dart).
  FoxAppHunt? get _app => h is FoxAppHunt ? h as FoxAppHunt : null;

  /// HUNT AGAIN: the hunt that ended, set on the board again (its device by its MAC, or its
  /// network); its walk carries on from where it was. The app's own hunt: hunted again by the app.
  Future<void> _again(FoxScene s) async {
    if (_app case final a?) return a.start(s.target);
    final b = h.board;
    // at once, never asked: a toast says so (hunt_stop.dart huntStart)
    if (s.target.isNotEmpty) {
      await huntStart(b, huntWho(s.target), () => b.foxHunt(s.target));
    } else if (s.probe.isNotEmpty) {
      await huntStart(b, 'any device probing for ${s.probe}', () => b.foxHuntProbe(s.probe));
    }
  }

  /// What a hunt that ended was of, in words (the device by the name it has now).
  String _ofWhat(FoxScene s) {
    if (s.target.isNotEmpty) return App.I.m.labelOf(s.target);
    if (s.probe.isNotEmpty) return 'any device probing for ${s.probe}';
    return '';
  }

  /// STOP: the hunt ended (the board's, or the app's own); null with nothing to stop.
  VoidCallback? get _stop {
    if (!h.running || h.huntKey.isEmpty) return null;
    final a = _app;
    return a != null ? a.stop : () => stopHunt(name: h.target.isEmpty ? null : App.I.m.labelOf(h.target));
  }

  // the map's widget, made again only when what it is given changes: a tap that changes nothing of
  // the map (BUZZ, the page's own state) never builds it again
  FoxMap? _mapW;
  Object? _mapArgs;

  FoxMap _map({FoxMapHud? hud, bool max = false}) {
    final args = (prefs.heat, h.board.who, hud, max);
    if (_mapW == null || _mapArgs != args) {
      _mapArgs = args;
      _mapW = FoxMap(key: _mapKey, hunt: h, full: true, heat: prefs.heat, who: h.board.who, hud: hud, onMax: max ? _goMax : null);
    }
    return _mapW!;
  }

  void _goMax() => _setMax(true);

  FoxHuntStrip _strip({FoxHudSlots? hud}) => FoxHuntStrip(
    key: _stripKey,
    hunt: h,
    buzz: prefs.buzz,
    heat: prefs.heat,
    onBuzz: () => _set(() => prefs.buzz = !prefs.buzz),
    onHeat: _heat,
    hud: hud,
  );

  /// The map filling the screen, the HUD over it (fox_hud.dart): the strip laid out as its panels,
  /// RESTORE and STOP at the top right, the map's own controls at the bottom right.
  Widget _maxView() {
    final stop = _stop;
    return Scaffold(
      backgroundColor: C.bg,
      body: Stack(
        children: [
          Positioned.fill(child: _map(hud: _hud)),
          Positioned.fill(
            child: _strip(
              hud: FoxHudSlots(
                topEnd: foxHudChips(context, key: const ValueKey('hudTopEnd'), [
                  KeyedSubtree(key: const ValueKey('foxMapRestore'), child: mapChip('Restore', Ph.arrowsIn, true, () => _setMax(false), lit: false)),
                  KeyedSubtree(key: const ValueKey('foxHudStop'), child: mapChip('Stop', Ph.stop, stop != null, stop ?? () {}, color: C.red, off: stop == null)),
                ]),
                bottomEnd: FoxHudMapControls(_hud, hunt: h),
                line: FoxHudNoWay(_hud),
              ),
            ),
          ),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final running = _shape.running;
    // Back while the map fills the screen: the page as it was, not away from it
    return PopScope(
      canPop: !_max,
      onPopInvokedWithResult: (didPop, _) {
        if (!didPop && _max) _setMax(false);
      },
      child: _max && running ? _maxView() : _page(running),
    );
  }

  /// No board that hunts here: said in one plain line.
  Widget _appLine() => Text(
    'No board hunts it here: its signal is what $thisMachine and its mesh hear of it, its walk $thisMachine\'s GPS.',
    key: const ValueKey('foxMapAppLine'),
    style: T.meta.copyWith(fontSize: 12.5, height: 1.35, color: C.amber),
  );

  /// The hunt ended: what it was of, and that its walk stays.
  Widget _endedLine() => ListenableBuilder(
    listenable: App.I.m,
    builder: (context, _) {
      final what = _ofWhat(h.scene);
      return Text(
        '${what.isEmpty ? 'The hunt' : 'The hunt of $what'} ended: its walk stays here till a new hunt begins.',
        key: const ValueKey('foxMapEnded'),
        style: T.meta.copyWith(fontSize: 12.5, height: 1.4),
      );
    },
  );

  Widget _heatChip() => Chip2('Heat', icon: Ph.thermometerSimple, on: prefs.heat, onTap: _heat);

  Widget _bottomNow() => ListenableBuilder(listenable: Listenable.merge([h, h.board]), builder: (context, _) => _bottom());

  /// On a car's low, wide screen: the hunt in a column, its map beside it with all of the height.
  Widget _carPage(bool running) => FoxMap(
    key: _mapKey,
    hunt: h,
    full: true,
    heat: prefs.heat,
    who: h.board.who,
    onMax: running ? _goMax : null,
    side: [
      if (_app != null) _appLine(),
      if (running) _strip() else ...[_endedLine(), CarWrap(children: [_heatChip()])],
      _bottomNow(),
    ],
  );

  Widget _page(bool running) {
    return ReconPage(
      title: 'Foxhunt map',
      body: _shape.starting
          ? _startingView()
          : !running && _shape.empty
          ? _none(context)
          : CarSplit.ofPage(context)
          ? _carPage(running)
          : Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                if (_app != null) Padding(padding: const EdgeInsets.fromLTRB(18, 2, 16, 6), child: _appLine()),
                if (running)
                  // snug with the top of the map, the map's own strip right under it (as the MAP
                  // tab's rows were); on a wide window a phone's width, at the left
                  Align(alignment: Alignment.centerLeft, child: _strip())
                else
                  // the hunt ended: its walk stays, HEAT still its own to switch
                  Padding(
                    padding: const EdgeInsets.fromLTRB(18, 4, 16, 6),
                    child: Row(
                      children: [
                        Expanded(child: _endedLine()),
                        const SizedBox(width: 8),
                        _heatChip(),
                      ],
                    ),
                  ),
                // MAX while a hunt runs: the map filling the screen under its HUD
                Expanded(child: _map(max: running)),
                Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 16), child: _bottomNow()),
              ],
            ),
    );
  }

  /// Under the map: STOP while Foxhunter hunts; once its hunt ended, HUNT AGAIN (greyed on a
  /// board that cannot hunt); nothing for an FPV or SDR hunt (no target to set again).
  Widget _bottom() {
    final s = h.scene;
    if (h.running) {
      final stop = _stop;
      if (stop == null) return const SizedBox.shrink();
      return Btn('Stop hunting', key: const ValueKey('foxMapStop'), icon: Ph.stop, color: C.red, expand: true, onTap: stop);
    }
    if (s.target.isEmpty && s.probe.isEmpty) return const SizedBox.shrink();
    return Btn('Hunt again', key: const ValueKey('foxMapAgain'), art: huntArt, expand: true, onTap: h.board.unified || _app != null ? () => _again(s) : null);
  }

  /// The name of the device the page was opened to hunt, with its MAC when it has one.
  String _askedFor() {
    final mac = widget.mac;
    final name = App.I.m.labelOf(mac, widget.title);
    return name == mac ? mac : '$name ($mac)';
  }

  /// HUNT on a device's row or its page, the board not hunting it yet: that the hunt is
  /// starting, over the map (nothing of another device's walk on it), till the board takes it.
  Widget _startingView() => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(18, 4, 16, 8),
        child: ListenableBuilder(
          listenable: App.I.m,
          builder: (context, _) => Text(
            'Starting the hunt of ${_askedFor()}: ${h.board.who} takes it in a moment.',
            key: const ValueKey('foxMapStarting'),
            style: T.meta.copyWith(fontSize: 12.5, height: 1.4, color: C.text),
          ),
        ),
      ),
      Expanded(child: FoxMap(hunt: h, full: true, heat: prefs.heat, who: h.board.who, only: widget.mac)),
      const SizedBox(height: 16),
    ],
  );

  /// Nothing hunted: said plainly (and, opened for a hunt the board did not start, that too), and
  /// how to start a hunt.
  Widget _none(BuildContext context) => SingleChildScrollView(
    child: Empty(
      'Nothing is hunted',
      body:
          '${widget.mac.isNotEmpty && !_took ? '${h.board.whoCap} did not start the hunt of ${_askedFor()}. ' : ''}'
          'Start a hunt from the Devices page: HUNT on a device\'s row, or ANY DEVICE PROBING FOR A NETWORK in Hunt > Probes. '
          'Its walk goes on this map as you go, and stays when the hunt ends.',
      art: huntArt,
      color: C.accent,
      action: Btn('Back to the hunt', icon: Ph.arrowLeft, kind: BtnKind.ghost, onTap: () => Navigator.of(context).maybePop()),
    ),
  );
}
