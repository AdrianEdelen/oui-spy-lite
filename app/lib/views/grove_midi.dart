// M5Stack's Unit Synth and Unit MIDI on the Grove port: a synthesizer the Recon plays, from here as from
// its own SENSORS screen. KEYS, a piano keyboard under the fingers; PADS, eight drums; SOUND, its
// instrument, volume and reverb; and for the Unit MIDI what is played into its MIDI IN. Every page fits
// its room whole, on a phone and on a desktop: nothing here scrolls. A small phone's tab has room for the
// things most used; the button beside the pages opens them over the whole screen, with the rest.
//
// What is played and set goes out as `grove set synth ...` (the firmware's link_proto.h). The synthesizer
// never answers: the Recon's C5 keeps what is set and says it, and what is played in, as SENSOR lines:
//   {"s":"synth","a":0,"prog":1,"vol":60,"rev":0,"thru":1}
//   {"s":"midi","a":0,"n":12,"mch":1,"msg":"C4 ON 100","keys":[60],"bpm":120}
part of 'grove_units.dart';

/// A MIDI unit's pages.
enum MidiPage {
  played('Played in', Ph.musicNotes),
  keys('Keys', Ph.pianoKeys),
  pads('Pads', Ph.gridFour),
  sound('Sound', Ph.sliders);

  const MidiPage(this.label, this.icon);
  final String label;
  final IconData icon;
}

/// The page picked, kept while the app runs; null: the unit's own first ([GroveMidiView]).
final midiPage = ValueNotifier<MidiPage?>(null);

/// The C the keyboard begins at, once its octave was moved; null: round C4.
final midiFirst = ValueNotifier<int?>(null);

/// How hard a key and a pad are struck, of 127: the Recon's own.
const _keyVel = 100, _padVel = 115;

/// `grove set synth [cmd]` to the Recon, kept out of the app's console: a hand on the keys sends a dozen a
/// second. What the unit could not do comes back as the port's [SensorPort.setErr].
Future<void> _synth(String cmd) async {
  final b = Board.I, l = 'grove set synth $cmd';
  try {
    await (b.local ? b.sendQuiet(l) : b.send(l));
  } catch (_) {
    // the link went with the line: the header says so
  }
}

/// A sheet of buttons over the page, [height] high (at that text scale) where there is room for it.
Future<void> _midiSheet(BuildContext context, double Function(double scale) height, Widget Function(BuildContext) body) =>
    showSheet<void>(
      context: context,
      isScrollControlled: true,
      useSafeArea: true,
      builder: (c) => SafeArea(
        child: SizedBox(
          height: height(MediaQuery.textScalerOf(c).scale(14) / 14),
          child: Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 12), child: body(c)),
        ),
      ),
    );

/// [text] laid out on one line, as a [Text] in [style] here would be.
TextPainter _laid(BuildContext context, String text, TextStyle style) => TextPainter(
  text: TextSpan(
    text: text,
    style: DefaultTextStyle.of(context).style.merge(style).merge(MediaQuery.boldTextOf(context) ? const TextStyle(fontWeight: FontWeight.bold) : null),
  ),
  textDirection: TextDirection.ltr,
  textScaler: MediaQuery.textScalerOf(context),
)..layout();

/// How large [text] is on one line.
Size _textSize(BuildContext context, String text, TextStyle style) {
  final p = _laid(context, text, style);
  final size = p.size;
  p.dispose();
  return size;
}

/// Whether a [Btn] [width] wide has room for [label] beside an icon: on a small phone in large text the
/// words come first.
bool btnIconFits(BuildContext context, String label, double width) =>
    _textSize(context, label, const TextStyle(fontFamily: sans, fontSize: 14, fontWeight: FontWeight.w600)).width + 54 <= width;

/// Buttons in a grid that fills the room it is given, every word of theirs whole: the largest type of
/// [sizes] and the first number to a row of [across] that leave each a finger's height, else any height.
class _MidiGrid extends StatelessWidget {
  const _MidiGrid(this.labels, this.cell, {required this.across, this.sizes = const [16, 14, 12, 11, 10], this.gap = 8});
  final List<String> labels;
  final Widget Function(int i, double size) cell;
  final List<int> across;
  final List<double> sizes;
  final double gap;

  bool _whole(BuildContext context, double size, Size cell) {
    if (cell.isEmpty) return false;
    for (final l in labels) {
      // its longest word first, on one line: once a word is broken, its pieces are what is measured
      final p = _laid(context, l, _MidiCell.style(size));
      final word = p.minIntrinsicWidth;
      p.layout(maxWidth: cell.width);
      final ok = word + 1 <= cell.width && p.height <= cell.height;
      p.dispose();
      if (!ok) return false;
    }
    return true;
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      var size = sizes.last, n = across.last;
      pick:
      for (final least in const [40.0, 0.0]) {
        for (final s in sizes) {
          for (final a in across) {
            final rows = (labels.length / a).ceil();
            final w = (box.maxWidth - gap * (a - 1)) / a, h = (box.maxHeight - gap * (rows - 1)) / rows;
            if (h < least || !_whole(context, s, Size(w - _MidiCell.pad.horizontal, h - _MidiCell.pad.vertical))) continue;
            (size, n) = (s, a);
            break pick;
          }
        }
      }
      return Column(
        children: [
          for (var r = 0; r < labels.length; r += n) ...[
            if (r > 0) SizedBox(height: gap),
            Expanded(
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  for (var i = r; i < r + n; i++) ...[
                    if (i > r) SizedBox(width: gap),
                    Expanded(child: i < labels.length ? cell(i, size) : const SizedBox()),
                  ],
                ],
              ),
            ),
          ],
        ],
      );
    },
  );
}

/// One button of a grid, its words on two lines where they need them; filled in the accent when [on].
/// [down] instead of [tap]: as the finger lands (a drum), not as it lifts.
class _MidiCell extends StatelessWidget {
  const _MidiCell(this.label, this.size, {super.key, this.on = false, this.tap, this.down});
  final String label;
  final double size;
  final bool on;
  final VoidCallback? tap, down;

  static const pad = EdgeInsets.symmetric(horizontal: 4, vertical: 2);
  static TextStyle style(double size) => TextStyle(fontFamily: sans, fontSize: size, fontWeight: FontWeight.w600, height: 1.15);

  @override
  Widget build(BuildContext context) {
    // as theme.dart's Btn looks
    final cell = Material(
      color: on ? C.accent : C.accent.withValues(alpha: 0.08),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(3),
        side: on ? BorderSide.none : BorderSide(color: C.accent.withValues(alpha: 0.5)),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: tap,
        child: Center(
          child: Padding(
            padding: pad,
            child: Text(label, textAlign: TextAlign.center, style: style(size).copyWith(color: on ? C.bg : C.accent)),
          ),
        ),
      ),
    );
    return down == null
        ? cell
        : Listener(
            behavior: HitTestBehavior.opaque,
            onPointerDown: (e) {
              if (e.kind != ui.PointerDeviceKind.mouse || e.buttons & kPrimaryButton != 0) down!();
            },
            child: cell,
          );
  }
}

/// A setting as a printed tile: its name over how it stands; a tap changes it.
class _MidiSet extends StatelessWidget {
  const _MidiSet(this.label, this.value, {super.key, this.icon, this.lit = false, this.tap});
  final String label, value;
  final IconData? icon;
  final bool lit;
  final VoidCallback? tap;
  @override
  Widget build(BuildContext context) => Panel(
    margin: EdgeInsets.zero,
    padding: const EdgeInsets.fromLTRB(12, 7, 10, 8),
    onTap: tap,
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(label.toUpperCase(), style: T.silk),
              const SizedBox(height: 2),
              Text(value, style: T.row.copyWith(color: lit ? C.accent : C.text)),
            ],
          ),
        ),
        if (icon != null) ...[const SizedBox(width: 6), Icon(icon, size: 16, color: C.silk)],
      ],
    ),
  );
}

/// The keys of a keyboard in [size], [whites] white ones from the C at [first]: each one's note and where
/// it is, the black ones last (they lie over the white ones).
List<(int, Rect)> midiKeyboard(Size size, int first, int whites) {
  final w = size.width / whites, black = w * 0.62;
  final white = <(int, Rect)>[], over = <(int, Rect)>[];
  var i = 0;
  for (var n = first; i < whites && n < 128; n++) {
    if (midiBlack(n)) {
      over.add((n, Rect.fromLTWH(i * w - black / 2, 0, black, size.height * 0.6)));
    } else {
      white.add((n, Rect.fromLTWH(i * w, 0, w, size.height)));
      i++;
    }
  }
  return [...white, ...over];
}

/// A keyboard: white keys light, black ones dark, those [lit] in the accent; with [names], each white
/// key's on it. [wide]: a strip of narrow keys, a lit one drawn at least this wide.
class _KeyboardPainter extends CustomPainter {
  _KeyboardPainter(this.first, this.whites, this.lit, {this.names, this.wide = 0}) : _accent = C.accent;
  final int first, whites;
  final Set<int> lit;
  final TextScaler? names;
  final double wide;
  final Color _accent;

  @override
  void paint(Canvas canvas, Size size) {
    final gap = wide > 0 ? 0.5 : 1.0;
    void key(Rect r, Color c) {
      final corner = Radius.circular(wide > 0 ? 0 : 3);
      canvas.drawRRect(RRect.fromRectAndCorners(r, bottomLeft: corner, bottomRight: corner), Paint()..color = c);
    }

    for (final (n, r) in midiKeyboard(size, first, whites)) {
      final on = lit.contains(n);
      if (midiBlack(n)) {
        // the ground shows round a black key, lit or not
        key(Rect.fromLTRB(r.left, r.top, r.right, r.bottom + gap * 2), C.bg);
        if (on && wide == 0) key(r.deflate(gap * 2), _accent);
        continue;
      }
      key(Rect.fromLTRB(r.left + gap, r.top, r.right - gap, r.bottom), on && wide == 0 ? _accent : C.text);
      final scaler = names;
      if (scaler == null) continue;
      final p = TextPainter(
        text: TextSpan(
          text: n % 12 == 0 ? midiNote(n) : midiNote(n)[0],
          style: const TextStyle(fontFamily: mono, fontSize: 12, fontWeight: FontWeight.w700, color: C.bg),
        ),
        textDirection: TextDirection.ltr,
        textScaler: scaler,
      )..layout();
      p.paint(canvas, Offset(r.center.dx - p.width / 2, r.bottom - p.height - 6));
      p.dispose();
    }
    if (wide == 0) return;
    for (final (n, r) in midiKeyboard(size, first, whites)) {
      if (!lit.contains(n)) continue;
      final w = math.max(wide, r.width);
      canvas.drawRect(Rect.fromLTWH((r.center.dx - w / 2).clamp(0, size.width - w), 0, w, size.height), Paint()..color = _accent);
    }
  }

  @override
  bool shouldRepaint(_KeyboardPainter o) =>
      o.first != first || o.whites != whites || o.names != names || o.wide != wide || o._accent != _accent || !setEquals(o.lit, lit);
}

/// A keyboard to play: every finger holds the key it is on, and slides from key to key. [key] is told
/// each key as it goes down and as the last finger leaves it; [lit]: keys held elsewhere, lit too.
class _PlayKeys extends StatefulWidget {
  const _PlayKeys({super.key, required this.first, required this.whites, required this.lit, required this.play});
  final int first, whites;
  final Set<int> lit;
  final void Function(int note, bool on) play;
  @override
  State<_PlayKeys> createState() => _PlayKeysState();
}

class _PlayKeysState extends State<_PlayKeys> {
  /// Each finger (or the mouse), and the note it holds.
  final _at = <int, int>{};

  int _note(Offset p) {
    final size = context.size!;
    // a finger slid off the keys' edge holds on to the key it is nearest
    final q = Offset(p.dx.clamp(0, size.width - 0.1), p.dy.clamp(0, size.height - 0.1));
    return midiKeyboard(size, widget.first, widget.whites).lastWhere((k) => k.$2.contains(q)).$1;
  }

  void _hold(int finger, int note) {
    final was = _at[finger];
    if (was == note) return;
    final struck = !_at.containsValue(note);
    setState(() => _at[finger] = note);
    if (was != null && !_at.containsValue(was)) widget.play(was, false);
    if (struck) widget.play(note, true);
  }

  void _lift(int finger) {
    final was = _at.remove(finger);
    if (was == null) return;
    setState(() {});
    if (!_at.containsValue(was)) widget.play(was, false);
  }

  /// Every key let go: other keys now lie under the fingers, or none.
  void _letGo(void Function(int, bool) play) {
    for (final n in _at.values.toSet()) {
      play(n, false);
    }
    _at.clear();
  }

  @override
  void didUpdateWidget(_PlayKeys old) {
    super.didUpdateWidget(old);
    if (old.first != widget.first || old.whites != widget.whites) _letGo(old.play);
  }

  @override
  void dispose() {
    _letGo(widget.play);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Listener(
    behavior: HitTestBehavior.opaque,
    onPointerDown: (e) {
      if (e.kind != ui.PointerDeviceKind.mouse || e.buttons & kPrimaryButton != 0) _hold(e.pointer, _note(e.localPosition));
    },
    onPointerMove: (e) {
      if (_at.containsKey(e.pointer)) _hold(e.pointer, _note(e.localPosition));
    },
    onPointerUp: (e) => _lift(e.pointer),
    onPointerCancel: (e) => _lift(e.pointer),
    child: CustomPaint(
      painter: _KeyboardPainter(widget.first, widget.whites, {..._at.values, ...widget.lit}, names: MediaQuery.textScalerOf(context)),
      child: const SizedBox.expand(),
    ),
  );
}

/// M5Stack's Unit Synth or Unit MIDI on the port, in pages: what is played in (the Unit MIDI; its first,
/// but for one picked by the port's mode, which may have no keyboard), the keys, the pads, the sound.
class GroveMidiView extends StatefulWidget {
  const GroveMidiView(this.s, {super.key, this.full = false, this.lead = const []});
  final SensorPort s;

  /// What stands at the top of the column on a car's low, wide screen (Grove | Mesh | Bluetooth).
  final List<Widget> lead;

  /// On a page of its own, over the whole screen ([openMidiMax]).
  final bool full;
  @override
  State<GroveMidiView> createState() => _GroveMidiViewState();
}

class _GroveMidiViewState extends State<GroveMidiView> {
  static const _lowest = 12, _highest = 120; // C0 to C9, as the Recon's keys go

  /// The pads struck a moment ago, lit.
  final _struck = <int>{};
  Timer? _dark, _tick;

  /// The volume under the finger, and until the Recon says the same; when it was last sent.
  double? _vol;
  bool _sliding = false;
  DateTime _volAt = DateTime.fromMillisecondsSinceEpoch(0);
  bool _shown = true;

  @override
  void initState() {
    super.initState();
    widget.s.midiGen.addListener(_heard);
    // a command's refusal goes away by itself
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => _heard());
  }

  @override
  void didUpdateWidget(GroveMidiView old) {
    super.didUpdateWidget(old);
    if (identical(old.s, widget.s)) return;
    old.s.midiGen.removeListener(_heard);
    widget.s.midiGen.addListener(_heard);
  }

  @override
  void dispose() {
    widget.s.midiGen.removeListener(_heard);
    _tick?.cancel();
    _dark?.cancel();
    super.dispose();
  }

  void _heard() {
    if (mounted && _shown) setState(() {});
  }

  /// A key down or up; a unit gone has nothing to let go.
  void _key(int note, bool on) {
    if (on) {
      unawaited(_synth('on $note $_keyVel'));
    } else if (widget.s.midi) {
      unawaited(_synth('off $note'));
    }
  }

  void _pad(int i) {
    unawaited(_synth('drum ${midiPads[i].$1} $_padVel'));
    setState(() => _struck.add(i));
    _dark?.cancel();
    _dark = Timer(const Duration(milliseconds: 150), () {
      if (mounted) setState(_struck.clear);
    });
  }

  void _volume(double v, {required bool last}) {
    setState(() {
      _vol = v;
      _sliding = !last;
    });
    final now = timeNow();
    if (!last && now.difference(_volAt) < const Duration(milliseconds: 120)) return;
    _volAt = now;
    unawaited(_synth('vol ${v.round()}'));
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final s = widget.s;
    // pulled out while its page was over the screen
    if (!s.midi) {
      return Empty(
        'No MIDI unit on the Grove port',
        icon: Ph.pianoKeys,
        action: Btn('Close', icon: Ph.arrowsIn, onTap: () => Navigator.of(context).maybePop()),
      );
    }
    final pages = [for (final p in MidiPage.values) if (p != MidiPage.played || s.midiIn) p];
    return ListenableBuilder(
      listenable: Listenable.merge([midiPage, midiFirst]),
      builder: (context, _) {
        final picked = midiPage.value;
        final page = picked != null && pages.contains(picked) ? picked : (s.mode == 'auto' ? pages.first : MidiPage.keys);
        // room is counted in lines of text: larger text, less of it
        final scale = MediaQuery.textScalerOf(context).scale(14) / 14;
        if (!widget.full && CarSplit.of(context)) return _carPage(s, pages, page, scale);
        return LayoutBuilder(
          builder: (context, box) => Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (box.maxHeight >= 330 * scale)
                SectionHead(
                  s.unit,
                  mark: 'sensors',
                  trailing: s.midiHere ? const Tag('LIVE', color: C.green) : const Tag('Not plugged in', color: C.amber),
                )
              else
                const SizedBox(height: 8),
              Padding(
                padding: const EdgeInsets.symmetric(horizontal: 16),
                child: Row(
                  children: [
                    Expanded(
                      child: Seg<MidiPage>(
                        items: [for (final p in pages) (p, p.label)],
                        icons: {for (final p in pages) p: p.icon},
                        value: page,
                        onChanged: (p) => midiPage.value = p,
                      ),
                    ),
                    const SizedBox(width: 8),
                    SenseMaxButton(() => widget.full ? Navigator.of(context).maybePop() : openMidiMax(context, s), close: widget.full),
                  ],
                ),
              ),
              Expanded(
                child: Padding(
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
                  child: LayoutBuilder(
                    builder: (context, room) => switch (page) {
                      MidiPage.played => _playedIn(s, room),
                      MidiPage.keys => _keys(s, room, scale),
                      MidiPage.pads => _pads(room),
                      MidiPage.sound => _sound(s, room, scale),
                    },
                  ),
                ),
              ),
              if (_setErr(s) case final e?) Padding(padding: const EdgeInsets.fromLTRB(18, 0, 16, 8), child: e),
            ],
          ),
        );
      },
    );
  }

  /// On a car's low, wide screen: its pages and what goes with the one on view in the column, the keys (the
  /// pads, the message) beside it with all of the height.
  Widget _carPage(SensorPort s, List<MidiPage> pages, MidiPage page, double scale) => LayoutBuilder(
    builder: (context, box) {
      const edge = 10.0;
      final (octaves, rows) = _board(box.maxWidth - CarSplit.sideOf(box.maxWidth) - 1 - 2 * edge, box.maxHeight - 2 * edge);
      final (_, down, up) = _octaves(octaves, rows);
      return CarSplit(
        side: [
          ...widget.lead,
          Seg<MidiPage>(
            items: [for (final p in pages) (p, p.label)],
            icons: {for (final p in pages) p: p.icon},
            value: page,
            onChanged: (p) => midiPage.value = p,
          ),
          ?_setErr(s),
          if (page == MidiPage.keys) ...[CarKeys([('Octave', Ph.minus, C.accent, down), ('Octave', Ph.plus, C.accent, up)]), _instrument(s)],
          if (page == MidiPage.pads) _volumeBar(s, under: true),
          CarKeys([('Full screen', Ph.arrowsOut, C.text, () => openMidiMax(context, s))]),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 4),
            child: Row(
              children: [
                Expanded(child: Text(s.unit.toUpperCase(), style: T.label)),
                s.midiHere ? const Tag('LIVE', color: C.green) : const Tag('Not plugged in', color: C.amber),
              ],
            ),
          ),
        ],
        child: Padding(
          padding: const EdgeInsets.all(edge),
          child: LayoutBuilder(
            builder: (context, room) => switch (page) {
              MidiPage.played => _playedIn(s, room),
              MidiPage.keys => _keyboards(s, octaves, rows),
              MidiPage.pads => _pads(room),
              MidiPage.sound => _sound(s, room, scale),
            },
          ),
        ),
      );
    },
  );

  int _prog(SensorPort s) => s.numOn('prog')?.toInt() ?? 1;

  /// A button's height, and a setting's tile's, at that text scale.
  static double _btnH(double scale) => 24 + 18 * scale;
  static double _tileH(double scale) => 18 + 37 * scale;

  /// The keyboards a room [w] by [h] has place for: how many whole octaves (and the C above) in a row, their
  /// keys wide enough for a finger, and how many rows, each an octave's worth higher than the one under it:
  /// on a phone held upright two, on a car's screen two wherever they fit.
  static (int, int) _board(double w, double h) {
    final car = CarScreen.I.on;
    final octaves = ((w / (car ? 42 : 44) - 1) / 7).floor().clamp(1, 4);
    return (octaves, car && h >= 240 || octaves == 1 && h >= 280 ? 2 : 1);
  }

  /// The lowest key of those keyboards, and what moves them an octave down and up (null at the ends).
  static (int, VoidCallback?, VoidCallback?) _octaves(int octaves, int rows) {
    final span = 12 * octaves * rows;
    final first = (midiFirst.value ?? 60 - 12 * (octaves * rows ~/ 2)).clamp(_lowest, _highest - span);
    void move(int by) => midiFirst.value = (first + by).clamp(_lowest, _highest - span);
    return (first, first > _lowest ? () => move(-12) : null, first < _highest - span ? () => move(12) : null);
  }

  static const _tall = 260.0; // a keyboard's height where there is room; no taller

  /// The keyboards, the highest at the top.
  Widget _keyboards(SensorPort s, int octaves, int rows) {
    final (first, _, _) = _octaves(octaves, rows);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      mainAxisSize: MainAxisSize.min,
      children: [
        for (var r = rows - 1; r >= 0; r--) ...[
          if (r < rows - 1) const SizedBox(height: 8),
          Flexible(
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxHeight: _tall),
              child: _PlayKeys(
                key: ValueKey('midi-keys-$r'),
                first: first + 12 * octaves * r,
                whites: 7 * octaves + 1,
                lit: s.midiKeys,
                play: _key,
              ),
            ),
          ),
        ],
      ],
    );
  }

  Widget _keys(SensorPort s, BoxConstraints room, double scale) {
    final btn = _btnH(scale) + 8, octave = room.maxHeight >= btn + 100;
    final left = room.maxHeight - (octave ? btn : 0);
    // the instrument over the keys while those keep a finger's height; the other settings where the keys
    // stay as tall as they get
    final set = _settings(s, room.maxWidth, scale), one = set.first.$1 + 8;
    final named = left >= one + 130;
    final (octaves, rows) = _board(room.maxWidth, left - (named ? one : 0));
    final (_, down, up) = _octaves(octaves, rows);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (octave) ...[
          SizedBox(
            height: _btnH(scale),
            child: Row(
              children: [
                Expanded(child: Btn('Octave', icon: Ph.minus, expand: true, onTap: down)),
                const SizedBox(width: 8),
                Expanded(child: Btn('Octave', icon: Ph.plus, expand: true, onTap: up)),
              ],
            ),
          ),
          const SizedBox(height: 8),
        ],
        if (named)
          for (final w in _fitting(set, math.max(one, left - rows * (_tall + 8)))) ...[w, const SizedBox(height: 8)],
        Flexible(child: _keyboards(s, octaves, rows)),
      ],
    );
  }

  Widget _pads(BoxConstraints room) => _MidiGrid(
    [for (final (_, name) in midiPads) name],
    (i, size) => _MidiCell(midiPads[i].$2, size, key: ValueKey('midi-pad-$i'), on: _struck.contains(i), down: () => _pad(i)),
    across: room.maxWidth > room.maxHeight ? const [4, 2] : const [2, 4],
  );

  Widget _sound(SensorPort s, BoxConstraints room, double scale) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      for (final (i, w) in _fitting(_settings(s, room.maxWidth, scale), room.maxHeight + 8).indexed) ...[if (i > 0) const SizedBox(height: 8), w],
    ],
  );

  /// The first of [rows] that fit in [height], each with 8 under it.
  static List<Widget> _fitting(List<(double, Widget)> rows, double height) {
    final out = <Widget>[];
    for (final (h, w) in rows) {
      if ((height -= h + 8) < 0) break;
      out.add(SizedBox(height: h, child: w));
    }
    return out;
  }

  /// Its instrument: a tap picks another.
  Widget _instrument(SensorPort s) => _MidiSet(
    'Instrument',
    '${_prog(s)}  ${midiProg(_prog(s))}',
    key: const ValueKey('midi-instrument'),
    icon: Ph.pianoKeys,
    tap: () => pickMidiInstrument(context, s),
  );

  /// Its volume: the slider between its name and how loud it is, or [under] them in a narrow column.
  Widget _volumeBar(SensorPort s, {bool under = false}) {
    final said = s.numOn('vol') ?? 0;
    // the finger's own until the Recon says the same, or for 2 s
    if (!_sliding && _vol != null && (_vol!.round() == said.round() || timeNow().difference(_volAt) > const Duration(seconds: 2))) _vol = null;
    final vol = (_vol ?? said).clamp(0.0, 100.0);
    final slider = SliderTheme(
      data: SliderTheme.of(context).copyWith(
        trackHeight: 3,
        activeTrackColor: C.accent,
        inactiveTrackColor: C.silkLine,
        thumbColor: C.accent,
        overlayColor: C.accent.withValues(alpha: 0.1),
        thumbShape: const RoundSliderThumbShape(enabledThumbRadius: 8),
        tickMarkShape: SliderTickMarkShape.noTickMark, // a hundred of them on a desktop
      ),
      child: Slider(
        key: const ValueKey('midi-volume'),
        value: vol,
        max: 100,
        divisions: 100,
        onChanged: (v) => _volume(v, last: false),
        onChangeEnd: (v) => _volume(v, last: true),
      ),
    );
    const name = Text('VOLUME', style: T.silk);
    final much = Text('${vol.round()} %', style: T.row);
    return Panel(
      margin: EdgeInsets.zero,
      padding: const EdgeInsets.symmetric(horizontal: 12),
      child: under
          ? Padding(
              padding: const EdgeInsets.only(top: 8),
              child: Column(children: [Row(children: [const Expanded(child: name), much]), SizedBox(height: 44, child: slider)]),
            )
          : Row(children: [name, Expanded(child: slider), much]),
    );
  }

  /// What is set on the unit, the most used first, in rows and their heights: two to a row where there is
  /// width for them.
  List<(double, Widget)> _settings(SensorPort s, double width, double scale) {
    final rev = s.numOn('rev')?.toInt() ?? 0;
    final thru = s.numOn('thru');
    final tile = _tileH(scale) + (CarScreen.I.on ? 3 : 0); // (a car's small words are larger beside its others)
    final half = (width - 8) / 2, icons = btnIconFits(context, 'Port mode', half);
    // two to a row where the longest instrument's name is whole in half of it
    final wide = _textSize(context, '120  Reverse cymbal', T.row).width + 48 <= half;
    Widget pair(Widget a, Widget? b) => Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Expanded(child: a),
        if (b != null) ...[const SizedBox(width: 8), Expanded(child: b)],
      ],
    );
    return [
      if (wide) (tile, pair(_instrument(s), _volumeBar(s))) else ...[(tile, _instrument(s)), (math.max(48, _btnH(scale)), _volumeBar(s))],
      (
        tile,
        pair(
          _MidiSet('Reverb', midiReverb(rev), key: const ValueKey('midi-reverb'), icon: Ph.caretDown, lit: rev > 0, tap: () => pickMidiReverb(context, s)),
          // the Unit MIDI: whether what is played in goes on to its synthesizer and its MIDI OUT
          thru == null
              ? null
              : _MidiSet(
                  'Thru',
                  thru != 0 ? 'On' : 'Off',
                  key: const ValueKey('midi-thru'),
                  icon: Ph.power,
                  lit: thru != 0,
                  tap: () => unawaited(_synth('thru ${thru != 0 ? 'off' : 'on'}')),
                ),
        ),
      ),
      (
        _btnH(scale),
        pair(
          Btn('Stop all', icon: icons ? Ph.stop : null, expand: true, onTap: () => unawaited(_synth('stop'))),
          Btn('Port mode', icon: icons ? Ph.plug : null, expand: true, onTap: () => pickGrovePortMode(context, s)),
        ),
      ),
    ];
  }

  Widget _playedIn(SensorPort s, BoxConstraints room) {
    final c = s.chipWith('msg', -1);
    final msg = '${c?.vals['msg'] ?? ''}';
    final keys = s.midiKeys.toList()..sort();
    final bpm = s.numOn('bpm'), ch = s.numOn('mch'), n = s.numOn('n');
    Size sized(String text, TextStyle style) => _textSize(context, text, style);

    // the message in the largest type that has the longest there is on one line, the numbers under it; then,
    // where there is room, every key there is
    TextStyle big(double size) => T.num.copyWith(fontSize: size, height: 1.2);
    final inner = room.maxWidth - 30, cells = 24 + sized('0', T.silk).height + sized('0', T.num.copyWith(fontSize: 19)).height;
    final label = sized('0', T.label).height + 2;
    double head(double size, double pad) => 2 + 2 * pad + label + sized('0', big(size)).height + sized('0', T.row).height;
    var size = 15.0, pad = 5.0;
    for (final (z, p) in const [(36.0, 12.0), (28.0, 12.0), (22.0, 10.0), (18.0, 6.0)]) {
      if (sized('CONTROL 119: 127', big(z)).width > inner || head(z, p) + 8 + cells > room.maxHeight) continue;
      (size, pad) = (z, p);
      break;
    }
    final numbers = head(size, pad) + 8 + cells <= room.maxHeight;
    final strip = room.maxHeight - head(size, pad) - cells - 16 >= 64;
    // the keys held by their names, or their number where those need more than a line; the line stays when
    // none is
    var held = keys.map(midiNote).join('  ');
    if (sized(held, T.row).width > inner) held = '${keys.length} keys held';
    if (keys.isEmpty) held = msg.isEmpty ? 'Waiting for its MIDI IN' : 'No key held';
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Panel(
          margin: EdgeInsets.zero,
          padding: EdgeInsets.symmetric(horizontal: 14, vertical: pad),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              if (head(size, pad) <= room.maxHeight) ...[const Text('LAST MESSAGE', style: T.label), const SizedBox(height: 2)],
              Text(
                msg.isNotEmpty ? msg : (s.midiHere ? 'Nothing yet' : 'Not plugged in'),
                style: big(size).copyWith(color: msg.isNotEmpty ? C.text : C.muted),
              ),
              Text(held, style: T.row.copyWith(color: keys.isEmpty ? C.muted : C.accent)),
            ],
          ),
        ),
        if (numbers) ...[
          const SizedBox(height: 8),
          _Cells([
            ('Channel', ch == null ? '--' : ch.toStringAsFixed(0), C.text),
            ('Tempo', bpm == null ? (msg.isEmpty ? '--' : 'No clock') : '${bpm.toStringAsFixed(0)} BPM', C.text),
            ('Messages', n == null ? '0' : n.toStringAsFixed(0), C.text),
          ]),
        ],
        if (strip) ...[
          const SizedBox(height: 8),
          Flexible(
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxHeight: 110),
              child: Panel(
                margin: EdgeInsets.zero,
                padding: const EdgeInsets.fromLTRB(10, 10, 10, 6),
                child: _MidiStrip(s.midiKeys),
              ),
            ),
          ),
        ],
      ],
    );
  }
}

/// The unit's pages over the whole screen: more keys (a phone turned sideways has the most), and everything
/// there is to set. A phone's system bars go, a desktop's window goes full screen; the button, Esc or the
/// back gesture leaves.
void openMidiMax(BuildContext context, SensorPort s) =>
    Navigator.of(context).push(MaterialPageRoute<void>(fullscreenDialog: true, builder: (_) => _MidiMaxPage(s)));

class _MidiMaxPage extends StatefulWidget {
  const _MidiMaxPage(this.s);
  final SensorPort s;
  @override
  State<_MidiMaxPage> createState() => _MidiMaxPageState();
}

class _MidiMaxPageState extends State<_MidiMaxPage> {
  static bool get _phone => defaultTargetPlatform == TargetPlatform.android || defaultTargetPlatform == TargetPlatform.iOS;

  @override
  void initState() {
    super.initState();
    if (_phone) {
      unawaited(SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky));
      // FPV's picture leaves the phone held upright
      unawaited(SystemChrome.setPreferredOrientations([DeviceOrientation.portraitUp, DeviceOrientation.landscapeLeft, DeviceOrientation.landscapeRight]));
    }
    if (desktopApp) unawaited(DeskWindow.fullScreen(true));
  }

  @override
  void dispose() {
    if (_phone) unawaited(layoutBars());
    if (desktopApp) unawaited(DeskWindow.fullScreen(false));
    super.dispose();
  }

  // the unit pulled out, or its name changed: the board says so, not the unit's own lines
  @override
  Widget build(BuildContext context) => CallbackShortcuts(
    bindings: {const SingleActivator(LogicalKeyboardKey.escape): () => Navigator.of(context).maybePop()},
    child: Focus(
      autofocus: true,
      child: Scaffold(
        resizeToAvoidBottomInset: !CarScreen.I.on, // (a car's keyboard lies over it: the box typed into keeps clear by itself)
        backgroundColor: C.bg,
        body: SafeArea(
          child: ShownBuilder(listenable: Board.I, builder: (context, _) => GroveMidiView(widget.s, full: true)),
        ),
      ),
    ),
  );
}

/// Every note there is on one narrow keyboard, the [held] ones marked, each octave's C named under it.
class _MidiStrip extends StatelessWidget {
  const _MidiStrip(this.held);
  final Set<int> held;
  static const _whites = 75; // C-1 to G9

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final octave = box.maxWidth * 7 / _whites;
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Expanded(child: CustomPaint(painter: _KeyboardPainter(0, _whites, held, wide: 4), child: const SizedBox.expand())),
          const SizedBox(height: 2),
          Row(
            children: [
              // the lowest octave's name (C-1) is the longest and says the least: left out
              SizedBox(width: octave),
              for (var o = 0; o < 10; o++)
                SizedBox(
                  width: o < 9 ? octave : octave * 5 / 7,
                  child: Text('C$o', maxLines: 1, softWrap: false, style: T.code.copyWith(fontSize: 10)),
                ),
            ],
          ),
        ],
      );
    },
  );
}

/// The instruments to pick from: their sixteen families, then a family's eight. One picked sounds at once,
/// so a few can be tried on the way.
Future<void> pickMidiInstrument(BuildContext context, SensorPort s) => _midiSheet(
  context,
  (scale) => 60 + 8 * 56 * scale,
  (_) => _MidiInstruments(s),
);

class _MidiInstruments extends StatefulWidget {
  const _MidiInstruments(this.s);
  final SensorPort s;
  @override
  State<_MidiInstruments> createState() => _MidiInstrumentsState();
}

class _MidiInstrumentsState extends State<_MidiInstruments> {
  int? _fam; // null: the families

  Future<void> _pick(int prog) async {
    await _synth('prog $prog');
    await _synth('note 60 $_keyVel 600');
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.s.midiGen,
    builder: (context, _) {
      final now = (widget.s.numOn('prog')?.toInt() ?? 1) - 1, fam = _fam;
      final across = MediaQuery.sizeOf(context).width >= 560 ? const [4, 2] : const [2];
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _MidiSheetHead(fam == null ? 'Instrument' : midiFams[fam], back: fam == null ? null : () => setState(() => _fam = null)),
          Expanded(
            child: fam == null
                ? _MidiGrid(
                    midiFams,
                    (i, size) => _MidiCell(midiFams[i], size, key: ValueKey('midi-fam-$i'), on: now ~/ 8 == i, tap: () => setState(() => _fam = i)),
                    across: across,
                    sizes: const [14, 12, 11],
                    gap: 6,
                  )
                : _MidiGrid(
                    [for (var i = fam * 8; i < fam * 8 + 8; i++) '${i + 1}  ${midiProgs[i]}'],
                    (n, size) {
                      final i = fam * 8 + n;
                      return _MidiCell('${i + 1}  ${midiProgs[i]}', size, key: ValueKey('midi-prog-${i + 1}'), on: now == i, tap: () => unawaited(_pick(i + 1)));
                    },
                    across: across,
                    sizes: const [14, 12, 11],
                    gap: 6,
                  ),
          ),
        ],
      );
    },
  );
}

/// The reverbs to pick from.
Future<void> pickMidiReverb(BuildContext context, SensorPort s) => _midiSheet(
  context,
  (scale) => 60 + 3 * 60 * scale,
  (c) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const _MidiSheetHead('Reverb'),
      Expanded(
        child: _MidiGrid(
          midiReverbs,
          (i, size) => _MidiCell(midiReverbs[i], size, on: s.numOn('rev') == i, tap: () {
            Navigator.pop(c);
            unawaited(_synth('reverb $i'));
          }),
          across: const [3],
          sizes: const [14, 12, 11],
          gap: 6,
        ),
      ),
    ],
  ),
);

/// A sheet's head, and [back] to the step before where there is one.
class _MidiSheetHead extends StatelessWidget {
  const _MidiSheetHead(this.title, {this.back});
  final String title;
  final VoidCallback? back;
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: back,
    child: Padding(
      padding: const EdgeInsets.fromLTRB(2, 10, 0, 14), // a finger's height: it is the way back
      child: SectionLine(lead: Icon(back == null ? Ph.pianoKeys : Ph.caretLeft, size: 15, color: back == null ? C.silk : C.accent), title: Text(title.toUpperCase(), style: T.label)),
    ),
  );
}
