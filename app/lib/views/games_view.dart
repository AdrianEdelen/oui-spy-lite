// GAMES (Devices, and the car's menu): the Recon's own screen, played from here (remote_play.dart). Its picture as
// large as the room lets it be; a tap on it is a tap on the Recon's screen, a drag a swipe, a long press a press held.
// USR1 and USR2 under it (a tap presses, two taps press twice, a long press holds), the swipes the games use as keys
// (a car's screen gives taps alone), sharp or smooth, full screen. A controller or a keyboard on the phone plays it
// as one on the Recon would (Gamepad.kt).
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/blue_modes.dart';
import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show thisMachine;
import '../data/remote_play.dart';
import '../data/usb_link.dart' show boardLinks;
import '../icons.dart' show artFor;
import '../theme.dart';
import 'feed_view.dart';

class GamesBody extends StatefulWidget {
  const GamesBody({super.key});

  /// A test's: a Recon here or not (null: the board's own say).
  @visibleForTesting
  static bool? boardHere;
  @override
  State<GamesBody> createState() => _GamesBodyState();
}

class _GamesBodyState extends State<GamesBody> {
  final r = RemotePlay.I;

  @override
  void initState() {
    super.initState();
    r.open();
  }

  @override
  void dispose() {
    r.close();
    super.dispose();
  }

  void _full() => Navigator.of(context).push(MaterialPageRoute(fullscreenDialog: true, builder: (_) => const _GamesFull()));

  /// A swipe across the middle of the Recon's screen: the games' weapon, map and menu.
  static void swipe(int dx, int dy) {
    const cx = RemotePlay.screenW ~/ 2, cy = RemotePlay.screenH ~/ 2;
    RemotePlay.I.drag(cx - dx * 60, cy - dy * 40, cx + dx * 60, cy + dy * 40);
  }

  @override
  Widget build(BuildContext context) {
    if (!(GamesBody.boardHere ?? Board.I.attached)) {
      return linkEmpty(
        context,
        'No Recon on $thisMachine',
        'Connect the Recon over $boardLinks: its screen shows here, and its games play from here.',
        icon: Ph.gameController,
        art: artFor('games'),
      );
    }
    return ListenableBuilder(
      listenable: Listenable.merge([r.games, r.gameOn]),
      builder: (context, _) => LayoutBuilder(
        builder: (context, box) {
          final car = CarSplit.of(context);
          // no game on the Recon: its games to pick from (its menus never come here)
          if (r.gameOn.value.isEmpty) return car ? _carList() : _list();
          if (car) return _car(box.biggest);
          return _play();
        },
      ),
    );
  }

  String get _playing => r.games.value?.where((g) => g.id == r.gameOn.value).firstOrNull?.name ?? r.gameOn.value.toUpperCase();

  /// What a pick says: no games heard (an older firmware), or none in this image.
  String get _none => r.games.value == null
      ? 'Asking the Recon for its games. A Recon whose firmware has no GAMES never answers.'
      : 'This Recon\'s firmware has no games in it.';

  /// The Recon's games, one big key each: the one picked starts on the Recon, and plays here.
  Widget _list() {
    final gs = r.games.value ?? const <PlayGame>[];
    return ListView(
      padding: const EdgeInsets.fromLTRB(12, 10, 12, 24),
      children: [
        SectionHead('Games on the Recon', icon: Ph.gameController),
        const SizedBox(height: 8),
        if (gs.isEmpty) Padding(padding: const EdgeInsets.all(8), child: Text(_none, style: T.body.copyWith(color: C.soft))),
        for (final g in gs)
          Padding(
            padding: const EdgeInsets.only(bottom: 10),
            child: Btn(g.name, key: ValueKey('games-pick-${g.id}'), art: artFor('games'), expand: true, onTap: () => r.start(g.id)),
          ),
        const SizedBox(height: 6),
        const GamesStatus(),
      ],
    );
  }

  Widget _carList() {
    final gs = r.games.value ?? const <PlayGame>[];
    return CarSplit(
      narrow: true,
      side: [
        for (final g in gs) CarKeys([(g.name, Ph.gameController, C.accent, () => r.start(g.id))]),
        const GamesStatus(),
      ],
      child: Empty(
        gs.isEmpty ? 'No games' : 'Pick a game',
        body: gs.isEmpty ? _none : 'It starts on the Recon and plays here, this screen its display.',
        icon: Ph.gameController,
        art: artFor('games'),
      ),
    );
  }

  /// A game on: its picture, the Recon's two buttons and the games' swipes under it.
  Widget _play() {
    return ListView(
          padding: const EdgeInsets.fromLTRB(12, 10, 12, 24),
          children: [
            const GamesPicture(),
            const SizedBox(height: 10),
            Row(
              children: [
                const Expanded(child: UsrKey(1)),
                const SizedBox(width: 10),
                const Expanded(child: UsrKey(2)),
                const SizedBox(width: 10),
                Btn('Full', icon: Ph.arrowsOut, onTap: _full),
              ],
            ),
            const SizedBox(height: 10),
            ActionStrip([
              ('Last gun', Ph.caretLeft, C.text, () => swipe(-1, 0)),
              ('Next gun', Ph.caretRight, C.text, () => swipe(1, 0)),
              ('Map', Ph.caretUp, C.text, () => swipe(0, -1)),
              ('Menu', Ph.caretDown, C.text, () => swipe(0, 1)),
            ]),
            const SizedBox(height: 10),
            Seg<PlayLook>(
              items: const [(PlayLook.sharp, 'Sharp'), (PlayLook.smooth, 'Smooth')],
              value: r.look,
              onChanged: (v) => setState(() => r.setLook(v)),
            ),
            const SizedBox(height: 10),
            Btn('Leave $_playing', key: const ValueKey('games-leave'), icon: Ph.signOut, color: C.amber, expand: true, onTap: r.leave),
            const SizedBox(height: 10),
            const GamesStatus(),
          ],
        );
  }

  /// A car's low, wide screen: the picture as tall as the screen, the keys beside it.
  Widget _car(Size box) {
    const air = 8.0;
    final pictureW = (box.height - 2 * air) * RemotePlay.screenW / RemotePlay.screenH + 2 * air;
    final keys = [
      CarKeys([
        ('USR1', Ph.numberCircleOne, C.accent, () => r.button(1, 'press')),
        ('USR2', Ph.numberCircleTwo, C.accent, () => r.button(2, 'press')),
      ]),
      CarKeys([
        ('Hold 1', Ph.handGrabbing, C.text, () => r.button(1, 'hold')),
        ('Back', Ph.arrowUUpLeft, C.text, () => r.button(2, 'double')),
      ]),
      CarKeys([
        ('Last gun', Ph.caretLeft, C.text, () => swipe(-1, 0)),
        ('Next gun', Ph.caretRight, C.text, () => swipe(1, 0)),
      ]),
      CarKeys([
        ('Map', Ph.caretUp, C.text, () => swipe(0, -1)),
        ('Menu', Ph.caretDown, C.text, () => swipe(0, 1)),
      ]),
      CarKeys([
        (r.look == PlayLook.sharp ? 'Sharp' : 'Smooth', Ph.sparkle, C.accent, () => setState(() => r.setLook(r.look == PlayLook.sharp ? PlayLook.smooth : PlayLook.sharp))),
        ('Full', Ph.arrowsOut, C.text, _full),
      ]),
      CarKeys([('Leave game', Ph.signOut, C.amber, r.leave)]),
      const GamesStatus(),
    ];
    return CarSplit(
      sideW: (box.width - pictureW - 1).clamp(250.0, box.width / 2),
      side: keys,
      child: const Padding(padding: EdgeInsets.all(air), child: Center(child: GamesPicture())),
    );
  }
}

/// The Recon's screen, its own shape, as large as the room: touch on it is touch on the Recon.
class GamesPicture extends StatefulWidget {
  const GamesPicture({super.key, this.fill = false});

  /// Full screen: no frame round it.
  final bool fill;
  @override
  State<GamesPicture> createState() => _GamesPictureState();
}

class _GamesPictureState extends State<GamesPicture> {
  Offset? _from, _to;

  (int, int) _at(Offset p, Size s) => ((p.dx / s.width * RemotePlay.screenW).round(), (p.dy / s.height * RemotePlay.screenH).round());

  @override
  Widget build(BuildContext context) {
    final r = RemotePlay.I;
    final picture = AspectRatio(
      aspectRatio: RemotePlay.screenW / RemotePlay.screenH,
      child: LayoutBuilder(
        builder: (context, box) {
          final size = box.biggest;
          return GestureDetector(
            key: const ValueKey('games-picture'),
            behavior: HitTestBehavior.opaque,
            onTapUp: (d) {
              final (x, y) = _at(d.localPosition, size);
              r.tap(x, y);
            },
            onLongPressStart: (d) {
              final (x, y) = _at(d.localPosition, size);
              r.hold(x, y);
            },
            onPanDown: (d) => _from = _to = d.localPosition,
            onPanUpdate: (d) => _to = d.localPosition,
            onPanEnd: (_) {
              final a = _from, b = _to;
              _from = _to = null;
              if (a == null || b == null) return;
              final (x0, y0) = _at(a, size);
              final (x1, y1) = _at(b, size);
              r.drag(x0, y0, x1, y1);
            },
            child: ValueListenableBuilder(
              valueListenable: r.frame,
              builder: (context, img, _) => img == null
                  ? const ColoredBox(
                      color: Colors.black,
                      child: Center(child: Icon(Ph.gameController, color: C.silk, size: 40)),
                    )
                  : RawImage(image: img, fit: BoxFit.fill, filterQuality: FilterQuality.medium),
            ),
          );
        },
      ),
    );
    if (widget.fill) return picture;
    return DecoratedBox(
      decoration: BoxDecoration(border: Border.all(color: C.silkLine)),
      child: picture,
    );
  }
}

/// USR1 or USR2: a tap presses it, two taps press it twice, a long press holds it.
class UsrKey extends StatelessWidget {
  const UsrKey(this.usr, {super.key});
  final int usr;
  @override
  Widget build(BuildContext context) {
    final r = RemotePlay.I;
    return GestureDetector(
      key: ValueKey('games-usr$usr'),
      behavior: HitTestBehavior.opaque,
      onTap: () {
        HapticFeedback.selectionClick();
        r.button(usr, 'press');
      },
      onDoubleTap: () {
        HapticFeedback.selectionClick();
        r.button(usr, 'double');
      },
      onLongPress: () {
        HapticFeedback.mediumImpact();
        r.button(usr, 'hold');
      },
      child: Container(
        height: 52,
        alignment: Alignment.center,
        decoration: BoxDecoration(
          color: C.accent.withValues(alpha: 0.08),
          border: Border.all(color: C.accent.withValues(alpha: 0.5)),
          borderRadius: BorderRadius.circular(10),
        ),
        child: Text('USR$usr', style: T.silk.copyWith(color: C.accent, fontSize: 16)),
      ),
    );
  }
}

/// How the picture comes, and the controller.
class GamesStatus extends StatelessWidget {
  const GamesStatus({super.key});
  @override
  Widget build(BuildContext context) {
    final r = RemotePlay.I;
    return ListenableBuilder(
      listenable: Listenable.merge([r.fps, r.padHere, r.frame, r.gameOn]),
      builder: (context, _) {
        final pad = r.padHere.value;
        final waiting = r.frame.value == null;
        return Padding(
          padding: const EdgeInsets.symmetric(vertical: 4),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              if (r.gameOn.value.isNotEmpty) ...[
                Text(
                  waiting ? 'WAITING FOR THE GAME\'S PICTURE' : '${r.fps.value.toStringAsFixed(0)} FPS',
                  style: T.silk.copyWith(color: waiting ? C.amber : C.text),
                ),
                const SizedBox(height: 4),
              ],
              Text(
                pad ? 'CONTROLLER: PLAYS THE RECON' : 'PLUG A CONTROLLER INTO THE PHONE, OR PAIR ONE',
                style: T.silk.copyWith(color: pad ? C.green : C.soft),
              ),
            ],
          ),
        );
      },
    );
  }
}

/// The picture alone, edge to edge; USR1 and USR2 at its sides on a phone.
class _GamesFull extends StatefulWidget {
  const _GamesFull();
  @override
  State<_GamesFull> createState() => _GamesFullState();
}

class _GamesFullState extends State<_GamesFull> {
  @override
  void initState() {
    super.initState();
    RemotePlay.I.open();
    if (!CarScreen.I.on) SystemChrome.setPreferredOrientations([DeviceOrientation.landscapeLeft, DeviceOrientation.landscapeRight]);
    SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky);
  }

  @override
  void dispose() {
    if (!CarScreen.I.on) SystemChrome.setPreferredOrientations(const []);
    SystemChrome.setEnabledSystemUIMode(SystemUiMode.edgeToEdge);
    RemotePlay.I.close();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      backgroundColor: Colors.black,
      body: SafeArea(
        child: Stack(
          children: [
            const Center(child: GamesPicture(fill: true)),
            if (!CarScreen.I.on) ...[
              const Positioned(left: 12, bottom: 12, width: 96, child: UsrKey(1)),
              const Positioned(right: 12, bottom: 12, width: 96, child: UsrKey(2)),
            ],
            Positioned(
              top: 8,
              right: 8,
              child: IconButton(
                key: const ValueKey('games-full-close'),
                iconSize: CarScreen.I.on ? 36 : 24,
                color: C.text,
                style: IconButton.styleFrom(backgroundColor: C.bg.withValues(alpha: 0.6)),
                icon: const Icon(Ph.x),
                onPressed: () => Navigator.of(context).pop(),
              ),
            ),
          ],
        ),
      ),
    );
  }
}
