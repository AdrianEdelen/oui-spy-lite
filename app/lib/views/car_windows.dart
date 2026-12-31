// The small windows on the drive's map in a car: what a person picked (LAYERS > WINDOWS) of the app's other pages, each at a
// glance down the map's side, its page at a tap. You stay in the middle of the map, out from under them.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../auto/auto_lists.dart' show sensorsNow;
import '../data/alerts.dart' show alertHead;
import '../data/blue_modes.dart';
import '../data/fox_hunt.dart';
import '../data/fox_meter.dart';
import '../data/fpv.dart';
import '../data/model.dart';
import '../data/net_finder.dart';
import '../data/probes.dart';
import '../data/talk.dart';
import '../data/talk_chat.dart';
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';
import 'car_view.dart' show CarDet;
import 'common.dart';
import 'map_layers.dart' show NameRoom;
import 'map_view.dart' show MapCredit;
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'fpv_view.dart' show fpvShowPicture;
import 'freedriver_view.dart' show netWord;
import 'hunt_stop.dart' show huntArt;
import 'shown.dart';
import 'wardrive_view.dart' show WdMapHand;

/// A window's words: the one that counts, large, and up to two under it.
typedef _Says = (String big, Color? color, List<(String, Color?)> under);

/// One to pick: its word is its page's in MENU.
class CarWindow {
  const CarWindow(this.word, this.icon, this._says, {this.opens, this.art});
  final String word;
  final IconData icon;
  final String? art;
  final _Says Function(Model m) _says;

  /// Its page in MENU, where that has another name.
  final String? opens;
  String get page => opens ?? word;

  Widget mark(Color c, double size) => art == null ? Icon(icon, size: size, color: c) : Tinted(art!, width: size * 1.1, height: size, fit: BoxFit.contain, color: c);
}

String _ago(double s) => s < 10 ? 'now' : (s < 60 ? '${s ~/ 10 * 10} s ago' : (s < 3600 ? '${s ~/ 60} min ago' : '${s ~/ 3600} h ago'));
FoxHunt get _hunt => !Board.I.unified && FoxAppHunt.I.mac.isNotEmpty ? FoxAppHunt.I : FoxHunt.I;

/// All there are, in the order they are picked from.
final carWindows = <CarWindow>[
  CarWindow('FEED', Ph.listBullets, (m) {
    final l = allDetections(m, since: m.now - 600);
    if (l.isEmpty) return ('-', null, [('Nothing in 10 min', null)]);
    return (CarDet.title(l.first), m.now - l.first.ts < 12 ? C.hot : null, [([if (l.first.rssi != null) '${l.first.rssi} dBm', _ago(m.now - l.first.ts)].join('  '), null), if (l.length > 1) (CarDet.title(l[1]), null)]);
  }),
  CarWindow('HUNT', Ph.crosshair, art: huntArt, (m) {
    final h = _hunt, r = h.meter;
    if (!h.running) return ('OFF', null, const []);
    final (word, c) = switch (r.trend) {
      FoxTrend.rising => ('CLOSER', C.green),
      FoxTrend.falling => ('FARTHER', C.red),
      FoxTrend.steady => ('STEADY', C.soft),
      FoxTrend.unknown => ('LISTENING', C.amber),
    };
    return (r.dbm == null ? '-' : '${r.dbm!.round()} dBm', r.dbm == null ? null : C.rssi(r.dbm!.round()), [(word, c)]);
  }),
  CarWindow('DRONES', Ph.drone, art: 'assets/art/marker-mavic.png', (m) {
    final l = [for (final x in m.windowDrones) if (m.now - x.last < droneLiveS) x];
    if (l.isEmpty) return ('NONE', null, [('flying now', null)]);
    final x = l.first, up = x.hagl ?? x.alt;
    return ('${l.length} LIVE', C.hot, [(x.label, null), ([if (up != null) '${up.round()} m up', _ago(m.now - x.last)].join('  '), null)]);
  }),
  CarWindow('FPV', Ph.videoCamera, (m) {
    final f = Fpv.I, i = f.info;
    if (!f.enabled) return ('OFF', null, const []);
    if (i == null) return ('-', null, [('No receiver', C.amber)]);
    return (i.scanning ? 'SCAN' : i.channelName, i.video ? C.green : null, [('${i.mhz} MHz  ${(i.signal * 100).round()}%', null)]);
  }),
  CarWindow('FLEET', Ph.graph, (m) {
    final on = m.nodes.values.where((n) => n.online).length;
    return ('$on ON', on > 0 ? C.green : null, [('of ${m.nodes.length} nodes', null)]);
  }),
  CarWindow('SENSORS', Ph.thermometer, art: artFor('sensors'), (m) {
    final l = sensorsNow(m);
    if (l.isEmpty) return ('-', null, [('No sensor', null)]);
    return (l.first.value, null, [(l.first.label, null), if (l.length > 1) ('${l[1].label} ${l[1].value}', null)]);
  }),
  CarWindow('FREEDRIVER', Ph.wifiHigh, art: artFor('freedriver'), (m) {
    final f = NetFinder.I;
    if (!f.on) return ('OFF', null, const []);
    final l = f.networks(), n = NetFinder.tally(l).$2;
    return ('$n WITH NET', n > 0 ? C.lime : null, [if (l.isNotEmpty) (l.first.by.ssid.isEmpty ? 'No name' : l.first.by.ssid, null), if (l.isNotEmpty) (netWord(f, l.first, f.live()), null)]);
  }),
  CarWindow('PROBES', Ph.broadcast, (m) {
    final p = Probes.I, l = p.recentNetworks();
    return ('${p.devices.length}', C.accent, [('phones asking', null), if (l.isNotEmpty) (l.first.name, null)]);
  }),
  CarWindow('TALK', Ph.microphone, (m) {
    final t = Talk.I;
    final (word, c) = switch (t.state) { 'rx' => ('HEARING', C.green), 'tx' => ('ON AIR', C.red), 'busy' => ('BUSY', C.amber), 'idle' => ('QUIET', null), _ => ('-', null) };
    return (word, c, [if (t.peer.isNotEmpty) (m.nodeName(t.peer), null), if (t.ch > 0) ('channel ${t.ch}', null)]);
  }),
  // (who wrote and how many: no message is there to be read at the wheel)
  CarWindow('CHAT', Ph.chatCircleText, (m) {
    final c = TalkChat.I, l = [for (final x in c.msgs) if (!x.mine && !x.note) x];
    return (c.unread > 0 ? '${c.unread} NEW' : 'NONE NEW', c.unread > 0 ? C.accent : null, [if (l.isNotEmpty) (m.nodeName(l.last.from), null), if (l.isNotEmpty) (_ago(m.now - l.last.t), null)]);
  }),
  CarWindow('ALERTS', Ph.bell, (m) {
    final l = m.alerts;
    return (m.muteAll ? 'SILENCED' : '${m.alertsUnacked} NEW', m.muteAll ? C.amber : (m.alertsUnacked > 0 ? C.hot : null), [
      if (l.isNotEmpty) (CarDet.title(l.first.det), typeColor(l.first.det)),
      if (l.isNotEmpty) (alertHead(l.first), null),
    ]);
  }),
  CarWindow('PCAP', Ph.record, (m) {
    final b = Board.I, c = b.modeId == 'blesniff' ? b.ctl.cap('sniff') : b.ctl.cap('pcap');
    return (c.live ? (c.state == 'paused' ? 'PAUSED' : 'ON') : 'OFF', c.live ? C.red : null, [if (c.live) ('${c.total} packets', null), if (c.live) ('${c.pps} a second', null)]);
  }),
];

/// As many at once, down the side.
const carWindowsMost = 4;

/// Those picked, in their order.
List<CarWindow> carWindowsOn() => [for (final w in App.I.s.carWindows) ?carWindows.where((x) => x.word == w).firstOrNull];

/// [w] put on the map or off it; one too many takes the oldest one's place.
void carWindowPick(CarWindow w) {
  final s = App.I.s, l = [...s.carWindows];
  if (!l.remove(w.word)) {
    l.add(w.word);
    if (l.length > carWindowsMost) l.removeAt(0);
  }
  s.carWindows = l;
  unawaited(s.save());
}

/// [map] with the windows picked down its right side.
class CarWindows extends StatefulWidget {
  const CarWindows({super.key, required this.map, required this.hand, required this.onOpen, required this.controls, this.showWindows = true});
  final bool showWindows;

  /// Over the visible map only. The map itself can extend behind the side windows.
  final Widget controls;

  /// The map, with or without its pictures' credit on it.
  final Widget Function({required bool credit}) map;
  final WdMapHand hand;

  /// A page of MENU's, by its word.
  final void Function(String page) onOpen;
  @override
  State<CarWindows> createState() => _CarWindowsState();
}

class _CarWindowsState extends State<CarWindows> {
  static final _by = Listenable.merge([App.I.s, App.I.m, Fpv.I, TalkChat.I, Talk.I]);
  bool _fpv = false, _fox = false;
  FoxHunt? _on;

  void _watch(bool fpv, bool fox) {
    if (fpv != _fpv) Fpv.I.openView(this, _fpv = fpv);
    if (fox != _fox) {
      _fox = fox;
      _on?.watch(false);
      _on = fox ? (_hunt..watch(true)) : null;
    }
  }

  @override
  void dispose() {
    _watch(false, false);
    NameRoom.part = null;
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) => ListenableBuilder(
      listenable: App.I.s,
      builder: (context, _) => !widget.showWindows || carWindowsOn().isEmpty ? _bare() : _withThem(box.biggest),
    ),
  );

  Widget _bare() {
    NameRoom.part = null;
    widget.hand.room = null;
    _watch(false, false);
    return Stack(
      children: [
        Positioned.fill(child: widget.map(credit: true)),
        _controls(0),
      ],
    );
  }

  Widget _controls(double side) => Positioned(
    top: 8,
    left: 8,
    right: side + 8,
    bottom: MapCredit.height + 8,
    child: widget.controls,
  );

  /// The map goes on under the windows, its middle and its names where they leave it free.
  Widget _withThem(Size all) {
    final side = (all.width * 0.34).clamp(128.0, 230.0), over = side + 6, map = Size(all.width + over, all.height);
    NameRoom.part = (map, Rect.fromLTWH(over, 0, all.width - over, all.height - 20));
    widget.hand.room = Size(all.width - over, all.height);
    return Stack(
      clipBehavior: Clip.hardEdge,
      children: [
        Positioned(left: -over, top: 0, width: map.width, height: map.height, child: widget.map(credit: false)),
        _controls(over),
        Positioned(right: 0, bottom: 0, child: MediaQuery.withNoTextScaling(child: const MapCredit())),
        Positioned(
          top: 6,
          right: 6,
          bottom: 22, // (the map's credit)
          width: side,
          child: ShownBuilder(
            listenable: _by,
            every: const Duration(milliseconds: 250),
            builder: (context, _) {
              final l = carWindowsOn(), shown = pageShown(context);
              WidgetsBinding.instance.addPostFrameCallback((_) {
                if (mounted) _watch(shown && l.any((w) => w.word == 'FPV'), shown && l.any((w) => w.word == 'HUNT'));
              });
              return LayoutBuilder(
                builder: (context, side) {
                  final h = math.min(94.0, side.maxHeight / carWindowsMost - 6);
                  return Column(
                    children: [
                      for (final w in l)
                        Padding(
                          padding: const EdgeInsets.only(bottom: 6),
                          child: SizedBox(height: h, width: double.infinity, child: _Window(w, onTap: () => widget.onOpen(w.page))),
                        ),
                    ],
                  );
                },
              );
            },
          ),
        ),
      ],
    );
  }
}

class _Window extends StatelessWidget {
  _Window(this.w, {required this.onTap}) : super(key: ValueKey('car-window-${w.word}'));
  final CarWindow w;
  final VoidCallback onTap;

  static const _small = TextStyle(fontFamily: sans, fontSize: 15, height: 1.15, fontWeight: FontWeight.w600, color: C.soft);

  @override
  Widget build(BuildContext context) {
    final (big, color, under) = w._says(App.I.m);
    final picture = w.word == 'FPV' && Fpv.I.enabled && fpvShowPicture(Fpv.I);
    return Semantics(
      button: true,
      label: '${w.word} $big',
      excludeSemantics: true,
      child: Material(
        color: C.bg.withValues(alpha: 0.86),
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(6), side: BorderSide(color: color ?? C.silkLine, width: 1.4)),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: onTap,
          child: picture
              ? RawImage(image: Fpv.I.frame, fit: BoxFit.cover, width: double.infinity, height: double.infinity)
              : Padding(
                  padding: const EdgeInsets.fromLTRB(8, 5, 8, 5),
                  // (all of it, smaller where a name is long: nothing cut)
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Row(
                        children: [
                          w.mark(color ?? C.accent, 17),
                          const SizedBox(width: 5),
                          Expanded(child: _fit(w.word, _small.copyWith(fontSize: 14, color: C.accent, fontFamily: mono, fontWeight: FontWeight.w700))),
                        ],
                      ),
                      const SizedBox(height: 2),
                      Expanded(
                        child: LayoutBuilder(
                          builder: (context, box) => FittedBox(
                            fit: BoxFit.scaleDown,
                            alignment: Alignment.topLeft,
                            child: SizedBox(
                              width: box.maxWidth,
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  _fit(big, TextStyle(fontFamily: sans, fontSize: 23, height: 1.15, fontWeight: FontWeight.w800, letterSpacing: -0.3, color: color ?? C.text)),
                                  for (final (t, c) in under) _fit(t, _small.copyWith(color: c)),
                                ],
                              ),
                            ),
                          ),
                        ),
                      ),
                    ],
                  ),
                ),
        ),
      ),
    );
  }

  static Widget _fit(String t, TextStyle s) => FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(t, maxLines: 1, softWrap: false, style: s));
}
